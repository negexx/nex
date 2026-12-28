# Builds and runs the allocator layout benchmark, pinned to one logical CPU. Writes layout.csv.
param(
    [string]$Out = (Join-Path ([IO.Path]::GetTempPath()) 'nex-buffer-bench'),
    [string]$Clang = 'clang++',
    [int]$Launches = 12
)
$ErrorActionPreference = 'Stop'
New-Item -ItemType Directory -Force $Out | Out-Null
& $Clang -std=c++23 -O3 -march=x86-64-v3 -DNDEBUG -Wall -Wextra -Werror `
    -o "$Out\layout.exe" "$PSScriptRoot\layout_bench.cpp" -lpsapi
if ($LASTEXITCODE) { throw 'build failed' }

function Invoke-Pinned([string]$Mode, [int]$Arg, [int]$Launch) {
    $log = "$Out\layout.$Mode.$Arg.$Launch.csv"
    $process = Start-Process "$Out\layout.exe" -ArgumentList $Mode, $Arg -NoNewWindow -PassThru `
        -RedirectStandardOutput $log
    $null = $process.Handle
    $process.ProcessorAffinity = 16
    $process.PriorityClass = 'High'
    $process.WaitForExit()
    if ($process.ExitCode) { throw "layout $Mode $Arg failed" }
    Get-Content $log | ForEach-Object { "$Launch,$_" }
}

$rows = foreach ($launch in 0..($Launches - 1)) {
    Invoke-Pinned 'time' ($launch % 6) $launch
}
$rows += foreach ($layout in 0..5) {
    Invoke-Pinned 'mem0' $layout 0
    Invoke-Pinned 'mem4' $layout 0
}
@('launch,impl,case,n,value,samples') + $rows | Set-Content "$PSScriptRoot\layout.csv"
