#!/bin/sh
# Builds the source package, installs it with pip into a fresh virtual environment (as a user would) and
# uses the installed commands from an unrelated directory. Also builds and installs a wheel.
# Needs python3 with setuptools, wheel and venv; skipped otherwise. No network is used.
ROOT=$(cd "$(dirname "$0")/.." && pwd)
command -v python3 >/dev/null 2>&1 || { echo "SKIP pip (python3 not available)"; exit 0; }
python3 -c "import setuptools, wheel, venv, ensurepip" 2>/dev/null || { echo "SKIP pip (needs python3 with setuptools, wheel and venv)"; exit 0; }
T=$(mktemp -d) || exit 1
trap 'rm -rf "$T"' EXIT
fail() { echo "FAIL pip: $*"; [ -f "$T/pip.log" ] && tail -15 "$T/pip.log"; exit 1; }

cp -R "$ROOT" "$T/src" || fail "copy"
rm -rf "$T/src/build" "$T/src/dist" "$T/src/caelix" "$T/src"/python/*.egg-info "$T/src"/src/*.o
(cd "$T/src" && python3 setup.py -q sdist --dist-dir "$T/dist" >/dev/null 2>&1) || fail "building the source package"
SDIST=$(ls "$T"/dist/*.tar.gz 2>/dev/null | head -n 1)
[ -n "$SDIST" ] || fail "no source package produced"

python3 -m venv --system-site-packages "$T/v1" >/dev/null 2>&1 || { echo "SKIP pip (cannot create a virtual environment)"; exit 0; }
"$T/v1/bin/pip" install --no-index --no-build-isolation -q "$SDIST" >"$T/pip.log" 2>&1 || fail "pip install of the source package"

mkdir "$T/work" && cd "$T/work" || exit 1
printf 'use util\nuse math\ndisplay util.clamp(99, 0, 10), math.sqrt(16)\nname = ask\ndisplay uppercase(name)\n' > t.clx
out=$(echo pamu | env -u CAELIX_STDLIB "$T/v1/bin/caelix" t.clx 2>&1)
[ "$out" = "10 4.0
PAMU" ] || fail "installed caelix did not run the program correctly: $out"
"$T/v1/bin/caelix" --version | grep -q "^Caelix " || fail "caelix --version"
# the installed SDK lets `caelix build` produce a native executable that runs on its own
echo pamu | env -u CAELIX_STDLIB "$T/v1/bin/caelix" build t.clx -o "$T/t_native" >"$T/build.log" 2>&1 || { cat "$T/build.log"; fail "caelix build with the installed copy"; }
out=$(echo pamu | env -u CAELIX_STDLIB "$T/t_native" 2>&1)
[ "$out" = "10 4.0
PAMU" ] || fail "natively compiled program printed the wrong output: $out"
"$T/v1/bin/clxpm" help | grep -q "Caelix Package Manager" || fail "clxpm help"
"$T/v1/bin/python" -m caelix_lang --version | grep -q "^Caelix " || fail "python -m caelix_lang"
"$T/v1/bin/python" -c "import caelix_lang; assert caelix_lang.binary_path()" || fail "caelix_lang.binary_path()"

# wheel
(cd "$T/src" && python3 setup.py -q bdist_wheel --dist-dir "$T/wheels" >/dev/null 2>&1) || fail "building the wheel"
WHEEL=$(ls "$T"/wheels/*.whl 2>/dev/null | head -n 1)
case "$WHEEL" in *-py3-none-*) ;; *) fail "wheel is not tagged py3-none-<platform>: $WHEEL";; esac
python3 -m venv --system-site-packages "$T/v2" >/dev/null 2>&1
"$T/v2/bin/pip" install --no-index -q "$WHEEL" >"$T/pip.log" 2>&1 || fail "pip install of the wheel"
"$T/v2/bin/caelix" --version | grep -q "^Caelix " || fail "wheel: caelix --version"
"$T/v2/bin/caelix" build t.clx -o "$T/t_native2" >"$T/build.log" 2>&1 || { cat "$T/build.log"; fail "wheel: caelix build"; }
[ "$(echo pamu | "$T/t_native2" 2>&1)" = "10 4.0
PAMU" ] || fail "wheel: natively compiled program printed the wrong output"
"$T/v2/bin/pip" uninstall -y -q caelix-lang >/dev/null 2>&1
[ ! -e "$T/v2/bin/caelix" ] || fail "uninstall left the caelix command behind"
echo "PASS pip"
