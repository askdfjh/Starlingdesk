# Starlingdesk

一个安装包就能互相远程控制的自建远控：自带网络层、被控端和主控端，登录同一账号即可在设备间直连串流。

> 网络层内部代号 **Starling**，产品名 **Starlingdesk**（2026-12 由 RemoteDesk 更名）。

## 组成

| 模块 | 位置 | 说明 |
|---|---|---|
| 图形壳 | `src/shell/` | Qt 6：账号登录、设备列表、被控开关、托盘常驻、发起串流 |
| 网络层 | `third_party/tailscale/` | 品牌化为 Starling，同账号节点自动互通 |
| 被控端 | `third_party/sunshine/` | 采集与编码，保留 NvFBC / KMS / VAAPI |
| 主控端 | `third_party/moonlight-qt/` | 解码、输入与串流窗口 |
| 账号服务 | 私有仓库 `Starlingdesk-private` 的 `server/authd` | 注册/登录、下发同账号共享配对口令 |

安装包不内置任何固定凭据。配对与被控口令在登录时由账号服务下发，节点身份落盘在本机，登录一次后重启免登录。

## 构建（Linux）

主要依赖：Qt 6、CMake ≥ 3.24、Ninja、Go、`qmake6`、ImageMagick（`convert`）、`dpkg-deb`；NVIDIA 硬采可选 `nvcc`/CUDA。

```bash
./build.sh all                  # 也可单独 shell / net / host / client
./packaging/linux/package.sh    # 产出 dist/starlingdesk_<版本>_<架构>.deb
```

产物统一落在 `dist/bin/`，再被 `dist/pkg/` 与 `.deb` 引用。第三方源码已在 `third_party/`，构建不需要联网拉源码；Sunshine 的 FetchContent 缓存在 `.deps/fc/`。

打包建议在目标最低 glibc 版本的系统上执行：deb 里随包的 `libstdc++` 会引用构建机的 GLIBC 符号，例如要支持 Ubuntu 22.04，就在 22.04 或更老的基线上打包。

私有部署：`private/server-url.txt`（不入库）会在构建时注入默认账号服务地址；运行时可用环境变量 `RD_LOGIN_SERVER`（控制面）和 `RD_AUTHD`（账号服务入口）覆盖，默认都取注入的地址。公共仓库构建出的包默认是占位地址。

## 构建（Windows）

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

## 使用

1. 首次使用在登录页点「注册新账号」，之后用同一账号登录。
2. 同账号的其他设备会自动出现在列表里；被控端在登录成功后自动开启。
3. 关闭主窗口默认收进系统托盘，被控端继续运行；退出请走托盘菜单「退出 Starlingdesk」。
4. 串流画质可在设备页选择 1080p/2K/4K 预设，并切换窗口/全屏。

## 自建服务端

想在自有 VPS 上部署控制面（Headscale）与账号服务，见 [docs/VPS_DEPLOY.md](docs/VPS_DEPLOY.md)：包含端口清单、`/authd/v1` 接口契约、ACL 隔离、反代配置与验收清单。

## 目录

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
