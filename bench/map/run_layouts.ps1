# Checks the candidate Map layouts against a model, then times the finalists on one logical CPU. Writes layouts_results.csv.
param(
    [string]$Out = (Join-Path ([IO.Path]::GetTempPath()) 'nex-map-layouts'),
    [string]$Rustc = 'rustc',
    [int]$Launches = 3
)
$ErrorActionPreference = 'Stop'
New-Item -ItemType Directory -Force $Out | Out-Null
$flags = '--edition', '2024', '-C', 'opt-level=3', '-C', 'target-cpu=x86-64-v3', '-C', 'codegen-units=1', '-D', 'warnings'
& $Rustc @flags -C debug-assertions=on -o "$Out\checked.exe" "$PSScriptRoot\layouts_bench.rs"
if ($LASTEXITCODE) { throw 'Rust build failed' }
& "$Out\checked.exe" check
if ($LASTEXITCODE) { throw 'model check failed' }
& $Rustc @flags -o "$Out\layouts.exe" "$PSScriptRoot\layouts_bench.rs"
if ($LASTEXITCODE) { throw 'Rust build failed' }
$rows = foreach ($launch in 1..$Launches) {
    $log = "$Out\layouts.$launch.csv"
    $process = Start-Process "$Out\layouts.exe" -ArgumentList 'final' -NoNewWindow -PassThru -RedirectStandardOutput $log
    $process.ProcessorAffinity = 16
    $process.WaitForExit()
    if ($process.ExitCode) { throw 'benchmark failed' }
    Get-Content $log | ForEach-Object { "$launch,$_" }
}
@('launch,impl,case,n,value,samples') + $rows | Set-Content "$PSScriptRoot\layouts_results.csv"
