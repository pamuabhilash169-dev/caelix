#!/bin/sh
# Portability guard. Some libc functions are only declared when the right feature-test macro is set (for example
# realpath() on glibc needs _XOPEN_SOURCE 700 or _DEFAULT_SOURCE), but Ubuntu's gcc hides the omission at -O2 through
# its fortify headers, and Android's bionic declares everything unconditionally. So we compile every source file with
# those accidents switched off and with implicit function declarations as hard errors (as GCC 14 and clang do).
cd "$(dirname "$0")/.." || exit 1
fail=0
for cc in cc clang; do
    command -v $cc >/dev/null 2>&1 || continue
    for f in src/*.c; do
        grep -qxF "$f" FILES || continue      # leftovers of older releases are not part of the program
        out=$($cc -std=c11 -O0 -U_FORTIFY_SOURCE -D_FORTIFY_SOURCE=0 -Iinclude -Werror=implicit-function-declaration \
              -DCAELIX_STDLIB_DIR=\"x\" -DCAELIX_SDK_DIR=\"x\" '-DCAELIX_LINK_LIBS="-lm"' -fsyntax-only "$f" 2>&1)
        if [ $? -ne 0 ]; then echo "FAIL portability ($cc) $f"; echo "$out" | grep -E "error" | head -3; fail=1; fi
    done
done
[ $fail -eq 0 ] && echo "PASS portability" || exit 1
