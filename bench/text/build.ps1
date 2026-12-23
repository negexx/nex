# Builds textbench.exe from cpp.cpp and main.rs.
$ErrorActionPreference = 'Stop'
$here = $PSScriptRoot
clang-cl /nologo /c /O2 /EHsc /MD /std:c++latest /W4 "$here\cpp.cpp" "/Fo$here\cpp.obj"
if ($LASTEXITCODE) { exit 1 }
& 'D:\nex\build\box-compare\toolchain\bin\rustc.exe' --edition 2021 -C opt-level=3 -C codegen-units=1 -C panic=abort -C "link-arg=$here\cpp.obj" -o "$here\textbench.exe" "$here\main.rs"
exit $LASTEXITCODE
