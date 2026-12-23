#!/bin/sh
# REPL line-editor test through a pseudo-terminal (needs python3; skipped otherwise).
ROOT=$(cd "$(dirname "$0")/.." && pwd)
command -v python3 >/dev/null 2>&1 || { echo "SKIP pty (python3 not available)"; exit 0; }
python3 -c "import pty" 2>/dev/null || { echo "SKIP pty (no pty module)"; exit 0; }
python3 "$ROOT/tests/pty_driver.py" "${CAELIX_BIN:-$ROOT/caelix}"
