# Starlingdesk VPS 自建部署指南（适配 AI 助手自动部署）

本文档面向希望在自有 VPS 上独立部署 Starlingdesk 控制面与账号服务的用户（或 AI 编程助手）。公共仓库不包含真实服务器地址与私有 `authd` 源码，按照下方**架构、端口与 `/authd/v1` 接口契约**即可在一台 Linux VPS 上完整部署并对接客户端。

本文是一份可直接落地的部署规格：按下方接口契约用任意语言实现 `authd`，即可被现有客户端直接使用。文中的地址、端口、路径均为示例，请按自己的环境替换。

## 1. 架构与端口清单

单台 VPS 即可运行全部服务端组件，通过反向代理共享同一个 HTTPS 域名与端口：

```
客户端 (Starlingdesk)
  │
  ├── HTTPS :8443 (或 :443) ──► Caddy / Nginx (TLS 终结)
  │     ├── /authd/*        ──► authd (127.0.0.1:8090，示例)  # 账号注册/登录、签发 preauthkey 与 pairkey
  │     └── /*              ──► Headscale (容器内 :8080)       # Starling/Tailscale 控制面 + 内置 DERP
  │
  └── UDP :3478             ──► Headscale 内置 STUN / DERP（NAT 打洞与中继兜底）
```

> **监听地址说明**：示例用 `127.0.0.1:8090`，端口可自行替换。如果反向代理和 `authd` 不在同一网络命名空间（例如 Caddy 跑在 Docker 容器里），`authd` 不能只监听 `127.0.0.1`，需改为容器可达的宿主机地址（如 Docker 默认网桥网关 `172.17.0.1`）；该地址只供反代访问，不要暴露公网。

### 防火墙放行端口

| 端口 | 协议 | 用途 |
| --- | --- | --- |
| `8443`（或 `443`） | TCP | HTTPS 入口（Headscale 控制面 + `/authd/*` + DERP） |
| `80` | TCP | 仅用于 Let's Encrypt HTTP-01 自动签发证书 |
| `3478` | UDP | STUN 打洞（P2P 直连必需） |

### 建议参数（示例）

| 配置 | 默认值 | 说明 |
| --- | --- | --- |
| `RD_LISTEN` / `-listen` | `127.0.0.1:8090` | authd 监听地址（端口可自行替换） |
| `RD_DB` / `-db` | `/var/lib/authd/accounts.json` | 账号存储文件（示例路径，600，目录 700） |
| `RD_HEADSCALE_URL` / `-headscale` | 外部 HTTPS 地址 | authd 调 Headscale API 的入口 |
| `RD_API_KEY` / `-apikey` | 无（必填） | Headscale 管理 API key，只从环境变量读取 |
| `RD_LOGIN_SERVER` / `-login-server` | 外部 HTTPS 地址 | 下发客户端的 `server` 字段 |
| `-key-ttl` | `2160h`（90 天） | preauthkey 有效期 |

## 2. `authd` 接口契约（与 `src/shell/Tailnet.cpp` 严格一致）

客户端通过 `POST <SERVER_URL>/authd/v1/<path>` 发送 JSON（`Content-Type: application/json`，15 秒超时）。

### 2.1 数据模型

账号可以用任意方式持久化；下面以单文件 JSON（示例 `/var/lib/authd/accounts.json`，先写临时文件再 `rename`，权限 600、目录 700）为例，每个账号 4 个字段：

* `username`：唯一主键，小写去首尾空格。**必须匹配 `^[a-z][a-z0-9-]{2,31}$`**（3–32 位，字母开头，仅小写字母/数字/连字符），且 `starlingdesk` 为保留名不可注册
* `password_hash`：`bcrypt` 哈希（默认 cost），禁止明文
* `created_at`：注册时间（Unix 秒）
* `pair_key`：同账号所有设备共享的配对口令，**首次登录时生成**，24 字节随机数的 Hex 串（48 字符）；老账号在首次登录时补生成
* `devices`：同账号设备公钥表，`device_id` → 该设备上报的公钥（`client_cert`、`host_cert`、`host_uniqueid`、`hostname`、`updated_at`）。**只存公钥证书，任何私钥都不会离开客户端**；该表用于零配对直连与单机撤权。

Headscale 侧不单独落库 `headscale_user` 字段：登录时按 `username` 同名 get-or-create（账号名规则已保证符合 Headscale 命名要求）。

### 2.2 `POST /authd/v1/register`

* **请求体**：

  ```json
  { "username": "alice", "password": "your-password" }
  ```

* **行为**：
  1. 校验 `username` 匹配上述正则且不等于 `starlingdesk`，密码至少 8 位；
  2. 若设置了环境变量 `RD_INVITE_CODE`，请求必须额外携带 `{"invite": "<邀请码>"}`，不匹配返回 `403`；
  3. 若账号已存在，返回 HTTP `409`；
  4. 只写入本地账号文件（`password_hash`），**不创建 Headscale 用户、不生成 pairkey**——这两步都发生在首次登录时；
  5. 返回 HTTP `200`（客户端收到 `200` 后会自动紧接着调用 `/authd/v1/login`）。
* **状态码**：
  * `200 OK`：`{"ok": "1"}`
  * `403 Forbidden`：`{"error": "邀请码错误"}`
  * `409 Conflict`：`{"error": "账号已存在"}`
  * `429 Too Many Requests`：同一 IP 每分钟超过 20 次注册/登录请求
  * `400 / 500`：`{"error": "<可读错误信息>"}`

### 2.3 `POST /authd/v1/login`

* **请求体**：

  ```json
  { "username": "alice", "password": "your-password" }
  ```

* **行为**：
  1. 校验账号与 `password_hash`；不匹配则返回 HTTP `401`，并按真实客户端 IP 记一次失败；
  2. **按真实客户端 IP 限流**：10 分钟内累计失败 5 次后，该 IP 的登录请求返回 `429` 并封禁 10 分钟；登录成功清零。此外所有注册/登录请求还有每 IP 每分钟 20 次的总量限制。反代部署时不能直接用 TCP 层的 `RemoteAddr`（那会是反代容器 IP，一个人输错就会封掉所有人），取真实 IP 的方法见 2.7；
  3. 在 Headscale 中按 `username` get-or-create 用户（并发撞唯一约束时改为再查一次）；
  4. 签发 preauthkey：**每次登录都新建** `reusable=true`、`ephemeral=false`、有效期为 `-key-ttl`（默认 10 分钟）的入网 key（节点本身保持非临时，避免手机切后台短暂离线被 Headscale 回收节点导致本地 `nodekey` 失效；`reusable=true` 防止首次入网响应因网络抖动丢失后重试被“authkey already used”锁死）。
     > Headscale 0.26+ 的 preauthkey 列表接口只返回脱敏值（`hskey-auth-<prefix>-***`），**不能从列表复用**。按“查找可复用 key”实现会把截断的 key 发给客户端，注册时报 `failed to parse auth-key: key too short`。
  5. 为该账号生成/取出 `pair_key`，并写入/更新一条 30 天有效、持久化到 `sessions.json` 的登录会话 `token`（`authd` 重启后旧会话仍然有效）；请求体可选携带 `"platform": "android"`，用于客户端区分平台会话与清理策略；
  6. 返回 HTTP `200` 与以下字段：

  ```json
  {
    "server": "https://sd.example.com:8443",
    "authkey": "<Headscale 签发的 preauthkey>",
    "user": "alice",
    "pairkey": "a1b2c3d4e5f6...",
    "token": "<设备公钥同步用的会话令牌>"
  }
  ```

* **字段要求**：
  * `server`（必填）：客户端随后会传给 `tailscale up --login-server=<server>`，必须与外部 HTTPS 访问地址一致；
  * `authkey`（必填）：Headscale 预授权密钥，客户端通过 `0600` 临时文件传给 `--auth-key=file:...`；
  * `pairkey`（必填）：同账号共享的 Sunshine Web 口令（客户端以用户名 `starlingdesk` + 密码 `pairkey` 访问对端 Web 接口）；
  * `token`（必填）：随机 32 字节 Hex，30 天有效并持久化在 `sessions.json`（与 `accounts.json` 同目录），用于 `Authorization: Bearer` 调用 2.4/2.5 公钥接口与 2.8–2.10 接口；服务端重启后不失效；
  * `user`（可选）：客户端当前不读取，其他实现可以省略。
* **状态码**：
  * `200 OK`：返回上述 JSON
  * `401 Unauthorized`：`{"error": "账号或密码错误"}`
  * `429 Too Many Requests`：`{"error": "尝试过多，请稍后再试"}`
  * `502 Bad Gateway`：Headscale 建用户或签发 key 失败时 `{"error": "签发接入凭据失败"}`
  * `400`：请求体格式错误

### 2.4 `POST /authd/v1/devices/certs`

零配对的核心：每台客户端只上报自己的**公钥证书**，并拉取同账号全部设备的公钥。

* **请求头**：`Authorization: Bearer <token>`（登录响应里的 `token`）
* **请求体**：

  ```json
  {
    "device_id": "<本机稳定 UUID>",
    "hostname": "DESKTOP-XXXX",
    "client_cert": "-----BEGIN CERTIFICATE-----\n...\n-----END CERTIFICATE-----\n",
    "host_cert": "-----BEGIN CERTIFICATE-----\n...\n-----END CERTIFICATE-----\n",
    "host_uniqueid": "<本机 Sunshine root.uniqueid>"
  }
  ```

* **行为**：
  1. 校验令牌与 `device_id`（8–64 位，`[A-Za-z0-9-]`）；
  2. `client_cert` 必须是 PEM；`host_cert` 可为空字符串（纯主控端从未开启被控，没有 host.pem），非空时同样必须是 PEM；两张证书都不超过 16 KB；**不接受任何私钥字段**；
  3. `host_uniqueid` 可为空，最长 128；
  4. 按 `device_id` 覆盖写入该账号的 `devices` 表；若本次 `host_cert` 为空而该设备此前上报过主机公钥，则保留旧值，避免一次空上报抹掉信任信息。并发下全程持有存储锁，临时文件 + `rename` 落盘；
  5. 返回该账号当前**全部**设备的公钥表。
* **响应体**：

  ```json
  {
    "devices": [
      {
        "device_id": "...",
        "hostname": "cachyos-x8664",
        "client_cert": "-----BEGIN CERTIFICATE-----\n...\n-----END CERTIFICATE-----\n",
        "host_cert": "-----BEGIN CERTIFICATE-----\n...\n-----END CERTIFICATE-----\n",
        "host_uniqueid": "..."
      }
    ]
  }
  ```

* **状态码**：`200`；`400`（格式错误/证书过大）；`401`（令牌缺失或过期）；`500`。
* 客户端拿到列表后会把每台设备的 `client_cert` 写入本机 Sunshine 的 `root.named_devices`，同时把自己 `client.pem` 写进隔离的 Moonlight 配置，点击「连接」即可直接串流。

### 2.5 `DELETE /authd/v1/devices/certs/{device_id}`

单机撤权：从该账号信任列表移除指定设备。设备丢失时除了从 Headscale 删除节点，也应调用本接口，形成双层阻断。

* **请求头**：`Authorization: Bearer <token>`
* **响应**：`200 {"ok":"1"}`；`401` 令牌无效；`404` 设备不存在；`400` 非法 `device_id`。

### 2.6 `GET /authd/v1/health`

返回 `200` 与 `{"status": "pass"}`，用于部署后快速探活。

### 2.8 `POST /authd/v1/share-tickets`（签发一次性自动登录票据）

用于桌面端「二维码分享 → 附带一次性自动登录」。除了要求登录会话 `Bearer token`，**还必须校验该会话所属账号的登录密码**，防止他人拿到本机残留 token 后静默签发自动登录票据。

* **请求头**：`Authorization: Bearer <token>`
* **请求体**：`{"password": "当前账号登录密码"}`
* **行为**：
  1. 校验 Bearer token 得到 `user`，并做每 IP 频率限制与失败限流检查；
  2. 校验 `password` 是否匹配 `user` 的 `password_hash`；错误则记录一次登录失败并返回 `403`；
  3. 通过后生成 32 字节随机 Hex 票据（64 字符），TTL **10 分钟**，**磁盘 `tickets.json`（与 `sessions.json` 同目录）只存票据的 SHA-256 哈希**，不存票据明文；
  4. 返回票据明文与有效期秒数（仅在这一次响应中出现，二维码也只携带票据明文，不含账号密码）。
* **状态码**：
  * `200 OK`：`{"ticket": "<64位hex>", "expires_in": 600}`
  * `400`：请求体格式错误；`401`：Bearer token 无效
  * `403 Forbidden`：`{"error":"账号密码错误，无法生成自动登录二维码"}`（且计入失败限流）
  * `429`：请求过于频繁

### 2.9 `POST /authd/v1/share-login`（凭票据免密登录）

* **请求体**：`{"ticket": "<64位hex>"}`
* **行为**：
  1. 限流检查（与登录共用 IP 失败限流桶）；
  2. **单次核销**：在互斥锁内先按哈希查出并删除票据，再立即原子落盘 `tickets.json`；**落盘成功后才继续发凭据**（落盘失败回滚内存项并报错），严格保证重启不复活、重放必失败；
  3. 核销成功后走与账密登录相同的 `issueCreds(user, false)`：签发**非临时节点**的新 preauthkey、同一 `pairkey` 与一张**全新的、独立的 30 天会话 token**（不影响分享者桌面端原有会话）。
* **状态码**：
  * `200 OK`：返回与 2.3 登录完全一致的字段（`server`、`authkey`、`pairkey`、`token`、`user`）
  * `400`：格式错误；`401`：`{"error":"一次性登录信息无效、已过期或已被使用"}`；`429`：限流；`502`：Headscale 签发失败

> 客户端兼容：二维码内容本质是 `starlingdesk://v1/p_...` 口令文本（内部键值多一行 `ticket=<hex>`）。不认识 `ticket` 的旧客户端与自建服务端只需按原有口令导入服务器地址即可；未实现 2.8/2.9 的自建 `authd` 用户可分享纯地址二维码/口令/文件，导入端遇票据失败会退回手动登录页并保留服务器地址。

### 2.10 `POST /authd/v1/tailscale/prune`（卸载重装自清洁）

Android 控制端入网成功后调用一次，用于回收本账号下同主机名的离线旧星链节点（解决手机卸载重装后出现“多出旧设备”）。

* **请求头**：`Authorization: Bearer <token>`
* **请求体**：`{"keep_ip": "100.x.y.z"}`（当前设备自身的 tailnet IPv4，必须属于 `100.64.0.0/10`）
* **行为**：只删除**同账号、同 `hostname`、当前处于离线状态**且 IP 不等于 `keep_ip` 的节点，绝不删除当前节点与在线节点。
* **响应**：`200 {"ok":true,"removed":<数量>,"removedIds":[...]}`；`400` 参数非法；`401` token 无效；`502` Headscale 查询失败。

### 2.11 安全基线

* `authd` 只监听内网/回环地址，不直接暴露公网端口；
* Headscale API Key 仅通过环境变量传入 `authd`（如 systemd 的 `EnvironmentFile`，权限 600），禁止写入仓库；
* 登录失败按真实客户端 IP 限流（5 次 / 10 分钟 → 封 10 分钟）；反代部署时 TCP 直连来源是反代容器，必须读 Caddy/Nginx 透传的 `X-Forwarded-For`（取**最右侧**有效地址，客户端自带的伪造值只在左侧）或 `X-Real-IP`，否则全站共用一个限流桶，任意用户输错 5 次就会把所有人封 10 分钟。建议仅在直连对端为回环/内网时采信这些请求头，其余情况退回 `RemoteAddr`；同时必须保证 `authd` 不直接暴露公网，避免有人伪造请求头绕过限流；
* 注册接口建议在反代层加限流；
* 密码使用 bcrypt，登录校验对不存在的账号也跑一遍 bcrypt，避免时序差异暴露账号是否存在。

## 3. Headscale 与 ACL 隔离配置要点

1. **多用户隔离（必须配置 ACL）**：在 Headscale `policy.hujson` 中按用户隔离，确保 A 账号看不到、也连不到 B 账号的设备：

   ```json
   {
     "acls": [
       {
         "action": "accept",
         "src": ["autogroup:member"],
         "dst": ["autogroup:self:*"]
       }
     ]
   }
   ```

   > 说明：`autogroup:self:*` 表示每个用户的节点仅能访问**同一用户自己名下**的所有节点端口（含 Sunshine/Moonlight 串流与 47990 配对端口）。较新的 Headscale 可用 `headscale policy set -f policy.hujson` 写入，也可配置 `policy.mode: database` 后用 API 管理。

2. **DERP 与多 STUN（二选一）**：NAT 类型探测要求至少两个**不同 IP** 的 STUN 节点，否则单节点永远测不出对称 NAT（`MappingVariesByDestIP` 恒为 false）。按部署形态选一种：

   **模板 A：公共 DERP 兜底（推荐，个人/开源自建开箱）**。保留自有内置 DERP，同时订阅 Tailscale 公共 DERP 表，客户端自动获得全球 20+ 个不同 IP 的 STUN 节点，双对称 NAT 时自动回退到就近低延迟中继：

   ```yaml
   derp:
     server:
       enabled: true      # 保留原有 region_id / stun_listen_addr 配置
     urls:
       - https://controlplane.tailscale.com/derpmap/default
     paths: []
     auto_update_enabled: true
     update_frequency: 24h
   ```

   **模板 B：纯私有，不走任何公共中继**。`urls: []`，保留自有单台 VPS 内置 DERP，并额外挂载一个不同 IP 的纯 STUN 探测节点（`stunonly: true`，只探测 NAT、不承载中继流量）。新建 `/etc/headscale/derp-stun.yaml`：

   ```yaml
   regions:
     998:
       regionid: 998
       regioncode: stun-probe
       regionname: STUN-Probe
       nodes:
         - name: 998a
           regionid: 998
           hostname: stun.example.com   # 与自有 DERP 不同 IP 的 STUN 服务
           stunport: 3478
           stunonly: true
   ```

   然后在 `config.yaml` 的 `derp.paths` 中引入该文件。容器部署时 `3478:3478/udp` 必须映射；对称 NAT 无法 P2P 打洞时会回退到自有 VPS 加密中继。

   验收：客户端执行 `tailscale netcheck`，`DERP latency` 中应出现 ≥2 个不同 IP 的节点，`MappingVariesByDestIP` 能正确反映当前网络是否为对称 NAT。

## 4. 反向代理参考（Caddy）

以域名 `sd.example.com`、端口 `8443` 为例（也可直接使用标准 `443` 端口）。`authd` 与 Caddy 同机时反代到 `127.0.0.1:8090`；Caddy 在容器里时改用容器可达的宿主机地址（如 `172.17.0.1`）：

```caddyfile
https://sd.example.com:8443 {
    handle /authd/* {
        reverse_proxy 127.0.0.1:8090
    }
    handle {
        reverse_proxy headscale:8080
    }
}
```

## 5. 客户端对接方式

部署完成后，有两种方式让 Starlingdesk 客户端连上你的 VPS：

1. **打包时注入默认地址（推荐正式分发）**： 在仓库根目录新建 `private/server-url.txt`（已在 `.gitignore` 中忽略，不会误提交）：

   ```text
   https://sd.example.com:8443
   ```

   然后按 `README.md` 重新构建 Linux / Windows / macOS 安装包即可。

2. **不重新编译，运行时临时指定（适合快速验证）**：

   ```bash
   RD_LOGIN_SERVER="https://sd.example.com:8443" \
   RD_AUTHD="https://sd.example.com:8443" \
   starlingdesk
   ```

   > 调试也可额外传 `RD_AUTHKEY="<headscale-preauth-key>"` 临时跳过 `authd` 直接测试 Headscale 入网。

### 写入本机配置与分发给其他电脑

公开空包本身不带服务器地址，首次启动会停在「连接服务器」页。部署收尾（人工或 AI 助手）可以直接把地址写进本机配置，装完打开就是注册/登录页。

**本机配置路径**

| 平台 | 路径 |
| --- | --- |
| Linux | `~/.config/Starlingdesk/server.conf` |
| Windows | `%LOCALAPPDATA%\Starlingdesk\server.conf` |
| macOS | `~/Library/Preferences/Starlingdesk/server.conf` |

文件内容只有一行（把 `https://sd.example.com:8443` 换成你的 `PUBLIC_URL`）：

```text
server=https://sd.example.com:8443
```

写入命令：

```bash
# Linux
mkdir -p ~/.config/Starlingdesk
printf 'server=https://sd.example.com:8443\n' > ~/.config/Starlingdesk/server.conf
chmod 600 ~/.config/Starlingdesk/server.conf
```

```powershell
# Windows（PowerShell）
$dir = Join-Path $env:LOCALAPPDATA 'Starlingdesk'
New-Item -ItemType Directory -Force -Path $dir | Out-Null
Set-Content -Path (Join-Path $dir 'server.conf') -Value 'server=https://sd.example.com:8443' -Encoding ascii
```

```bash
# macOS
mkdir -p ~/Library/Preferences/Starlingdesk
printf 'server=https://sd.example.com:8443\n' > ~/Library/Preferences/Starlingdesk/server.conf
chmod 600 ~/Library/Preferences/Starlingdesk/server.conf
```

**分发给其他电脑**

其他电脑同样先装公开空包，然后不用手动输地址：

1. 在第一台已连上的电脑打开「设置 → 服务器」，点「导出配置」。
2. 弹窗里可填 4–8 位提取密码：留空导出明文文件；填写则导出加密文件（PBKDF2-HMAC-SHA256 派生 + HMAC 完整性校验，密码错误或文件被改动会被直接拒绝）。
3. 把导出的 `.conf` / `.starling` 通过微信发给对方：Windows/macOS/Linux 桌面端直接双击文件（或拖进 Starlingdesk 窗口）导入；安卓端在「连接服务器」页点「文件导入」选择该文件。加密文件会先弹框索要**提取密码**。
4. 也可以先复制服务器地址粘贴进输入框，再点「连接服务器」，效果相同。

> 导出的配置文件只含服务器地址（预留 `invite=` 字段），不含账号、令牌或任何私钥；「二维码分享」附带一次性票据时也只额外含一次性随机 `ticket=`（10 分钟、单次使用），不含账号密码。

## 6. 验收清单

1. `curl -sS https://sd.example.com:8443/authd/v1/health` 返回 `200` 与 `{"status":"pass"}`。
2. `curl -sS -X POST https://sd.example.com:8443/authd/v1/register -H 'Content-Type: application/json' -d '{"username":"test1","password":"Password123!"}'` 返回 `200` 与 `{"ok":"1"}`。
3. 调用 `/authd/v1/login` 返回包含 `server`、`authkey`、`pairkey`、`token` 的 `200` JSON；再次登录应返回同一个 `pairkey`，以及一个全新的完整 `authkey`（`hskey-auth-` 前缀后至少 77 字符，不能是 16 位脱敏前缀）。
4. 密码错误连续 5 次后，同一 IP 的第 6 次登录返回 `429`；同一 IP 每分钟超过 20 次注册/登录请求也返回 `429`。
5. 两台设备使用同一账号登录后互相可见，且另一测试账号 `test2` 无法看到 `test1` 的设备。
6. 登录后检查 `accounts.json`：`devices` 中只有 `client_cert` / `host_cert` 公钥，**不含任何私钥**；删除某台设备的记录后，该设备再次连接被拒绝。
7. 点击「连接」，首次连接即直接出画面：无 PIN 提示、无“尚未配对”弹窗；两台机器都应只在各自 `identity/` 下持有私钥。
8. 运行随包 Moonlight 前后，本机独立安装的官方 Moonlight 主机列表与证书保持不变（配置已隔离到 `AppConfigLocation/moonlight`）。

## 7. 无 VPS 方案：家里电脑 + Cloudflare Tunnel

没有 VPS 也能用：把服务端跑在家里常开的电脑、旧笔记本、迷你主机或 NAS 上，用免费的 **Cloudflare Tunnel** 把控制面映射到公网 HTTPS，不需要公网 IP，也不用改路由器端口映射或折腾证书。

> **效果边界**：登录、设备列表与零配对直连与 VPS 版一致；串流流量不走 Cloudflare——P2P 打洞成功时端到端直连，打洞失败时回退到 Tailscale 公共 DERP，延迟和带宽取决于家庭宽带上行与 NAT 类型。**能否稳定串流，前提是 `tailscale status` 显示 `direct`。**

### 7.1 两条路线

| 路线 | 需要准备什么 | 重启后地址会变吗 | 适合谁 |
| --- | --- | --- | --- |
| **路线 A：临时体验**（Quick Tunnel） | 一台装了 Docker 的电脑 | **会变**（随机 `*.trycloudflare.com`） | 先花几分钟跑通 |
| **路线 B：长期稳定**（固定 Tunnel） | 1 个托管在 Cloudflare 的域名 | **不会变** | 长期自用 / 分发 |

### 7.2 容器拓扑

```
公网客户端 ──► Cloudflare Edge (HTTPS) ──► cloudflared 容器
                                                │ Docker 内网 HTTP
                                                ▼
                                            caddy:80
                                     ┌──────────┴──────────┐
                                     ▼                     ▼
                              /authd/*               其余路径 /*
                            authd:8090             headscale:8080
```

**关键前提**：`caddy` 和 `authd` 都不写 `ports:`，宿主机不暴露任何端口，外部只能经 `cloudflared` 进入。下面的 XFF 重写依赖这个前提；如果直接把 Caddy 暴露到公网，`CF-Connecting-IP` 可被伪造，必须改回第 2.5 节的最右侧 XFF 逻辑。

### 7.3 Caddyfile

Cloudflare 会把真实客户端 IP 放在 `CF-Connecting-IP`。Caddy 在转发给 `authd` 时用它覆盖 `X-Forwarded-For`，这样 `authd` 现有的“取最右侧 XFF”逻辑拿到的就是真实客户端 IP，不需要改 `authd` 代码：

```caddyfile
:80 {
    handle /authd/* {
        reverse_proxy authd:8090 {
            header_up X-Forwarded-For {http.request.header.CF-Connecting-IP}
        }
    }
    handle {
        reverse_proxy headscale:8080
    }
}
```

TLS 由 Cloudflare 终结，容器内只跑 HTTP。

### 7.4 docker-compose.yml

```yaml
services:
  headscale:
    image: headscale/headscale:stable
    container_name: starling-headscale
    restart: unless-stopped
    command: serve
    volumes:
      - ./headscale:/etc/headscale
      - ./data/headscale:/var/lib/headscale
    # 不写 ports:

  authd:
    build: ./authd
    container_name: starling-authd
    restart: unless-stopped
    env_file: ./.env
    environment:
      RD_LISTEN: "0.0.0.0:8090"
      RD_DB: "/var/lib/authd/accounts.json"
      RD_HEADSCALE_URL: "http://headscale:8080"
    volumes:
      - ./data/authd:/var/lib/authd
    depends_on:
      - headscale
    # 不写 ports:

  caddy:
    image: caddy:2-alpine
    container_name: starling-caddy
    restart: unless-stopped
    volumes:
      - ./Caddyfile:/etc/caddy/Caddyfile:ro
    depends_on:
      - headscale
      - authd
    # 不写 ports:

  cloudflared:
    image: cloudflare/cloudflared:latest
    container_name: starling-tunnel
    restart: unless-stopped
    # 路线 B
    command: tunnel --no-autoupdate --protocol http2 run --token ${CF_TUNNEL_TOKEN}
    # 路线 A 改为：command: tunnel --no-autoupdate --protocol http2 --url http://caddy:80
    depends_on:
      - caddy
```

`.env` 至少包含以下内容，权限 `600`：

```dotenv
# 路线 B 才需要
CF_TUNNEL_TOKEN=eyJhI...
# headscale apikeys create 的输出；缺失时 authd 会直接退出
RD_API_KEY=<headscale-api-key>
RD_HEADSCALE_URL=http://headscale:8080
# 必须等于 PUBLIC_URL，authd 用它给客户端下发 server
RD_LOGIN_SERVER=https://sd.example.com
```

### 7.5 Headscale 最小配置

`./headscale/config.yaml`：

```yaml
server_url: https://sd.example.com
listen_addr: 0.0.0.0:8080
metrics_listen_addr: 127.0.0.1:9090
grpc_listen_addr: 127.0.0.1:50443
grpc_allow_insecure: false

noise:
  private_key_path: /var/lib/headscale/noise_private.key

prefixes:
  v4: 100.64.0.0/10
  v6: fd7a:115c:a1e0::/48

derp:
  # Cloudflare Tunnel 不转发 UDP 3478，关闭内嵌 DERP，改用公共 DERP
  server:
    enabled: false
  urls:
    - https://controlplane.tailscale.com/derpmap/default
  paths: []
  auto_update_enabled: true
  update_frequency: 24h

database:
  type: sqlite
  sqlite:
    path: /var/lib/headscale/db.sqlite

dns:
  magic_dns: true
  base_domain: sd.internal
  override_local_dns: false
  nameservers:
    global:
      - 223.5.5.5
  search_domains: []

policy:
  mode: file
  path: /etc/headscale/policy.hujson

log:
  level: info
  format: text
```

`./headscale/policy.hujson`：

```json
{
  "acls": [
    {
      "action": "accept",
      "src": ["autogroup:member"],
      "dst": ["autogroup:self:*"]
    }
  ]
}
```

`policy.mode: file` 会在 Headscale 启动时直接加载策略，不需要再执行 `headscale policy set`；只有 `mode: database` 才用 CLI 写库。

### 7.6 初始化顺序

1. **路线 A**：先启动 `cloudflared` 和 `caddy`，从 `docker logs starling-tunnel` 里提取 `https://*.trycloudflare.com` 作为 `PUBLIC_URL`。**路线 B**：直接使用固定域名。
2. 把 `PUBLIC_URL` 写入 `headscale/config.yaml` 的 `server_url`，以及 `.env` 的 `RD_LOGIN_SERVER`。
3. 启动 `headscale`，执行：
   ```bash
   docker exec starling-headscale headscale apikeys create --expiration 90d
   ```
   把输出的 key 写入 `.env` 的 `RD_API_KEY`，再启动 `authd`。
4. 等所有容器就绪后跑 7.7 的验收。

### 7.7 验收清单

1. `curl -sS https://sd.example.com/authd/v1/health` 返回 `{"status":"pass"}`。
2. `/authd/v1/register` 与 `/authd/v1/login` 正常；再次登录返回同一个 `pairkey`。
3. 密码错误连续 5 次后，同一公网 IP 的第 6 次登录返回 `429`；换另一个公网 IP 仍能正常登录，确认没有全站共用一个限流桶。
4. 两个测试账号互相看不到对方设备；同账号两台设备可见。
5. 配对与串流可用。
6. 在任一节点执行 `tailscale status`，确认与对端是 `direct` 而不是 `relay`；显示 `relay` 说明走了公共 DERP，串流质量可能不可用。

### 7.8 注意事项

* **Quick Tunnel 地址会变**：重启后要同步更新 `server_url` 与 `RD_LOGIN_SERVER`，并重启 `headscale`、`authd`；路线 A 只适合体验。
* **公共 DERP 只是兜底**：对称 NAT、CGNAT、公司网络下无法打洞时会走公共 DERP，带宽和延迟不适合稳定串流；家庭宽带上行太小也会成为瓶颈。
* **Cloudflare Tunnel 长连接**：默认 `--protocol http2` 更稳；如果频繁断线，先确认 `cloudflared` 日志，再尝试去掉该参数走 QUIC。
* **限流按公网 IP 计数**：家庭或公司通常共用一个出口 IP，所有设备共享 5 次失败额度，一人输错会锁住全家。自建 `authd` 时建议改成按“用户名 + IP”计数，或把阈值放宽到 10 次。
* **Windows 家用机**：Docker Desktop 需要开机自启并保持用户登录，同时在电源设置里关闭睡眠，否则“长期稳定”不成立。
* **Cloudflare 只承载控制面**：串流流量不经过 Tunnel，避免触发 Cloudflare 对视频流量的限制。

### 7.9 让其他电脑 / 手机 / 第三人快速接入

主机端部署完成并登录 Starlingdesk 后，不需要让其他电脑、手机或朋友手动输入 `https://...` 地址：

1. **二维码分享（推荐手机端：扫码直达设备列表、免输账号密码）**
   - 桌面端打开「设置 → 服务器 → 二维码分享」，默认勾选「附带一次性自动登录（10 分钟内有效，仅可用 1 次，扫码后免登账号）」。
   - 输入**当前登录账号的登录密码**确认身份（不是提取密码；密码只发给服务器校验，二维码里只有服务器地址和一次性 `ticket=` 随机票据，不含密码/token）。若不需要自动登录，取消勾选即可，无需输密码。
   - 手机端装上无预置服务器的安卓包（Android 安装包由构建方单独分发，公开仓库不含 Android 源码）后，首启进入「连接服务器」页点「扫码导入」扫码（允许相机权限）：带票据的二维码会自动核销票据并签发独立 30 天会话，直接进设备列表；票据过期或被用掉会自动回到登录页并保留服务器地址。
2. **分享口令（推荐电脑互发，尤其适合路线 A 临时隧道）**：在主机端打开「设置 → 服务器 → 分享口令」（可留空免密或设 4–8 位提取密码），复制生成的 `starlingdesk://v1/...` 发给对方。对方装好公开空包后，复制口令再打开 Starlingdesk 会自动弹窗一键连接；安卓端也可点「粘贴口令」（支持直接粘贴整段聊天文字自动提取口令）。若路线 A 重启导致域名变化，只需重新复制一次新口令发给对方即可无缝切换。
3. **配置文件导入**：在主机端打开「设置 → 服务器 → 导出配置」生成 `.starling` / `.conf`（支持加密提取码）。桌面端收到后直接双击或拖进窗口；安卓端在「连接服务器」页点「文件导入」选中该文件导入，加密文件按提示输入提取密码。
4. **手机反向分享已连服务器**：手机已连上服务器后，「连接服务器」页里的「我的服务器二维码」（仅地址）和「复制分享口令」可以把本机当前服务器配置再发给其他人。
5. **跨平台与第三方自建兼容提示**：
   - Windows / Linux 均可互相远控；macOS 与 Android 均为**控制端**（可远控 Windows/Linux 并聊天互传，不能本机被控）。Android 使用纯用户态内嵌网络栈，不弹系统 VPN 授权框；手机卸载重装会自动清理同主机旧设备证书与同名离线旧节点，不会在列表里堆积幽灵设备。
   - 若第三方自建的 `authd` 尚未升级实现 2.8/2.9 票据接口：分享方取消勾选「附带一次性自动登录」即可正常分享纯地址二维码、口令或配置文件；扫码方遇到票据接口 404/401 时会保留已导入的服务器地址并退回登录页手动登录。
