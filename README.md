# Starlingdesk

一个安装包就能互相远程控制的自建远控：自带网络层、被控端和主控端，登录同一账号即可在设备间直连串流。

> 网络层内部代号 **Starling**，产品名 **Starlingdesk**（2026-12 由 RemoteDesk 更名）。

## 核心特性

- **单包一体化**：内置网络层（Starling / Tailscale）、被控端（Sunshine）与主控端（Moonlight），装一个包即可开箱远控。
- **同账号零配对直连**：每台设备在本机独立生成私钥（私钥不离机），账号服务只同步同账号设备公钥；设备列表里点一下就串流，不用手工输 PIN 配对。
- **画质自动匹配与双端同步**：内置 `1080p 60` / `2K 60` / `4K 60` 与「自动匹配」预设（低延迟直连支持 2K 165Hz 等高刷原生规格，弱网自动降档）；被控端自动同步分辨率与刷新率并在断开后还原，支持多显示器选择与实时切屏。
- **顶栏一体化聊天与文件互传**：远控时顶部快捷条提供截图、切屏、全屏、性能浮层、聊天与退出远控；本机被远端控制时屏幕顶部也会出现「正在被控」快捷条（聊天 / 停止被控）；非远控时主窗口顶栏也提供「互传」入口。聊天面板都挂在顶栏下方下拉展开，记录按日期分段（今天 / 昨天 / 日期）并按设备本地持久化；支持文字、截图直贴，整个面板任意位置可拖入图片/文件直接发送（≤20MB 直接送达，更大文件才需对方确认），点击图片可放大预览并复制或用默认程序打开，走内网 P2P 直传。
- **零门槛分享接入**：公开安装包不写死服务器地址；支持一键生成 `starlingdesk://v1/...` 分享口令（复制后打开软件自动识别连接），也支持导出 `.starling` 配置文件双击关联导入（向下兼容 `.conf`）。
- **完全隔离共存**：独立配置与端口（Linux 打洞端口 41642、Moonlight 便携隔离目录），不干扰系统里已装的官方 Tailscale 或 Moonlight。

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

### 第 3 步：给其他电脑 / 朋友装机（免手输地址）

支持三种零门槛导入方式（只包含服务器地址，不含账号密码、令牌或私钥）：

1. **推荐：一键分享口令（最适合微信/QQ 与 Cloudflare 临时隧道）**
   - 在已配好的电脑打开「设置 → 服务器 → 分享口令」，留空生成免密口令，或设 4–8 位提取密码生成加密口令（`starlingdesk://v1/...`），自动复制到剪贴板。
   - 发给对方后，对方装好公开安装包，**只要复制了这条口令再打开 Starlingdesk**，软件会自动识别剪贴板并弹窗询问一键连接；也可直接点击 `starlingdesk://` 链接或粘贴到输入框连接。
2. **`.starling` 配置文件双击导入**
   - 打开「设置 → 服务器 → 导出配置」，导出明文或加密的 `starlingdesk.starling`（PBKDF2-HMAC-SHA256 + HMAC 校验，向下兼容 `.conf`）。
   - 对方收到文件后**直接双击**即可唤起 Starlingdesk 导入，也可以直接从微信/QQ 拖进窗口。
3. **随包自动接管**：把 `server.conf` 或 `starlingdesk.starling` 放在程序同目录随包分发，首次启动会自动导入配置目录。

## 日常使用

- **设备页与画质同步**：显示同账号在线设备的直连 / 中继状态与延迟，支持 `1080p 60`、`2K 60`、`4K 60` 及「自动匹配」高刷预设与窗口 / 全屏切换；被控页可开启「双端自动同步分辨率与帧率」并指定默认采集显示器。
- **远控顶栏与快捷键**：进入远控后屏幕顶部居中会出现可自动收起的圆角快捷条，支持一键截图（自动复制并保存到下载目录）、切屏 1/2、全屏、性能浮层、在顶栏下方展开聊天与一键退出远控；对应键盘快捷键为 `Ctrl+Alt+Shift+F1/F2/X/S/Q`（macOS 为 `Ctrl+Option+Shift+...`）。**本机被控且远端正在连接时**，被控电脑屏幕顶部同样会显示常驻快捷条（`● 正在被控` / 聊天 / 停止被控），可随时查看互传或直接断开被控。
- **P2P 聊天与文件互传**：远控 / 被控顶栏点「聊天」在下方展开聊天面板；非远控时点主窗口顶栏的「互传」按钮在顶栏下方下拉展开（可在「设置」中开关该入口）。聊天记录按日期分组并按设备保存在本机，支持文字、截图直贴、整面板拖拽图片/文件直接发送（图片与 ≤20MB 文件即时送达，更大文件需对方确认接收）；点击图片气泡可放大预览，支持复制或用系统默认程序打开；输入框左下角 `+` 按钮统一选择图片或文件，全部走 TCP 47995 内网直传。
- **跨平台支持边界**：Windows 与 Linux（X11 完整支持；Wayland 下顶栏聊天按需手动呼出）支持完整主控 + 被控；**macOS 端当前为控制端模式**，可远程控制 Windows / Linux 设备并使用聊天传文件与远控顶栏，本机被控暂未开放；**Android 控制端（开发中）** 仅做控制端，目标是与桌面端统一的 UI，登录同账号即可控制，不做 PIN/配对。
- **托盘常驻与切服**：关闭窗口默认最小化到系统托盘，彻底退出请用托盘菜单「退出 Starlingdesk」；切服会二次确认并清理旧账号令牌、设备缓存与信任名单。

## 近期更新

- **2026-12**：
  - 新增「画质自动匹配」、Sunshine `dd_*` 双端分辨率/刷新率自动同步（支持 2K 165Hz 等高刷）与多显示器选择切屏。
  - 聊天面板可从远控 / 被控顶栏与主窗口顶栏「互传」按钮直接下拉展开（移除右侧贴边抽屉），聊天记录按日期分组并本地持久化；`+` 按钮统一发送图片/文件；重做聊天框视觉，图片气泡支持点击放大预览与复制/打开；修复整面板拖拽（含输入框）并支持小文件直接发送；新增被控端「正在被控」顶栏快捷条。
  - 新增桌面端 P2P 聊天/图片/大文件互传（接收确认）与远控顶部快捷操作栏。
  - 新增 `starlingdesk://v1/...` 一键分享口令、剪贴板自动识别与 `.starling` 三端双击文件关联导入。
  - 完成 Windows / Linux（X11 & Wayland）/ macOS（控制端模式）跨平台兼容性适配。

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
- UIAccess（被控端跨 UIPI 操作管理员窗口与非安全桌面 UAC）：壳清单 `packaging/windows/app.manifest` 开启 `uiAccess="true"`；构建时 `packaging/windows/sign-win.ps1` 会在 `.deps/signing` 自动生成一张本机自签代码签名证书（私钥不入库）并给 `Starlingdesk.exe` 签名，公钥证书 `starlingdesk-codesign.cer` 随包分发。安装器把该证书写入本机「受信任的根证书颁发机构」与「受信任的发布者」，且 Windows 只对安装在 `Program Files` 下的已签名 UIAccess 程序生效（安装器会在选目录页拦截提示）；卸载时按证书主题清理。TokenUIAccess 不会随子进程继承，所以被控端 `sunshine.exe` 也由 `packaging/windows/apply-uiaaccess.ps1` 用 `mt.exe` 重写内嵌清单为 `uiAccess="true"` 并签名（需要 Windows SDK 的 `mt.exe`），壳再通过 `ShellExecuteEx` 启动它，经 AppInfo 校验后单独授予 UIAccess；启动失败时会退回普通子进程保证串流可用（日志记录 `被控端进程权限状态`）。注：Windows 默认「变暗」的安全桌面（Secure Desktop）UAC 仍受系统隔离限制，如需远程点击 UAC 弹窗，请在被控端「更改用户账户控制设置」中选择「不降低桌面亮度」一档（或改用 SYSTEM 服务模式运行 Sunshine）。
- 安装后校验：`powershell -ExecutionPolicy Bypass -File packaging\windows\check-uiaaccess.ps1`（打印签名、证书存储、Starlingdesk/sunshine 进程的 UIAccess 与提权状态）。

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
