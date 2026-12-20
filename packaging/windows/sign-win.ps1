# Starlingdesk Windows code signing for UIAccess.
#
# Windows UIAccess (manifest uiAccess="true") only takes effect when the exe:
#   1) embeds a manifest with uiAccess="true"
#   2) is Authenticode-signed by a certificate trusted in LocalMachine\Root
#   3) lives in a secure location such as Program Files
#
# This script manages a machine-local self-signed code-signing certificate under
# .deps\signing (gitignored), signs the given exe with it, and exports the public
# certificate so the installer can add it to LocalMachine\Root on target machines.
# The private key never leaves the build machine / never enters the repo.
#
# Works with Windows PowerShell 5.1 (PKI module) - not PowerShell 7.
#
# Usage:
#   powershell -NoProfile -ExecutionPolicy Bypass -File sign-win.ps1 -Exe <path> [-CertOut <path>]

param(
    [Parameter(Mandatory = $true)][string]$Exe,
    [string]$CertOut = ""
)

$ErrorActionPreference = "Stop"

$Root = (Resolve-Path (Join-Path $PSScriptRoot "..\..")).Path
$SignDir = Join-Path $Root ".deps\signing"
$PfxPath = Join-Path $SignDir "starlingdesk-codesign.pfx"
$PassPath = Join-Path $SignDir "starlingdesk-codesign.pass"
$CerPath = Join-Path $SignDir "starlingdesk-codesign.cer"
$ThumbPath = Join-Path $SignDir "starlingdesk-codesign.thumbprint"

if (-not (Test-Path -LiteralPath $Exe)) { throw "Exe not found: $Exe" }
New-Item -ItemType Directory -Path $SignDir -Force | Out-Null

function New-SigningCert {
    $pass = [Guid]::NewGuid().ToString("N")
    Set-Content -LiteralPath $PassPath -Value $pass -Encoding ASCII -NoNewline

    $cert = New-SelfSignedCertificate `
        -Type CodeSigningCert `
        -Subject "CN=Starlingdesk Code Signing" `
        -FriendlyName "Starlingdesk Code Signing" `
        -CertStoreLocation "Cert:\CurrentUser\My" `
        -KeyAlgorithm RSA -KeyLength 3072 -HashAlgorithm SHA256 `
        -KeyExportPolicy Exportable `
        -NotBefore (Get-Date).AddDays(-1) -NotAfter (Get-Date).AddYears(10)

    $sec = ConvertTo-SecureString -String $pass -AsPlainText -Force
    Export-PfxCertificate -Cert $cert -FilePath $PfxPath -Password $sec | Out-Null
    Export-Certificate -Cert $cert -FilePath $CerPath | Out-Null
    Set-Content -LiteralPath $ThumbPath -Value $cert.Thumbprint -Encoding ASCII -NoNewline
    Write-Host "Generated self-signed code signing cert: $($cert.Thumbprint)"
}

if (-not (Test-Path -LiteralPath $PfxPath) -or -not (Test-Path -LiteralPath $PassPath)) {
    New-SigningCert
}

$pass = (Get-Content -LiteralPath $PassPath -Raw).Trim()
$sec = ConvertTo-SecureString -String $pass -AsPlainText -Force

$thumb = ""
if (Test-Path -LiteralPath $ThumbPath) {
    $thumb = (Get-Content -LiteralPath $ThumbPath -Raw).Trim()
}
if (-not $thumb) {
    # Recover thumbprint from the PFX (no private key persisted here).
    $tmp = New-Object System.Security.Cryptography.X509Certificates.X509Certificate2($PfxPath, $pass)
    $thumb = $tmp.Thumbprint
    Set-Content -LiteralPath $ThumbPath -Value $thumb -Encoding ASCII -NoNewline
}

$cert = Get-ChildItem "Cert:\CurrentUser\My" |
    Where-Object { $_.Thumbprint -eq $thumb } |
    Select-Object -First 1
if (-not $cert) {
    Import-PfxCertificate -FilePath $PfxPath -CertStoreLocation "Cert:\CurrentUser\My" -Password $sec | Out-Null
    $cert = Get-ChildItem "Cert:\CurrentUser\My" |
        Where-Object { $_.Thumbprint -eq $thumb } |
        Select-Object -First 1
    if (-not $cert) { throw "Failed to import code signing certificate into CurrentUser\\My" }
}

# Make sure the exported public cert exists even if the PFX predates it.
if (-not (Test-Path -LiteralPath $CerPath)) {
    Export-Certificate -Cert $cert -FilePath $CerPath | Out-Null
}

$sig = Set-AuthenticodeSignature -FilePath $Exe -Certificate $cert -HashAlgorithm SHA256
if (-not $sig) { throw "Set-AuthenticodeSignature returned nothing for $Exe" }
if (-not $sig.SignerCertificate -or $sig.SignerCertificate.Thumbprint -ne $thumb) {
    throw "Signature verification failed for $Exe (signer mismatch)"
}
if ($sig.Status -eq "HashMismatch" -or $sig.Status -eq "NotSigned") {
    throw "Signature status invalid for ${Exe}: $($sig.Status) $($sig.StatusMessage)"
}

if ($CertOut) {
    $outDir = Split-Path -Parent $CertOut
    if ($outDir) { New-Item -ItemType Directory -Path $outDir -Force | Out-Null }
    Copy-Item -LiteralPath $CerPath -Destination $CertOut -Force
}

Write-Host "Signed: $Exe"
Write-Host "  Signer: $($cert.Subject) [$thumb]"
Write-Host "  Public cert: $CerPath"
if ($CertOut) { Write-Host "  Cert copied to: $CertOut" }
