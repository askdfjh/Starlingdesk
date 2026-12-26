#include "AccountCert.h"

#include <QCryptographicHash>

#include <algorithm>
#include <cstdint>
#include <vector>

namespace {

// 小端 uint32 多精度无符号整数（内部自动去除高位 0 limb）
struct Big {
    std::vector<uint32_t> limbs;

    Big() = default;
    explicit Big(uint32_t v) { if (v) limbs.push_back(v); }

    static Big fromBigEndian(const QByteArray &bytes)
    {
        Big r;
        int end = bytes.size();
        while (end > 0) {
            const int start = std::max(0, end - 4);
            uint32_t limb = 0;
            for (int j = start; j < end; ++j)
                limb = (limb << 8) | static_cast<uchar>(bytes.at(j));
            r.limbs.push_back(limb);
            end = start;
        }
        r.normalize();
        return r;
    }

    QByteArray toBigEndianFixed(int byteCount) const
    {
        QByteArray out(byteCount, '\0');
        for (int i = 0; i < byteCount; ++i) {
            const int bitPos = i * 8;
            const int limbIdx = bitPos / 32;
            if (limbIdx < size()) {
                const uint32_t b = (limbs[limbIdx] >> (bitPos % 32)) & 0xFFu;
                out[byteCount - 1 - i] = static_cast<char>(b);
            }
        }
        return out;
    }

    void normalize()
    {
        while (!limbs.empty() && limbs.back() == 0) limbs.pop_back();
    }

    bool isZero() const { return limbs.empty(); }
    bool isOne() const { return limbs.size() == 1 && limbs[0] == 1; }
    bool isEven() const { return limbs.empty() || (limbs[0] & 1u) == 0; }
    int size() const { return static_cast<int>(limbs.size()); }

    int bitLength() const
    {
        if (limbs.empty()) return 0;
        uint32_t t = limbs.back();
        int bits = static_cast<int>(limbs.size() - 1) * 32;
        while (t) { ++bits; t >>= 1; }
        return bits;
    }

    bool bit(int index) const
    {
        const int li = index / 32;
        if (li < 0 || li >= size()) return false;
        return ((limbs[li] >> (index % 32)) & 1u) != 0;
    }

    Big shr1() const
    {
        Big r;
        r.limbs.resize(size());
        uint32_t carry = 0;
        for (int i = size() - 1; i >= 0; --i) {
            const uint32_t cur = limbs[i];
            r.limbs[i] = (cur >> 1) | (carry << 31);
            carry = cur & 1u;
        }
        r.normalize();
        return r;
    }

    uint32_t modSmall(uint32_t m) const
    {
        uint64_t rem = 0;
        for (int i = size() - 1; i >= 0; --i) rem = ((rem << 32) | limbs[i]) % m;
        return static_cast<uint32_t>(rem);
    }

    friend bool operator!=(const Big &a, const Big &b) { return compare(a, b) != 0; }
    static int compare(const Big &a, const Big &b)
    {
        if (a.size() != b.size()) return a.size() < b.size() ? -1 : 1;
        for (int i = a.size() - 1; i >= 0; --i) {
            if (a.limbs[i] != b.limbs[i]) return a.limbs[i] < b.limbs[i] ? -1 : 1;
        }
        return 0;
    }

    static Big add(const Big &a, const Big &b)
    {
        Big r;
        const int n = std::max(a.size(), b.size());
        r.limbs.resize(n);
        uint64_t carry = 0;
        for (int i = 0; i < n; ++i) {
            const uint64_t sum = carry + (i < a.size() ? a.limbs[i] : 0u)
                                 + (i < b.size() ? b.limbs[i] : 0u);
            r.limbs[i] = static_cast<uint32_t>(sum);
            carry = sum >> 32;
        }
        if (carry) r.limbs.push_back(static_cast<uint32_t>(carry));
        r.normalize();
        return r;
    }

    // 要求 a >= b
    static Big sub(const Big &a, const Big &b)
    {
        Big r;
        r.limbs.resize(a.size());
        uint64_t borrow = 0;
        for (int i = 0; i < a.size(); ++i) {
            const uint64_t subtrahend = (i < b.size() ? b.limbs[i] : 0u) + borrow;
            uint64_t val = a.limbs[i];
            if (val < subtrahend) { val += (uint64_t(1) << 32); borrow = 1; } else borrow = 0;
            r.limbs[i] = static_cast<uint32_t>(val - subtrahend);
        }
        r.normalize();
        return r;
    }
};

static Big mulBig(const Big &a, const Big &b)
{
    Big r;
    r.limbs.assign(a.size() + b.size() + 1, 0);
    for (int i = 0; i < a.size(); ++i) {
        uint64_t carry = 0;
        for (int j = 0; j < b.size(); ++j) {
            const uint64_t sum = uint64_t(a.limbs[i]) * b.limbs[j] + r.limbs[i + j] + carry;
            r.limbs[i + j] = static_cast<uint32_t>(sum);
            carry = sum >> 32;
        }
        int pos = i + b.size();
        while (carry) {
            const uint64_t sum = uint64_t(r.limbs[pos]) + carry;
            r.limbs[pos] = static_cast<uint32_t>(sum);
            carry = sum >> 32;
            ++pos;
        }
    }
    r.normalize();
    return r;
}

static Big modBig(const Big &a, const Big &m)
{
    Big rem;
    for (int i = a.bitLength() - 1; i >= 0; --i) {
        rem = Big::add(rem, rem);
        if (a.bit(i)) {
            if (rem.isZero()) rem = Big(1); else rem.limbs[0] |= 1u;
        }
        if (Big::compare(rem, m) >= 0) rem = Big::sub(rem, m);
    }
    return rem;
}

// Montgomery 模乘上下文：固定 k 个 uint32 limb（R = 2^(32k)），模数 m 为奇数、m < R 且 m > R/2
class Montgomery {
public:
    explicit Montgomery(const Big &mod)
        : m(mod)
        , k(mod.size())
    {
        const uint32_t m0 = m.limbs[0];
        uint32_t inv = m0;
        for (int i = 0; i < 5; ++i) inv = static_cast<uint32_t>(inv * (2u - m0 * inv));
        n0inv = 0u - inv; // -m0^{-1} mod 2^32

        rawOne = toVec(Big(1));
        Big r(1);
        for (int i = 0; i < 32 * k; ++i) r = modDouble(r);
        montOne = toVec(r); // R mod m = Montgomery 域中的 1

        Big r2 = r;
        for (int i = 0; i < 32 * k; ++i) r2 = modDouble(r2);
        r2ModM = toVec(r2);
    }

    Big mulMod(const Big &a, const Big &b) const
    {
        const auto ma = montMul(toVec(Big::compare(a, m) >= 0 ? modBig(a, m) : a), r2ModM);
        const auto mb = montMul(toVec(Big::compare(b, m) >= 0 ? modBig(b, m) : b), r2ModM);
        return fromVec(montMul(montMul(ma, mb), rawOne));
    }

    Big modPow(const Big &base, const Big &exp) const
    {
        const Big baseReduced = Big::compare(base, m) >= 0 ? modBig(base, m) : base;
        std::vector<uint32_t> montBase = montMul(toVec(baseReduced), r2ModM);
        std::vector<uint32_t> acc = montOne;
        const int bits = exp.bitLength();
        for (int i = bits - 1; i >= 0; --i) {
            acc = montMul(acc, acc);
            if (exp.bit(i)) acc = montMul(acc, montBase);
        }
        return fromVec(montMul(acc, rawOne));
    }

private:
    Big m;
    int k = 0;
    uint32_t n0inv = 0;
    std::vector<uint32_t> montOne;
    std::vector<uint32_t> r2ModM;
    std::vector<uint32_t> rawOne;

    Big modDouble(const Big &x) const
    {
        Big d = Big::add(x, x);
        if (Big::compare(d, m) >= 0) d = Big::sub(d, m);
        return d;
    }

    std::vector<uint32_t> toVec(const Big &b) const
    {
        std::vector<uint32_t> out(k, 0);
        for (int i = 0; i < k && i < b.size(); ++i) out[i] = b.limbs[i];
        return out;
    }

    static Big fromVec(const std::vector<uint32_t> &v)
    {
        Big b;
        b.limbs = v;
        b.normalize();
        return b;
    }

    std::vector<uint32_t> montMul(const std::vector<uint32_t> &a, const std::vector<uint32_t> &b) const
    {
        std::vector<uint32_t> prod(2 * k + 2, 0);
        for (int i = 0; i < k; ++i) {
            uint64_t carry = 0;
            for (int j = 0; j < k; ++j) {
                const uint64_t sum = uint64_t(a[i]) * b[j] + prod[i + j] + carry;
                prod[i + j] = static_cast<uint32_t>(sum);
                carry = sum >> 32;
            }
            int pos = i + k;
            while (carry) {
                const uint64_t sum = uint64_t(prod[pos]) + carry;
                prod[pos] = static_cast<uint32_t>(sum);
                carry = sum >> 32;
                ++pos;
            }
        }

        for (int i = 0; i < k; ++i) {
            const uint32_t u = static_cast<uint32_t>(uint64_t(prod[i]) * n0inv);
            uint64_t carry = 0;
            for (int j = 0; j < k; ++j) {
                const uint64_t sum = uint64_t(u) * m.limbs[j] + prod[i + j] + carry;
                prod[i + j] = static_cast<uint32_t>(sum);
                carry = sum >> 32;
            }
            int pos = i + k;
            while (carry) {
                const uint64_t sum = uint64_t(prod[pos]) + carry;
                prod[pos] = static_cast<uint32_t>(sum);
                carry = sum >> 32;
                ++pos;
            }
        }

        std::vector<uint32_t> res(k + 1, 0);
        for (int i = 0; i <= k; ++i) res[i] = prod[k + i];

        bool needSub = (res[k] != 0);
        if (!needSub) {
            for (int i = k - 1; i >= 0; --i) {
                if (res[i] != m.limbs[i]) { needSub = res[i] > m.limbs[i]; break; }
            }
        }
        if (needSub) {
            uint64_t borrow = 0;
            for (int i = 0; i < k; ++i) {
                const uint64_t subtrahend = uint64_t(m.limbs[i]) + borrow;
                uint64_t val = res[i];
                if (val < subtrahend) { val += (uint64_t(1) << 32); borrow = 1; } else borrow = 0;
                res[i] = static_cast<uint32_t>(val - subtrahend);
            }
            res[k] = static_cast<uint32_t>(uint64_t(res[k]) - borrow);
        }
        res.resize(k);
        return res;
    }
};

// 精确无符号长除法：q = a / b，r = a % b（b != 0）
static void divMod(const Big &a, const Big &b, Big &q, Big &r)
{
    q = Big();
    r = Big();
    const int n = a.bitLength();
    if (n == 0) return;
    for (int i = n - 1; i >= 0; --i) {
        r = Big::add(r, r);
        if (a.bit(i)) {
            if (r.isZero()) r = Big(1); else r.limbs[0] |= 1u;
        }
        if (Big::compare(r, b) >= 0) {
            r = Big::sub(r, b);
            // q 对应置第 i 位
            const int li = i / 32;
            if (q.size() <= li) q.limbs.resize(li + 1, 0);
            q.limbs[li] |= (uint32_t(1) << (i % 32));
            q.normalize();
        }
    }
}

// 扩展欧几里得求 a 模 m 的逆元（调用方保证 gcd(a, m) == 1）
static Big modInverse(const Big &a, const Big &m)
{
    Big r0 = m, r1 = modBig(a, m);
    Big t0(0), t1(1);
    while (!r1.isZero()) {
        Big q, rem;
        divMod(r0, r1, q, rem);
        // t2 = t0 - q*t1 (mod m)，先算 q*t1 mod m
        Big prod = modBig(mulBig(q, t1), m);
        Big t2;
        if (Big::compare(t0, prod) >= 0) t2 = Big::sub(t0, prod);
        else t2 = Big::sub(m, Big::sub(prod, t0));
        r0 = r1;
        r1 = rem;
        t0 = t1;
        t1 = t2;
    }
    return r0.isOne() ? t0 : Big(0);
}

class Sha256Drbg {
public:
    explicit Sha256Drbg(const QByteArray &seed) : m_seed(seed) {}

    QByteArray read(int size)
    {
        while (m_buf.size() < size) {
            QByteArray ctr(4, '\0');
            ctr[0] = static_cast<char>((m_ctr >> 24) & 0xFF);
            ctr[1] = static_cast<char>((m_ctr >> 16) & 0xFF);
            ctr[2] = static_cast<char>((m_ctr >> 8) & 0xFF);
            ctr[3] = static_cast<char>(m_ctr & 0xFF);
            m_buf.append(QCryptographicHash::hash(m_seed + ctr, QCryptographicHash::Sha256));
            ++m_ctr;
        }
        const QByteArray out = m_buf.left(size);
        m_buf.remove(0, size);
        return out;
    }

private:
    QByteArray m_seed;
    uint32_t m_ctr = 0;
    QByteArray m_buf;
};

const int PREFILTER_PRIMES[] = {
    3, 5, 7, 11, 13, 17, 19, 23, 29, 31, 37, 41, 43, 47, 53, 59, 61, 67, 71, 73, 79, 83, 89, 97,
    101, 103, 107, 109, 113, 127, 131, 137, 139, 149, 151, 157, 163, 167, 173, 179, 181, 191, 193,
    197, 199, 211, 223, 227, 229, 233, 239, 241, 251,
};
const int MR_BASES[] = {
    2, 3, 5, 7, 11, 13, 17, 19, 23, 29, 31, 37, 41, 43, 47, 53, 59, 61, 67, 71, 73, 79, 83, 89,
};

static bool isPrime(const Big &n)
{
    for (int p : PREFILTER_PRIMES)
        if (n.modSmall(static_cast<uint32_t>(p)) == 0) return false;

    const Big nMinus1 = Big::sub(n, Big(1));
    Big d = nMinus1;
    int s = 0;
    while (d.isEven()) { d = d.shr1(); ++s; }

    const Montgomery mont(n);
    for (int base : MR_BASES) {
        const Big x0 = mont.modPow(Big(static_cast<uint32_t>(base)), d);
        if (x0.isOne() || Big::compare(x0, nMinus1) == 0) continue;
        Big x = x0;
        bool hit = false;
        for (int i = 0; i < s - 1; ++i) {
            x = mont.mulMod(x, x);
            if (Big::compare(x, nMinus1) == 0) { hit = true; break; }
        }
        if (!hit) return false;
    }
    return true;
}

static Big nextPrime(Sha256Drbg &reader)
{
    while (true) {
        QByteArray b = reader.read(128);
        b[0] = static_cast<char>(static_cast<uchar>(b.at(0)) | 0xC0u);
        b[127] = static_cast<char>(static_cast<uchar>(b.at(127)) | 0x01u);
        const Big candidate = Big::fromBigEndian(b);
        if (isPrime(candidate)) return candidate;
    }
}

// DER 编码工具（与 Kotlin 侧严格一致）
static QByteArray derLength(int length)
{
    if (length < 128) return QByteArray(1, static_cast<char>(length));
    QByteArray bytes;
    int v = length;
    while (v > 0) { bytes.prepend(static_cast<char>(v & 0xFF)); v >>= 8; }
    return QByteArray(1, static_cast<char>(0x80 | bytes.size())) + bytes;
}

static QByteArray derTlv(int tag, const QByteArray &content)
{
    return QByteArray(1, static_cast<char>(tag)) + derLength(content.size()) + content;
}

static QByteArray derSeq(const QByteArray &content) { return derTlv(0x30, content); }
static QByteArray derOid(const QByteArray &oid) { return derTlv(0x06, oid); }
static QByteArray derNull() { return QByteArray::fromHex("0500"); }

static QByteArray derIntBytes(QByteArray b)
{
    int first = 0;
    while (first + 1 < b.size() && static_cast<uchar>(b.at(first)) == 0) ++first;
    b = b.mid(first);
    if (static_cast<uchar>(b.at(0)) & 0x80) b.prepend('\0');
    return derTlv(0x02, b);
}

static QByteArray derIntBig(const Big &v)
{
    const int byteLen = v.bitLength() > 0 ? (v.bitLength() + 7) / 8 : 1;
    return derIntBytes(v.toBigEndianFixed(byteLen));
}

static QByteArray toPem(const char *label, const QByteArray &der)
{
    const QByteArray b64 = der.toBase64();
    QByteArray out = QByteArray("-----BEGIN ") + label + "-----\n";
    for (int i = 0; i < b64.size(); i += 64) {
        out.append(b64.mid(i, 64));
        out.append('\n');
    }
    out.append("-----END ");
    out.append(label);
    out.append("-----\n");
    return out;
}

} // namespace

AccountCert::Identity AccountCert::derive(const QString &pairKey)
{
    Identity out;
    const QString trimmed = pairKey.trimmed();
    if (trimmed.isEmpty()) return out;

    const QByteArray seed = QCryptographicHash::hash(
        QByteArray("StarlingdeskAccountCert/v1:") + trimmed.toUtf8(),
        QCryptographicHash::Sha256);
    Sha256Drbg reader(seed);

    const Big p = nextPrime(reader);
    Big q, phi;
    const Big publicExp(65537u);
    while (true) {
        q = nextPrime(reader);
        phi = mulBig(Big::sub(p, Big(1)), Big::sub(q, Big(1)));
        if (Big::compare(q, p) != 0 && phi.modSmall(65537u) != 0) break;
    }
    const Big n = mulBig(p, q);

    const Big d = modInverse(publicExp, phi);
    const Big dp = modBig(d, Big::sub(p, Big(1)));
    const Big dq = modBig(d, Big::sub(q, Big(1)));
    const Big qinv = modInverse(q, p);

    const QByteArray oidRsa = QByteArray::fromHex("2a864886f70d010101");
    const QByteArray oidSig = QByteArray::fromHex("2a864886f70d01010b");
    const QByteArray oidCn = QByteArray::fromHex("550403");
    const QByteArray algRsa = derSeq(derOid(oidRsa) + derNull());
    const QByteArray algSig = derSeq(derOid(oidSig) + derNull());

    const QByteArray pkcs1 = derSeq(
        derIntBig(Big(0)) + derIntBig(n) + derIntBig(publicExp) + derIntBig(d)
        + derIntBig(p) + derIntBig(q) + derIntBig(dp) + derIntBig(dq) + derIntBig(qinv));
    const QByteArray pkcs8 = derSeq(derIntBig(Big(0)) + algRsa + derTlv(0x04, pkcs1));

    const QByteArray pubKeyBitStr = derTlv(0x03, QByteArray(1, '\0') + derSeq(derIntBig(n) + derIntBig(publicExp)));
    const QByteArray spki = derSeq(algRsa + pubKeyBitStr);

    const QByteArray cnUtf8("Starlingdesk Account");
    const QByteArray name = derSeq(derTlv(0x31, derSeq(derOid(oidCn) + derTlv(0x0C, cnUtf8))));
    const QByteArray validity = derSeq(
        derTlv(0x17, QByteArray("250101000000Z")) + derTlv(0x17, QByteArray("450101000000Z")));
    const QByteArray version = derTlv(0xA0, derIntBytes(QByteArray(1, 2)));

    const QByteArray modBytes256 = n.toBigEndianFixed(256);
    const QByteArray serialHash = QCryptographicHash::hash(modBytes256, QCryptographicHash::Sha256).left(16);
    const QByteArray serial = derIntBytes(serialHash);
    const QByteArray tbs = derSeq(version + serial + algSig + name + validity + name + spki);

    // RSASSA-PKCS1-v1_5 数学签名 m^d mod n
    const QByteArray hash = QCryptographicHash::hash(tbs, QCryptographicHash::Sha256);
    const QByteArray digestInfoPrefix = QByteArray::fromHex("3031300d060960864801650304020105000420");
    const int psLen = 256 - 3 - digestInfoPrefix.size() - hash.size();
    QByteArray em(256, '\0');
    em[1] = '\x01';
    for (int i = 0; i < psLen; ++i) em[2 + i] = static_cast<char>(0xFF);
    em[2 + psLen] = '\0';
    em.replace(3 + psLen, digestInfoPrefix.size(), digestInfoPrefix);
    em.replace(3 + psLen + digestInfoPrefix.size(), hash.size(), hash);

    const Montgomery montN(n);
    const Big sigInt = montN.modPow(Big::fromBigEndian(em), d);
    const QByteArray signature = sigInt.toBigEndianFixed(256);
    const QByteArray certDer = derSeq(tbs + algSig + derTlv(0x03, QByteArray(1, '\0') + signature));

    out.certPem = QString::fromLatin1(toPem("CERTIFICATE", certDer));
    out.keyPem = QString::fromLatin1(toPem("PRIVATE KEY", pkcs8));
    out.ok = true;
    return out;
}

