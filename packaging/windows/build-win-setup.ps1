<#
.SYNOPSIS
  在 Windows 本机打完整安装包（替代 Linux 交叉编译 + 打包）。

  流程：壳(exe) + Qt DLL/插件 + GCC 运行库 + sunshine/moonlight/tailscale/wintun
        -> payload.zip -> 用 Go 编出 Starlingdesk-Setup.exe

.PARAMETER ShellExe
  壳 exe。默认取 build-win-native.ps1 的产物 build\win-native\src\shell\starlingdesk.exe。
  必须是 GCC 13.x 编的（和 Qt 6.8.3 自带 mingw 同源），否则直接报错退出。

.PARAMETER UpstreamDir
  上游依赖来源目录，需要有 tailscale.exe / tailscaled.exe / wintun.dll /
  sunshine\ / moonlight\。默认取已安装目录 C:\Program Files\Starlingdesk\bin。

.EXAMPLE
  .\packaging\windows\build-win-setup.ps1
#>
[CmdletBinding()]
param(
    [string]$QtDir        = 'C:\Qt\6.8.3\mingw_64',
    [string]$MingwDir     = 'C:\Qt\Tools\mingw1310_64',
    [string]$ShellExe     = '',
    [string]$UpstreamDir  = '',
    [string]$GoExe        = '',
    [string]$QtGccExpected = '13'
)

$ErrorActionPreference = 'Stop'
$Root = Split-Path -Parent (Split-Path -Parent $PSScriptRoot)
$BuildDir = Join-Path $Root 'build\win-payload'
$DistDir  = Join-Path $Root 'dist\win'
$SetupDir = Join-Path $PSScriptRoot 'setup'

function Say($m) { Write-Host "==> $m" -ForegroundColor Cyan }
function Die($m) { Write-Host "错误: $m" -ForegroundColor Red; exit 1 }

# ---------- 解析外部工具 ----------
if (-not $GoExe) {
    $cand = @(
        (Join-Path $env:USERPROFILE 'rd-tools\go\bin\go.exe'),
        'C:\Go\bin\go.exe'
    )
    $c = Get-Command go.exe -ErrorAction SilentlyContinue
    if ($c) { $cand = @($c.Source) + $cand }
    $GoExe = $cand | Where-Object { Test-Path $_ } | Select-Object -First 1
    if (-not $GoExe) { Die "找不到 go.exe，把 Go 装到 C:\Go 或放到 $env:USERPROFILE\rd-tools\go" }
}
$windres = Join-Path $MingwDir 'bin\windres.exe'
if (-not (Test-Path $windres)) { Die "缺少 windres：$windres" }
# windres 预处理器要调 gcc，得把 mingw 放进 PATH
$env:PATH = (Join-Path $MingwDir 'bin') + ';' + $env:PATH

if (-not $ShellExe) { $ShellExe = Join-Path $Root 'build\win-native\src\shell\starlingdesk.exe' }
if (-not (Test-Path $ShellExe)) { Die "没有壳 exe：$ShellExe（先跑 packaging\windows\build-win-native.ps1）" }
foreach ($p in @($QtDir, $MingwDir)) { if (-not (Test-Path $p)) { Die "路径不存在：$p" } }

if (-not $UpstreamDir) { $UpstreamDir = 'C:\Program Files\Starlingdesk\bin' }
if (-not (Test-Path $UpstreamDir)) { Die "找不到上游依赖目录：$UpstreamDir" }

# ---------- 闸一：壳必须和 Qt 同代 GCC ----------
Say "校验壳 exe 的编译器"
$bytes = [System.IO.File]::ReadAllBytes($ShellExe)
$text  = [System.Text.Encoding]::ASCII.GetString($bytes)
$vers = [regex]::Matches($text, 'GCC: \([^)]*\)\s*([0-9]+\.[0-9]+\.[0-9]+)') |
        ForEach-Object { $_.Groups[1].Value } | Sort-Object -Unique
if (-not $vers) { Die "壳 exe 里找不到 GCC 标记，不敢往下打包" }
Write-Host ("    发现编译标记：" + ($vers -join ', '))
$bad = $vers | Where-Object { ($_ -split '\.')[0] -ne $QtGccExpected }
if ($bad) {
    Die ("壳是 GCC " + ($bad -join '/') + " 编的，Qt 6.8.3 是 GCC $QtGccExpected.x 编的，运行库会打架。" +
         "`n       重编壳：packaging\windows\build-win-native.ps1")
}

# ---------- 组装 payload ----------
Say "组装目录 $BuildDir"
if (Test-Path $BuildDir) { Remove-Item $BuildDir -Recurse -Force }
foreach ($d in 'platforms','styles','imageformats','iconengines','tls','bin','bin\sunshine','bin\moonlight') {
    New-Item -ItemType Directory (Join-Path $BuildDir $d) -Force | Out-Null
}

Copy-Item $ShellExe (Join-Path $BuildDir 'Starlingdesk.exe') -Force

foreach ($dll in 'Qt6Core','Qt6Gui','Qt6Widgets','Qt6Network') {
    Copy-Item (Join-Path $QtDir "bin\$dll.dll") $BuildDir -Force
}
# 运行库必须来自编译壳的同一套 mingw
foreach ($dll in 'libgcc_s_seh-1','libstdc++-6','libwinpthread-1') {
    $src = Join-Path $MingwDir "bin\$dll.dll"
    if (-not (Test-Path $src)) { Die "缺少运行库：$src" }
    Copy-Item $src $BuildDir -Force
}
# Qt 插件：本地 Qt 缺哪个目录（比如没装 qtsvg），就从已安装目录里取同版本官方文件
$installedRoot = Split-Path -Parent $UpstreamDir
foreach ($plug in 'platforms','styles','imageformats','iconengines','tls') {
    $srcDir = Join-Path $QtDir "plugins\$plug"
    $files = @()
    if (Test-Path $srcDir) { $files = @(Get-ChildItem $srcDir -Filter *.dll) }
    if ($plug -eq 'platforms') { $files = @($files | Where-Object { $_.Name -eq 'qwindows.dll' }) }
    if ($files.Count -eq 0) {
        $alt = Join-Path $installedRoot $plug
        if (Test-Path $alt) {
            $files = @(Get-ChildItem $alt -Filter *.dll)
            if ($files.Count) { Write-Host "    $plug 取自已安装目录（本地 Qt 缺这个模块）" -ForegroundColor Yellow }
        }
    }
    if ($files.Count -eq 0) { Die "没有可用的 $plug 插件" }
    foreach ($f in $files) { Copy-Item $f.FullName (Join-Path $BuildDir $plug) -Force }
}

Say "网络层 / 被控端 / 主控端"
foreach ($f in 'tailscale.exe','tailscaled.exe','wintun.dll') {
    $src = Join-Path $UpstreamDir $f
    if (-not (Test-Path $src)) { Die "缺少 $src" }
    Copy-Item $src (Join-Path $BuildDir 'bin') -Force
}
Copy-Item (Join-Path $UpstreamDir 'sunshine\*')   (Join-Path $BuildDir 'bin\sunshine') -Recurse -Force
Copy-Item (Join-Path $UpstreamDir 'moonlight\*')  (Join-Path $BuildDir 'bin\moonlight') -Recurse -Force

$ico = Join-Path $PSScriptRoot 'starlingdesk.ico'
if (-not (Test-Path $ico)) {
    $alt = 'C:\Program Files\Starlingdesk\starlingdesk.ico'
    if (Test-Path $alt) { $ico = $alt } else { Die "缺少图标 starlingdesk.ico" }
}
Copy-Item $ico (Join-Path $BuildDir 'starlingdesk.ico') -Force

# 排障入口（与 Linux 打包脚本保持一致）
$debugCmd = @'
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
'@ -replace "`r?`n", "`r`n"
[System.IO.File]::WriteAllText((Join-Path $BuildDir 'debug.cmd'), $debugCmd, [System.Text.Encoding]::GetEncoding(936))

# ---------- 打 zip ----------
Say "生成载荷 payload.zip"
New-Item -ItemType Directory $DistDir -Force | Out-Null
$payload = Join-Path $DistDir 'payload.zip'
if (Test-Path $payload) { Remove-Item $payload -Force }
& "$env:SystemRoot\system32\tar.exe" -a -c -f $payload -C $BuildDir .
if ($LASTEXITCODE -ne 0) { Die "打包 payload.zip 失败" }
Copy-Item $payload (Join-Path $SetupDir 'payload.zip') -Force
Write-Host ("    payload.zip {0:N1} MB" -f ((Get-Item $payload).Length / 1MB))

# ---------- 资源 + 编译安装器 ----------
Say "编译安装器"
$rc = Join-Path $SetupDir 'rsrc.rc'
$rcManifest = (Join-Path $SetupDir 'setup.manifest') -replace '\\','/'
$rcIcon     = $ico -replace '\\','/'
@"
1 24 "$rcManifest"
1 ICON "$rcIcon"
"@ | Set-Content $rc -Encoding ASCII
& $windres -i $rc -o (Join-Path $SetupDir 'rsrc.syso')
if ($LASTEXITCODE -ne 0) { Die "windres 失败" }

Push-Location $SetupDir
try {
    $env:GOOS = 'windows'; $env:GOARCH = 'amd64'; $env:CGO_ENABLED = '0'
    $env:GOTOOLCHAIN = 'local'; $env:GOFLAGS = '-mod=mod'
    & $GoExe build -trimpath -ldflags '-s -w -H windowsgui' -o (Join-Path $DistDir 'Starlingdesk-Setup.exe') .
    if ($LASTEXITCODE -ne 0) { Die "go build 失败" }
} finally { Pop-Location }

$setup = Join-Path $DistDir 'Starlingdesk-Setup.exe'
if (-not (Test-Path $setup)) { Die "没有产出安装包" }
Write-Host ("    安装包：{0}  {1:N1} MB" -f $setup, ((Get-Item $setup).Length / 1MB)) -ForegroundColor Green
Write-Host "    双击安装会弹 UAC，装到 C:\Program Files\Starlingdesk（静默无向导）" -ForegroundColor Green
