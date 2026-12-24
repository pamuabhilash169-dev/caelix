#!/bin/sh
# Checks the source folder before `make test`. FILES lists what this release ships in the folders that builds and tests
# read with wildcards; anything else there is a leftover of an older release (unzipped over it) and breaks the tests.
#   (no option) check    --prune: move leftovers to stale-files/    --write: rewrite FILES (maintainers)
cd "$(dirname "$0")/.." || exit 1
export LC_ALL=C
list() {
    find src include compiler stdlib tests examples tools bench -type f ! -name '*.o' ! -name 'caelix_test.*' ! -name '*.pyc' | sort
}
if [ "$1" = "--write" ]; then list > FILES; echo "FILES: $(wc -l < FILES) entries"; exit 0; fi
[ -f FILES ] || { echo "check: FILES is missing; extract the release again into a new folder"; exit 1; }

stale=$(list | while IFS= read -r f; do grep -qxF "$f" FILES || printf '%s\n' "$f"; done)
if [ "$1" = "--prune" ]; then
    [ -n "$stale" ] || { echo "nothing to prune"; exit 0; }
    printf '%s\n' "$stale" | while IFS= read -r f; do
        mkdir -p "stale-files/$(dirname "$f")" && mv "$f" "stale-files/$f" && echo "moved $f"
    done
    exit 0
fi
if [ -n "$stale" ]; then
    echo "These files are not part of this release (left over from an older one, or newly added):"
    printf '%s\n' "$stale" | sed 's/^/  /'
    echo "Run 'make prune' to move them to stale-files/. If you added them yourself, run 'make manifest'."
    exit 1
fi
if [ -e caelix ] && ! ./caelix --version >/dev/null 2>&1; then
    echo "./caelix exists but cannot run. Android shared storage (~/storage, /sdcard) does not allow programs to run:"
    echo "copy the folder into Termux's own home, then:  make clean && make"
    exit 1
fi
echo "PASS source tree"
