# Starlingdesk

一个安装包就能互相远程控制的自建远控：自带网络层、被控端和主控端，登录同一账号即可在设备间直连串流。

> 网络层内部代号 **Starling**，产品名 **Starlingdesk**（2026-12 由 RemoteDesk 更名）。

## 核心特性

- **单包一体化**：内置网络层（Starling / Tailscale）、被控端（Sunshine）与主控端（Moonlight），装一个包即可双向远控。
- **同账号零配对直连**：每台设备在本机独立生成私钥（私钥不离机），账号服务只同步同账号设备公钥；设备列表里点一下就串流，不用手工输 PIN 配对。
- **完全隔离共存**：独立配置与端口（Linux 打洞端口 41642、Moonlight 便携隔离目录），不干扰系统里已装的官方 Tailscale 或 Moonlight。
- **无配置空包 + 加密配置拖拽**：公开安装包不写死服务器地址；支持本机自动读取 `server.conf`，也支持导出带提取密码的 `starlingdesk.conf`，拖进窗口一键连接。

## 快速上手

### 第 1 步：部署服务端

部署方式见 [docs/VPS_DEPLOY.md](docs/VPS_DEPLOY.md)，支持两种：

- **自有 VPS 部署（推荐）**：Headscale + authd + DERP/多 STUN，适合长期使用。
- **无 VPS 本机部署**：用 Cloudflare Tunnel 等方式把本机服务暴露出去，适合先跑通。

可以直接把 `docs/VPS_DEPLOY.md` 交给 AI 助手协助部署；收尾时按文档里的命令把 `PUBLIC_URL` 写进本机 `server.conf`，装完公开空包就能直接进注册页。

### 第 2 步：安装第 1 台电脑并注册账号

1. 从 GitHub Releases 下载对应平台（Windows / Linux）的公开安装包并安装。
2. 如果本机已按第 1 步写入 `server.conf`（或装的是自带地址的私有构建包），打开就进注册 / 登录页；否则会停在连接服务器页，粘贴服务器地址（形如 `https://sd.example.com:8443`）即可连通。
3. 点「注册新账号」并登录。登录成功后本机自动完成公钥同步，开启「允许被控」就能被同账号其他设备连接。

### 第 3 步：给其他电脑装机（免手输地址）

1. 在第 1 台电脑打开「设置 → 服务器 → 导出配置」：留空导出明文，或设 4–8 位提取密码导出加密的 `starlingdesk.conf`（PBKDF2-HMAC-SHA256 派生 + HMAC 完整性校验，只含服务器地址，不含账号、令牌或私钥）。
2. 把 `starlingdesk.conf` 通过微信等方式发到另一台电脑；那台电脑装同一个公开安装包后，直接把文件从聊天窗口拖进 Starlingdesk 窗口（加密文件会弹窗输入提取密码），连通后登录同一个账号，即可在设备列表直接发起零配对串流。
3. 也可以把 `server.conf` 放在程序同目录随包分发，客户端首次启动会自动接管到配置目录。

## 日常使用

- **设备页**：显示同账号在线设备的直连 / 中继状态与延迟，支持 1080p / 2K / 4K 画质预设与窗口 / 全屏切换。
- **托盘常驻**：关闭窗口默认最小化到系统托盘，被控端继续在线；可在「设置」页关掉这个行为。彻底退出请用托盘菜单「退出 Starlingdesk」。
- **切换服务器**：登录页底部或「设置 → 服务器」都能随时切换；切服会二次确认，并清理旧账号令牌、设备缓存与被控端信任名单。

## 架构组成

| 模块 | 位置 | 说明 |
|---|---|---|
| 图形壳 | `src/shell/` | Qt 6：账号登录、设备列表、被控开关、托盘常驻、发起串流 |
| 网络层 | `third_party/tailscale/` | 品牌化为 Starling，同账号节点自动互通 |
| 被控端 | `third_party/sunshine/` | 采集与编码，保留 NvFBC / KMS / VAAPI |
| 主控端 | `third_party/moonlight-qt/` | 解码、输入与串流窗口 |
| 账号服务 | 私有部署（`server/authd`，不在公开仓库） | 注册 / 登录、下发入网令牌与同账号设备公钥同步（`/authd/v1`） |

安装包不内置任何固定凭据；每台设备的私钥只保留在本机，账号服务只同步公钥；节点身份落盘在本机，登录一次后重启免登录。

## 从源码构建

### Linux

主要依赖：Qt 6、CMake ≥ 3.24、Ninja、Go、`qmake6`、ImageMagick（`convert`）、`dpkg-deb`；NVIDIA 硬采可选 `nvcc`/CUDA。

```bash
./build.sh all                  # 也可单独 shell / net / host / client
./packaging/linux/package.sh    # 产出 dist/starlingdesk_<版本>_<架构>.deb
```

产物统一落在 `dist/bin/`，再被 `dist/pkg/` 与 `.deb` 引用。第三方源码已在 `third_party/`，构建不需要联网拉源码；Sunshine 的 FetchContent 缓存在 `.deps/fc/`。

打包建议在目标最低 glibc 版本的系统上执行：deb 里随包的 `libstdc++` 会引用构建机的 GLIBC 符号，例如要支持 Ubuntu 22.04，就在 22.04 或更老的基线上打包。

**私有包与公开空包**：`private/server-url.txt`（不入库）存在时，构建会注入默认地址，得到私有包；不存在时构建的是无配置公开空包——首次启动进入连接服务器页，Linux 的 `starlingdesk-netup.service` 也不会硬编码占位域名。运行时地址优先级为：环境变量（`RD_LOGIN_SERVER` / `RD_AUTHD`）> 本机 `server.conf` > 编译期注入地址。

### Windows

- 依赖目录：`.deps/qt/6.8.3/mingw_64`（Qt 官方 mingw 包）
- 交叉工具链必须是 **GCC 13.x**，与 Qt 的 ABI 对齐；版本不符会直接拒绝构建
- 交叉打包：`./packaging/windows/build-win.sh`
- 在 Windows 本机构建壳：`packaging/windows/build-win-native.ps1`
- 安装包：Inno Setup 编译 `packaging/windows/setup/starlingdesk.iss`

也可以用已编好的壳跳过交叉编译：

```bash
RD_SHELL_EXE=/path/to/shell-bundle/Starlingdesk.exe \
RD_RUNTIME_DIR=/path/to/shell-bundle ./packaging/windows/build-win.sh
```

## 目录结构

```
src/shell/             Qt 图形壳（本仓库自有代码）
third_party/           tailscale / sunshine / moonlight-qt 上游源码与本地补丁
packaging/linux/       .deb 打包
packaging/windows/     Windows 交叉构建、原生构建与 Inno Setup 安装器
packaging/macos/       macOS 应用打包
packaging/icons/       应用图标源文件
docs/                  自建服务端部署文档
build.sh               本机构建入口
third_party/PATCHES.md 上游修改清单，同步上游时必须重放
```

`build/`、`dist/`、`.deps/` 为构建产物/缓存，不入库。

## 第三方组件与许可

本项目整体以 **GPL-3.0** 发布，见根目录 [LICENSE](LICENSE)。

随包分发的第三方组件：

| 组件 | 许可 | 源码 |
|---|---|---|
| Tailscale（已品牌化修改） | BSD 3-Clause | `third_party/tailscale` |
| Sunshine | GNU GPL v3 | `third_party/sunshine` |
| Moonlight | GNU GPL v3 | `third_party/moonlight-qt` |
| Wintun | 专有许可的 API 使用例外 | 随包 `Wintun-License.txt` |

安装包会附带 `THIRD-PARTY-NOTICES`（含许可全文与对应源码地址）。对 `third_party/` 的任何改动都必须记录到 `third_party/PATCHES.md`。
