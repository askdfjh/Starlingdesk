#!/usr/bin/env bash
# 打 Windows 目录与安装包
# 壳用 mingw 交叉编译，被控端/主控端用上游 Windows 便携版，网络层 Go 交叉编译
set -euo pipefail

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)"
DEPS="$ROOT/.deps"
QT="$DEPS/qt/6.8.3/mingw_64"
OUT="$ROOT/dist/win/RemoteDesk"
MINGW_LIB="/usr/x86_64-w64-mingw32/bin"

log() { printf '\033[1;34m==>\033[0m %s\n' "$*"; }

log "生成图标"
ICON="$ROOT/packaging/linux/remotedesk.svg"
for s in 16 32 48 64 128 256; do
    convert -background none "$ICON" -resize ${s}x${s} "/tmp/rd-$s.png" 2>/dev/null
done
convert "/tmp/rd-16.png" "/tmp/rd-32.png" "/tmp/rd-48.png" "/tmp/rd-64.png" \
        "/tmp/rd-128.png" "/tmp/rd-256.png" "$ROOT/packaging/windows/remotedesk.ico"
rm -f /tmp/rd-*.png

log "交叉编译壳"
cmake -S "$ROOT" -B "$ROOT/build/win" -G Ninja -DCMAKE_BUILD_TYPE=Release \
    -DCMAKE_TOOLCHAIN_FILE="$ROOT/packaging/windows/toolchain-mingw.cmake" \
    -DCMAKE_PREFIX_PATH="$QT" -DQT_HOST_PATH="$DEPS/qthost/6.8.3/gcc_64" >/dev/null
cmake --build "$ROOT/build/win" --target remotedesk -j"$(nproc)" >/dev/null

log "组装目录"
rm -rf "$OUT"
mkdir -p "$OUT/platforms" "$OUT/styles" "$OUT/imageformats" "$OUT/tls" "$OUT/iconengines" \
         "$OUT/bin/sunshine" "$OUT/bin/moonlight"
install -m755 "$ROOT/build/win/src/shell/remotedesk.exe" "$OUT/RemoteDesk.exe"

for dll in Qt6Core Qt6Gui Qt6Widgets Qt6Network; do
    install -m755 "$QT/bin/$dll.dll" "$OUT/"
done
# mingw 运行库（GCC 16，向下兼容 Qt 自带的 13.1 构建）
for dll in libgcc_s_seh-1 libstdc++-6 libwinpthread-1; do
    install -m755 "$MINGW_LIB/$dll.dll" "$OUT/"
done

install -m755 "$QT/plugins/platforms/qwindows.dll" "$OUT/platforms/"
if [ -f "$QT/plugins/styles/qmodernwindowsstyle.dll" ]; then
    install -m755 "$QT/plugins/styles/qmodernwindowsstyle.dll" "$OUT/styles/"
fi
for f in "$QT/plugins/imageformats/"*.dll; do install -m755 "$f" "$OUT/imageformats/"; done
for f in "$QT/plugins/iconengines/"*.dll; do install -m755 "$f" "$OUT/iconengines/"; done
for f in "$QT/plugins/tls/"*.dll; do install -m755 "$f" "$OUT/tls/"; done

log "网络层"
install -m755 "$ROOT/dist/win/tailscale.exe" "$OUT/bin/"
install -m755 "$ROOT/dist/win/tailscaled.exe" "$OUT/bin/"
install -m755 "$DEPS/win/wintun.dll" "$OUT/bin/"

log "被控端 / 主控端"
cp -a "$DEPS/win/sz/Sunshine/." "$OUT/bin/sunshine/"
cp -a "$DEPS/win/mz/." "$OUT/bin/moonlight/"
cp -f "$ROOT/packaging/windows/remotedesk.ico" "$OUT/remotedesk.ico"

# 排障入口：带 Qt 插件调试跑一次，然后把日志摊开
cat > "$OUT/debug.cmd" <<'CMD'
@echo off
set QT_DEBUG_PLUGINS=1
set QT_LOGGING_RULES=*=true
start "" "%~dp0RemoteDesk.exe"
timeout /t 6 >nul
if exist "%LOCALAPPDATA%\RemoteDesk\remotedesk.log" (
    notepad "%LOCALAPPDATA%\RemoteDesk\remotedesk.log"
) else (
    echo 没有生成日志，程序可能在 Qt 初始化前就退出了。
    pause
)
CMD

log "生成载荷"
( cd "$OUT" && rm -f "$ROOT/dist/win/payload.zip" && zip -q -r "$ROOT/dist/win/payload.zip" . )
install -m644 "$ROOT/dist/win/payload.zip" "$ROOT/packaging/windows/setup/payload.zip"

log "生成安装程序"
if [ ! -x "$HOME/go/bin/rsrc" ]; then
    GOPROXY="${GOPROXY:-https://goproxy.cn,direct}" go install github.com/akavel/rsrc@latest
fi
( cd "$ROOT/packaging/windows/setup"
  "$HOME/go/bin/rsrc" -manifest setup.manifest -ico "$ROOT/packaging/windows/remotedesk.ico" -o rsrc.syso
  GOOS=windows GOARCH=amd64 CGO_ENABLED=0 go build -trimpath -ldflags '-s -w -H windowsgui' \
      -o "$ROOT/dist/win/RemoteDesk-Setup.exe" . )

log "完成"
du -sh "$OUT"
ls -lh "$ROOT/dist/win/RemoteDesk-Setup.exe"
