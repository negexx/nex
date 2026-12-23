cd "$(dirname "$0")"
R=/d/nex/build/box-compare/toolchain/bin/rustc.exe; F="--edition 2024 -C opt-level=3 -C target-cpu=x86-64-v3 -C target-feature=+aes -C codegen-units=1 -D warnings"
$R $F -o setbench.exe main.rs && ./run.sh tune
node table.mjs tune mem.tune.csv tune.?.csv; node table.mjs twins tune.?.csv; echo STEP1DONE
