#!/bin/sh
# compiler/parser.clx (the parser written in Caelix) must print exactly what `caelix --ast` prints, for every .clx
# file of the project: the same tree, the same syntax errors (message, source line, caret), the same exit status.
cd "$(dirname "$0")/.." || exit 1
CAELIX=./caelix
tmp=$(mktemp -d); trap 'rm -rf "$tmp"' EXIT
pass=0; fail=0
for f in tests/cases/*.clx examples/*.clx stdlib/*.clx tests/ast/*.clx tests/ir/*.clx compiler/*.clx; do
    [ -f "$f" ] || continue
    $CAELIX --ast "$f" > "$tmp/c.txt" 2>&1; rc_c=$?
    timeout 300 $CAELIX compiler/parser.clx "$f" > "$tmp/k.txt" 2>&1 < /dev/null; rc_k=$?
    if cmp -s "$tmp/c.txt" "$tmp/k.txt" && [ $rc_c -eq $rc_k ]; then pass=$((pass+1))
    else fail=$((fail+1)); echo "FAIL parser $f (exit $rc_c vs $rc_k)"; diff "$tmp/c.txt" "$tmp/k.txt" | head -${DIFFLINES:-4}; fi
done
[ $fail -eq 0 ] && echo "PASS parser ($pass files)" || { echo "parser: $fail files differ"; exit 1; }
