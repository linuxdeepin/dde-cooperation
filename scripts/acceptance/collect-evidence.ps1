<#
.SYNOPSIS
Collect Windows environment, process, certificate/trust and log evidence for
the Barrier replacement acceptance matrix (T10/T12/T13).

.DESCRIPTION
Default output: %USERPROFILE%\tmp\barrier-acceptance\<timestamp>
The certificate is listed but never copied: Barrier.pem contains the private
key. Trust databases and the configuration file are copied.

.PARAMETER OutDir
Output directory. Defaults to %USERPROFILE%\tmp\barrier-acceptance\<time>.

.PARAMETER AppName
Application/process name. Default: dde-cooperation.

.PARAMETER OrgName
Organization directory name. Default: deepin.

.EXAMPLE
powershell -ExecutionPolicy Bypass -File scripts\acceptance\collect-evidence.ps1
#>
param(
    [string]$OutDir = "",
    [string]$AppName = "dde-cooperation",
    [string]$OrgName = "deepin"
)

$ErrorActionPreference = "Continue"

if ($OutDir -eq "") {
    $OutDir = Join-Path $env:USERPROFILE ("tmp\barrier-acceptance\" + (Get-Date -Format "yyyyMMdd-HHmmss"))
}
New-Item -ItemType Directory -Force -Path $OutDir | Out-Null
$OutDir = (Resolve-Path $OutDir).Path

$profileCandidates = @(
    (Join-Path $env:LOCALAPPDATA "$OrgName\$AppName"),
    (Join-Path $env:APPDATA "$OrgName\$AppName")
)
$logCandidates = @(
    (Join-Path $env:LOCALAPPDATA "cache\$OrgName\$AppName"),
    (Join-Path $env:LOCALAPPDATA "$OrgName\$AppName\logs")
)

# ---- environment -----------------------------------------------------------
$envFile = Join-Path $OutDir "environment.md"
$os = Get-CimInstance Win32_OperatingSystem -ErrorAction SilentlyContinue
$screens = @()
try {
    Add-Type -AssemblyName System.Windows.Forms
    $screens = [System.Windows.Forms.Screen]::AllScreens
} catch {
    $screens = @()
}

$proc = Get-Process -Name $AppName -ErrorAction SilentlyContinue | Select-Object -First 1
$exePath = if ($proc) { $proc.Path } else { "" }
$fileVersion = ""
if ($exePath -and (Test-Path $exePath)) {
    $fileVersion = (Get-Item $exePath).VersionInfo.FileVersion
}

@(
    "# Barrier acceptance evidence",
    "",
    "- generated: $(Get-Date -Format 'yyyy-MM-ddTHH:mm:ss')",
    "- host: $env:COMPUTERNAME",
    "- os: $($os.Caption) $($os.Version) build $($os.BuildNumber) $($os.OSArchitecture)",
    "- session: $env:SESSIONNAME",
    "- app: $AppName (org: $OrgName)",
    "- executable: $(if ($exePath) { $exePath } else { '<not running>' })",
    "- file version: $(if ($fileVersion) { $fileVersion } else { '<unknown>' })",
    "- profile candidates: $($profileCandidates -join '; ')",
    "- log candidates: $($logCandidates -join '; ')",
    "- screens:"
) | Set-Content -Path $envFile
foreach ($screen in $screens) {
    Add-Content -Path $envFile -Value ("  - {0} {1}x{2} primary={3}" -f $screen.DeviceName, $screen.Bounds.Width, $screen.Bounds.Height, $screen.Primary)
}

# -- processes ---------------------------------------------------------------
$procFile = Join-Path $OutDir "processes.txt"
Get-CimInstance Win32_Process -ErrorAction SilentlyContinue |
    Where-Object { $_.Name -match "$AppName|barriers|barrierc" } |
    Select-Object ProcessId, ParentProcessId, Name, CommandLine |
    Format-List |
    Out-File -FilePath $procFile -Encoding utf8

$barrierProcs = Get-Process -Name barriers,barrierc -ErrorAction SilentlyContinue
$checkFile = Join-Path $OutDir "processes-check.txt"
if ($barrierProcs) {
    "FAIL: barriers/barrierc process present: $($barrierProcs.Id -join ',')" | Set-Content -Path $checkFile
} else {
    "PASS: no barriers/barrierc process" | Set-Content -Path $checkFile
}

# ---- profile and trust -----------------------------------------------------
$profileOut = Join-Path $OutDir "profile"
New-Item -ItemType Directory -Force -Path $profileOut | Out-Null
$foundProfile = $null
foreach ($candidate in $profileCandidates) {
    if (Test-Path (Join-Path $candidate "SSL")) {
        $foundProfile = $candidate
        break
    }
}

if ($foundProfile) {
    Get-ChildItem -Path $foundProfile -Recurse -File -ErrorAction SilentlyContinue |
        Select-Object FullName, Length, LastWriteTime |
        Format-Table -AutoSize |
        Out-File -FilePath (Join-Path $profileOut "files.txt") -Encoding utf8

    $fingerprintDir = Join-Path $foundProfile "SSL\Fingerprints"
    if (Test-Path $fingerprintDir) {
        Get-ChildItem -Path $fingerprintDir -File -ErrorAction SilentlyContinue |
            Copy-Item -Destination $profileOut -Force
    }
    foreach ($name in @("barrier.sgc")) {
        $configPath = Join-Path $foundProfile $name
        if (Test-Path $configPath) {
            Copy-Item -Path $configPath -Destination $profileOut -Force
        }
    }
    "certificate listed but not copied (contains the private key): $(Join-Path $foundProfile 'SSL\Barrier.pem')" |
        Set-Content -Path (Join-Path $profileOut "README.txt")
} else {
    "profile directory missing: $($profileCandidates -join '; ')" |
        Set-Content -Path (Join-Path $profileOut "README.txt")
}

# ---- logs ------------------------------------------------------------------
$logOut = Join-Path $OutDir "logs"
New-Item -ItemType Directory -Force -Path $logOut | Out-Null
$copiedLog = $null
foreach ($candidate in $logCandidates) {
    if (-not (Test-Path $candidate)) { continue }
    $newest = Get-ChildItem -Path $candidate -Filter *.log -File -ErrorAction SilentlyContinue |
        Sort-Object LastWriteTime -Descending |
        Select-Object -First 1
    if ($newest) {
        Copy-Item -Path $newest.FullName -Destination $logOut -Force
        $copiedLog = $newest.FullName
        break
    }
}

if ($copiedLog) {
    $signals = Select-String -Path (Join-Path $logOut (Split-Path $copiedLog -Leaf)) `
        -Pattern 'peer fingerprint|barrier session|deskmesh|clipboard|TLS|plaintext' `
        -ErrorAction SilentlyContinue |
        Select-Object -Last 300
    $signals | ForEach-Object { $_.Line } | Set-Content -Path (Join-Path $logOut "signals.txt")
    $fingerprints = Select-String -Path (Join-Path $logOut (Split-Path $copiedLog -Leaf)) `
        -Pattern 'peer fingerprint' -ErrorAction SilentlyContinue
    $fingerprints | ForEach-Object { $_.Line } | Set-Content -Path (Join-Path $logOut "fingerprints.txt")
    "copied: $copiedLog" | Set-Content -Path (Join-Path $logOut "README.txt")
} else {
    "no *.log file under $($logCandidates -join '; ')" |
        Set-Content -Path (Join-Path $logOut "README.txt")
}

# ---- summary ---------------------------------------------------------------
$fingerprintFile = Join-Path $logOut "fingerprints.txt"
$hasFingerprint = if ((Test-Path $fingerprintFile) -and ((Get-Item $fingerprintFile).Length -gt 0)) { "Yes" } else { "No" }
$checkText = Get-Content -Path $checkFile -Raw
$checkText = if ($checkText) { $checkText.Trim() } else { "Pending" }

@(
    "# Acceptance evidence",
    "",
    "- Output: $OutDir",
    "- Generated: $(Get-Date -Format 'yyyy-MM-ddTHH:mm:ss')",
    "- Host: $env:COMPUTERNAME",
    "- App: $AppName",
    "- Executable: $(if ($exePath) { $exePath } else { '<not running>' })",
    "- File version: $(if ($fileVersion) { $fileVersion } else { '<unknown>' })",
    "",
    "## Files",
    "",
    "- environment.md: machine, display, versions",
    "- processes.txt / processes-check.txt: process list and barrier-child check",
    "- profile/: trust databases and config (certificate intentionally not copied)",
    "- logs/: newest log, signals.txt, fingerprints.txt",
    "",
    "## Manual checks to fill",
    "",
    "| Check | Result | Notes |",
    "|---|---|---|",
    "| No barriers/barrierc child | $checkText | |",
    "| Peer fingerprint line present | $hasFingerprint | |",
    "| Trust database matches peer | Pending | |",
    "| Text clipboard both directions | Pending | |",
    "| Image clipboard both directions | Pending | |",
    "| Input/clipboard errors in log | Pending | see logs/signals.txt |",
    "",
    "Attach this directory to the corresponding row in",
    "docs/barrier-replacement-acceptance.md."
) | Set-Content -Path (Join-Path $OutDir "summary.md")

Write-Host "evidence written to $OutDir"
if ($barrierProcs) { exit 1 }
