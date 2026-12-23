#!/bin/sh
# run.sh tune | main      three launches, one process at a time, each pinned to logical CPU 4.
cd "$(dirname "$0")"
go() { out=$1; shift; ./setbench.exe "$@" cpu=4 > $out.csv 2> $out.err || echo "FAILED $out"; echo "$out: $(tail -1 $out.err)"; }
case $1 in
  tune) go mem.tune mem val=tune; for i in 0 1 2; do go tune.$i tune launch=$i; done ;;
  main) go mem.all mem val=u64,u32,str
        for i in 0 1 2; do for m in bench ops tiny; do go $m.$i $m launch=$i; done; done ;;
esac
echo ALLDONE
