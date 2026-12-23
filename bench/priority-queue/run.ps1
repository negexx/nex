# Checks every variant against the model, then times them on one logical CPU. Writes results.csv.
# -MaxN 262144 leaves out the 2M sizes, which take most of the time.
param([int]$Launches = 3, [int]$MaxN = 2097152)
$ErrorActionPreference = 'Stop'
$rustc = 'D:\nex\build\box-compare\toolchain\bin\rustc.exe'
$flags = '--edition', '2024', '-C', 'opt-level=3', '-C', 'target-cpu=x86-64-v3', '-C', 'codegen-units=1', '-D', 'warnings'
Set-Location $PSScriptRoot
& $rustc @flags -C debug-assertions=on -C overflow-checks=on -o checked.exe pqbench.rs
if ($LASTEXITCODE) { throw 'build failed' }
& .\checked.exe check
if ($LASTEXITCODE) { throw 'model check failed' }
& $rustc @flags -o pqbench.exe pqbench.rs
if ($LASTEXITCODE) { throw 'build failed' }
$rows = foreach ($launch in 1..$Launches) {
    $log = "$PSScriptRoot\launch.$launch.csv"
    $process = Start-Process "$PSScriptRoot\pqbench.exe" -ArgumentList 'time', $MaxN -NoNewWindow -PassThru -RedirectStandardOutput $log
    $null = $process.Handle
    $process.ProcessorAffinity = 16
    $process.WaitForExit()
    if ($process.ExitCode) { throw 'benchmark failed' }
    Get-Content $log | ForEach-Object { "$launch,$_" }
}
@('launch,impl,case,elem_bytes,n,value,unit') + $rows | Set-Content results.csv
node analyze.mjs results.csv
