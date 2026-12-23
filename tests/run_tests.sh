#!/bin/sh
# Runs every tests/cases/*.clx and compares stdout+stderr to the matching .out file.
# Use `sh tests/run_tests.sh --update` to regenerate the .out files.
cd "$(dirname "$0")/cases" || exit 1
CAELIX=../../caelix
export TZ=UTC
export CAELIX_STDLIB=../../stdlib
if ! $CAELIX --version >/dev/null 2>&1; then
    echo "error: $CAELIX is missing or is not a working Caelix binary."
    echo "Rebuild from scratch:  make clean && make"
    exit 2
fi
pass=0; fail=0
trap 'rm -f caelix_test.txt caelix_test.db caelix_test.db.tmp caelix_test.bin' EXIT
for f in *.clx; do
    base=${f%.clx}
    if [ -f "$base.in" ]; then actual=$($CAELIX "$f" < "$base.in" 2>&1)
    else actual=$($CAELIX "$f" < /dev/null 2>&1); fi
    if [ "$1" = "--update" ]; then printf '%s\n' "$actual" > "$base.out"; continue; fi
    expected=$(cat "$base.out" 2>/dev/null)
    if [ "$actual" = "$expected" ]; then pass=$((pass+1)); echo "PASS $base"
    else fail=$((fail+1)); echo "FAIL $base"; printf -- '--- expected\n%s\n--- actual\n%s\n' "$expected" "$actual"; fi
done
[ "$1" = "--update" ] && exit 0
echo "$pass passed, $fail failed"
[ "$fail" -eq 0 ]
