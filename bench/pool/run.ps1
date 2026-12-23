# Builds the Pool benchmarks into -Out and checks every variant against a model. With -Phase run it also
# counts memory, times everything -Launches times, one process at a time, pinned to one logical CPU,
# writes results.csv and applies the decision rules to it (decisions.txt).
# -Phase verify times nothing. -Filter: comma-separated parts of impl/case/elem/n/holes, all must match;
# a filtered run writes results.filtered.csv and leaves results.csv alone.
param(
    [string]$Out = (Join-Path $PSScriptRoot 'out'),
    [string]$Rustc = 'D:\nex\build\box-compare\toolchain\bin\rustc.exe',
    [ValidateSet('verify', 'run')][string]$Phase = 'verify',
    [string]$Filter = '',
    [int]$Launches = 3,
    [double]$MaxMinutes = 28,
    [int]$Affinity = 16,
    [switch]$SkipBuild # reuse the executables that -Phase verify left in -Out
)
$ErrorActionPreference = 'Stop'
New-Item -ItemType Directory -Force $Out | Out-Null
$clock = [Diagnostics.Stopwatch]::StartNew()
$source = "$PSScriptRoot\pool_bench.rs"
$flags = '--edition', '2024', '-C', 'target-cpu=x86-64-v3', '-C', 'codegen-units=1', '-D', 'warnings', '--check-cfg', 'cfg(count)'
function Invoke-Build([string]$Name, [string[]]$More) {
    if ($SkipBuild) { return }
    & $Rustc @flags @More -o "$Out\$Name.exe" $source
    if ($LASTEXITCODE) { throw "$Name build failed" }
}
function Invoke-Pinned([string]$Name, [string]$Arguments, [string]$Log) {
    $process = Start-Process "$Out\$Name.exe" -ArgumentList $Arguments -NoNewWindow -PassThru -RedirectStandardOutput $Log
    $null = $process.Handle # keeps the exit code readable
    $process.ProcessorAffinity = $Affinity
    $process.WaitForExit()
    if ($process.ExitCode) { throw "$Name $Arguments failed with $($process.ExitCode)" }
}
Invoke-Build 'pool_checked' @('-C', 'opt-level=1', '-C', 'debug-assertions=on', '-C', 'overflow-checks=on')
Invoke-Build 'pool_rs' @('-C', 'opt-level=3')
Invoke-Build 'pool_count' @('-C', 'opt-level=1', '--cfg', 'count')
Invoke-Pinned 'pool_checked' 'check' "$Out\check.txt"
Get-Content "$Out\check.txt"
if ($Phase -eq 'verify') {
    # One pass over every case at n = 8 and 1024 with debug assertions. Its times mean nothing.
    Invoke-Pinned 'pool_checked' 'smoke' "$Out\smoke.txt"
    "smoke: $((Get-Content "$Out\smoke.txt").Count) cases ran"
    return
}
$suffix = if ($Filter) { '.filtered' } else { '' }
$argument = if ($Filter) { " $Filter" } else { '' }
Invoke-Pinned 'pool_count' "memory$argument" "$Out\memory.csv"
$rows = @(Get-Content "$Out\memory.csv" | ForEach-Object { "1,$_" })
$longest = 0.0
foreach ($launch in 1..$Launches) {
    $start = $clock.Elapsed.TotalMinutes
    if ($start + $longest -gt $MaxMinutes) { Write-Warning "launch $launch skipped: it would pass $MaxMinutes minutes"; break }
    Invoke-Pinned 'pool_rs' "bench$argument" "$Out\bench.$launch.csv"
    $rows += Get-Content "$Out\bench.$launch.csv" | ForEach-Object { "$launch,$_" }
    @('launch,impl,case,elem_bytes,n,holes,value,samples') + $rows | Set-Content "$PSScriptRoot\results$suffix.csv"
    $longest = [Math]::Max($longest, $clock.Elapsed.TotalMinutes - $start)
    "launch $launch took $([Math]::Round($clock.Elapsed.TotalMinutes - $start, 1)) minutes"
}
& "$Out\pool_rs.exe" decide "$PSScriptRoot\results$suffix.csv" | Set-Content "$PSScriptRoot\decisions$suffix.txt"
if ($LASTEXITCODE) { throw 'decide failed' }
"done in $([Math]::Round($clock.Elapsed.TotalMinutes, 1)) minutes"
