#!/usr/bin/env bash
# 打 Windows 目录与安装包
# 壳用 mingw 交叉编译，被控端/主控端用上游 Windows 便携版，网络层 Go 交叉编译
set -euo pipefail

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)"
DEPS="$ROOT/.deps"
QT="$DEPS/qt/6.8.3/mingw_64"
OUT="$ROOT/dist/win/Starlingdesk"
# 壳必须用与 Qt 同版本的 mingw 编译。Qt 官方 mingw 包由 GCC 13.1 构建，
# 用别的版本（例如 GCC 16）编出来的 exe 与 Qt 链接的 libstdc++ ABI 不一致，
# 启动时会在创建窗口的阶段 0xC0000374（堆损坏）直接崩掉，表现为双击无反应。
# 换工具链时把它对准 Qt 的版本，或设 RD_ALLOW_GCC_MISMATCH=1 强行跳过校验。
MINGW_BIN="${MINGW_BIN:-/usr/x86_64-w64-mingw32/bin}"
MINGW_LIB="$MINGW_BIN"

# 可选：直接使用别处编好的壳，跳过交叉编译与工具链校验。
# 典型用法是在 Windows 上跑 packaging/windows/build-win-native.ps1，
# 把它产出的 bundle 目录传过来：
#   RD_SHELL_EXE=/path/to/shell-bundle/Starlingdesk.exe ./build-win.sh
# 这样构建机就不需要装同版本的 mingw。
SHELL_EXE="${RD_SHELL_EXE:-}"
# 随包运行库目录：默认取壳所在目录（bundle 里会带这三个 DLL）
RUNTIME_DIR="${RD_RUNTIME_DIR:-}"

log() { printf '\033[1;34m==>\033[0m %s\n' "$*"; }

# Qt 官方 mingw 包由 GCC 13.1 构建；换 Qt 版本时同步改这个期望值
QT_GCC_EXPECTED="${QT_GCC_EXPECTED:-13}"

host_gcc_version() {
    "$MINGW_BIN/x86_64-w64-mingw32-g++" -dumpversion 2>/dev/null || echo unknown
}

log "生成图标"
ICON="$ROOT/packaging/icons/starlingdesk.png"
convert "$ICON" -define icon:auto-resize=256,128,64,48,32,24,16 \
        "$ROOT/packaging/windows/starlingdesk.ico"

if [ -n "$SHELL_EXE" ]; then
    log "使用外部壳: $SHELL_EXE（跳过交叉编译）"
    [ -f "$SHELL_EXE" ] || { echo "找不到 RD_SHELL_EXE 指向的文件"; exit 1; }
    if [ -z "$RUNTIME_DIR" ]; then
        RUNTIME_DIR="$(cd "$(dirname "$SHELL_EXE")" && pwd)"
    fi
    [[ "$SHELL_EXE" = /* ]] || SHELL_EXE="$(cd "$(dirname "$SHELL_EXE")" && pwd)/$(basename "$SHELL_EXE")"
    EXE="$SHELL_EXE"
else
    log "校验工具链"
    HOST_GCC="$(host_gcc_version)"
    log "Qt 期望 GCC ${QT_GCC_EXPECTED}.x，交叉工具链 GCC ${HOST_GCC}"
    if [ "$HOST_GCC" != "unknown" ]; then
        if [ "${HOST_GCC%%.*}" != "${QT_GCC_EXPECTED%%.*}" ] && [ "${RD_ALLOW_GCC_MISMATCH:-0}" != "1" ]; then
            printf '\033[1;31m错误\033[0m Qt 用 GCC %s.x 构建，当前交叉工具链是 GCC %s。\n' "$QT_GCC_EXPECTED" "$HOST_GCC"
            echo "       版本不一致编出来的 exe 会在启动创建窗口时崩溃（0xC0000374）。"
            echo "       请把 MINGW_BIN 指向 GCC ${QT_GCC_EXPECTED}.x 的 mingw，"
            echo "       或改用 packaging/windows/build-win-native.ps1 在 Windows 上用 Qt 自带的 mingw 编译，"
            echo "       再用 RD_SHELL_EXE 指向它的产物；"
            echo "       或设 RD_ALLOW_GCC_MISMATCH=1 跳过校验。"
            exit 1
        fi
    fi

    log "交叉编译壳"
    # 私有部署：private/server-url.txt（不入库）提供默认控制面/账号服务地址
    rdlogin_args=()
    if [ -f "$ROOT/private/server-url.txt" ]; then
        rdlogin_args+=(-DRD_LOGIN_SERVER="$(tr -d '[:space:]' < "$ROOT/private/server-url.txt")")
        log "注入私有服务器地址（private/server-url.txt）"
    fi
    cmake -S "$ROOT" -B "$ROOT/build/win" -G Ninja -DCMAKE_BUILD_TYPE=Release \
        -DCMAKE_TOOLCHAIN_FILE="$ROOT/packaging/windows/toolchain-mingw.cmake" \
        -DCMAKE_PREFIX_PATH="$QT" -DQT_HOST_PATH="$DEPS/qthost/6.8.3/gcc_64" \
        "${rdlogin_args[@]}" >/dev/null
    cmake --build "$ROOT/build/win" --target starlingdesk -j"$(nproc)" >/dev/null
    EXE="$ROOT/build/win/src/shell/starlingdesk.exe"
    RUNTIME_DIR="$MINGW_LIB"
fi

# 产物再校验一次：确认 exe 真是用期望的 GCC 编出来的。
# 曾经出过 GCC 15/16 编的 exe 配 Qt 的 GCC 13.1 运行库，装完双击直接退出。
log "校验产物"
EXE_GCC="$(grep -a -o 'GCC: ([^)]*) [0-9][0-9.]*' "$EXE" 2>/dev/null \
    | sed 's/.*) //' | sort -u | tr '\n' ' ')"
EXE_GCC="${EXE_GCC% }"
if [ -z "$EXE_GCC" ]; then
    printf '\033[1;33m警告\033[0m 读不出 exe 的 GCC 版本，无法确认与 Qt 匹配\n'
else
    log "exe 编译用 GCC: ${EXE_GCC}"
    for v in $EXE_GCC; do
        if [ "${v%%.*}" != "${QT_GCC_EXPECTED%%.*}" ] && [ "${RD_ALLOW_GCC_MISMATCH:-0}" != "1" ]; then
            printf '\033[1;31m错误\033[0m exe 里有 GCC %s 编译的代码，与 Qt 的 GCC %s.x 不匹配，\n' \
                "$v" "$QT_GCC_EXPECTED"
            echo "       这个 exe 装到机器上会在创建窗口时崩溃。已中止，不生成安装包。"
            exit 1
        fi
    done
fi

log "组装目录"
rm -rf "$OUT"
mkdir -p "$OUT/platforms" "$OUT/styles" "$OUT/imageformats" "$OUT/tls" "$OUT/iconengines" \
         "$OUT/bin/sunshine" "$OUT/bin/moonlight"
install -m755 "$EXE" "$OUT/Starlingdesk.exe"

# UIAccess（远程操作 UAC 管理员确认框）：壳清单带 uiAccess=true，Windows 要求 exe 经过
# Authenticode 签名且签名证书在本机受信任根里、程序装在 Program Files 下才会授予 UIAccess。
# 证书在本机 .deps/signing 自签生成（不入库），公钥证书随包放进安装目录，由安装器导入系统根。
log "签名（UIAccess）"
SIGN_SCRIPT="$ROOT/packaging/windows/sign-win.ps1"
win_path() { cygpath -w "$1" 2>/dev/null || printf '%s' "$1"; }
if [ "${RD_SKIP_SIGN:-0}" = "1" ]; then
    printf '\033[1;33m警告\033[0m RD_SKIP_SIGN=1：跳过签名；带 uiAccess 的 exe 未签名会被 Windows 拒绝启动\n'
else
    if command -v powershell.exe >/dev/null 2>&1; then
        powershell.exe -NoProfile -ExecutionPolicy Bypass -File "$(win_path "$SIGN_SCRIPT")" \
            -Exe "$(win_path "$OUT/Starlingdesk.exe")" \
            -CertOut "$(win_path "$OUT/starlingdesk-codesign.cer")" \
            || { echo "签名失败：Windows 安装包需要签名后的 Starlingdesk.exe 以启用 UIAccess"; exit 1; }
    else
        printf '\033[1;31m错误\033[0m 未找到 powershell.exe，无法为 Starlingdesk.exe 签名（UIAccess 必需）。\n'
        echo "       请在 Windows 上执行打包；若要产出不含 UIAccess 能力的包，设置 RD_SKIP_SIGN=1。"
        exit 1
    fi
fi

for dll in Qt6Core Qt6Gui Qt6Widgets Qt6Network; do
    install -m755 "$QT/bin/$dll.dll" "$OUT/"
done
# mingw 运行库：必须与编译 exe 的 GCC 同版本（也就与 Qt 的构建版本一致）
for dll in libgcc_s_seh-1 libstdc++-6 libwinpthread-1; do
    if [ -f "$RUNTIME_DIR/$dll.dll" ]; then
        install -m755 "$RUNTIME_DIR/$dll.dll" "$OUT/"
    else
        printf '\033[1;31m错误\033[0m 缺少运行库 %s（找的是 %s）\n' "$dll.dll" "$RUNTIME_DIR"
        echo "       用 RD_SHELL_EXE 时，运行库要跟壳放同一个目录，或用 RD_RUNTIME_DIR 指定。"
        exit 1
    fi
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

# TokenUIAccess 不会随子进程继承：sunshine.exe 自身也要嵌 uiAccess="true" 并签名，
# 由壳通过 ShellExecuteEx 启动经 AppInfo 校验后单独授予 UIAccess
if [ "${RD_SKIP_SIGN:-0}" = "1" ]; then
    printf '\033[1;33m警告\033[0m RD_SKIP_SIGN=1：跳过被控端 UIAccess 清单与签名（远程将无法操作 UAC 确认框）\n'
else
    if command -v powershell.exe >/dev/null 2>&1; then
        powershell.exe -NoProfile -ExecutionPolicy Bypass \
            -File "$(win_path "$ROOT/packaging/windows/apply-uiaaccess.ps1")" \
            -Exe "$(win_path "$OUT/bin/sunshine/sunshine.exe")" \
            || { echo "被控端 UIAccess 处理失败（需要 Windows SDK 的 mt.exe 与本机证书）"; exit 1; }
    else
        printf '\033[1;31m错误\033[0m 未找到 powershell.exe，无法为 sunshine.exe 写入 UIAccess 清单并签名。\n'
        echo "       请在 Windows 上执行打包；若要跳过，设置 RD_SKIP_SIGN=1。"
        exit 1
    fi
fi
cp -f "$ROOT/packaging/windows/starlingdesk.ico" "$OUT/starlingdesk.ico"

# 排障入口：带 Qt 插件调试跑一次，然后把日志摊开
cat > "$OUT/debug.cmd" <<'CMD'
@echo off
set QT_DEBUG_PLUGINS=1
set QT_LOGGING_RULES=*=true
start "" "%~dp0Starlingdesk.exe"
timeout /t 6 >nul
if exist "%LOCALAPPDATA%\Starlingdesk\starlingdesk.log" (
    notepad "%LOCALAPPDATA%\Starlingdesk\starlingdesk.log"
) else (
    echo 没有生成日志，程序可能在 Qt 初始化前就退出了。
    pause
)
CMD

log "生成第三方声明"
{
    echo "THIRD-PARTY-NOTICES"
    echo "==================="
    echo
    echo "本安装包包含以下第三方组件，版权归各自作者所有："
    echo
    echo "1. Tailscale (tailscaled / tailscale CLI，已按本产品品牌化修改)"
    echo "   Copyright (c) 2020 Tailscale Inc & contributors. BSD 3-Clause License."
    echo "   修改后源码与上游一致，见 https://github.com/askdfjh/Starlingdesk/tree/main/third_party/tailscale （含 PATCHES.md）。"
    echo
    echo "2. Sunshine"
    echo "   GNU GPL v3。对应源码：https://github.com/askdfjh/Starlingdesk/tree/main/third_party/sunshine"
    echo
    echo "3. Moonlight"
    echo "   GNU GPL v3。对应源码：https://github.com/askdfjh/Starlingdesk/tree/main/third_party/moonlight-qt"
    echo
    echo "4. Wintun (wintun.dll)"
    echo "   Copyright WireGuard LLC。随包分发依据其预编译许可的 API 使用例外条款，"
    echo "   许可文本见随包 Wintun-License.txt。"
    echo
    echo "=================== 1. Tailscale (BSD 3-Clause) ==================="
    echo
    cat "$ROOT/third_party/tailscale/LICENSE"
    echo
    echo "=================== 2. Sunshine (GPL v3) ==================="
    echo
    cat "$ROOT/third_party/sunshine/LICENSE"
    echo
    echo "=================== 3. Moonlight (GPL v3) ==================="
    echo
    cat "$ROOT/third_party/moonlight-qt/LICENSE"
} > "$OUT/THIRD-PARTY-NOTICES"
python3 - "$ROOT/.deps/win/wintun.zip" "$OUT/Wintun-License.txt" <<'PY'
import sys, zipfile
data = zipfile.ZipFile(sys.argv[1]).read("wintun/LICENSE.txt")
open(sys.argv[2], "wb").write(data)
PY
[ -f "$OUT/Wintun-License.txt" ] || { echo "Wintun-License.txt 生成失败"; exit 1; }

log "生成安装程序（Inno Setup 向导，交互式安装）"
# 载荷目录 dist/win/Starlingdesk/ 已就绪，starlingdesk.iss 直接引用它。
# ISCC 在 Windows 上运行；本机装了 wine 的 Inno 时也可以：
ISCC_BIN="${ISCC_BIN:-}"
if [ -z "$ISCC_BIN" ]; then
    ISCC_BIN="$(command -v iscc 2>/dev/null || true)"
fi
if [ -z "$ISCC_BIN" ] && command -v wine >/dev/null 2>&1; then
    for d in "$HOME/.wine/drive_c/Program Files (x86)/Inno Setup 6" \
             "$HOME/.wine/drive_c/Program Files/Inno Setup 6"; do
        [ -f "$d/ISCC.exe" ] && ISCC_BIN="wine $d/ISCC.exe" && break
    done
fi
if [ -n "$ISCC_BIN" ]; then
    ( cd "$ROOT" && $ISCC_BIN packaging/windows/setup/starlingdesk.iss ) \
        || { echo "ISCC 编译失败"; exit 1; }
else
    echo "未找到 iscc（Inno Setup 6.3+）。请把载荷目录 dist/win/Starlingdesk 拷到 Windows 机器后执行："
    echo "  iscc packaging\\windows\\setup\\starlingdesk.iss"
    echo "产物：dist\\win\\Starlingdesk-Setup.exe"
fi

log "完成"
du -sh "$OUT"
ls -lh "$ROOT/dist/win/Starlingdesk-Setup.exe"
