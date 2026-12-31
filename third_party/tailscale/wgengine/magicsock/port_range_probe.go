// Copyright (c) Tailscale Inc & contributors
// SPDX-License-Identifier: BSD-3-Clause

package magicsock

import (
	"bytes"
	"encoding/binary"
	"math/rand"
	"net"
	"net/netip"
	"sort"
	"sync"
	"sync/atomic"
	"time"

	"tailscale.com/tailcfg"
	"tailscale.com/tstime/mono"
)

// Route-B UU-style NAT traversal on the main magicsock UDP socket.
//
// Copied from GameViewer's Enhanced Hole Punching (route B, primary socket only):
//   - No separate data-carrying tunnel socket: 4-byte punch packets go out on
//     c.pconn4, so NAT mappings belong to the main socket itself and WireGuard/disco
//     run natively on it with zero endpoint-port mismatch.
//   - ① SelectStrategy matrix (RVA 0x210e9a): classify local NAT via multi-STUN
//     mapped ports (Cone / LinearSymmeric / RandomSymmeric, delta & lastPort),
//     combine with remote NAT type received via signaling to pick strategy 0..10.
//     Linear strategies extrapolate ports by delta (k=1..50, or k*local_delta for
//     BothLinear), with a 5s random-port fallback for Cone->Linear. Fixed target
//     sets rotate on a 20s epoch and are sent one-by-one from a pending queue
//     (like UU's +0x768/+0x758 DoPunch loop), never golden-ratio scanning 65535 ports.
//   - ② NAT type / delta / lastPort + measured public STUN mappings are exchanged
//     over native disco.CallMeMaybe. We append 3 reserved TEST-NET-2 (RFC 5737)
//     marker addresses 198.51.100.{1,2,3} whose *ports* carry natType/delta/lastPort,
//     plus up to 4 real measured STUN mapped IP:Port candidates. handleCallMeMaybe
//     strips the 3 markers before native endpoint processing (so we never ping
//     reserved addresses), while native CallMeMaybe automatically pings our real
//     measured mapped addresses on the peer side.
//   - ③ Firewall TCP precheck (RVA 0x214858): TCP connect 119.29.29.29:53 and
//     223.5.5.5:53 (10s after start, 5s timeout). If both fail: log
//     "found firewall, stop punch" and stop punching; recheck periodically.
//   - On receiving a punch packet on the main socket: reply to request (never to
//     response -> no ACK storm), lock peer source address and inject it into
//     endpointState to kick native disco pings. Once a native direct path is
//     active and receiving, stop punching for that peer (UU ++punch_epoch_).

const (
	uuPunchReqLen = 4

	punchEpochDuration     = 20 * time.Second // UU default +0x9f0 = 20000ms
	punchSendInterval      = 15 * time.Millisecond
	punchLinearCount       = 50  // UU ConePunchToLinearSymmeric count=50
	punchRandomCount       = 500 // UU ConePunchToRandomSymmeric count=500
	punchWarmupRandomCount = 250 // UU strategy 0/1 branch A random batch
	punchBothLinearK       = 30  // UU BothLinearSymmeric k=30
	punchConeLinearBudget  = 5 * time.Second
	punchSlowThreshold     = 90 * time.Second
	punchSlowInterval      = 2 * time.Second
	punchAssistDuration    = 8 * time.Second
	punchStunProbePeriod   = 40 * time.Second
	punchLockIdleTimeout   = 20 * time.Second

	punchFwInitialDelay = 10 * time.Second  // UU +0x9f8 = 10000ms
	punchFwTimeout      = 5 * time.Second   // UU +0xa00 = 5000ms
	punchFwRecheckOK    = 120 * time.Second // UU +0xa10 = 120000ms budget
	punchFwRetryBlocked = 30 * time.Second
)

var (
	uuPunchReq  = []byte{0x05, 0x84, 0x95, 0x04}
	uuPunchResp = []byte{0xfe, 0x73, 0xa4, 0xc6}
	stunCookie  = []byte{0x21, 0x12, 0xa4, 0x42}

	// Reserved metadata carriers inside CallMeMaybe.MyNumber (stripped on receipt).
	cmmMetaDeltaIP = netip.MustParseAddr("198.51.100.2")
	cmmMetaLastIP  = netip.MustParseAddr("198.51.100.3")
	cmmMetaNatIP   = netip.MustParseAddr("198.51.100.1")
)

// UU NAT classification enum values (ClassifyNatType @ RVA 0x210634).
const (
	natNone   = 0
	natCone   = 1
	natLinear = 2
	natRandom = 3
)

type natInfo struct {
	ready    bool
	nat      int
	delta    int
	lastPort int
	ports    []uint16
	addrs    []netip.AddrPort // measured public STUN IP:Port mappings
}

type remoteNatInfo struct {
	updatedAt time.Time
	nat       int
	delta     int
	lastPort  int
}

type punchPeerState struct {
	ip          netip.Addr
	mu          sync.Mutex
	epoch       int64
	targets     []netip.AddrPort // fixed backup target set (+0x758)
	queue       []netip.AddrPort // pending send queue (+0x768)
	strategy    uint8
	builtAt     time.Time
	fallbackAt  time.Time // strategy 2: 5s random-port fallback
	fallbackDue bool
	firstSeenAt time.Time
	locked      bool
	lockedTo    netip.AddrPort
	lockedAt    time.Time
	lastRecv    time.Time
	lastPunchTx time.Time
	lastAssist  time.Time
	stoppedLog  bool

	lastInjectIP netip.AddrPort
	lastInjectAt time.Time
}

type punchTunnel struct {
	c *Conn

	mu     sync.Mutex
	peers  map[netip.Addr]*punchPeerState
	closed bool

	natMu          sync.Mutex
	stunTxidPrefix [4]byte
	stunPorts      []uint16
	stunAddrs      []netip.AddrPort
	localNat       natInfo
	lastStunProbe  time.Time
	lastNatReport  string

	remoteMu   sync.Mutex
	remoteNats map[*endpoint]remoteNatInfo

	rngMu sync.Mutex
	rng   *rand.Rand

	firewallBlocked atomic.Bool
}

func newPunchTunnel(c *Conn) *punchTunnel {
	pt := &punchTunnel{
		c:          c,
		peers:      make(map[netip.Addr]*punchPeerState),
		remoteNats: make(map[*endpoint]remoteNatInfo),
		rng:        rand.New(rand.NewSource(time.Now().UnixNano())),
	}
	seed := time.Now().UnixNano()
	pt.stunTxidPrefix = [4]byte{0x53, 0x44, byte(seed >> 8), byte(seed)} // "SD" + 2 seed bytes
	go pt.controlLoop()
	go pt.sendLoop()
	go pt.firewallLoop()
	c.logf("magicsock: route-B punch started: UU 8-strategy matrix + CallMeMaybe NAT exchange + firewall precheck on main socket")
	return pt
}

// selectPunchStrategy mirrors UU SelectStrategy (RVA 0x210e9a).
func selectPunchStrategy(localNAT, remoteNAT int) uint8 {
	if localNAT == natNone || remoteNAT == natNone {
		return 0
	}
	switch {
	case localNAT == natCone && remoteNAT == natCone:
		return 1
	case localNAT == natCone && remoteNAT == natLinear:
		return 2
	case localNAT == natLinear && remoteNAT == natCone:
		return 3
	case localNAT == natCone && remoteNAT == natRandom:
		return 4
	case localNAT == natRandom && remoteNAT == natCone:
		return 5
	case localNAT == natLinear && remoteNAT == natLinear:
		return 6
	case localNAT == natLinear && remoteNAT == natRandom:
		return 7
	case localNAT == natRandom && remoteNAT == natLinear:
		return 8
	case localNAT == natRandom && remoteNAT == natRandom:
		return 9
	default:
		return 10
	}
}

// pairPriority mirrors UU GetStunCandidateGroupPairPriority (RVA 0x2143d4).
func pairPriority(localNAT, remoteNAT, localPort, remotePort int) int {
	bonus := 90
	switch {
	case localNAT == natNone || remoteNAT == natNone:
		bonus = 70
	case localNAT == natCone && remoteNAT == natLinear:
		bonus = 10
	case localNAT == natCone && remoteNAT == natRandom:
		bonus = 20
	case localNAT == natCone && remoteNAT == natCone:
		bonus = 30
	case localNAT == natLinear && remoteNAT == natLinear:
		bonus = 40
	case localNAT == natLinear && remoteNAT == natRandom:
		bonus = 50
	case localNAT == natRandom && remoteNAT == natRandom:
		bonus = 60
	}
	return (localPort+remotePort)*100 + bonus
}

// classifyNATType mirrors UU's classifier (0x210634) for our primary socket.
func classifyNATType(ports []uint16, stunServerCount int) (nat int, delta int, lastPort int) {
	if len(ports) == 0 {
		return natNone, 0, 0
	}
	sp := append([]uint16(nil), ports...)
	sort.Slice(sp, func(i, j int) bool { return sp[i] < sp[j] })
	uniq := []uint16{sp[0]}
	for _, p := range sp[1:] {
		if p != uniq[len(uniq)-1] {
			uniq = append(uniq, p)
		}
	}
	lastPort = int(uniq[len(uniq)-1])
	switch len(uniq) {
	case 1:
		if stunServerCount >= 2 {
			return natCone, 0, lastPort
		}
		return natRandom, 0, lastPort
	case 2:
		return natRandom, 0, lastPort
	default:
		d := int(uniq[1]) - int(uniq[0])
		if d == 0 {
			return natCone, 0, lastPort
		}
		for i := 2; i < len(uniq); i++ {
			if int(uniq[i])-int(uniq[i-1]) != d {
				return natRandom, 0, lastPort
			}
		}
		return natLinear, d, lastPort
	}
}

func (pt *punchTunnel) stunServers() []netip.AddrPort {
	c := pt.c
	c.mu.Lock()
	dm := c.derpMap
	c.mu.Unlock()
	if dm == nil {
		return nil
	}
	out := make([]netip.AddrPort, 0, 4)
	seen := make(map[string]bool)
	for _, r := range dm.Regions {
		if r == nil {
			continue
		}
		for _, n := range r.Nodes {
			if n == nil || n.IPv4 == "" || n.STUNPort <= 0 {
				continue
			}
			ip, err := netip.ParseAddr(n.IPv4)
			if err != nil || !ip.IsValid() || !ip.Is4() {
				continue
			}
			port := n.STUNPort
			if port == 0 {
				port = 3478
			}
			ap := netip.AddrPortFrom(ip, uint16(port))
			if !seen[ap.String()] {
				seen[ap.String()] = true
				out = append(out, ap)
				if len(out) >= 4 {
					return out
				}
			}
		}
	}
	return out
}

func (pt *punchTunnel) hasMainV4Socket() bool {
	return pt.c.pconn4.groupAtomic.Load() != nil && pt.c.pconn4.connAt(0) != nil
}

func (pt *punchTunnel) probeLocalNAT() {
	if !pt.hasMainV4Socket() || pt.firewallBlocked.Load() {
		return
	}
	servers := pt.stunServers()
	if len(servers) == 0 {
		return
	}
	var req [20]byte
	req[0], req[1] = 0x00, 0x01 // Binding Request
	req[2], req[3] = 0x00, 0x00
	copy(req[4:8], stunCookie)
	copy(req[8:12], pt.stunTxidPrefix[:])
	now := time.Now()
	binary.BigEndian.PutUint64(req[12:20], uint64(now.UnixNano()))

	pt.natMu.Lock()
	pt.stunPorts = nil
	pt.stunAddrs = nil
	pt.lastStunProbe = now
	pt.natMu.Unlock()

	for _, srv := range servers {
		_, _ = pt.c.pconn4.WriteToUDPAddrPort(req[:], srv)
	}
	go func() {
		time.Sleep(1500 * time.Millisecond)
		pt.natMu.Lock()
		ports := append([]uint16(nil), pt.stunPorts...)
		nat, delta, lastPort := classifyNATType(ports, len(servers))
		pt.localNat = natInfo{
			ready:    true,
			nat:      nat,
			delta:    delta,
			lastPort: lastPort,
			ports:    ports,
			addrs:    append([]netip.AddrPort(nil), pt.stunAddrs...),
		}
		ln := pt.localNat
		pt.natMu.Unlock()

		natName := map[int]string{natNone: "None", natCone: "Cone", natLinear: "LinearSymmeric", natRandom: "RandomSymmeric"}[nat]
		rep := natName
		if nat == natLinear {
			rep += " delta=" + itoa(delta)
		}
		pt.natMu.Lock()
		lastRep := pt.lastNatReport
		pt.lastNatReport = rep
		pt.natMu.Unlock()
		if rep != lastRep {
			pt.c.logf("magicsock: punch local NAT classified as %s (lastPort=%d, distinctPorts=%d, samples=%v)", rep, lastPort, len(ln.ports), ln.ports)
		}
	}()
}

func itoa(v int) string {
	if v == 0 {
		return "0"
	}
	neg := v < 0
	if neg {
		v = -v
	}
	var buf [20]byte
	i := len(buf)
	for v > 0 {
		i--
		buf[i] = byte('0' + v%10)
		v /= 10
	}
	if neg {
		i--
		buf[i] = '-'
	}
	return string(buf[i:])
}

// ---------- ② NAT parameters exchange via native CallMeMaybe ----------

// augmentCallMeMaybeAddrs appends NAT-type/delta/lastPort markers and our measured
// public STUN mapping candidates to a native CallMeMaybe MyNumber list.
func (pt *punchTunnel) augmentCallMeMaybeAddrs(eps []netip.AddrPort) []netip.AddrPort {
	if pt == nil || pt.firewallBlocked.Load() {
		return eps
	}
	pt.natMu.Lock()
	ln := pt.localNat
	pt.natMu.Unlock()
	if !ln.ready {
		return eps
	}

	out := make([]netip.AddrPort, 0, len(eps)+7)
	seen := make(map[netip.AddrPort]bool, cap(out))
	add := func(ap netip.AddrPort) {
		if !ap.IsValid() || seen[ap] {
			return
		}
		seen[ap] = true
		out = append(out, ap)
	}
	for _, ep := range eps {
		add(ep)
	}

	// Up to 4 real measured STUN public IP:Port mappings: native handleCallMeMaybe
	// on the peer will automatically send disco pings to these and open our pinhole.
	addedMapped := 0
	for _, ma := range ln.addrs {
		if addedMapped >= 4 {
			break
		}
		if isPublicPunchIPv4(ma.Addr()) {
			add(ma)
			addedMapped++
		}
	}

	// Metadata markers (stripped by peer's handleCallMeMaybe before native logic).
	add(netip.AddrPortFrom(cmmMetaNatIP, uint16(ln.nat)))
	add(netip.AddrPortFrom(cmmMetaDeltaIP, uint16(clampUint16(ln.delta))))
	add(netip.AddrPortFrom(cmmMetaLastIP, uint16(clampUint16(ln.lastPort))))
	return out
}

func clampUint16(v int) int {
	if v < 0 {
		return 0
	}
	if v > 65535 {
		return 65535
	}
	return v
}

// filterAndRecordCallMeMaybe is called from handleCallMeMaybe before de.mu.Lock().
// It records remote NAT type/delta/lastPort and removes our reserved marker
// addresses from MyNumber so native code never pings them.
func (pt *punchTunnel) filterAndRecordCallMeMaybe(de *endpoint, myNumber []netip.AddrPort) []netip.AddrPort {
	var (
		hasMeta  bool
		natVal   int = natNone
		deltaVal int
		lastVal  int
		filtered = make([]netip.AddrPort, 0, len(myNumber))
	)
	for _, ap := range myNumber {
		ip := ap.Addr()
		switch ip {
		case cmmMetaNatIP:
			hasMeta = true
			natVal = int(ap.Port())
			continue
		case cmmMetaDeltaIP:
			hasMeta = true
			deltaVal = int(ap.Port())
			continue
		case cmmMetaLastIP:
			hasMeta = true
			lastVal = int(ap.Port())
			continue
		}
		filtered = append(filtered, ap)
	}
	if hasMeta && de != nil {
		if natVal < 0 || natVal > 3 {
			natVal = natNone
		}
		pt.remoteMu.Lock()
		old, ok := pt.remoteNats[de]
		pt.remoteNats[de] = remoteNatInfo{
			updatedAt: time.Now(),
			nat:       natVal,
			delta:     deltaVal,
			lastPort:  lastVal,
		}
		pt.remoteMu.Unlock()
		if !ok || old.nat != natVal || old.delta != deltaVal || old.lastPort != lastVal {
			pt.c.logf("magicsock: punch learned peer NAT via CallMeMaybe: nat=%d delta=%d lastPort=%d", natVal, deltaVal, lastVal)
		}
	}
	return filtered
}

func (pt *punchTunnel) getRemoteNat(de *endpoint) remoteNatInfo {
	if de == nil {
		return remoteNatInfo{nat: natCone, lastPort: 0}
	}
	pt.remoteMu.Lock()
	rn, ok := pt.remoteNats[de]
	pt.remoteMu.Unlock()
	if !ok || time.Since(rn.updatedAt) > 3*time.Minute {
		// Until peer's CallMeMaybe arrives, assume Cone (native CallMeMaybe/STUN
		// behavior) but keep default fallback; once learned we use real value.
		return remoteNatInfo{nat: natCone}
	}
	return rn
}

// ---------- peer collection & ① strategy target building ----------

// peerCandidates returns active peer public IPv4 seed ports and endpoint handles,
// plus whether a native direct path is already active ("writable p2p").
func (pt *punchTunnel) collectPeerTargets() (map[netip.Addr][]uint16, map[netip.Addr]*endpoint, map[netip.Addr]bool) {
	c := pt.c
	c.mu.Lock()
	eps := make([]*endpoint, 0, len(c.peerMap.byNodeKey))
	for _, pi := range c.peerMap.byNodeKey {
		if pi != nil && pi.ep != nil {
			eps = append(eps, pi.ep)
		}
	}
	c.mu.Unlock()

	seedPorts := make(map[netip.Addr][]uint16)
	ipOwner := make(map[netip.Addr]*endpoint)
	directOK := make(map[netip.Addr]bool)
	for _, de := range eps {
		if de == nil {
			continue
		}
		de.mu.Lock()
		hasDirect := de.bestAddr.epAddr.ap.IsValid() && de.bestAddr.epAddr.ap.Addr() != tailcfg.DerpMagicIPAddr
		lastRx := de.lastRecvUDPAny.Load()
		isActiveDirect := hasDirect && !lastRx.IsZero() && mono.Since(lastRx) < 15*time.Second
		for ap := range de.endpointState {
			ip := ap.Addr()
			if !ap.IsValid() || !ip.Is4() || ip == tailcfg.DerpMagicIPAddr {
				continue
			}
			if !isPublicPunchIPv4(ip) {
				continue
			}
			if isActiveDirect {
				directOK[ip] = true
			}
			seedPorts[ip] = append(seedPorts[ip], ap.Port())
			ipOwner[ip] = de
		}
		de.mu.Unlock()
	}
	return seedPorts, ipOwner, directOK
}

func isPublicPunchIPv4(ip netip.Addr) bool {
	if !ip.IsValid() || !ip.Is4() || ip.IsPrivate() || ip.IsLoopback() || ip.IsLinkLocalUnicast() || ip.IsUnspecified() {
		return false
	}
	// Exclude TEST-NET-1/2/3 and multicast/reserved.
	if ip.IsMulticast() || netip.MustParsePrefix("192.0.2.0/24").Contains(ip) ||
		netip.MustParsePrefix("198.51.100.0/24").Contains(ip) ||
		netip.MustParsePrefix("203.0.113.0/24").Contains(ip) {
		return false
	}
	if ip == tailcfg.DerpMagicIPAddr {
		return false
	}
	return !netip.MustParsePrefix("100.64.0.0/10").Contains(ip)
}

func (pt *punchTunnel) randomPorts(count int) []uint16 {
	pt.rngMu.Lock()
	defer pt.rngMu.Unlock()
	seen := make(map[uint16]bool, count)
	out := make([]uint16, 0, count)
	for len(out) < count {
		// Ephemeral public source ports live in 1024..65535.
		p := uint16(1024 + pt.rng.Intn(65535-1024))
		if !seen[p] {
			seen[p] = true
			out = append(out, p)
		}
	}
	sort.Slice(out, func(i, j int) bool { return out[i] < out[j] })
	return out
}

// buildStrategyTargets builds the fixed epoch target set using UU's SelectStrategy matrix.
func (pt *punchTunnel) buildStrategyTargets(ip netip.Addr, seeds []uint16, de *endpoint, epoch int64) (uint8, []netip.AddrPort, string, bool) {
	pt.natMu.Lock()
	ln := pt.localNat
	pt.natMu.Unlock()
	rn := pt.getRemoteNat(de)
	if !ln.ready {
		// Local NAT not measured yet: conservative small seed-anchor set only.
		out := make([]netip.AddrPort, 0, len(seeds))
		for _, p := range seeds {
			out = append(out, netip.AddrPortFrom(ip, p))
		}
		return 1, dedupTargets(out, 50), "pre-NAT seed set", false
	}

	strat := selectPunchStrategy(ln.nat, rn.nat)
	// Prioritize seed anchors using UU pair-priority formula (local NAT pair weight).
	lFirst := 41641
	if len(ln.ports) > 0 {
		lFirst = int(ln.ports[0])
	}
	sortedSeeds := append([]uint16(nil), seeds...)
	sort.SliceStable(sortedSeeds, func(i, j int) bool {
		return pairPriority(ln.nat, rn.nat, lFirst, int(sortedSeeds[i])) > pairPriority(ln.nat, rn.nat, lFirst, int(sortedSeeds[j]))
	})

	ports := make([]uint16, 0, punchRandomCount+len(sortedSeeds))
	addPort := func(p int) {
		if p > 0 && p <= 65535 {
			ports = append(ports, uint16(p))
		}
	}

	var desc string
	fallbackDue := false

	// Linear extrapolation helpers.
	linearAround := func(anchor, delta, count int) {
		if delta <= 0 {
			delta = 1
		}
		for k := 1; k <= count; k++ {
			addPort(anchor + k*delta)
		}
	}
	seedFallbackWindow := func() {
		// Small bounded window around known seeds if delta unknown.
		for _, s := range sortedSeeds {
			if len(ports) >= 120 {
				break
			}
			for k := 1; k <= 20 && len(ports) < 120; k++ {
				addPort(int(s) + k*64)
				addPort(int(s) - k*64)
			}
		}
	}

	switch strat {
	case 0, 1: // Cone-Cone or None: known Cone ports first; small warmup random pool on epoch
		for _, p := range sortedSeeds {
			addPort(int(p))
		}
		if strat == 0 {
			for _, p := range pt.randomPorts(punchWarmupRandomCount) {
				addPort(int(p))
			}
		}
		desc = "Cone/pre-known seeds + warmup"
	case 2: // Cone -> Linear: remote_port + k*delta (count=50), 5s random fallback
		if rn.delta > 0 && rn.lastPort > 0 {
			linearAround(rn.lastPort, rn.delta, punchLinearCount)
		} else {
			seedFallbackWindow()
		}
		fallbackDue = true
		desc = "ConePunchToLinearSymmeric (count=50, 5s random fallback)"
	case 3, 5: // Linear->Cone / Random->Cone: remote Cone port is fixed, hit it directly
		for _, p := range sortedSeeds {
			addPort(int(p))
		}
		desc = "to-Cone fixed remote Cone ports"
	case 4: // Cone -> Random: 500 random remote ports
		for _, p := range pt.randomPorts(punchRandomCount) {
			addPort(int(p))
		}
		desc = "ConePunchToRandomSymmeric (500 random ports)"
	case 6: // Both Linear: predicted = remote_last_port + local_delta*k, plus k*remote_delta
		for k := 1; k <= punchBothLinearK; k++ {
			if ln.delta > 0 {
				addPort(rn.lastPort + ln.delta*k)
			}
			if rn.delta > 0 {
				addPort(rn.lastPort + rn.delta*k)
			}
		}
		if len(ports) == 0 {
			seedFallbackWindow()
		}
		desc = "BothLinearSymmericPunch (k=30)"
	case 7: // Linear -> Random: linear predictions + random pool
		if rn.delta > 0 && rn.lastPort > 0 {
			linearAround(rn.lastPort, rn.delta, 30)
		}
		for _, p := range pt.randomPorts(punchWarmupRandomCount) {
			addPort(int(p))
		}
		desc = "Linear->Random (delta + 250 random)"
	case 8: // Random -> Linear: remote Linear extrapolation + small random pool
		if rn.delta > 0 && rn.lastPort > 0 {
			linearAround(rn.lastPort, rn.delta, punchLinearCount)
		} else {
			seedFallbackWindow()
		}
		for _, p := range pt.randomPorts(150) {
			addPort(int(p))
		}
		desc = "Random->Linear (50 delta + 150 random)"
	default: // 9 Both Random, or 10 mixed/unknown fallback
		if strat == 10 && rn.delta > 0 && rn.lastPort > 0 {
			linearAround(rn.lastPort, rn.delta, 30)
		}
		cnt := punchRandomCount
		if strat == 10 {
			cnt = punchWarmupRandomCount
		}
		for _, p := range pt.randomPorts(cnt) {
			addPort(int(p))
		}
		if strat == 9 {
			desc = "BothRandomSymmeric (500 random)"
		} else {
			desc = "Fallback mixed strategy"
		}
	}

	// Always keep known seeds reachable too (put known seeds at the front of the queue).
	finalPorts := make([]uint16, 0, len(ports)+len(sortedSeeds))
	finalPorts = append(finalPorts, sortedSeeds...)
	finalPorts = append(finalPorts, ports...)

	targets := make([]netip.AddrPort, 0, len(finalPorts))
	for _, p := range finalPorts {
		targets = append(targets, netip.AddrPortFrom(ip, p))
	}
	limit := punchRandomCount + 64
	targets = dedupTargets(targets, limit)
	return strat, targets, desc, fallbackDue
}

func dedupTargets(in []netip.AddrPort, limit int) []netip.AddrPort {
	seen := make(map[netip.AddrPort]bool, len(in))
	out := make([]netip.AddrPort, 0, len(in))
	for _, ap := range in {
		if seen[ap] || !ap.IsValid() || ap.Port() == 0 {
			continue
		}
		seen[ap] = true
		out = append(out, ap)
		if limit > 0 && len(out) >= limit {
			break
		}
	}
	return out
}

// ---------- ③ firewall precheck ----------

func (pt *punchTunnel) checkFirewallOnce() (bool, string) {
	type res struct {
		addr string
		ok   bool
	}
	ch := make(chan res, 2)
	for _, addr := range []string{"119.29.29.29:53", "223.5.5.5:53"} {
		go func(a string) {
			conn, err := net.DialTimeout("tcp", a, punchFwTimeout)
			if err == nil && conn != nil {
				_ = conn.Close()
				ch <- res{addr: a, ok: true}
			} else {
				ch <- res{addr: a, ok: false}
			}
		}(addr)
	}
	var oks []string
	for i := 0; i < 2; i++ {
		r := <-ch
		if r.ok {
			oks = append(oks, r.addr)
		}
	}
	if len(oks) == 0 {
		return false, "both 119.29.29.29:53 and 223.5.5.5:53 unreachable"
	}
	return true, "tcp reachable: " + oks[0]
}

func (pt *punchTunnel) firewallLoop() {
	timer := time.NewTimer(punchFwInitialDelay)
	defer timer.Stop()
	select {
	case <-pt.c.connCtx.Done():
		return
	case <-timer.C:
	}

	for {
		if !pt.c.networkDown() {
			pass, detail := pt.checkFirewallOnce()
			wasBlocked := pt.firewallBlocked.Swap(!pass)
			if pass && wasBlocked {
				pt.c.logf("magicsock: punch firewall check passed (%s), resuming punch", detail)
			} else if !pass {
				if !wasBlocked {
					pt.c.logf("magicsock: punch found firewall, stop punch (%s)", detail)
				}
			}
		}
		wait := punchFwRecheckOK
		if pt.firewallBlocked.Load() {
			wait = punchFwRetryBlocked
		}
		t := time.NewTimer(wait)
		select {
		case <-pt.c.connCtx.Done():
			t.Stop()
			return
		case <-t.C:
		}
	}
}

// ---------- control & UU DoPunch-style send loops ----------

func (pt *punchTunnel) controlLoop() {
	c := pt.c
	ticker := time.NewTicker(2 * time.Second)
	defer ticker.Stop()
	pt.probeLocalNAT()
	lastCmmPush := time.Now()

	for {
		select {
		case <-pt.c.connCtx.Done():
			return
		case <-ticker.C:
		}
		if pt.c.networkDown() {
			continue
		}
		now := time.Now()
		pt.natMu.Lock()
		needStun := now.Sub(pt.lastStunProbe) >= punchStunProbePeriod
		pt.natMu.Unlock()
		if needStun {
			pt.probeLocalNAT()
		}

		if pt.firewallBlocked.Load() {
			continue
		}

		seedPorts, ipOwner, directOK := pt.collectPeerTargets()
		liveIPs := make(map[netip.Addr]bool, len(seedPorts))
		var cmmPushEps []*endpoint

		pt.mu.Lock()
		for ip, seeds := range seedPorts {
			liveIPs[ip] = true
			if directOK[ip] {
				// has writable p2p connection, stop punch (UU ++punch_epoch_).
				if ps := pt.peers[ip]; ps != nil {
					ps.mu.Lock()
					if !ps.stoppedLog {
						ps.epoch++
						ps.stoppedLog = true
						ps.targets = nil
						ps.queue = nil
						c.logf("magicsock: punch: direct path writable for %v, stop punch (epoch=%d)", ip, ps.epoch)
					}
					ps.mu.Unlock()
				}
				continue
			}
			ps, ok := pt.peers[ip]
			if !ok {
				ps = &punchPeerState{ip: ip, firstSeenAt: now}
				pt.peers[ip] = ps
			}
			de := ipOwner[ip]
			ps.mu.Lock()
			if ps.stoppedLog {
				ps.stoppedLog = false
				ps.firstSeenAt = now
			}
			if ps.locked && now.Sub(ps.lastRecv) > punchLockIdleTimeout {
				c.logf("magicsock: punch: locked mapping for %v idle >%v, restarting punch", ip, punchLockIdleTimeout)
				ps.locked = false
				ps.builtAt = time.Time{}
			}
			if !ps.locked {
				// Strategy 2: after 5s budget expires without lock, append 500 random ports (UU lambda 0x218685).
				if ps.fallbackDue && now.Sub(ps.builtAt) >= punchConeLinearBudget && now.Sub(ps.builtAt) < punchEpochDuration {
					fb := pt.appendRandomTargets(ip, punchRandomCount)
					ps.targets = append(ps.targets, fb...)
					ps.queue = append(ps.queue, fb...)
					ps.fallbackDue = false
					c.logf("magicsock: punch: strategy 2 budget 5s elapsed for %v, appending %d random fallback ports", ip, punchRandomCount)
				}
				if len(ps.targets) == 0 || now.Sub(ps.builtAt) >= punchEpochDuration {
					ps.epoch++
					strat, targets, desc, fbDue := pt.buildStrategyTargets(ip, seeds, de, ps.epoch)
					ps.strategy = strat
					ps.targets = targets
					ps.queue = append([]netip.AddrPort(nil), targets...)
					ps.builtAt = now
					ps.fallbackDue = fbDue
					c.logf("magicsock: punch: epoch %d peer %v strategy=%d (%s) targets=%d seeds=%v", ps.epoch, ip, strat, desc, len(targets), seeds)
				}
			}
			ps.mu.Unlock()
		}
		for ip := range pt.peers {
			if !liveIPs[ip] {
				delete(pt.peers, ip)
			}
		}
		// Clean stale endpoint NAT cache entries occasionally and schedule CallMeMaybe pushes.
		if now.Sub(lastCmmPush) >= punchEpochDuration {
			lastCmmPush = now
			liveEps := make(map[*endpoint]bool, len(ipOwner))
			for _, de := range ipOwner {
				liveEps[de] = true
			}
			for ip, de := range ipOwner {
				if !directOK[ip] && de != nil {
					cmmPushEps = append(cmmPushEps, de)
				}
			}
			pt.mu.Unlock()

			pt.remoteMu.Lock()
			for de := range pt.remoteNats {
				if !liveEps[de] {
					delete(pt.remoteNats, de)
				}
			}
			pt.remoteMu.Unlock()

			// Actively push our NAT parameters & measured public mappings via native
			// CallMeMaybe over DERP to unconnected peers (bidirectional ② exchange).
			for _, de := range cmmPushEps {
				de.mu.Lock()
				derpAddr := de.derpAddr
				de.mu.Unlock()
				if derpAddr.IsValid() {
					pt.c.enqueueCallMeMaybe(derpAddr, de)
				}
			}
			continue
		}
		pt.mu.Unlock()
	}
}

func (pt *punchTunnel) appendRandomTargets(ip netip.Addr, count int) []netip.AddrPort {
	ports := pt.randomPorts(count)
	out := make([]netip.AddrPort, 0, count)
	for _, p := range ports {
		out = append(out, netip.AddrPortFrom(ip, p))
	}
	return out
}

func (pt *punchTunnel) sendLoop() {
	ticker := time.NewTicker(punchSendInterval)
	defer ticker.Stop()
	for {
		select {
		case <-pt.c.connCtx.Done():
			return
		case <-ticker.C:
		}
		if !pt.hasMainV4Socket() || pt.c.networkDown() || pt.c.onlyTCP443.Load() || pt.firewallBlocked.Load() {
			continue
		}
		now := time.Now()
		type sendJob struct {
			resp bool
			dst  netip.AddrPort
		}
		var jobs []sendJob

		pt.mu.Lock()
		for _, ps := range pt.peers {
			ps.mu.Lock()
			if ps.locked {
				if now.Sub(ps.lockedAt) < punchAssistDuration && now.Sub(ps.lastAssist) >= 1*time.Second {
					ps.lastAssist = now
					jobs = append(jobs, sendJob{resp: true, dst: ps.lockedTo})
				}
				ps.mu.Unlock()
				continue
			}
			if len(ps.targets) == 0 {
				ps.mu.Unlock()
				continue
			}
			// Backoff after 90s without success.
			if now.Sub(ps.firstSeenAt) > punchSlowThreshold && now.Sub(ps.lastPunchTx) < punchSlowInterval {
				ps.mu.Unlock()
				continue
			}
			// UU DoPunch: pop one from queue; when empty refill from target backup.
			if len(ps.queue) == 0 {
				ps.queue = append(ps.queue, ps.targets...)
			}
			dst := ps.queue[0]
			ps.queue = ps.queue[1:]
			ps.lastPunchTx = now
			jobs = append(jobs, sendJob{dst: dst})
			ps.mu.Unlock()
		}
		pt.mu.Unlock()

		for _, j := range jobs {
			if j.resp {
				_, _ = pt.c.pconn4.WriteToUDPAddrPort(uuPunchResp, j.dst)
			} else {
				_, _ = pt.c.pconn4.WriteToUDPAddrPort(uuPunchReq, j.dst)
			}
		}
	}
}

// onMainSocketRx is called from receiveIP on packets arriving on the primary
// UDP socket. Returns true if b is a punch control packet and was consumed.
func (pt *punchTunnel) onMainSocketRx(b []byte, ipp netip.AddrPort) bool {
	if len(b) < 4 {
		return false
	}
	// Side-channel parse of our own STUN Binding Responses (do NOT consume them;
	// netcheck's ReceiveSTUNPacket should still see them).
	if len(b) >= 20 && b[0] == 0x01 && b[1] == 0x01 && bytes.Equal(b[4:8], stunCookie) {
		if bytes.Equal(b[8:12], pt.stunTxidPrefix[:]) {
			for i := 20; i+4 <= len(b); {
				atyp := binary.BigEndian.Uint16(b[i : i+2])
				alen := int(binary.BigEndian.Uint16(b[i+2 : i+4]))
				if i+4+alen > len(b) {
					break
				}
				val := b[i+4 : i+4+alen]
				if atyp == 0x0020 && alen >= 8 && val[1] == 0x01 {
					mport := binary.BigEndian.Uint16(val[2:4]) ^ 0x2112
					mip := netip.AddrFrom4([4]byte{val[4] ^ 0x21, val[5] ^ 0x12, val[6] ^ 0xa4, val[7] ^ 0x42})
					maddr := netip.AddrPortFrom(mip, mport)
					pt.natMu.Lock()
					pt.stunPorts = append(pt.stunPorts, mport)
					pt.stunAddrs = append(pt.stunAddrs, maddr)
					pt.natMu.Unlock()
				}
				i += 4 + ((alen + 3) &^ 3)
			}
		}
		return false
	}

	isReq := bytes.Equal(b, uuPunchReq)
	isResp := bytes.Equal(b, uuPunchResp)
	if !isReq && !isResp {
		return false
	}
	if pt.firewallBlocked.Load() {
		return false
	}

	now := time.Now()
	pt.mu.Lock()
	ps := pt.peers[ipp.Addr()]
	pt.mu.Unlock()

	de := pt.findEndpointByIP(ipp.Addr())
	if de == nil && ps == nil {
		return false
	}

	if isReq {
		_, _ = pt.c.pconn4.WriteToUDPAddrPort(uuPunchResp, ipp)
	}

	if ps == nil {
		ps = &punchPeerState{ip: ipp.Addr(), firstSeenAt: now}
		pt.mu.Lock()
		pt.peers[ipp.Addr()] = ps
		pt.mu.Unlock()
	}

	shouldInject := false
	ps.mu.Lock()
	newLock := !ps.locked || ps.lockedTo != ipp
	ps.locked = true
	ps.lockedTo = ipp
	ps.lockedAt = now
	ps.lastRecv = now
	ps.fallbackDue = false
	if newLock {
		ps.epoch++ // invalidate any queued epoch snapshots (UU ++punch_epoch_)
		pt.c.logf("magicsock: punch: main-socket hole OPEN to peer endpoint %v (got %s)", ipp, map[bool]string{true: "REQ", false: "RESP"}[isReq])
	}
	if ps.lastInjectIP != ipp || now.Sub(ps.lastInjectAt) > 2*time.Second {
		ps.lastInjectIP = ipp
		ps.lastInjectAt = now
		shouldInject = true
	}
	ps.mu.Unlock()

	if de != nil && shouldInject {
		de.injectPunchCandidate(ipp)
	}
	return true
}

func (pt *punchTunnel) findEndpointByIP(ip netip.Addr) *endpoint {
	c := pt.c
	c.mu.Lock()
	defer c.mu.Unlock()
	for _, pi := range c.peerMap.byNodeKey {
		if pi == nil || pi.ep == nil {
			continue
		}
		de := pi.ep
		de.mu.Lock()
		ok := false
		for ap := range de.endpointState {
			if ap.Addr() == ip {
				ok = true
				break
			}
		}
		de.mu.Unlock()
		if ok {
			return de
		}
	}
	return nil
}

// injectPunchCandidate injects a verified live peer source address into the
// endpoint candidate set and kicks native disco pings (same mechanism as
// handleCallMeMaybe).
func (de *endpoint) injectPunchCandidate(ipp netip.AddrPort) {
	de.mu.Lock()
	defer de.mu.Unlock()

	now := time.Now()
	st, ok := de.endpointState[ipp]
	if !ok {
		de.endpointState[ipp] = &endpointState{callMeMaybeTime: now}
		de.debugUpdates.Add(EndpointChange{
			When: now,
			What: "punch-injectCandidate",
			To:   ipp,
		})
	} else {
		st.callMeMaybeTime = now
	}
	for _, es := range de.endpointState {
		es.lastPing = 0
	}
	de.sendDiscoPingsLocked(mono.Now(), false)
}
