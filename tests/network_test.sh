#!/bin/sh
# Starts a Caelix TCP server and a Caelix client on loopback and checks the exchange.
ROOT=$(cd "$(dirname "$0")/.." && pwd)
CAELIX=${CAELIX_BIN:-$ROOT/caelix}
T=$(mktemp -d) || exit 1
SRV=""
trap '[ -n "$SRV" ] && kill $SRV 2>/dev/null; rm -rf "$T"' EXIT
fail() { echo "FAIL network: $*"; [ -f "$T/server.err" ] && cat "$T/server.err"; exit 1; }

cat > "$T/server.clx" <<'V'
use network
use files
use system
srv = network.listen(0, "127.0.0.1")
network.timeout(srv, 15)
files.write(system.getenv("PORTFILE"), string(network.port(srv)))
conn = network.accept(srv)
line = network.recv_line(conn)
network.send(conn, "echo: " + line + "\n")
network.send(conn, "second line\n")
network.close(conn)
network.close(srv)
V

cat > "$T/client.clx" <<'V'
use network
use files
use system
port = number(files.read(system.getenv("PORTFILE")))
c = network.connect("127.0.0.1", port)
display network.send(c, "hello world\n")
display network.recv_line(c)
display network.recv_line(c)
display network.recv_line(c)
network.close(c)
try
  network.send(c, "x")
catch e
  display e
try
  network.connect("127.0.0.1", 1)
catch e
  display e
display network.resolve("127.0.0.1"), type(network.hostname())
V

PORTFILE="$T/port" "$CAELIX" "$T/server.clx" 2> "$T/server.err" &
SRV=$!
i=0; while [ ! -s "$T/port" ] && [ $i -lt 50 ]; do sleep 0.1; i=$((i+1)); done
[ -s "$T/port" ] || fail "server did not start"

expected='12
echo: hello world
second line
null
network: invalid or closed socket handle
network: cannot connect to 127.0.0.1:1: Connection refused
127.0.0.1 String'
out=$(PORTFILE="$T/port" "$CAELIX" "$T/client.clx" 2>&1)
[ "$out" = "$expected" ] || { echo "FAIL network"; printf '%s\n' "$out"; exit 1; }
wait $SRV 2>/dev/null; SRV=""
echo "PASS network"
