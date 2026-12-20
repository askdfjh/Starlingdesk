# Add uiAccess="true" to an existing exe's embedded manifest and sign it.
#
# token UIAccess is NOT inherited by child processes, so sunshine.exe itself
# needs its own uiAccess="true" manifest and a trusted signature (and must live
# under Program Files). We rewrite the embedded RT_MANIFEST resource with the
# Windows SDK tool mt.exe, then sign with the build-local self-signed cert.
#
# Works with Windows PowerShell 5.1 (ASCII only).
#
# Usage:
#   powershell -NoProfile -ExecutionPolicy Bypass -File apply-uiaaccess.ps1 -Exe <path> [-CertOut <path>] [-MtExe <path>]

param(
    [Parameter(Mandatory = $true)][string]$Exe,
    [string]$CertOut = "",
    [string]$MtExe = ""
)

$ErrorActionPreference = "Stop"

if (-not (Test-Path -LiteralPath $Exe)) { throw "Exe not found: $Exe" }

if (-not $MtExe) {
    $roots = @(
        "${env:ProgramFiles(x86)}\Windows Kits\10\bin",
        "$env:ProgramFiles\Windows Kits\10\bin"
    )
    foreach ($root in $roots) {
        if (-not (Test-Path -LiteralPath $root)) { continue }
        $cands = Get-ChildItem -LiteralPath $root -Recurse -Filter mt.exe -ErrorAction SilentlyContinue |
            Where-Object { $_.FullName -match '\\x64\\mt\.exe$' } |
            Sort-Object FullName -Descending
        if ($cands) { $MtExe = $cands[0].FullName; break }
    }
}
if (-not $MtExe -or -not (Test-Path -LiteralPath $MtExe)) {
    throw "mt.exe (Windows SDK) not found; install the Windows SDK or pass -MtExe <path>"
}

$tmp = Join-Path ([IO.Path]::GetTempPath()) ("starlingdesk-uia-" + [Guid]::NewGuid().ToString("N"))
New-Item -ItemType Directory -Path $tmp -Force | Out-Null
$manifest = Join-Path $tmp "app.manifest"

# mt.exe 的 -inputresource/-outputresource 对含空格路径静默失败（返回 0 但不写文件），
# 所以切到 exe 所在目录、只传文件名
$fullExe = (Resolve-Path -LiteralPath $Exe).Path
$exeDir = Split-Path -Parent $fullExe
$exeName = Split-Path -Leaf $fullExe

Push-Location -LiteralPath $exeDir
try {
    & $MtExe -nologo "-inputresource:$exeName;#1" "-out:$manifest" | Out-Null
    if ($LASTEXITCODE -ne 0 -or -not (Test-Path -LiteralPath $manifest)) {
        throw "mt.exe failed to extract manifest from $Exe (exit $LASTEXITCODE)"
    }

    [xml]$doc = Get-Content -LiteralPath $manifest -Raw -Encoding UTF8
    $node = $doc.SelectSingleNode("//*[local-name()='requestedExecutionLevel']")
    if (-not $node) {
        throw "requestedExecutionLevel not found in embedded manifest of $Exe"
    }
    $level = $node.GetAttribute("level")
    if ($level -ne "asInvoker") {
        throw "unexpected requestedExecutionLevel '$level' in $Exe (expected asInvoker)"
    }
    $node.SetAttribute("uiAccess", "true")

    $settings = New-Object System.Xml.XmlWriterSettings
    $settings.Encoding = New-Object System.Text.UTF8Encoding($false)
    $settings.Indent = $false
    $writer = [System.Xml.XmlWriter]::Create($manifest, $settings)
    try { $doc.Save($writer) } finally { $writer.Close() }

    # 注意：-manifest 必须与路径分两个参数传（写成 -manifest:path 时 mt 会报 c10100a7）
    & $MtExe -nologo -manifest $manifest "-outputresource:$exeName;#1" | Out-Null
    if ($LASTEXITCODE -ne 0) {
        throw "mt.exe failed to embed manifest into $Exe (exit $LASTEXITCODE)"
    }
} finally {
    Pop-Location
    Remove-Item -LiteralPath $tmp -Recurse -Force -ErrorAction SilentlyContinue
}

$txt = [Text.Encoding]::ASCII.GetString([IO.File]::ReadAllBytes($Exe))
if (-not $txt.Contains('uiAccess="true"')) {
    throw "uiAccess=`"true`" not found in $Exe after manifest update"
}

$signArgs = @{ Exe = $Exe }
if ($CertOut) { $signArgs.CertOut = $CertOut }
& (Join-Path $PSScriptRoot "sign-win.ps1") @signArgs

Write-Host "UIAccess manifest applied: $Exe"
