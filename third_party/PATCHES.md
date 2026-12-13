# Starlingdesk 对 tailscale 上游的本地修改（PATCHES）

上游：github.com/tailscale/tailscale（快照，非 git 跟踪上游）
本目录整体入库（整体计划 §五），同步上游时必须逐项重放以下补丁。

## 品牌化改名为 Starling（2026-12-13）

内部代号 Starling：Windows 服务名 / 命名管道 / 注册表键 / 虚网卡 /
ProgramData 目录全部与官方 Tailscale 隔离。产品 UI 层仍叫 Starlingdesk。

| # | 文件 | 修改 | 目的 |
|---|------|------|------|
| 1 | cmd/tailscaled/tailscaled_windows.go | `const serviceName = "Starling"` | Windows 服务名 |
| 2 | cmd/tailscaled/install_windows.go | 服务 Description 提到 "Starlingdesk network" | 服务显示描述 |
| 3 | paths/paths.go | DefaultTailscaledSocket 管道段 `Tailscale\tailscaled` → `Starling\tailscaled` | LocalAPI 命名管道 |
| 4 | util/winutil/winutil_windows.go | regBase `SOFTWARE\Tailscale IPN` → `SOFTWARE\Starling` | 偏好/状态注册表键 |
| 5 | cmd/tailscaled/tailscaled.go | defaultTunName windows 返回 "Starling" | Wintun 虚网卡名 |
| 6 | cmd/tailscaled/syspolicy.go | ProgramData\Tailscale\syspolicy.json → Starling | 策略文件路径 |
| 7 | envknob/envknob.go | ProgramData\Tailscale\tailscaled-env.txt → Starling | 环境变量覆盖文件 |
| 8 | clientupdate/clientupdate_windows.go | ProgramData\Tailscale（×2）→ Starling | 更新缓存/日志目录 |
| 9 | ipn/auditlog/store.go | ProgramData\Tailscale\audit-log.json → Starling | 审计日志路径 |

配套：
- 安装器 packaging/windows/setup/starlingdesk.iss 的 ServiceName = 'Starling'，
  并在 PrepareToInstall 清理旧版（Go 安装器时代）遗留的 "Tailscale" 服务
  （仅当其 binPath 指向本产品安装目录，避免误删官方客户端服务）。
- 壳 src/shell/Tailnet.cpp 的回退管道 `\\.\pipe\starling`。
- 安装包含 THIRD-PARTY-NOTICES 与 Wintun-License.txt（build-win.sh 生成）。

## 未改动（有意保留）

- `Tailscale IPN` 策略回退键（syspolicy/policy_store_windows.go）与
  legacy 偏好迁移目录（ipnlocal/profiles_windows.go）：官方客户端迁移逻辑，
  我们全新安装走不到，保留以减少 patch 面。
- Synology/QNAP/群晖打包路径、systray（Linux 通知名）、ssh-auth-none-demo：
  不在我们的发货路径上。
