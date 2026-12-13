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

Headscale 侧不单独落库 `headscale_user` 字段：登录时按 `username` 同名 get-or-create（账号名规则已保证符合 Headscale 命名要求）。

### 2.2 `POST /authd/v1/register`

* **请求体**：

  ```json
  { "username": "alice", "password": "your-password" }
  ```

* **行为**：
  1. 校验 `username` 匹配上述正则且不等于 `starlingdesk`，密码至少 8 位；
  2. 若账号已存在，返回 HTTP `409`；
  3. 只写入本地账号文件（`password_hash`），**不创建 Headscale 用户、不生成 pairkey**——这两步都发生在首次登录时；
  4. 返回 HTTP `200`（客户端收到 `200` 后会自动紧接着调用 `/authd/v1/login`）。
* **状态码**：
  * `200 OK`：`{"ok": "1"}`
  * `409 Conflict`：`{"error": "账号已存在"}`
  * `400 / 500`：`{"error": "<可读错误信息>"}`

### 2.3 `POST /authd/v1/login`

* **请求体**：

  ```json
  { "username": "alice", "password": "your-password" }
  ```

* **行为**：
  1. 校验账号与 `password_hash`；不匹配则返回 HTTP `401`，并按真实客户端 IP 记一次失败；
  2. **按真实客户端 IP 限流**：10 分钟内累计失败 5 次后，该 IP 的登录请求返回 `429` 并封禁 10 分钟；登录成功清零。反代部署时不能直接用 TCP 层的 `RemoteAddr`（那会是反代容器 IP，一个人输错就会封掉所有人），取真实 IP 的方法见 2.5；
  3. 在 Headscale 中按 `username` get-or-create 用户（并发撞唯一约束时改为再查一次）；
  4. 签发 preauthkey：优先复用该用户名下 **`reusable=true`、`used=false`、且剩余有效期超过 7 天**的 key；没有则新建 `reusable=true`、`ephemeral=false`、有效期为 `-key-ttl`（默认 90 天）的 key。
     > Headscale 只对 `reusable=false` 的 key 置 `used=true`；`reusable=true` 的 key 被设备使用后 `used` 仍为 `false`，所以上面的复用条件可以命中，不要因为“用过一次”就跳过它。
     > 如果更在意 key 的泄露面，也可以改成每次登录签发 10 分钟一次性 key（`reusable=false`）：客户端每次登录本来就会重新调用 `/login` 取新 key，两种策略都兼容；选择可复用 key 时，建议把有效期设短一些，并只在登录响应中通过 HTTPS 下发。
  5. 为该账号生成/取出 `pair_key`；
  6. 返回 HTTP `200` 与以下字段：

  ```json
  {
    "server": "https://sd.example.com:8443",
    "authkey": "<Headscale 签发的 preauthkey>",
    "user": "alice",
    "pairkey": "a1b2c3d4e5f6..."
  }
  ```

* **字段要求**：
  * `server`（必填）：客户端随后会传给 `tailscale up --login-server=<server>`，必须与外部 HTTPS 访问地址一致；
  * `authkey`（必填）：Headscale 预授权密钥，客户端通过 `0600` 临时文件传给 `--auth-key=file:...`；
  * `pairkey`（必填）：同账号共享的 Sunshine 配对口令（客户端以用户名 `starlingdesk` + 密码 `pairkey` 访问对端 `https://<100.x.x.x>:47990/api/pin`）；
  * `user`（可选）：客户端当前不读取，其他实现可以省略。
* **状态码**：
  * `200 OK`：返回上述 JSON
  * `401 Unauthorized`：`{"error": "账号或密码错误"}`
  * `429 Too Many Requests`：`{"error": "尝试过多，请稍后再试"}`
  * `502 Bad Gateway`：Headscale 建用户或签发 key 失败时 `{"error": "签发接入凭据失败"}`
  * `400`：请求体格式错误

### 2.4 `GET /authd/v1/health`

返回 `200` 与 `{"status": "pass"}`，用于部署后快速探活。

### 2.5 安全基线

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

2. **内置 DERP（可选但强烈推荐）**：在 Headscale `config.yaml` 中开启 `derp.server.enabled: true`，并配置 `stun_listen_addr: "0.0.0.0:3478"`，容器需映射 `3478:3478/udp`，这样在对称 NAT 无法 P2P 打洞时会自动回退到自有 VPS 加密中继。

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

## 6. 验收清单

1. `curl -sS https://sd.example.com:8443/authd/v1/health` 返回 `200` 与 `{"status":"pass"}`。
2. `curl -sS -X POST https://sd.example.com:8443/authd/v1/register -H 'Content-Type: application/json' -d '{"username":"test1","password":"Password123!"}'` 返回 `200` 与 `{"ok":"1"}`。
3. 调用 `/authd/v1/login` 返回包含 `server`、`authkey`、`pairkey` 的 `200` JSON；再次登录应返回同一个 `pairkey`，且 `authkey` 可复用。
4. 密码错误连续 5 次后，同一 IP 的第 6 次登录返回 `429`。
5. 两台设备使用同一账号登录后互相可见，且另一测试账号 `test2` 无法看到 `test1` 的设备。
6. 点击「配对」与「连接」，确认可自动完成 PIN 提交并建立 Moonlight 串流。
