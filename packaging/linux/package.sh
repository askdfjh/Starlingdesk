#!/usr/bin/env bash
# 打 Linux 安装包：/opt/remotedesk + 桌面图标 + 开机网络层服务
# 运行库（Qt、SDL2、FFmpeg、libplacebo…）全部随包，目标机不需要额外安装任何东西
set -euo pipefail

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)"
DIST="$ROOT/dist"
SRCBIN="$DIST/bin"
PKG="$DIST/pkg"
APP="$PKG/opt/remotedesk"
VER="1.0.0"
ARCH="amd64"

log() { printf '\033[1;34m==>\033[0m %s\n' "$*"; }

for f in remotedesk tailscale tailscaled sunshine moonlight; do
    [ -x "$SRCBIN/$f" ] || { echo "缺少 dist/bin/$f，先跑 ./build.sh all"; exit 1; }
done

rm -rf "$PKG"
mkdir -p "$APP/bin" "$APP/lib" "$APP/assets" "$PKG/usr/bin" \
         "$PKG/usr/share/applications" "$PKG/usr/share/icons/hicolor/256x256/apps" \
         "$PKG/lib/systemd/system" "$PKG/DEBIAN"

log "复制二进制与资源"
install -m755 "$SRCBIN"/{remotedesk,tailscale,tailscaled,moonlight} "$APP/bin/"
install -m755 "$SRCBIN/sunshine" "$APP/bin/"
rm -rf "$APP/assets"/*
cp -a "$ROOT/build/sunshine/assets/." "$APP/assets/" 2>/dev/null || true

# ---- 收集共享库：把非 glibc 的依赖全部带上 ----
log "收集运行库"
BLACKLIST='^(linux-vdso|ld-linux|libc\.so|libm\.so|libdl\.so|libpthread\.so|librt\.so|libresolv\.so|libnss_|libnvidia|libcuda|libEGL_nvidia|libGLX_nvidia)'
collect() {
    local target="$1" libs lib base
    libs="$(ldd "$target" 2>/dev/null | awk '/=> \//{print $3} /^\//{print $1}' || true)"
    while IFS= read -r lib; do
        if [ -z "$lib" ] || [ ! -f "$lib" ]; then
            continue
        fi
        base="$(basename "$lib")"
        if echo "$base" | grep -Eq "$BLACKLIST"; then
            continue
        fi
        if [ ! -e "$APP/lib/$base" ]; then
            cp -L "$lib" "$APP/lib/$base"
            collect "$APP/lib/$base"
        fi
    done <<< "$libs"
}
for bin in "$APP/bin"/*; do collect "$bin"; done

# ---- Qt 插件与 QML 模块 ----
QTDIR="$(qmake6 -query QT_INSTALL_LIBS)"
QTQML="$(qmake6 -query QT_INSTALL_QML)"
QTPLUG="$(qmake6 -query QT_INSTALL_PLUGINS)"
log "打包 Qt 插件与 QML"
mkdir -p "$APP/lib/qt6/plugins" "$APP/lib/qt6/qml"
for p in platforms imageformats iconengines platformthemes platforminputcontexts \
         xcbglintegrations wayland-decoration-client wayland-graphics-integration-client \
         wayland-shell-integration tls multimedia; do
    [ -d "$QTPLUG/$p" ] && cp -a "$QTPLUG/$p" "$APP/lib/qt6/plugins/" || true
done
cp -a "$QTQML/." "$APP/lib/qt6/qml/" 2>/dev/null || true

# ---- 图标与桌面项 ----
log "桌面图标"
ICON="$ROOT/packaging/linux/remotedesk.svg"
if [ -f "$ICON" ]; then
    convert -background none "$ICON" -resize 256x256 "$PKG/usr/share/icons/hicolor/256x256/apps/remotedesk.png"
    cp -a "$ICON" "$PKG/usr/share/icons/hicolor/remotedesk.svg"
fi

cat > "$PKG/usr/share/applications/remotedesk.desktop" <<'DESK'
[Desktop Entry]
Type=Application
Name=RemoteDesk
Name[zh_CN]=远程桌面
Comment=远程控制另一台电脑
Comment[zh_CN]=远程控制另一台电脑
Exec=remotedesk
Icon=remotedesk
Terminal=false
Categories=Network;RemoteAccess;
DESK

cat > "$PKG/usr/bin/remotedesk" <<'LAUNCH'
#!/bin/sh
PREFIX=/opt/remotedesk
export LD_LIBRARY_PATH="$PREFIX/lib${LD_LIBRARY_PATH:+:$LD_LIBRARY_PATH}"
export QT_PLUGIN_PATH="$PREFIX/lib/qt6/plugins"
export QML2_IMPORT_PATH="$PREFIX/lib/qt6/qml"
exec "$PREFIX/bin/remotedesk" "$@"
LAUNCH
chmod 755 "$PKG/usr/bin/remotedesk"

# ---- 网络层常驻服务 ----
cat > "$PKG/lib/systemd/system/remotedesk-tailscaled.service" <<'UNIT'
[Unit]
Description=RemoteDesk 网络层
After=network-online.target
Wants=network-online.target

[Service]
Type=simple
ExecStart=/opt/remotedesk/bin/tailscaled --state=/var/lib/remotedesk/tailscaled.state --socket=/run/remotedesk/tailscaled.sock --port=41641
# 桌面程序以普通用户身份连这个套接字，所以放开本地权限
ExecStartPost=/bin/sh -c 'chmod 0666 /run/remotedesk/tailscaled.sock 2>/dev/null || true'
RuntimeDirectory=remotedesk
StateDirectory=remotedesk
Restart=always
RestartSec=3

[Install]
WantedBy=multi-user.target
UNIT

cat > "$PKG/lib/systemd/system/remotedesk-netup.service" <<'UNIT'
[Unit]
Description=RemoteDesk 接入网络
After=remotedesk-tailscaled.service
Requires=remotedesk-tailscaled.service

[Service]
Type=oneshot
# 首次开机自动注册（内置密钥），之后每次启动是空操作
ExecStart=/bin/sh -c '/opt/remotedesk/bin/tailscale --socket=/run/remotedesk/tailscaled.sock up --login-server=https://your-server.example.com:8443 --authkey=REDACTED_AUTHKEY --hostname=$(hostname -s) --accept-dns=false --accept-routes=false --timeout=30s || true'
RemainAfterExit=yes

[Install]
WantedBy=multi-user.target
UNIT

cat > "$PKG/DEBIAN/postinst" <<'POST'
#!/bin/sh
set -e
chmod 755 /opt/remotedesk/bin/sunshine
# KMS 采集所需能力，装完直接可用
setcap 'cap_sys_admin,cap_sys_nice+ep' /opt/remotedesk/bin/sunshine || true
if command -v systemctl >/dev/null 2>&1; then
    systemctl daemon-reload || true
    systemctl enable remotedesk-tailscaled.service || true
    systemctl restart remotedesk-tailscaled.service || true
    # 用内置密钥自动接入，桌面程序只读状态，全程不需要用户操作
    systemctl enable remotedesk-netup.service || true
    systemctl start remotedesk-netup.service || true
fi
exit 0
POST

cat > "$PKG/DEBIAN/prerm" <<'PRE'
#!/bin/sh
set -e
if command -v systemctl >/dev/null 2>&1; then
    systemctl disable --now remotedesk-netup.service || true
    systemctl disable --now remotedesk-tailscaled.service || true
fi
exit 0
PRE

cat > "$PKG/DEBIAN/control" <<CTRL
Package: remotedesk
Version: $VER
Section: net
Priority: optional
Architecture: $ARCH
Installed-Size: $(du -sk "$APP" | cut -f1)
Maintainer: RemoteDesk
Description: 一个安装包就能互相远程控制（直连）
 自带网络层、被控端与主控端，安装后登录同一网络即可互相连接。
CTRL

chmod 755 "$PKG/DEBIAN/postinst" "$PKG/DEBIAN/prerm"
mkdir -p "$DIST"
DEB="$DIST/remotedesk_${VER}_${ARCH}.deb"
log "生成 $(basename "$DEB")"
dpkg-deb --root-owner-group -Zxz --build "$PKG" "$DEB" >/dev/null

log "完成："
ls -lh "$DEB"
