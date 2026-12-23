#!/bin/sh
# caelix --highlight must never change the text, must color keywords, and must obey NO_COLOR.
ROOT=$(cd "$(dirname "$0")/.." && pwd)
CAELIX=${CAELIX_BIN:-$ROOT/caelix}
ESC=$(printf '\033')
T=$(mktemp -d) || exit 1
trap 'rm -rf "$T"' EXIT
fail() { echo "FAIL highlight: $*"; exit 1; }
n=0
for f in "$ROOT"/tests/cases/*.clx "$ROOT"/examples/*.clx "$ROOT"/stdlib/*.clx; do
    "$CAELIX" --highlight "$f" > "$T/out" || fail "crashed on $f"
    sed "s/$ESC\[[0-9;]*m//g" "$T/out" > "$T/stripped"
    cmp -s "$T/stripped" "$f" || fail "text changed for $f"
    n=$((n+1))
done
printf 'if x\ndisplay "a {b} {c: 1}" // hi\n' > "$T/s.clx"
out=$("$CAELIX" --highlight "$T/s.clx")
case "$out" in *"${ESC}[35mif${ESC}[0m"*) ;; *) fail "keyword 'if' not colored";; esac
case "$out" in *"${ESC}[1;36mdisplay${ESC}[0m"*) ;; *) fail "'display' not colored";; esac
case "$out" in *"${ESC}[1;33m{b}${ESC}[0m"*) ;; *) fail "interpolation {b} not marked";; esac
case "$out" in *"${ESC}[1;33m{c: 1}"*) fail "{c: 1} is literal text, not interpolation";; esac
case "$out" in *"${ESC}[90m// hi${ESC}[0m"*) ;; *) fail "comment not gray";; esac
printf 'display uppercase(name), "a/n/b" sep = "-"\nreverse = 1\n' > "$T/s2.clx"
out=$("$CAELIX" --highlight "$T/s2.clx")
case "$out" in *"${ESC}[36muppercase${ESC}[0m"*) ;; *) fail "string operation word not colored";; esac
case "$out" in *"${ESC}[35msep${ESC}[0m"*) ;; *) fail "'sep' not colored as a keyword";; esac
case "$out" in *"${ESC}[1;35m/n/${ESC}[0m"*) ;; *) fail "/n/ not marked as an escape";; esac
case "$out" in *"${ESC}[36mreverse${ESC}[0m"*) fail "plain variable 'reverse' must not be colored as an operation";; esac
printf 'age = ask (int) "Age: "\nx = ask (name)\n' > "$T/s3.clx"
out=$("$CAELIX" --highlight "$T/s3.clx")
case "$out" in *"${ESC}[1;36mask${ESC}[0m (${ESC}[93mint${ESC}[0m)"*) ;; *) fail "the type in 'ask (int)' not colored: $out";; esac
case "$out" in *"${ESC}[93mname"*) fail "'(name)' is a prompt expression, not a type";; esac
plain=$(NO_COLOR=1 "$CAELIX" --highlight "$T/s.clx")
case "$plain" in *"$ESC"*) fail "NO_COLOR still produced escape codes";; esac
echo "PASS highlight ($n files)"
