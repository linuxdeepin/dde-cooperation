<#
.SYNOPSIS
Sample process count, CPU time and RSS for the cooperation process during an
idle or soak session (T13 stability checks).

.DESCRIPTION
Writes monitor.csv and summary.txt. Exits 1 if a barriers/barrierc child
process appears. Default output: %USERPROFILE%\tmp\barrier-acceptance\monitor-<time>

.PARAMETER Seconds
Sampling duration in seconds. Default: 1800.

.PARAMETER IntervalSeconds
Sampling interval in seconds. Default: 5.

.PARAMETER OutDir
Output directory.

.PARAMETER AppName
Process name. Default: dde-cooperation.

.EXAMPLE
powershell -ExecutionPolicy Bypass -File scripts\acceptance\monitor-session.ps1 -Seconds 28800
#>
param(
    [int]$Seconds = 1800,
    [int]$IntervalSeconds = 5,
    [string]$OutDir = "",
    [string]$AppName = "dde-cooperation"
)

$ErrorActionPreference = "Continue"

if ($OutDir -eq "") {
    $OutDir = Join-Path $env:USERPROFILE ("tmp\barrier-acceptance\monitor-" + (Get-Date -Format "yyyyMMdd-HHmmss"))
}
New-Item -ItemType Directory -Force -Path $OutDir | Out-Null
$OutDir = (Resolve-Path $OutDir).Path

$csv = Join-Path $OutDir "monitor.csv"
"timestamp,pid,comm,cpu_seconds,rss_kb,barrier_children,app_processes" | Set-Content -Path $csv

$start = Get-Date
$end = $start.AddSeconds($Seconds)
$lastReport = $start
$barrierSeen = $false

while ((Get-Date) -lt $end) {
    $timestamp = Get-Date -Format "o"
    $barrier = @(Get-Process -Name barriers,barrierc -ErrorAction SilentlyContinue)
    if ($barrier.Count -gt 0) { $barrierSeen = $true }

    $apps = @(Get-Process -Name $AppName -ErrorAction SilentlyContinue)
    if ($apps.Count -eq 0) {
        "$timestamp,0,none,0,0,$($barrier.Count),0" | Add-Content -Path $csv
    } else {
        foreach ($app in $apps) {
            $cpuSeconds = if ($app.CPU) { [math]::Round($app.CPU, 1) } else { 0 }
            $rssKb = [math]::Round($app.WorkingSet64 / 1024)
            "$timestamp,$($app.Id),$($app.ProcessName),$cpuSeconds,$rssKb,$($barrier.Count),$($apps.Count)" |
                Add-Content -Path $csv
        }
    }

    $now = Get-Date
    if (($now - $lastReport).TotalSeconds -ge 60) {
        Write-Host ("monitoring: {0}s elapsed, app processes: {1}, barrier children: {2}" -f `
            [math]::Round(($now - $start).TotalSeconds), $apps.Count, $barrier.Count)
        $lastReport = $now
    }

    Start-Sleep -Seconds $IntervalSeconds
}

# ---- summary ---------------------------------------------------------------
$rows = Import-Csv -Path $csv | Where-Object { [int]$_.pid -gt 0 }
$samples = @($rows | Group-Object timestamp)
$totals = @()
foreach ($sample in $samples) {
    $sum = ($sample.Group | Measure-Object -Property rss_kb -Sum).Sum
    $totals += $sum
}

$maxProcessRss = 0
$avgTotalRss = 0
$maxTotalRss = 0
if ($rows.Count -gt 0) {
    $maxProcessRss = ($rows | Measure-Object -Property rss_kb -Maximum).Maximum
}
if ($totals.Count -gt 0) {
    $avgTotalRss = [math]::Round(($totals | Measure-Object -Average).Average)
    $maxTotalRss = ($totals | Measure-Object -Maximum).Maximum
}

@(
    "samples: $($samples.Count)",
    "process rows: $($rows.Count)",
    "max process RSS: $maxProcessRss kB",
    "avg total RSS: $avgTotalRss kB",
    "max total RSS: $maxTotalRss kB",
    "",
    "duration: $([math]::Round(((Get-Date) - $start).TotalSeconds))s",
    "interval: ${IntervalSeconds}s",
    "app: $AppName",
    "",
    "cpu_seconds is the process CPU time reported by Get-Process; RSS is in kB.",
    "The barrier child check is present on every row."
) | Set-Content -Path (Join-Path $OutDir "summary.txt")

Get-Content -Path (Join-Path $OutDir "summary.txt") | Write-Host
Write-Host "monitor data written to $OutDir"

if ($barrierSeen) {
    Write-Error "FAIL: barriers/barrierc child process observed"
    exit 1
}
