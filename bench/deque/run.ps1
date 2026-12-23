# Builds the Deque benchmarks into -Out and runs each -Launches times, one process at a time, pinned
# to one logical CPU. Writes results.csv. The g++ build runs only the std::deque cases, to add
# libstdc++'s std::deque beside the MSVC STL one that clang++ uses.
param(
    [string]$Out = (Join-Path ([IO.Path]::GetTempPath()) 'nex-deque-bench'),
    [string]$Rustc = 'rustc',
    [string]$Gxx = 'g++',
    [int]$Launches = 3
)
$ErrorActionPreference = 'Stop'
New-Item -ItemType Directory -Force $Out | Out-Null
$warnings = '-Wall', '-Wextra', '-Wpedantic', '-Wconversion', '-Wsign-conversion', '-Wshadow',
    '-Wold-style-cast', '-Woverloaded-virtual', '-Wnon-virtual-dtor', '-Wdouble-promotion',
    '-Wformat=2', '-Wimplicit-fallthrough', '-Wcast-qual', '-Wextra-semi', '-Werror'
$common = '-std=c++23', '-O3', '-march=x86-64-v3', '-DNDEBUG'
& clang++ @common @warnings -Wnull-dereference -o "$Out\deque_cpp.exe" "$PSScriptRoot\deque_bench.cpp"
if ($LASTEXITCODE) { throw 'clang++ build failed' }
& $Gxx @common @warnings -o "$Out\deque_gcc.exe" "$PSScriptRoot\deque_bench.cpp" -lstdc++exp -static
if ($LASTEXITCODE) { throw 'g++ build failed' }
& $Rustc --edition 2024 -C opt-level=3 -C target-cpu=x86-64-v3 -C codegen-units=1 -D warnings -o "$Out\deque_rs.exe" "$PSScriptRoot\deque_bench.rs"
if ($LASTEXITCODE) { throw 'Rust build failed' }
$rows = foreach ($launch in 1..$Launches) {
    foreach ($name in 'deque_cpp', 'deque_rs', 'deque_gcc') {
        $log = "$Out\$name.$launch.csv"
        $options = @{
            FilePath = "$Out\$name.exe"
            NoNewWindow = $true
            PassThru = $true
            RedirectStandardOutput = $log
        }
        if ($name -eq 'deque_gcc') { $options.ArgumentList = 'std_deque' }
        $process = Start-Process @options
        $process.ProcessorAffinity = 16
        $process.WaitForExit()
        if ($process.ExitCode) { throw "$name failed with $($process.ExitCode)" }
        Get-Content $log | ForEach-Object { "$launch,$_" }
    }
}
@('launch,impl,case,elem_bytes,n,value,samples') + $rows | Set-Content "$PSScriptRoot\results.csv"
