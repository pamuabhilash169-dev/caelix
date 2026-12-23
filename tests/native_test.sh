#!/bin/sh
# `caelix build --native` (machine code made by compiler/native.clx, no C compiler) must behave like the VM.
cd "$(dirname "$0")/.." || exit 1
CAELIX=$PWD/caelix
tmp=$(mktemp -d); trap 'rm -rf "$tmp"' EXIT
pass=0; fail=0
echo 'say 1' > "$tmp/probe.clx"
"$CAELIX" build "$tmp/probe.clx" --native -o "$tmp/probe" > "$tmp/probe.txt" 2>&1
if [ $? -eq 69 ]; then echo "SKIP native (no native backend for this processor)"; exit 0; fi
for f in tests/cases/*.clx; do
    # each side runs in its own copy of the project: some programs write files
    rm -rf "$tmp/a" "$tmp/b"; cp -r . "$tmp/a"; cp -r . "$tmp/b"
    "$CAELIX" build "$f" --native -o "$tmp/prog" > "$tmp/build.txt" 2>&1; rc_b=$?
    if [ $rc_b -ne 0 ]; then            # a program that does not parse must fail with the VM's message
        "$CAELIX" "$f" < /dev/null > "$tmp/vm.txt" 2>&1; rc_v=$?
        if cmp -s "$tmp/vm.txt" "$tmp/build.txt" && [ $rc_v -eq $rc_b ]; then pass=$((pass+1))
        else fail=$((fail+1)); echo "FAIL native build $f (exit $rc_v vs $rc_b)"; diff "$tmp/vm.txt" "$tmp/build.txt" | head -6; fi
        continue
    fi
    (cd "$tmp/a" && timeout 60 "$CAELIX" "$f" < /dev/null > "$tmp/vm.txt" 2>&1); rc_v=$?
    (cd "$tmp/b" && timeout 60 "$tmp/prog" < /dev/null > "$tmp/nat.txt" 2>&1); rc_n=$?
    if cmp -s "$tmp/vm.txt" "$tmp/nat.txt" && [ $rc_v -eq $rc_n ]; then pass=$((pass+1))
    else fail=$((fail+1)); echo "FAIL native $f (exit $rc_v vs $rc_n)"; diff "$tmp/vm.txt" "$tmp/nat.txt" | head -6; fi
done
[ $fail -eq 0 ] && echo "PASS native ($pass programs)" || { echo "native: $fail differ"; exit 1; }
