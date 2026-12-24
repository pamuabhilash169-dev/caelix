#!/usr/bin/env python3
"""Packaging for Caelix.

`pip install <name>` compiles the C interpreter on the user's machine (needs a C compiler) and installs the commands
`caelix` and `clxpm`, plus the standard library under <prefix>/share/caelix/stdlib (found at run time relative to
the binary). The PyPI name is DIST_NAME below; the commands and the language are always called caelix / clxpm.

Environment variables read at build time:
  CC, CFLAGS, LDFLAGS   compiler and flags (as usual)
  CAELIX_TLS            auto (default: use OpenSSL if its development files are found) | 1 | 0
  CAELIX_OPENSSL        folder of a static OpenSSL (include/, lib/libssl.a, lib/libcrypto.a) to bundle (for wheels)
  CAELIX_TARGET         android when cross-compiling for Android (tools/build_android_wheel.sh)
"""
import glob
import os
import re
import shlex
import shutil
import subprocess
import sys
import sysconfig
import tempfile

from setuptools import setup
from setuptools.command.build_py import build_py
from setuptools.command.install_scripts import install_scripts
try:
    from setuptools.command.install_data import install_data
except ImportError:
    from distutils.command.install_data import install_data

try:
    from setuptools.command.bdist_wheel import bdist_wheel
except ImportError:  # older setuptools: the wheel package provides it
    from wheel.bdist_wheel import bdist_wheel

DIST_NAME = "caelix-lang"          # the name on PyPI ("caelix" itself is already taken there)
HERE = os.path.dirname(os.path.abspath(__file__))


def read_version():
    with open(os.path.join(HERE, "include", "caelix.h"), encoding="utf-8") as f:
        m = re.search(r'#define CAELIX_VERSION "([^"]+)"', f.read())
    if not m:
        raise SystemExit("cannot find CAELIX_VERSION in include/caelix.h")
    return m.group(1)


def find_compiler():
    env = os.environ.get("CC")
    if env:
        return shlex.split(env)
    for name in ("cc", "gcc", "clang"):
        path = shutil.which(name)
        if path:
            return [path]
    return None


def run(cmd):
    return subprocess.run(cmd, stdout=subprocess.PIPE, stderr=subprocess.PIPE, universal_newlines=True)


def use_tls(cc, cflags, ldflags):
    mode = os.environ.get("CAELIX_TLS", "auto").strip().lower()
    if mode in ("0", "no", "off", "false"):
        return False
    if mode in ("1", "yes", "on", "true"):
        return True
    libs = ldflags if any("ssl" in f for f in ldflags) else ["-lssl", "-lcrypto"] + ldflags
    with tempfile.TemporaryDirectory() as d:
        probe = os.path.join(HERE, "tools", "tls_probe.c")
        return run(cc + cflags + [probe, "-o", os.path.join(d, "probe")] + libs).returncode == 0


def build_binary(out_path, lib_path):
    """Compiles the interpreter (`caelix`) and the runtime library (`libcaelix.a`) that `caelix build` links
    compiled programs against."""
    if sys.platform.startswith(("win", "cygwin")):
        raise SystemExit("Caelix needs a POSIX system (Linux, macOS, Android/Termux, or WSL on Windows).")
    cc = find_compiler()
    if not cc:
        raise SystemExit("Caelix is built from C source and no C compiler was found. Install one "
                         "(Termux: pkg install clang; Debian/Ubuntu: apt install build-essential; macOS: xcode-select --install) "
                         "and run pip again.")
    cflags = ["-std=c11", "-O2", "-I" + os.path.join(HERE, "include")] + shlex.split(os.environ.get("CFLAGS", ""))
    ldflags = shlex.split(os.environ.get("LDFLAGS", ""))
    bundle = os.environ.get("CAELIX_OPENSSL")
    static_ssl = []
    if bundle:
        static_ssl = [os.path.join(bundle, "lib", n) for n in ("libssl.a", "libcrypto.a")]
        missing = [p for p in static_ssl if not os.path.isfile(p)]
        if missing:
            raise SystemExit("caelix: CAELIX_OPENSSL has no %s" % ", ".join(missing))
        cflags += ["-I" + os.path.join(bundle, "include")]
    tls = True if bundle else use_tls(cc, cflags, ldflags)
    android = os.environ.get("CAELIX_TARGET") == "android" or sysconfig.get_platform().startswith("android")
    # Android's C library has pthreads built in, and the NDK has no libpthread to link
    link_libs = ["-lm"] if android else ["-lm", "-lpthread"]
    if bundle:
        link_libs += ["-ldl"]                # OpenSSL itself goes into caelix and libcaelix.a
    elif tls and not any("ssl" in f for f in ldflags):
        link_libs = ["-lssl", "-lcrypto"] + link_libs
    # the libraries `caelix build` passes to the C compiler when it links a compiled program
    cflags += ["-DCAELIX_LINK_LIBS=\"%s\"" % " ".join(ldflags + link_libs)] + (["-DCAELIX_TLS"] if tls else [])
    print("caelix: compiling the interpreter (HTTPS %s)" % ("enabled" if tls else "disabled: OpenSSL development files not found"))
    objdir = os.path.join(os.path.dirname(out_path), "obj")
    os.makedirs(objdir, exist_ok=True)
    objects, lib_objects = [], []
    SOURCES = ["ast", "cgen", "compiler", "core", "database", "date", "dump", "edit", "error", "gc", "highlight", "http", "ir", "iropt", "lexer",
               "lower", "main", "memory", "native", "network", "parser", "runtime", "runtime_glue", "sysutil", "vm"]
    for src in [os.path.join(HERE, "src", n + ".c") for n in SOURCES]:       # explicit: leftovers of older versions are ignored
        obj = os.path.join(objdir, os.path.basename(src)[:-2] + ".o")
        cmd = cc + cflags + ["-c", src, "-o", obj]
        result = run(cmd)
        if result.returncode != 0:
            raise SystemExit("caelix: compilation failed\n$ %s\n%s" % (" ".join(shlex.quote(c) for c in cmd), result.stderr))
        objects.append(obj)
        if os.path.basename(src) not in ("main.c", "compiler.c", "cgen.c"):       # the front-ends are not part of the runtime
            lib_objects.append(obj)
    plain = cc + objects + static_ssl + ["-o", out_path] + ldflags + link_libs
    # link-time optimisation for the program only (libcaelix.a keeps ordinary objects); fall back if unsupported
    sources = [os.path.join(HERE, "src", n + ".c") for n in SOURCES]
    lto = cc + cflags + ["-flto"] + sources + static_ssl + ["-o", out_path] + ldflags + link_libs
    if os.environ.get("CAELIX_LTO") == "0" or run(lto).returncode != 0:
        result = run(plain)
        if result.returncode != 0:
            raise SystemExit("caelix: linking failed\n$ %s\n%s" % (" ".join(shlex.quote(c) for c in plain), result.stderr))
    ar = shutil.which(os.environ.get("AR", "ar")) or shutil.which("llvm-ar")
    if not ar:
        raise SystemExit("caelix: cannot find `ar` to build libcaelix.a (install binutils or LLVM tools)")
    if os.path.exists(lib_path):
        os.remove(lib_path)
    if not static_ssl:
        result = run([ar, "rcs", lib_path] + lib_objects)
    else:
        # merge OpenSSL into libcaelix.a, so programs built on the user's machine need no OpenSSL there. Only commands
        # that both GNU ar and llvm-ar (Android NDK) know: llvm-ar has no `open`.
        script = ["create " + lib_path] + ["addmod " + o for o in lib_objects] + ["addlib " + p for p in static_ssl]
        result = subprocess.run([ar, "-M"], input="\n".join(script + ["save", "end", ""]), stdout=subprocess.PIPE,
                                stderr=subprocess.PIPE, universal_newlines=True)
    if result.returncode != 0:
        raise SystemExit("caelix: building libcaelix.a failed\n%s" % result.stderr)


class build_py_with_binary(build_py):
    def run(self):
        super().run()
        base = os.path.join(self.get_finalized_command("build").build_base, "caelix-binary")
        os.makedirs(base, exist_ok=True)
        exe = os.path.join(base, "caelix")
        lib = os.path.join(base, "libcaelix.a")
        build_binary(exe, lib)
        self.distribution.caelix_binary = exe
        self.distribution.caelix_lib = lib


class install_scripts_with_binary(install_scripts):
    def run(self):
        super().run()                                   # installs clxpm (listed in scripts=)
        exe = getattr(self.distribution, "caelix_binary", None)
        if exe is None:
            self.run_command("build_py")
            exe = self.distribution.caelix_binary
        self.mkpath(self.install_dir)
        dst = os.path.join(self.install_dir, "caelix")
        self.copy_file(exe, dst)
        os.chmod(dst, 0o755)
        self.outfiles.append(dst)


class install_data_with_sdk(install_data):
    """Also installs the SDK `caelix build` needs: share/caelix/include/caelix.h and share/caelix/lib/libcaelix.a."""
    def run(self):
        if getattr(self.distribution, "caelix_lib", None) is None:
            self.run_command("build_py")
        self.data_files = list(self.data_files or [])
        self.data_files.append(("share/caelix/include", [os.path.join(HERE, "include", "caelix.h")]))
        self.data_files.append(("share/caelix/lib", [self.distribution.caelix_lib]))
        bundle = os.environ.get("CAELIX_OPENSSL")
        if bundle:
            self.data_files.append(("share/caelix/licenses", [os.path.join(bundle, "OPENSSL-LICENSE.txt")]))
        super().run()


class bdist_wheel_platform(bdist_wheel):
    """The wheel holds a compiled executable, not a Python extension: tag it py3-none-<platform>."""
    def finalize_options(self):
        super().finalize_options()
        self.root_is_pure = False

    def get_tag(self):
        _, _, plat = super().get_tag()
        return "py3", "none", plat


with open(os.path.join(HERE, "README.md"), encoding="utf-8") as f:
    LONG_DESCRIPTION = f.read()

setup(
    name=DIST_NAME,
    version=read_version(),
    description="Caelix: a small programming language written in C: interpreter, REPL and native compiler (display, ask, classes, modules).",
    long_description=LONG_DESCRIPTION,
    long_description_content_type="text/markdown",
    license="MIT",
    license_files=["LICENSE"],
    python_requires=">=3.8",
    classifiers=[
        "License :: OSI Approved :: MIT License",
        "Operating System :: POSIX",
        "Programming Language :: C",
        "Topic :: Software Development :: Interpreters",
        "Topic :: Software Development :: Compilers",
    ],
    keywords="caelix programming-language interpreter repl",
    package_dir={"": "python"},
    packages=["caelix_lang"],
    scripts=["clxpm"],
    data_files=[("share/caelix/stdlib", sorted(glob.glob("stdlib/*.clx"))),
                ("share/caelix/compiler", sorted(glob.glob("compiler/*.clx")))],
    cmdclass={
        "build_py": build_py_with_binary,
        "install_scripts": install_scripts_with_binary,
        "install_data": install_data_with_sdk,
        "bdist_wheel": bdist_wheel_platform,
    },
    zip_safe=False,
)
