"""python -m caelix_lang file.clx   (same as running the `caelix` command)"""
import os
import sys

from . import binary_path


def main():
    exe = binary_path()
    if not exe:
        sys.stderr.write("caelix_lang: the caelix executable was not found; reinstall with: pip install --force-reinstall caelix-lang\n")
        return 1
    os.execv(exe, [exe] + sys.argv[1:])


if __name__ == "__main__":
    sys.exit(main())
