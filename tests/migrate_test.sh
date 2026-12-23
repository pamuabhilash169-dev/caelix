#!/bin/sh
# tools/migrate_to_indent.py must turn an old 'end'-style program into one that prints exactly the same output
# (tests/migrate/old_style.out was produced by the last interpreter that still used 'end').
ROOT=$(cd "$(dirname "$0")/.." && pwd)
CAELIX=${CAELIX_BIN:-$ROOT/caelix}
command -v python3 >/dev/null 2>&1 || { echo "SKIP migrate (python3 not available)"; exit 0; }
T=$(mktemp -d) || exit 1
trap 'rm -rf "$T"' EXIT
python3 "$ROOT/tools/migrate_to_indent.py" "$ROOT/tests/migrate/old_style.clx" > "$T/new.clx" || { echo "FAIL migrate: tool crashed"; exit 1; }
if grep -qE '^[[:space:]]*(end|loop)[[:space:]]*$|else if' "$T/new.clx"; then echo "FAIL migrate: old keywords left behind"; cat "$T/new.clx"; exit 1; fi
"$CAELIX" "$T/new.clx" > "$T/out.txt" 2>&1
if cmp -s "$T/out.txt" "$ROOT/tests/migrate/old_style.out"; then echo "PASS migrate"; else echo "FAIL migrate: output differs"; diff "$T/out.txt" "$ROOT/tests/migrate/old_style.out"; exit 1; fi
# converting an already-converted file must change nothing
python3 "$ROOT/tools/migrate_to_indent.py" "$T/new.clx" > "$T/again.clx"
cmp -s "$T/new.clx" "$T/again.clx" || { echo "FAIL migrate: not idempotent"; diff "$T/new.clx" "$T/again.clx" | head; exit 1; }
echo "PASS migrate_idempotent"
