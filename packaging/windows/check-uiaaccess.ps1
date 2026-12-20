# Verify UIAccess state for an installed Starlingdesk (ASCII only; works in Windows PowerShell 5.1).
# Usage: powershell -NoProfile -ExecutionPolicy Bypass -File check-uiaaccess.ps1
param(
    [string]$InstallDir = (Join-Path $env:ProgramFiles "Starlingdesk")
)

$ErrorActionPreference = "Continue"

Add-Type -TypeDefinition @"
using System;
using System.Runtime.InteropServices;
public static class StarlingdeskTokenCheck {
    [DllImport("advapi32.dll", SetLastError = true)]
    static extern bool OpenProcessToken(IntPtr process, uint access, out IntPtr token);
    [DllImport("advapi32.dll", SetLastError = true)]
    static extern bool GetTokenInformation(IntPtr token, int cls, out int info, int len, out int ret);
    [DllImport("kernel32.dll", SetLastError = true)]
    static extern IntPtr OpenProcess(uint access, bool inherit, int pid);
    [DllImport("kernel32.dll", SetLastError = true)]
    static extern bool CloseHandle(IntPtr handle);
    public static string Describe(int pid) {
        IntPtr proc = OpenProcess(0x1000, false, pid);
        if (proc == IntPtr.Zero) return "OpenProcess failed";
        try {
            IntPtr token;
            if (!OpenProcessToken(proc, 0x0008, out token)) return "OpenProcessToken failed";
            try {
                int ui = 0, elev = 0, size = 0;
                bool okUi = GetTokenInformation(token, 26, out ui, 4, out size);
                bool okEl = GetTokenInformation(token, 20, out elev, 4, out size);
                if (!okUi) return "GetTokenInformation(TokenUIAccess) failed";
                return "UIAccess=" + (ui != 0 ? "YES" : "no") + " Elevated=" + (okEl && elev != 0 ? "YES" : "no");
            } finally { CloseHandle(token); }
        } finally { CloseHandle(proc); }
    }
}
"@

Write-Host "== Install dir ==" -ForegroundColor Cyan
Write-Host "  $InstallDir"
$exe = Join-Path $InstallDir "Starlingdesk.exe"
if (Test-Path -LiteralPath $exe) {
    $sig = Get-AuthenticodeSignature -LiteralPath $exe
    Write-Host "  Signature : $($sig.Status) / $($sig.SignerCertificate.Subject)"
    Write-Host "  Thumbprint: $($sig.SignerCertificate.Thumbprint)"
    $txt = [Text.Encoding]::ASCII.GetString([IO.File]::ReadAllBytes($exe))
    Write-Host "  Manifest  : uiAccess=`"true`"=$($txt.Contains('uiAccess="true"'))"
    $inSecure = $exe.StartsWith($env:ProgramFiles, [StringComparison]::OrdinalIgnoreCase)
    Write-Host "  Location  : $(if ($inSecure) { 'secure (Program Files)' } else { 'NOT under Program Files -> UIAccess will NOT be granted' })"
} else {
    Write-Host "  (not found: $exe)" -ForegroundColor Yellow
}

$sun = Join-Path $InstallDir "bin\sunshine\sunshine.exe"
if (Test-Path -LiteralPath $sun) {
    $ssig = Get-AuthenticodeSignature -LiteralPath $sun
    $stxt = [Text.Encoding]::ASCII.GetString([IO.File]::ReadAllBytes($sun))
    Write-Host "  Sunshine  : $($ssig.Status) / $($ssig.SignerCertificate.Subject)"
    Write-Host "  Sunshine manifest uiAccess=`"true`"=$($stxt.Contains('uiAccess="true"'))"
} else {
    Write-Host "  (sunshine.exe not found: $sun)" -ForegroundColor Yellow
}

Write-Host "== Machine certificate stores ==" -ForegroundColor Cyan
$certs = Get-ChildItem Cert:\LocalMachine\Root, Cert:\LocalMachine\TrustedPublisher -ErrorAction SilentlyContinue |
    Where-Object { $_.Subject -like "*Starlingdesk Code Signing*" }
if ($certs) {
    $certs | ForEach-Object { Write-Host "  $($_.PSParentPath -replace '.*::','')  $($_.Subject) [$($_.Thumbprint)]" }
} else {
    Write-Host "  (no Starlingdesk Code Signing cert found in LocalMachine Root / TrustedPublisher)" -ForegroundColor Yellow
}

Write-Host "== Running process tokens ==" -ForegroundColor Cyan
$procs = Get-Process -Name Starlingdesk, sunshine -ErrorAction SilentlyContinue
if ($procs) {
    foreach ($p in $procs) {
        Write-Host ("  {0,-16} PID {1,-6} {2}" -f $p.ProcessName, $p.Id, [StarlingdeskTokenCheck]::Describe($p.Id))
    }
} else {
    Write-Host "  (Starlingdesk / sunshine not running)"
}
