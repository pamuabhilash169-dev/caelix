#!/bin/sh
# Differential fuzzing: random scoping-heavy programs (tests/fuzz/gen.py) must behave identically on the IR virtual
# machine, when compiled with `caelix build`, and on the AST tree-walking backend (`caelix dev_ops -tree_walk_int`). FUZZ_N programs (default 40), starting at seed FUZZ_SEED (default 1).
cd "$(dirname "$0")" || exit 1
CAELIX=../caelix
command -v python3 >/dev/null 2>&1 || { echo "SKIP fuzz (python3 not found)"; exit 0; }
[ -x $CAELIX ] && [ -f ../libcaelix.a ] || { echo "error: build first (make)"; exit 2; }
tmp=$(mktemp -d); trap 'rm -rf "$tmp"' EXIT
export TZ=UTC CAELIX_STDLIB=../stdlib
n=${FUZZ_N:-40}; seed=${FUZZ_SEED:-1}; bad=0; i=0
while [ $i -lt "$n" ]; do
    s=$((seed + i)); i=$((i + 1))
    python3 fuzz/gen.py $s > "$tmp/p.clx"
    timeout 20 $CAELIX "$tmp/p.clx" > "$tmp/i.txt" 2>&1
    timeout 20 $CAELIX dev_ops -tree_walk_int "$tmp/p.clx" > "$tmp/o.txt" 2>&1
    if $CAELIX build "$tmp/p.clx" -o "$tmp/n" > "$tmp/b.txt" 2>&1; then timeout 20 "$tmp/n" > "$tmp/c.txt" 2>&1; else cp "$tmp/b.txt" "$tmp/c.txt"; fi
    # error messages name the file: compare ignoring the temporary path
    sed "s#$tmp/##g" "$tmp/i.txt" > "$tmp/i2.txt"; sed "s#$tmp/##g" "$tmp/c.txt" > "$tmp/c2.txt"; sed "s#$tmp/##g" "$tmp/o.txt" > "$tmp/o2.txt"
    if ! cmp -s "$tmp/i2.txt" "$tmp/c2.txt" || ! cmp -s "$tmp/i2.txt" "$tmp/o2.txt"; then bad=$((bad + 1)); echo "MISMATCH seed $s (reproduce: python3 tests/fuzz/gen.py $s)"; fi
done
if [ $bad -eq 0 ]; then echo "PASS fuzz ($n programs)"; else echo "FAIL fuzz: $bad mismatches"; exit 1; fi
