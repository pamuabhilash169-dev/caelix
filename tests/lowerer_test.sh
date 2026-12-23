#!/bin/sh
# compiler/lowerer.clx (the resolver and lowering written in Caelix) must print exactly the IR that
# `caelix build FILE --emit-ir` prints (OPT="" : the optimized IR; OPT="--no-opt": the raw lowering), for every .clx
# file of the project: the same frames, functions, instructions, register and label numbers, and the same errors.
cd "$(dirname "$0")/.." || exit 1
CAELIX=./caelix
tmp=$(mktemp -d); trap 'rm -rf "$tmp"' EXIT
pass=0; fail=0
for opt in ${OPTS:-"--no-opt" ""}; do
for f in tests/cases/*.clx examples/*.clx stdlib/*.clx tests/ast/*.clx tests/ir/*.clx compiler/*.clx; do
    [ -f "$f" ] || continue
    $CAELIX build "$f" --emit-ir $opt > "$tmp/c.txt" 2>&1; rc_c=$?
    timeout 300 $CAELIX compiler/lowerer.clx $opt "$f" > "$tmp/k.txt" 2>&1 < /dev/null; rc_k=$?
    if cmp -s "$tmp/c.txt" "$tmp/k.txt" && [ $rc_c -eq $rc_k ]; then pass=$((pass+1))
    else fail=$((fail+1)); echo "FAIL lowerer $opt $f (exit $rc_c vs $rc_k)"; diff "$tmp/c.txt" "$tmp/k.txt" | head -${DIFFLINES:-6}; fi
done
done
[ $fail -eq 0 ] && echo "PASS lowerer ($pass comparisons)" || { echo "lowerer: $fail differ"; exit 1; }
