#!/bin/sh
# The IR: every test program must lower to well-formed IR (the verifier runs inside `caelix build`), and the IR of
# tests/ir/*.clx must match the golden *.ir files (set UPDATE=1 to rewrite them after an intended change).
cd "$(dirname "$0")" || exit 1
CAELIX=../../caelix
export CAELIX_STDLIB=../../stdlib
[ -x ../caelix ] || { echo "error: build first (make)"; exit 2; }
fail=0
diffout=$(mktemp) || exit 2
trap 'rm -f "$diffout"' EXIT
cd cases
for f in *.clx; do
    out=$($CAELIX build "$f" --emit-ir 2>&1); rc=$?
    base=${f%.clx}
    if [ $rc -ne 0 ] && ! grep -q "^Syntax error" "$base.out" 2>/dev/null; then echo "FAIL ir $base (rc=$rc)"; echo "$out" | head -3; fail=1; fi
done
cd ../ir
for f in *.clx; do
    base=${f%.clx}
    if [ -n "$UPDATE" ]; then $CAELIX build "$f" --emit-ir > "$base.ir"; continue; fi
    if ! $CAELIX build "$f" --emit-ir 2>&1 | diff -u "$base.ir" - > "$diffout"; then echo "FAIL ir golden $base"; head -20 "$diffout"; fail=1; fi
done
[ $fail -eq 0 ] && echo "PASS ir" || exit 1
