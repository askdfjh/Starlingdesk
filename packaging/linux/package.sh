#!/usr/bin/env bash
# 打 Linux 安装包：/opt/starlingdesk + 桌面图标 + 开机网络层服务
# 运行库（Qt、SDL2、FFmpeg、libplacebo…）全部随包，目标机不需要额外安装任何东西
set -euo pipefail

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)"
DIST="$ROOT/dist"
SRCBIN="$DIST/bin"
PKG="$DIST/pkg"
APP="$PKG/opt/starlingdesk"
VER="1.0.2"
ARCH="amd64"

log() { printf '\033[1;34m==>\033[0m %s\n' "$*"; }

CONVERT="$(command -v convert || command -v magick || true)"
if [ -z "$CONVERT" ]; then
    echo "需要 ImageMagick（convert 或 magick）来生成多尺寸图标" >&2
    exit 1
fi

for f in starlingdesk tailscale tailscaled sunshine moonlight; do
    [ -x "$SRCBIN/$f" ] || { echo "缺少 dist/bin/$f，先跑 ./build.sh all"; exit 1; }
done

rm -rf "$PKG"
mkdir -p "$APP/bin" "$APP/lib" "$APP/assets" "$PKG/usr/bin" \
         "$PKG/usr/share/applications" "$PKG/usr/share/mime/packages" \
         "$PKG/usr/share/icons/hicolor/256x256/apps" \
         "$PKG/lib/systemd/system" "$PKG/DEBIAN"

log "复制二进制与资源"
install -m755 "$SRCBIN"/{starlingdesk,tailscale,tailscaled,moonlight} "$APP/bin/"
install -m755 "$SRCBIN/sunshine" "$APP/bin/"
rm -rf "$APP/assets"/*
cp -a "$ROOT/build/sunshine/assets/." "$APP/assets/" 2>/dev/null || true

# ---- 收集共享库：把非 glibc 的依赖全部带上 ----
log "收集运行库"
# 排除 glibc 以及与目标机驱动强绑定的 OpenGL/EGL/DRM/Vulkan 栈。
# 注意：libstdc++/libgcc_s 仍随包，构建机较新的 C++ 运行库是跨发行版兼容的前提。
BLACKLIST='^(linux-vdso|ld-linux|libc\.so|libm\.so|libdl\.so|libpthread\.so|librt\.so|libresolv\.so|libnss_|libGL\.so|libEGL\.so|libGLX\.so|libGLdispatch\.so|libdrm\.so|libvulkan\.so|libnvidia|libcuda|libEGL_nvidia|libGLX_nvidia)'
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

# 插件自身的依赖也要补收（例如 libqxcb 依赖的 libxcb-cursor 等）。
# QML 模块只依赖已随包的 Qt 库，不逐个 ldd，避免打包时间被拖长。
log "收集 Qt 插件依赖"
JOBS="$(nproc 2>/dev/null || echo 4)"
TMPLIBS="$(mktemp)"
find "$APP/lib/qt6/plugins" -type f -name '*.so*' -print0 2>/dev/null \
    | xargs -0 -r -n1 -P"$JOBS" ldd 2>/dev/null \
    | awk '/=> \//{print $3} /^\//{print $1}' | sort -u > "$TMPLIBS" || true
while IFS= read -r lib; do
    [ -n "$lib" ] && [ -f "$lib" ] || continue
    base="$(basename "$lib")"
    echo "$base" | grep -Eq "$BLACKLIST" && continue
    if [ ! -e "$APP/lib/$base" ]; then
        # collect 只拷贝入参的依赖，插件直接依赖的库本身要先拷进来
        cp -L "$lib" "$APP/lib/$base"
        collect "$APP/lib/$base"
    fi
done < "$TMPLIBS"
rm -f "$TMPLIBS"

# ---- 图标与桌面项 ----
log "桌面图标"
ICON="$ROOT/packaging/icons/starlingdesk.png"
if [ -f "$ICON" ]; then
    for s in 16 32 48 64 128 256 512; do
        mkdir -p "$PKG/usr/share/icons/hicolor/${s}x${s}/apps"
        "$CONVERT" "$ICON" -filter Lanczos -resize ${s}x${s} \
            "$PKG/usr/share/icons/hicolor/${s}x${s}/apps/starlingdesk.png"
    done
    # 精简桌面/直接运行 dist/bin 时的窗口与托盘图标兜底
    cp -f "$PKG/usr/share/icons/hicolor/256x256/apps/starlingdesk.png" \
        "$APP/bin/starlingdesk.png"
fi

cat > "$PKG/usr/share/applications/starlingdesk.desktop" <<'DESK'
[Desktop Entry]
Type=Application
Name=Starlingdesk
Name[zh_CN]=远程桌面
Comment=远程控制另一台电脑
Comment[zh_CN]=远程控制另一台电脑
Exec=starlingdesk %u
Icon=starlingdesk
Terminal=false
Categories=Network;RemoteAccess;
MimeType=x-scheme-handler/starlingdesk;application/x-starlingdesk-config;
DESK

cat > "$PKG/usr/share/mime/packages/starlingdesk.xml" <<'MIME'
<?xml version="1.0" encoding="UTF-8"?>
<mime-info xmlns="http://www.freedesktop.org/standards/shared-mime-info">
  <mime-type type="application/x-starlingdesk-config">
    <comment>Starlingdesk Server Configuration</comment>
    <comment xml:lang="zh_CN">Starlingdesk 服务器配置</comment>
    <glob pattern="*.starling"/>
  </mime-type>
</mime-info>
MIME

cat > "$PKG/usr/bin/starlingdesk" <<'LAUNCH'
#!/bin/sh
PREFIX=/opt/starlingdesk
export LD_LIBRARY_PATH="$PREFIX/lib${LD_LIBRARY_PATH:+:$LD_LIBRARY_PATH}"
export QT_PLUGIN_PATH="$PREFIX/lib/qt6/plugins"
export QML2_IMPORT_PATH="$PREFIX/lib/qt6/qml"
exec "$PREFIX/bin/starlingdesk" "$@"
LAUNCH
chmod 755 "$PKG/usr/bin/starlingdesk"

# ---- 网络层常驻服务 ----
# 私有部署：真实控制面地址只从 private/server-url.txt 读取，公共仓库里不写死地址。
# 没有该文件时照常打“无配置空包”：开机重连不带 --login-server，沿用
# tailscaled.state 里记录的真实控制面，首启由用户在客户端里连接服务器。
LOGIN_SERVER=""
PRIVATE_LOGIN_SERVER=0
if [ -f "$ROOT/private/server-url.txt" ]; then
    LOGIN_SERVER="$(tr -d '[:space:]' < "$ROOT/private/server-url.txt")"
    PRIVATE_LOGIN_SERVER=1
    log "注入私有服务器地址（private/server-url.txt）"
else
    log "未找到 private/server-url.txt：本次构建无配置空包（首启在客户端连接服务器）"
fi

cat > "$PKG/lib/systemd/system/starlingdesk-tailscaled.service" <<'UNIT'
[Unit]
Description=Starlingdesk 网络层
After=network-online.target
Wants=network-online.target

[Service]
Type=simple
ExecStart=/opt/starlingdesk/bin/tailscaled --state=/var/lib/starlingdesk/tailscaled.state --socket=/run/starlingdesk/tailscaled.sock --port=41642 --tun=starlingdesk0
# 仅向 starlingdesk 组开放套接字读写，避免 0666 暴露给本机所有用户
# tailscaled 异步创建套接字：先等它出现，再把权限收紧到专用组
ExecStartPost=/bin/sh -c 'timeout 10 sh -c "while [ ! -S /run/starlingdesk/tailscaled.sock ]; do sleep 0.1; done"; chgrp starlingdesk /run/starlingdesk/tailscaled.sock 2>/dev/null || true; chmod 0660 /run/starlingdesk/tailscaled.sock 2>/dev/null || true'
RuntimeDirectory=starlingdesk
StateDirectory=starlingdesk
Restart=always
RestartSec=3

[Install]
WantedBy=multi-user.target
UNIT

cat > "$PKG/lib/systemd/system/starlingdesk-netup.service" <<'UNIT'
[Unit]
Description=Starlingdesk 接入网络
After=starlingdesk-tailscaled.service
Requires=starlingdesk-tailscaled.service

[Service]
Type=oneshot
# 无人值守：节点身份落盘后，开机静默重连，不需要任何凭据。
# 首次注册不在这里发生——用户在程序里登录账号时完成，安装包不含任何密钥。
ExecStart=/bin/sh -c '[ -s /var/lib/starlingdesk/tailscaled.state ] && /opt/starlingdesk/bin/tailscale --socket=/run/starlingdesk/tailscaled.sock up@LOGIN_SERVER_ARG@ --hostname=$(hostname -s) --accept-dns=false --accept-routes=false --timeout=30s || true'
RemainAfterExit=yes

[Install]
WantedBy=multi-user.target
UNIT
# 占位符单独替换，避免 heredoc 展开 $(hostname -s) 等运行时命令；
# 空包不带 --login-server，私有包注入真实地址
if [ "$PRIVATE_LOGIN_SERVER" = 1 ]; then
    sed -i "s|@LOGIN_SERVER_ARG@| --login-server=$LOGIN_SERVER|" \
        "$PKG/lib/systemd/system/starlingdesk-netup.service"
else
    sed -i "s|@LOGIN_SERVER_ARG@||" "$PKG/lib/systemd/system/starlingdesk-netup.service"
fi

# ---- 路由守卫 ----
# 系统里若同时装着官方 Tailscale，两边共用 table 52，官方重启会清掉本产品的路由，
# 于是 ping 通但数据面全丢。用 /32 主机路由兜底，不碰对方的网段。
cat > "$PKG/opt/starlingdesk/bin/netup-routes.sh" <<'ROUTE'
#!/bin/sh
SOCK=/run/starlingdesk/tailscaled.sock
TS=/opt/starlingdesk/bin/tailscale
DEV=starlingdesk0
[ -S "$SOCK" ] || exit 0
ip link show "$DEV" >/dev/null 2>&1 || exit 0
"$TS" --socket="$SOCK" status 2>/dev/null \
  | awk 'NR>1 && $1 ~ /^100\./ {print $1}' \
  | while read -r ip; do
        ip route replace "$ip/32" dev "$DEV" 2>/dev/null || true
    done
ROUTE
chmod 755 "$PKG/opt/starlingdesk/bin/netup-routes.sh"

cat > "$PKG/lib/systemd/system/starlingdesk-routes.service" <<'UNIT'
[Unit]
Description=Starlingdesk 路由守卫
After=starlingdesk-tailscaled.service
Requires=starlingdesk-tailscaled.service

[Service]
Type=oneshot
ExecStart=/opt/starlingdesk/bin/netup-routes.sh
UNIT

cat > "$PKG/lib/systemd/system/starlingdesk-routes.timer" <<'UNIT'
[Unit]
Description=Starlingdesk 路由守卫（周期性补路由）

[Timer]
OnBootSec=5s
OnUnitActiveSec=20s

[Install]
WantedBy=timers.target
UNIT

cat > "$PKG/DEBIAN/postinst" <<'POST'
#!/bin/sh
set -e
chmod 755 /opt/starlingdesk/bin/sunshine
# KMS 采集所需能力，装完直接可用
setcap 'cap_sys_admin,cap_sys_nice+ep' /opt/starlingdesk/bin/sunshine || true
if command -v systemctl >/dev/null 2>&1; then
    getent group starlingdesk >/dev/null 2>&1 || groupadd --system starlingdesk || true
    if [ -n "$SUDO_USER" ]; then
        usermod -aG starlingdesk "$SUDO_USER" 2>/dev/null || true
    fi
    systemctl daemon-reload || true
    systemctl enable starlingdesk-tailscaled.service || true
    systemctl restart starlingdesk-tailscaled.service || true
    # 桌面用户登录后要跑 tailscale up，改 pref 需要 operator 身份；
    # 装的时候就知道是谁装的，这里一次设好，之后 GUI 登录全程免提权
    if [ -n "$SUDO_USER" ]; then
        i=0
        while [ $i -lt 10 ] && [ ! -S /run/starlingdesk/tailscaled.sock ]; do
            sleep 0.5; i=$((i+1))
        done
        # 当前桌面会话尚未刷新附加组时，用 ACL 让安装用户立即免注销可用
        chgrp starlingdesk /run/starlingdesk/tailscaled.sock 2>/dev/null || true
        chmod 0660 /run/starlingdesk/tailscaled.sock 2>/dev/null || true
        command -v setfacl >/dev/null 2>&1 && setfacl -m "u:${SUDO_USER}:rw" /run/starlingdesk/tailscaled.sock 2>/dev/null || true
        /opt/starlingdesk/bin/tailscale --socket=/run/starlingdesk/tailscaled.sock \
            set --operator="$SUDO_USER" 2>/dev/null || true
    fi
    systemctl enable starlingdesk-netup.service || true
    systemctl start starlingdesk-netup.service || true
    # 补主机路由，否则和官方 Tailscale 共存时数据面会被清掉
    systemctl enable --now starlingdesk-routes.timer || true
    systemctl start starlingdesk-routes.service || true
    # 放行专用网卡与打洞端口；和发行版 tailscaled 共存时 41641 会被占用
    if command -v ufw >/dev/null 2>&1 && ufw status 2>/dev/null | grep -q "Status: active"; then
        ufw allow in on starlingdesk0 >/dev/null 2>&1 || true
        ufw allow 41642/udp >/dev/null 2>&1 || true
    fi
fi
# 覆盖升级后立即刷新图标/桌面项/MIME 缓存，避免启动器继续显示旧图标
command -v gtk-update-icon-cache >/dev/null 2>&1 && gtk-update-icon-cache -q -t -f /usr/share/icons/hicolor 2>/dev/null || true
command -v update-mime-database >/dev/null 2>&1 && update-mime-database /usr/share/mime 2>/dev/null || true
command -v update-desktop-database >/dev/null 2>&1 && update-desktop-database -q /usr/share/applications 2>/dev/null || true
exit 0
POST

cat > "$PKG/DEBIAN/prerm" <<'PRE'
#!/bin/sh
set -e
if command -v systemctl >/dev/null 2>&1; then
    systemctl disable --now starlingdesk-netup.service || true
    systemctl disable --now starlingdesk-routes.timer || true
    systemctl disable --now starlingdesk-tailscaled.service || true
fi
exit 0
PRE

# 旧产品名 remotedesk 的服务/端口与本包冲突，安装前必须先卸载旧包
cat > "$PKG/DEBIAN/control" <<CTRL
Package: starlingdesk
Version: $VER
Section: net
Priority: optional
Architecture: $ARCH
Conflicts: remotedesk
Installed-Size: $(du -sk "$APP" | cut -f1)
Maintainer: Starlingdesk
Description: 一个安装包就能互相远程控制（直连）
 自带网络层、被控端与主控端，安装后登录同一网络即可互相连接。
CTRL

chmod 755 "$PKG/DEBIAN/postinst" "$PKG/DEBIAN/prerm"

log "生成第三方声明"
{
    echo "THIRD-PARTY-NOTICES"
    echo "==================="
    echo
    echo "本安装包包含以下第三方组件，版权归各自作者所有："
    echo
    echo "1. Tailscale (tailscaled / tailscale CLI，已按本产品品牌化修改)"
    echo "   Copyright (c) 2020 Tailscale Inc & contributors. BSD 3-Clause License."
    echo "   修改后源码：https://github.com/askdfjh/Starlingdesk/tree/main/third_party/tailscale"
    echo
    echo "2. Sunshine"
    echo "   GNU GPL v3。对应源码：https://github.com/askdfjh/Starlingdesk/tree/main/third_party/sunshine"
    echo
    echo "3. Moonlight"
    echo "   GNU GPL v3。对应源码：https://github.com/askdfjh/Starlingdesk/tree/main/third_party/moonlight-qt"
    echo
    echo "=================== 1. Tailscale (BSD 3-Clause) ==================="
    echo
    cat "$ROOT/third_party/tailscale/LICENSE"
    echo
    echo "=================== 2. Sunshine (GPL v3) ========================="
    echo
    cat "$ROOT/third_party/sunshine/LICENSE"
    echo
    echo "=================== 3. Moonlight (GPL v3) ========================"
    echo
    cat "$ROOT/third_party/moonlight-qt/LICENSE"
} > "$APP/THIRD-PARTY-NOTICES"

mkdir -p "$DIST"
DEB="$DIST/starlingdesk_${VER}_${ARCH}.deb"
log "生成 $(basename "$DEB")"
dpkg-deb --root-owner-group -Zxz --build "$PKG" "$DEB" >/dev/null

log "完成："
ls -lh "$DEB"
