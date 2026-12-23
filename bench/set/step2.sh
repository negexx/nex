cd "$(dirname "$0")"
R=/d/nex/build/box-compare/toolchain/bin/rustc.exe; F="--edition 2024 -C opt-level=3 -C target-cpu=x86-64-v3 -C target-feature=+aes -C codegen-units=1 -D warnings"
$R $F -o setbench.exe main.rs & b=$!
$R $F -C debug-assertions=on -o checked.exe main.rs && ./checked.exe check > check.log 2>&1; echo "check exit $?, $(grep -c ^ok check.log) ok, $(tail -1 check.log)"
wait $b; echo "build exit $?"
grep -q "all checks passed" check.log && ./run.sh main; echo STEP2DONE
