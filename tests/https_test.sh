#!/bin/sh
# HTTPS client test against local TLS servers with generated certificates.
# Needs: a Caelix built with TLS, python3, and the openssl command. Skipped otherwise.
ROOT=$(cd "$(dirname "$0")/.." && pwd)
CAELIX=${CAELIX_BIN:-$ROOT/caelix}
command -v python3 >/dev/null 2>&1 || { echo "SKIP https (python3 not available for the test server)"; exit 0; }
command -v openssl >/dev/null 2>&1 || { echo "SKIP https (openssl command not available to make certificates)"; exit 0; }
T=$(mktemp -d) || exit 1
PIDS=""
trap 'for p in $PIDS; do kill $p 2>/dev/null; done; rm -rf "$T"' EXIT
fail() { echo "FAIL https: $*"; exit 1; }

echo 'use http
display http.tls' > "$T/probe.clx"
[ "$("$CAELIX" "$T/probe.clx")" = "true" ] || { echo "SKIP https (this Caelix build has no TLS)"; exit 0; }

mkcert() {  # mkcert <name> <subjectAltName>
    openssl req -x509 -newkey rsa:2048 -nodes -days 2 -subj "/CN=$1" -addext "subjectAltName=$2" \
        -keyout "$T/$1.key" -out "$T/$1.pem" >/dev/null 2>&1 || fail "could not generate a certificate"
}
mkcert localhost "DNS:localhost,IP:127.0.0.1"
mkcert other.test "DNS:other.test"

start() {   # start <cert-name> <portfile>
    python3 "$ROOT/tests/https_server.py" "$T/$1.pem" "$T/$1.key" "$T/$2" &
    PIDS="$PIDS $!"
    i=0; while [ ! -s "$T/$2" ] && [ $i -lt 50 ]; do sleep 0.1; i=$((i+1)); done
    [ -s "$T/$2" ] || fail "test server did not start"
}
start localhost port1
start other.test port2
P1=$(cat "$T/port1"); P2=$(cat "$T/port2")

run() {  # run <env-assignments...> -- script
    env "$@" "$CAELIX" "$T/t.clx" 2>&1
}

# 1. certificate not trusted -> rejected with an explanation
echo "use http
try
  http.get(\"https://localhost:$P1/hi\")
catch e
  display e" > "$T/t.clx"
out=$(run X=1)
case "$out" in *"certificate for 'localhost' was rejected"*"SSL_CERT_FILE"*) ;; *) fail "untrusted certificate was not rejected: $out";; esac

# 2. trusted certificate: hostname and IP address both verify; chunked works over TLS
echo "use http
r = http.get(\"https://localhost:$P1/hi\")
display r.status, r.body, r.headers[\"content-length\"]
display http.get(\"https://127.0.0.1:$P1/hi\").body
display http.get(\"https://localhost:$P1/chunked\").body
display http.get(\"https://localhost:$P1/nope\").status" > "$T/t.clx"
out=$(run SSL_CERT_FILE="$T/localhost.pem")
[ "$out" = "200 secure hello 12
secure hello
secure chunks
404" ] || fail "trusted request: $out"

# 3. valid certificate for the wrong name -> hostname mismatch is caught
echo "use http
try
  http.get(\"https://localhost:$P2/hi\")
catch e
  display e" > "$T/t.clx"
out=$(run SSL_CERT_FILE="$T/other.test.pem")
case "$out" in *"was rejected"*"mismatch"*) ;; *) fail "hostname mismatch not caught: $out";; esac

# 4. plain http:// to a TLS port fails cleanly, https:// to a closed port reports the connection
echo "use http
for u in [\"http://127.0.0.1:$P1/hi\", \"https://127.0.0.1:1/\"]
  try
    http.get(u)
  catch e
    display e" > "$T/t.clx"
out=$(run SSL_CERT_FILE="$T/localhost.pem")
case "$out" in *"cannot connect to 127.0.0.1:1"*) ;; *) fail "closed port: $out";; esac

echo "PASS https"
