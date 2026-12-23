# Builds checked.exe (debug assertions, for `check`) with -Checked, and setbench.exe (for timing).
param([switch]$Checked, [string]$Rustc = 'D:\nex\build\box-compare\toolchain\bin\rustc.exe')
$ErrorActionPreference = 'Stop'
$flags = '--edition', '2024', '-C', 'opt-level=3', '-C', 'target-cpu=x86-64-v3', '-C', 'target-feature=+aes', '-C', 'codegen-units=1', '-D', 'warnings'
if ($Checked) { & $Rustc @flags -C debug-assertions=on -o "$PSScriptRoot\checked.exe" "$PSScriptRoot\main.rs" }
if ($LASTEXITCODE) { throw 'checked build failed' }
& $Rustc @flags -o "$PSScriptRoot\setbench.exe" "$PSScriptRoot\main.rs"
if ($LASTEXITCODE) { throw 'build failed' }
