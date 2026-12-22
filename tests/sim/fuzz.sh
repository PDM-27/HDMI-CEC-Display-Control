#!/bin/sh
# fuzz.sh <first> <last>   random sessions, forty at a time, then a summary
cd "$(dirname "$0")/../build/${SIMDIR:-sim}" || exit 1
rm -rf fz; mkdir fz
seq "$1" "$2" | xargs -P 40 -I{} sh -c 'KIND='"${3:-fuzz}"'; sleep 0.0$(( {} % 10 )); timeout 300 ./service_sim.exe $KIND {} > fz/{}.txt 2>&1; echo "exit $?" >> fz/{}.txt'
tail -qn1 fz/*.txt | sort | uniq -c
grep -h "^  FAIL" fz/*.txt | sed 's/seed [0-9]* step [0-9]*, //; s/[0-9]*ms later/Nms later/' | sort | uniq -c | sort -rn
