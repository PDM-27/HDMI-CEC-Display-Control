#!/bin/sh
# Every scenario once, side by side, and what each one found.
cd "$(dirname "$0")/../build/${SIMDIR:-sim}" || exit 1
rm -rf out; mkdir out
./service_sim.exe | tr -d '\r' | xargs -P 24 -I{} sh -c 'timeout 200 ./service_sim.exe {} > out/{}.txt 2>&1; echo "exit $?" >> out/{}.txt'
for f in out/*.txt; do
  echo "$(basename "$f" .txt): $(tail -n1 "$f")"; grep -E "^  (FAIL|info)" "$f"
done
