#!/bin/sh
# The AST tree-walking backend (`caelix dev_ops -tree_walk_int`) is a supported, independent engine: every test program
# must give the expected output on it too. It shares the parser and the runtime library with the other backends but not
# the resolver, the IR, the VM or the C backend, which also makes it the independent reference for them.
cd "$(dirname "$0")/cases" || exit 1
CAELIX=../../caelix
export TZ=UTC CAELIX_STDLIB=../../stdlib
trap 'rm -f caelix_test.txt caelix_test.db caelix_test.db.tmp caelix_test.bin' EXIT
pass=0; fail=0
for f in *.clx; do
    base=${f%.clx}
    if [ -f "$base.in" ]; then out=$($CAELIX dev_ops -tree_walk_int "$f" < "$base.in" 2>&1); else out=$($CAELIX dev_ops -tree_walk_int "$f" < /dev/null 2>&1); fi
    if [ "$out" = "$(cat "$base.out")" ]; then pass=$((pass+1)); else fail=$((fail+1)); echo "FAIL tree-walk $base"; fi
done
[ $fail -eq 0 ] && echo "PASS tree-walk ($pass programs)" || { echo "tree-walk: $fail failed"; exit 1; }
