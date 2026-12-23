#!/bin/sh
# Three launches, one process at a time, each pinned to logical CPU 4.
cd "$(dirname "$0")"
for i in 1 2 3; do
  for v in u64 v64 str; do ./mapv2.exe bench val=$v cpu=4 > full.$v.$i.csv 2> full.$v.$i.err || echo "FAILED $v $i"; echo "$v $i: $(tail -1 full.$v.$i.err)"; done
  ./mapv2.exe tiny cpu=4 > full.tiny.$i.csv 2> full.tiny.$i.err || echo "FAILED tiny $i"; echo "tiny $i: $(tail -1 full.tiny.$i.err)"
done
echo ALLDONE
