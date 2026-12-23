#!/bin/sh
# Tests the http module against a local throwaway server (needs python3; skipped otherwise).
ROOT=$(cd "$(dirname "$0")/.." && pwd)
command -v python3 >/dev/null 2>&1 || { echo "SKIP http (python3 not available for the test server)"; exit 0; }
T=$(mktemp -d) || exit 1
python3 "$ROOT/tests/http_server.py" "$T/port" &
SRV=$!
trap 'kill $SRV 2>/dev/null; rm -rf "$T"' EXIT
i=0; while [ ! -s "$T/port" ] && [ $i -lt 50 ]; do sleep 0.1; i=$((i+1)); done
[ -s "$T/port" ] || { echo "SKIP http (test server did not start)"; exit 0; }
PORT=$(cat "$T/port")
cat > "$T/t.clx" <<V
use http
base = "http://127.0.0.1:$PORT"
r = http.get(base + "/hi.txt")
display r.status, r.body, r.headers["x-test"]
display http.get(base + "/missing").status
display http.get(base + "/chunked").body
display http.post(base + "/echo", "a=1", "text/x").body
display http.request("POST", base + "/echo", "zz").body
try
  http.get("ftp://example.com/")
catch e
  display e
try
  http.get("http://127.0.0.1:1/")
catch e
  display e
V
expected='200 hello yes
404
Hello, chunked world
got:text/x:a=1
got:text/plain:zz
http: URL must start with http:// or https:// (got "ftp://example.com/")
http: cannot connect to 127.0.0.1:1: Connection refused'
out=$("${CAELIX_BIN:-$ROOT/caelix}" "$T/t.clx" 2>&1)
if [ "$out" = "$expected" ]; then echo "PASS http"; else echo "FAIL http"; printf '%s\n' "$out"; exit 1; fi
