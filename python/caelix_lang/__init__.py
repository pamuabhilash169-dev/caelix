"""Caelix, a small interpreted programming language written in C.

Installing this package (pip install caelix-lang) builds the interpreter and puts two commands on your PATH:
`caelix` (run programs, start the REPL) and `clxpm` (package manager). This module only helps you find them.
"""
import os
import shutil
import sysconfig

try:
    from importlib.metadata import version as _version
    __version__ = _version("caelix-lang")
except Exception:  # pragma: no cover - metadata not available
    __version__ = "unknown"


def binary_path():
    """Full path of the installed `caelix` executable, or None if it cannot be found."""
    scripts = sysconfig.get_path("scripts")
    if scripts:
        candidate = os.path.join(scripts, "caelix")
        if os.access(candidate, os.X_OK):
            return candidate
    return shutil.which("caelix")
