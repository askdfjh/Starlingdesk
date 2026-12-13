#!/usr/bin/env bash
set -euo pipefail

ROOT="$(cd "$(dirname "$0")/../.." && pwd)"
BUILD_DIR="${1:-$ROOT/build}"
VERSION="${2:-0.4.0}"
APP="$BUILD_DIR/src/shell/Starlingdesk.app"
OUT_DIR="$ROOT/dist"
DMG="$OUT_DIR/Starlingdesk-${VERSION}-macos.dmg"

if [[ ! -d "$APP" ]]; then
    echo "未找到 $APP，请先执行 cmake --build" >&2
    exit 1
fi

mkdir -p "$OUT_DIR"

# 1. 打包 Qt6 运行时框架与插件
MACDEPLOYQT="${MACDEPLOYQT:-$(command -v macdeployqt || true)}"
if [[ -z "$MACDEPLOYQT" ]]; then
    echo "未找到 macdeployqt，请设置 PATH 或 MACDEPLOYQT 环境变量" >&2
    exit 1
fi
"$MACDEPLOYQT" "$APP" -always-overwrite

# 2. 拷入随包运行时（若已构建并放在 build/runtime 下）
RUNTIME_DIR="$BUILD_DIR/runtime"
if [[ -d "$RUNTIME_DIR" ]]; then
    for bin in tailscaled tailscale sunshine moonlight; do
        if [[ -f "$RUNTIME_DIR/$bin" ]]; then
            cp -f "$RUNTIME_DIR/$bin" "$APP/Contents/MacOS/$bin"
            chmod +x "$APP/Contents/MacOS/$bin"
        fi
    done
fi

# 3. 可选 Developer ID 签名（传入 CODESIGN_IDENTITY 环境变量即可启用）
if [[ -n "${CODESIGN_IDENTITY:-}" ]]; then
    codesign --force --deep --options runtime --timestamp \
        --sign "$CODESIGN_IDENTITY" "$APP"
    codesign --verify --deep --strict "$APP"
fi

# 4. 生成 .dmg 安装镜像
STAGE="$(mktemp -d)"
trap 'rm -rf "$STAGE"' EXIT
cp -R "$APP" "$STAGE/"
ln -s /Applications "$STAGE/Applications"
rm -f "$DMG"
hdiutil create -volname "Starlingdesk" -srcfolder "$STAGE" -ov -format UDZO "$DMG"

echo "已生成: $DMG"
