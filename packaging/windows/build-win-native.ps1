# 在 Windows 本机编译 Starlingdesk 壳（不交叉编译）
#
# 用 Qt 官方 mingw 包自带的编译器，保证 exe 与 Qt 的 libstdc++ 是同一套 ABI。
# 换用其它版本的 mingw 编出来的 exe 会在启动创建窗口时崩溃（0xC0000374）。
#
# 用法：
#   powershell -ExecutionPolicy Bypass -File packaging\windows\build-win-native.ps1
#   可选参数：-QtDir <Qt 目录> -MingwDir <mingw 目录> -BuildDir <构建目录>

param(
    [string]$QtDir = "C:\Qt\6.8.3\mingw_64",
    [string]$MingwDir = "C:\Qt\Tools\mingw1310_64",
    [string]$BuildDir = "",
    [switch]$EmptyShell
)

$ErrorActionPreference = "Stop"
$Root = (Resolve-Path (Join-Path $PSScriptRoot "..\..")).Path
if (-not $BuildDir) {
    $BuildDir = Join-Path $Root $(if ($EmptyShell) { "build\win-native-empty" } else { "build\win-native" })
}

# cmake / ninja 可能装在 PATH，也可能只是 pip 装进了 Python 的 Scripts 目录
function Resolve-Tool([string]$name) {
    $c = Get-Command $name -ErrorAction SilentlyContinue
    if ($c) { return $c.Source }
    try {
        $p = & python -c "import sysconfig,os;print(os.path.join(sysconfig.get_path('scripts'),'$name.exe'))" 2>$null
        if ($p -and (Test-Path -LiteralPath $p)) { return $p }
    } catch { }
    return $null
}

$cmake = Resolve-Tool "cmake"
$ninja = Resolve-Tool "ninja"
if (-not $cmake) { throw "找不到 cmake，请安装：python -m pip install cmake ninja" }
if (-not $ninja) { throw "找不到 ninja，请安装：python -m pip install cmake ninja" }
if (-not (Test-Path "$QtDir\bin\Qt6Core.dll")) { throw "Qt 目录不对：$QtDir" }
if (-not (Test-Path "$MingwDir\bin\g++.exe")) { throw "mingw 目录不对：$MingwDir" }

$ver = (& "$MingwDir\bin\g++.exe" -dumpversion)
if ($ver -and ($ver.Split('.')[0] -ne "13")) {
    Write-Warning "mingw 是 GCC $ver，Qt 6.8.3 是 GCC 13 构建的；版本差别大时编出来的 exe 会崩在创建窗口。"
}

# 图标是构建时生成的，缺失就从已安装的版本里取
$ico = Join-Path $Root "packaging\windows\starlingdesk.ico"
if (-not (Test-Path $ico)) {
    $installed = "C:\Program Files\Starlingdesk\starlingdesk.ico"
    if (Test-Path $installed) { Copy-Item $installed $ico }
    else { throw "缺少 starlingdesk.ico，请先用 ImageMagick 从 packaging/icons/starlingdesk.png 生成" }
}

$env:Path = "$MingwDir\bin;$QtDir\bin;$env:Path"

# 私有部署：private/server-url.txt（不入库）提供默认控制面/账号服务地址；
# 传入 -EmptyShell 时强制留空，产出可安全公开发布的空壳版。
$rdLoginArgs = @()
$serverUrlFile = Join-Path $Root "private\server-url.txt"
if ($EmptyShell) {
    $rdLoginArgs += "-DRD_LOGIN_SERVER="
    Write-Host "==> 空壳构建模式（-EmptyShell）：不注入私有服务器地址"
} elseif (Test-Path $serverUrlFile) {
    $serverUrl = (Get-Content $serverUrlFile -Raw).Trim()
    if ($serverUrl) {
        $rdLoginArgs += "-DRD_LOGIN_SERVER=$serverUrl"
        Write-Host "==> 注入私有服务器地址（private/server-url.txt）"
    }
}

& $cmake -S $Root -B $BuildDir -G Ninja `
    -DCMAKE_BUILD_TYPE=Release `
    -DCMAKE_MAKE_PROGRAM="$ninja" `
    -DCMAKE_PREFIX_PATH="$QtDir" `
    -DCMAKE_C_COMPILER="$MingwDir\bin\gcc.exe" `
    -DCMAKE_CXX_COMPILER="$MingwDir\bin\g++.exe" `
    @rdLoginArgs
if ($LASTEXITCODE -ne 0) { throw "cmake 配置失败" }

& $cmake --build $BuildDir -j 8
if ($LASTEXITCODE -ne 0) { throw "编译失败" }

$exe = Join-Path $BuildDir "src\shell\starlingdesk.exe"

# 打一个可直接交给 build-win.sh 的小包：壳 + 同源运行库
# 用法（在 Linux 构建机上）：
#   RD_SHELL_EXE=<bundle>/Starlingdesk.exe packaging/windows/build-win.sh
$bundle = Join-Path $BuildDir "bundle"
New-Item -ItemType Directory $bundle -Force | Out-Null
Copy-Item $exe (Join-Path $bundle "Starlingdesk.exe") -Force
foreach ($d in 'libgcc_s_seh-1','libstdc++-6','libwinpthread-1') {
    Copy-Item (Join-Path $MingwDir "bin\$d.dll") $bundle -Force
}

# UIAccess：exe 必须带 Authenticode 签名，安装器会把这个自签证书装进系统受信任根
$bundleExe = Join-Path $bundle "Starlingdesk.exe"
$bundleCer = Join-Path $bundle "starlingdesk-codesign.cer"
& powershell.exe -NoProfile -ExecutionPolicy Bypass -File (Join-Path $PSScriptRoot "sign-win.ps1") `
    -Exe $bundleExe -CertOut $bundleCer
if ($LASTEXITCODE -ne 0) { throw "签名失败：UIAccess 要求签名后的 exe，未签名会被 Windows 拒绝启动" }

Write-Host "编译完成：$exe" -ForegroundColor Green
Write-Host "可分发小包：$bundle（壳 + 运行库 + 签名证书，给 build-win.sh 的 RD_SHELL_EXE 用）" -ForegroundColor Green
Write-Host "注意：清单带 uiAccess=true，bundle 里的 exe 不能直接在非 Program Files 目录启动；请用安装包安装后运行" -ForegroundColor Yellow
Write-Host "替换本机安装目录里的 exe 需要管理员权限：C:\Program Files\Starlingdesk\Starlingdesk.exe"
