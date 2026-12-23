#!/bin/sh
# compiler/lexer.clx (the lexer written in Caelix) must print exactly what `caelix --tokens` prints, for every .clx
# file of the project: same tokens, same lexical errors, same exit status.
cd "$(dirname "$0")/.." || exit 1
CAELIX=./caelix
tmp=$(mktemp -d); trap 'rm -rf "$tmp"' EXIT
pass=0; fail=0
for f in tests/cases/*.clx examples/*.clx stdlib/*.clx tests/ast/*.clx tests/ir/*.clx compiler/*.clx; do
    [ -f "$f" ] || continue
    $CAELIX --tokens "$f" > "$tmp/c.txt" 2>&1; rc_c=$?
    timeout 120 $CAELIX compiler/lexer.clx "$f" > "$tmp/k.txt" 2>&1 < /dev/null; rc_k=$?
    if cmp -s "$tmp/c.txt" "$tmp/k.txt" && [ $rc_c -eq $rc_k ]; then pass=$((pass+1))
    else fail=$((fail+1)); echo "FAIL lexer $f (exit $rc_c vs $rc_k)"; diff "$tmp/c.txt" "$tmp/k.txt" | head -4; fi
done
[ $fail -eq 0 ] && echo "PASS lexer ($pass files)" || { echo "lexer: $fail files differ"; exit 1; }
