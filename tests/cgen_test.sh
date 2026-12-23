#!/bin/sh
# compiler/main.clx --emit-c (the C backend written in Caelix) must print exactly what `caelix build --emit-c` prints,
# optimized and --no-opt, for every .clx file of the project. The compiler is built natively first, for speed.
cd "$(dirname "$0")/.." || exit 1
CAELIX=./caelix
tmp=$(mktemp -d); trap 'rm -rf "$tmp"' EXIT
CAELIX_SDK=. $CAELIX build compiler/main.clx -o "$tmp/caelixc" || { echo "cgen: cannot build compiler/main.clx"; exit 1; }
pass=0; fail=0
for opt in "--no-opt" ""; do
for f in tests/cases/*.clx examples/*.clx stdlib/*.clx tests/ast/*.clx tests/ir/*.clx compiler/*.clx; do
    [ -f "$f" ] || continue
    $CAELIX build "$f" --emit-c $opt > "$tmp/c.c" 2>&1; rc_c=$?
    "$tmp/caelixc" build "$f" --emit-c $opt > "$tmp/k.c" 2>&1 < /dev/null; rc_k=$?
    if cmp -s "$tmp/c.c" "$tmp/k.c" && [ $rc_c -eq $rc_k ]; then pass=$((pass+1))
    else fail=$((fail+1)); echo "FAIL cgen $opt $f (exit $rc_c vs $rc_k)"; diff "$tmp/c.c" "$tmp/k.c" | head -${DIFFLINES:-6}; fi
done
done
[ $fail -eq 0 ] && echo "PASS cgen ($pass comparisons)" || { echo "cgen: $fail differ"; exit 1; }
