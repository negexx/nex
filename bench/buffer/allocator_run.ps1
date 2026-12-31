# Builds and runs the allocator benchmark, pinned to one logical CPU. Writes allocator.csv, and
# allocator_load.csv with the load of the whole machine before each launch.
param(
    [string]$Out = (Join-Path ([IO.Path]::GetTempPath()) 'nex-buffer-bench'),
    [string]$Clang = 'clang++',
    [int]$Launches = 12
)
$ErrorActionPreference = 'Stop'
New-Item -ItemType Directory -Force $Out | Out-Null
& $Clang -std=c++23 -O3 -march=x86-64-v3 -DNDEBUG -Wall -Wextra -Werror `
    -o "$Out\allocator.exe" "$PSScriptRoot\allocator_bench.cpp"
if ($LASTEXITCODE) { throw 'build failed' }

function Invoke-Pinned([string[]]$Arguments, [string]$Log) {
    $process = Start-Process "$Out\allocator.exe" -ArgumentList $Arguments -NoNewWindow -PassThru `
        -RedirectStandardOutput $Log -RedirectStandardError "$Log.err"
    $null = $process.Handle
    $process.ProcessorAffinity = 16
    $process.PriorityClass = 'High'
    $process.WaitForExit()
    if ($process.ExitCode) { throw "allocator $Arguments failed" }
}

$load = @('launch,total_percent,build_processes')
$rows = foreach ($launch in 0..($Launches - 1)) {
    $total = (Get-CimInstance Win32_PerfFormattedData_PerfOS_Processor -Filter "Name='_Total'").PercentProcessorTime
    $builds = @(Get-Process | Where-Object Name -Match '^(clang.*|cl|link|lld.*|ninja|rustc|ctest)$').Count
    $load += "$launch,$total,$builds"
    $log = "$Out\allocator.time.$launch.csv"
    Invoke-Pinned @('time', "$launch") $log
    Get-Content $log | ForEach-Object { "$launch,$_" }
}
Invoke-Pinned @('space') "$Out\allocator.space.csv"
$rows += Get-Content "$Out\allocator.space.csv" | ForEach-Object { "0,$_" }
@('launch,impl,case,n,ns_or_ratio,cycles,samples') + $rows | Set-Content "$PSScriptRoot\allocator.csv"
$load | Set-Content "$PSScriptRoot\allocator_load.csv"
Get-Content "$Out\allocator.time.0.csv.err"
