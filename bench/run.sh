#!/bin/sh
# Times each benchmark (best of 5, in ms) on the VM, a --native build and a C build.
cd "$(dirname "$0")/.." || exit 1
tmp=$(mktemp -d); trap 'rm -rf "$tmp"' EXIT
best() { for k in 1 2 3 4 5; do s=$(date +%s%N); "$@" >/dev/null; echo $(( ($(date +%s%N) - s) / 1000000 )); done | sort -n | head -1; }
printf '%-10s %8s %8s %8s\n' bench vm native c
for f in bench/*.clx; do
    ./caelix build "$f" --native -o "$tmp/n" || exit 1
    CAELIX_SDK=. ./caelix build "$f" -o "$tmp/c" || exit 1
    printf '%-10s %8s %8s %8s\n' "$(basename "$f" .clx)" "$(best ./caelix "$f")" "$(best "$tmp/n")" "$(best "$tmp/c")"
done
