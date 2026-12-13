#!/usr/bin/env bash
# Starlingdesk 构建入口。第三方源码已在 third_party/，无需联网拉取。
# 产物统一落到 dist/bin：
#   tailscaled/tailscale  账号 + 打洞直连（BSD-3）
#   sunshine              被控端，保留 nvfbc（NVIDIA 笔记本）与 KMS/VAAPI（AMD/Intel）
#   moonlight             主控端串流
#   starlingdesk            图形壳
set -euo pipefail

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
DIST="$ROOT/dist"
BIN="$DIST/bin"
BUILD="$ROOT/build"
JOBS="$(nproc 2>/dev/null || echo 4)"
TARGET="${1:-all}"

mkdir -p "$BIN" "$BUILD"

log() { printf '\033[1;34m==>\033[0m %s\n' "$*"; }

build_net() {
    # 网络层：只要 tailscale 与 tailscaled，其余 50 多个命令一律不构建
    log "构建 tailscale / tailscaled"
    export GOPROXY="${GOPROXY:-https://goproxy.cn,direct}"
    export GOSUMDB="${GOSUMDB:-sum.golang.google.cn}"
    export CGO_ENABLED=0
    ( cd "$ROOT/third_party/tailscale" \
        && go build -trimpath -ldflags '-s -w' -o "$BIN/tailscale" ./cmd/tailscale \
        && go build -trimpath -ldflags '-s -w' -o "$BIN/tailscaled" ./cmd/tailscaled )
}

build_host() {
    # 被控端：Sunshine。nvfbc 必须保留（NVIDIA 走 NvFBC 采集）
    local args=(
        -DCMAKE_BUILD_TYPE=Release
        -DCMAKE_INSTALL_PREFIX=/opt/starlingdesk
        -DBUILD_DOCS=OFF
        -DBUILD_TESTS=OFF
        -DSUNSHINE_ENABLE_TRAY=OFF
        -DBUILD_WERROR=OFF
        # 外部源码下载缓存放 .deps，重装系统/清 build 目录后不用重下
        -DFETCHCONTENT_BASE_DIR="$ROOT/.deps/fc"
    )
    if [ -n "${RD_PROXY:-}" ]; then
        export http_proxy="$RD_PROXY" https_proxy="$RD_PROXY" all_proxy="$RD_PROXY"
        log "走代理 $RD_PROXY 下载依赖"
    fi
    if [ -z "$(command -v nvcc 2>/dev/null)" ] && [ -x /opt/cuda/bin/nvcc ]; then
        PATH="/opt/cuda/bin:$PATH"
    fi
    if [ -n "$(command -v nvcc 2>/dev/null)" ]; then
        # 有 CUDA 工具链就编进 NvFBC 采集（NVIDIA 笔记本走这条路）
        args+=(-DSUNSHINE_ENABLE_CUDA=ON)
        log "检测到 nvcc，编入 CUDA/NvFBC 采集"
    else
        args+=(-DSUNSHINE_ENABLE_CUDA=OFF)
        log "未检测到 nvcc，关闭 CUDA 路径（NVIDIA 将退回 KMS 采集）"
    fi
    log "配置 sunshine"
    cmake -S "$ROOT/third_party/sunshine" -B "$BUILD/sunshine" -G Ninja "${args[@]}"
    log "构建 sunshine"
    cmake --build "$BUILD/sunshine" --target sunshine -j "$JOBS"
    local out="$BUILD/sunshine/sunshine"
    [ -f "$out" ] || { echo "找不到 sunshine 产物"; exit 1; }
    cp -f "$out" "$BIN/sunshine"
    # KMS 采集需要这两个能力，随包二进制直接带上
    sudo -n setcap 'cap_sys_admin,cap_sys_nice+ep' "$BIN/sunshine" 2>/dev/null \
        || echo "提示: setcap 未执行（需要 root），打包脚本会补"
}

build_client() {
    # 主控端：moonlight-qt（QML 界面，Qt6 运行时随包分发）
    log "构建 moonlight"
    local out="$BUILD/moonlight"
    mkdir -p "$out"
    ( cd "$out" \
        && qmake6 "$ROOT/third_party/moonlight-qt/moonlight-qt.pro" CONFIG+=release \
        && make -j"$JOBS" )
    local exe
    exe="$(find "$out" -maxdepth 2 -type f -name moonlight | head -n1)"
    [ -n "$exe" ] || { echo "找不到 moonlight 产物"; exit 1; }
    cp -f "$exe" "$BIN/moonlight"
}

build_shell() {
    log "构建图形壳"
    local args=(-DCMAKE_BUILD_TYPE=Release)
    # 私有部署：private/server-url.txt（不入库）提供默认控制面/账号服务地址
    if [ -f "$ROOT/private/server-url.txt" ]; then
        args+=(-DRD_LOGIN_SERVER="$(tr -d '[:space:]' < "$ROOT/private/server-url.txt")")
        log "注入私有服务器地址（private/server-url.txt）"
    fi
    cmake -S "$ROOT" -B "$BUILD/shell" -G Ninja "${args[@]}"
    cmake --build "$BUILD/shell" --target starlingdesk -j "$JOBS"
    cp -f "$BUILD/shell/src/shell/starlingdesk" "$BIN/starlingdesk"
}

case "$TARGET" in
    net)    build_net ;;
    host)   build_host ;;
    client) build_client ;;
    shell)  build_shell ;;
    all)    build_net; build_host; build_client; build_shell ;;
    *)      echo "用法: $0 [net|host|client|shell|all]"; exit 1 ;;
esac

if [ "$TARGET" = all ] || [ "$TARGET" = net ] || [ "$TARGET" = host ] \
   || [ "$TARGET" = client ] || [ "$TARGET" = shell ]; then
    log "产物："
    ls -lh "$BIN"
fi
