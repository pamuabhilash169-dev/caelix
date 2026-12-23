#!/bin/sh
# End-to-end test of clxpm + `use` resolution, in a scratch directory.
ROOT=$(cd "$(dirname "$0")/.." && pwd)
T=$(mktemp -d) || exit 1
trap 'rm -rf "$T"' EXIT
cd "$T" || exit 1
fail() { echo "FAIL clxpm: $*"; exit 1; }

"$ROOT/clxpm" create greeter >/dev/null || fail create
cat > greeter/main.clx <<'V'
function shout(s)
  give s + "!"
V
mkdir app && cd app || exit 1
"$ROOT/clxpm" install ../greeter | grep -q "installed greeter 0.1.0" || fail install
printf 'use greeter\ndisplay greeter.shout("hi")\n' > main.clx
[ "$("$ROOT/caelix" main.clx)" = "hi!" ] || fail "use installed package"
"$ROOT/clxpm" list | grep -q "^greeter 0.1.0" || fail list
printf 'function shout(s)\n  give s + "!!"\n' > ../greeter/main.clx
"$ROOT/clxpm" update >/dev/null || fail update
[ "$("$ROOT/caelix" main.clx)" = "hi!!" ] || fail "update picked up changes"
"$ROOT/clxpm" remove greeter >/dev/null || fail remove
"$ROOT/caelix" main.clx >/dev/null 2>&1 && fail "package should be gone"
"$ROOT/clxpm" install ../nope >/dev/null 2>&1 && fail "bad install should fail"
"$ROOT/clxpm" create math >/dev/null 2>&1; "$ROOT/clxpm" install math >/dev/null 2>&1 && fail "reserved name accepted"

# ---- registry (file:// so no server is needed) ----
cd "$T" || exit 1
printf '{\n  "name": "greeter",\n  "version": "1.0.0"\n}\n' > greeter/caelix.json
printf 'function shout(s)\n  give s + "?"\n' > greeter/main.clx
"$ROOT/clxpm" pack greeter reg | grep -q "packed greeter 1.0.0" || fail pack
[ -f reg/greeter/latest ] && [ -f reg/greeter/1.0.0.tar.gz ] || fail "pack layout"
mkdir app2 && cd app2 || exit 1
printf 'use greeter\ndisplay greeter.shout("hi")\n' > main.clx
"$ROOT/clxpm" install greeter >/dev/null 2>&1 && fail "install without CLXPM_REGISTRY should fail"
export CLXPM_REGISTRY="file://$T/reg"
"$ROOT/clxpm" install greeter | grep -q "installed greeter 1.0.0 (registry)" || fail "registry install"
[ "$("$ROOT/caelix" main.clx)" = "hi?" ] || fail "use registry package"
"$ROOT/clxpm" list | grep -q "greeter 1.0.0  (registry" || fail "list registry"
cd "$T" && sed -i 's/1.0.0/1.1.0/' greeter/caelix.json && printf 'function shout(s)\n  give s + "??"\n' > greeter/main.clx
"$ROOT/clxpm" pack greeter reg >/dev/null || fail pack2
cd app2 || exit 1
"$ROOT/clxpm" update | grep -q "greeter 1.1.0" || fail "registry update"
[ "$("$ROOT/caelix" main.clx)" = "hi??" ] || fail "update applied"
"$ROOT/clxpm" install greeter@1.0.0 | grep -q "greeter 1.0.0" || fail "pinned install"
[ "$("$ROOT/caelix" main.clx)" = "hi?" ] || fail "pinned version applied"
"$ROOT/clxpm" install greeter@9.9.9 >/dev/null 2>&1 && fail "missing version accepted"
"$ROOT/clxpm" install nosuchpkg >/dev/null 2>&1 && fail "missing package accepted"
# tampered archive must be rejected by the checksum
echo junk >> "$T/reg/greeter/1.0.0.tar.gz"
"$ROOT/clxpm" install greeter@1.0.0 2>&1 | grep -q "checksum mismatch" || fail "checksum not enforced"
# unsafe paths must be rejected
mkdir "$T/evil" && echo 'display 1' > "$T/evil/main.clx" && printf '{"name":"evil","version":"1"}' > "$T/evil/caelix.json"
mkdir -p "$T/reg/evil"
if tar -czf "$T/reg/evil/1.tar.gz" -C "$T/evil" --transform='s,^\./,../,' . 2>/dev/null; then
    echo 1 > "$T/reg/evil/latest"
    "$ROOT/clxpm" install evil 2>&1 | grep -q "unsafe paths" || fail "path traversal not rejected"
fi
echo "PASS clxpm"
