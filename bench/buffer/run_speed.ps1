# Builds and runs the "further speed" benchmarks, pinned to one logical CPU. Writes speed.csv.
param(
    [string]$Out = (Join-Path ([IO.Path]::GetTempPath()) 'nex-buffer-bench'),
    [string]$Rustc = 'rustc',
    [int]$Launches = 5
)
$ErrorActionPreference = 'Stop'
New-Item -ItemType Directory -Force $Out | Out-Null
& clang++ -std=c++23 -O3 -march=x86-64-v3 -DNDEBUG -Wall -Wextra -Wpedantic -Wconversion -Wsign-conversion `
    -Wshadow -Wold-style-cast -Woverloaded-virtual -Wnon-virtual-dtor -Wnull-dereference -Wdouble-promotion `
    -Wformat=2 -Wimplicit-fallthrough -Wcast-qual -Wextra-semi -Werror `
    -o "$Out\speed_cpp.exe" "$PSScriptRoot\speed_bench.cpp"
if ($LASTEXITCODE) { throw 'C++ build failed' }
& $Rustc --edition 2024 -C opt-level=3 -C target-cpu=x86-64-v3 -C codegen-units=1 -o "$Out\alias_rs.exe" "$PSScriptRoot\alias_bench.rs"
if ($LASTEXITCODE) { throw 'Rust build failed' }
$rows = foreach ($launch in 1..$Launches) {
    foreach ($exe in 'speed_cpp', 'alias_rs') {
        $log = "$Out\$exe.$launch.csv"
        $process = Start-Process "$Out\$exe.exe" -NoNewWindow -PassThru -RedirectStandardOutput $log
        $process.ProcessorAffinity = 16
        $process.WaitForExit()
        if ($process.ExitCode) { throw "$exe failed" }
        Get-Content $log | ForEach-Object { "$launch,$_" }
    }
}
@('launch,impl,case,n,value,samples') + $rows | Set-Content "$PSScriptRoot\speed.csv"
