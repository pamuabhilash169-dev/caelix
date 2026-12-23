#!/bin/sh
# Compiles every tests/cases/*.clx with `caelix build` and checks that the native executable prints exactly what
# the interpreter prints (the same .out files tests/run_tests.sh uses). Programs with a syntax error must be
# rejected at build time with the same message.
cd "$(dirname "$0")/cases" || exit 1
CAELIX=../../caelix
export TZ=UTC
export CAELIX_STDLIB=../../stdlib
if ! $CAELIX --version >/dev/null 2>&1; then
    echo "error: $CAELIX is missing or is not a working Caelix binary. Rebuild: make clean && make"
    exit 2
fi
if [ ! -f ../../libcaelix.a ]; then echo "error: libcaelix.a is missing (run make)"; exit 2; fi
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"; rm -f caelix_test.txt caelix_test.db caelix_test.db.tmp caelix_test.bin' EXIT
pass=0; fail=0
for f in *.clx; do
    base=${f%.clx}
    if build_out=$($CAELIX build "$f" -o "$tmp/$base" 2>&1); then
        if [ -f "$base.in" ]; then actual=$("$tmp/$base" < "$base.in" 2>&1)
        else actual=$("$tmp/$base" < /dev/null 2>&1); fi
    else
        actual=$build_out                      # a syntax error is reported at build time
    fi
    expected=$(cat "$base.out" 2>/dev/null)
    if [ "$actual" = "$expected" ]; then pass=$((pass+1)); echo "PASS $base"
    else fail=$((fail+1)); echo "FAIL $base"; printf -- '--- expected\n%s\n--- actual\n%s\n' "$expected" "$actual"; fi
done
echo "compiled: $pass passed, $fail failed"
[ "$fail" -eq 0 ]
