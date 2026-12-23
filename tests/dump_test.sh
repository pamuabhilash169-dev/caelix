#!/bin/sh
# `caelix --tokens` and `caelix --ast` are stable formats (docs/SELFHOST.md): a lexer/parser written in Caelix is checked by diffing against them.
cd "$(dirname "$0")/ast" || exit 1
CAELIX=../../caelix; fail=0
for f in *.clx; do
    b=${f%.clx}
    $CAELIX --tokens "$f" | diff -u "$b.tokens" - > /dev/null || { echo "FAIL tokens $b"; fail=1; }
    $CAELIX --ast "$f" | diff -u "$b.ast" - > /dev/null || { echo "FAIL ast $b"; fail=1; }
done
[ $fail -eq 0 ] && echo "PASS dump" || exit 1
