# Builds and runs the Map benchmark, pinned to one logical CPU. Writes results.csv.
param(
    [string]$Out = (Join-Path ([IO.Path]::GetTempPath()) 'nex-map-bench'),
    [string]$Rustc = 'rustc',
    [int]$Launches = 3
)
$ErrorActionPreference = 'Stop'
New-Item -ItemType Directory -Force $Out | Out-Null
& $Rustc --edition 2024 -C opt-level=3 -C target-cpu=x86-64-v3 -C codegen-units=1 -D warnings -o "$Out\map.exe" "$PSScriptRoot\map_bench.rs"
if ($LASTEXITCODE) { throw 'Rust build failed' }
$rows = foreach ($launch in 1..$Launches) {
    $log = "$Out\map.$launch.csv"
    $process = Start-Process "$Out\map.exe" -NoNewWindow -PassThru -RedirectStandardOutput $log
    $process.ProcessorAffinity = 16
    $process.WaitForExit()
    if ($process.ExitCode) { throw 'benchmark failed' }
    Get-Content $log | ForEach-Object { "$launch,$_" }
}
@('launch,impl,case,n,value,samples') + $rows | Set-Content "$PSScriptRoot\results.csv"
