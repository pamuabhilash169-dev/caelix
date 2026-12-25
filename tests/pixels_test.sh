#!/bin/sh
# drives a pixels program over its local server, as the browser would
cd "$(dirname "$0")/.." || exit 1
command -v python3 >/dev/null || { echo "SKIP pixels (no python3)"; exit 0; }
tmp=$(mktemp -d); pid=""; trap '[ -n "$pid" ] && kill $pid 2>/dev/null; rm -rf "$tmp"' EXIT
PIXELS_NO_OPEN=1 PIXELS_SECRET=testkey ./caelix examples/pixels_demo.clx > "$tmp/out" 2>&1 & pid=$!
python3 - "$tmp/out" <<'P' || { cat "$tmp/out"; exit 1; }
import sys, time, json, re, urllib.request, urllib.error
for _ in range(100):
    m = re.search(r'open (\S+)', open(sys.argv[1]).read())
    if m: break
    time.sleep(0.1)
url = m.group(1)
page = urllib.request.urlopen(url, timeout=10).read().decode()
assert '<div id="app">' in page and 'function draw' in page and '\\{' not in page
def send(i, values={}, args=[]):
    d = json.dumps({"id": i, "args": args, "values": values}).encode()
    return json.load(urllib.request.urlopen(url + 'event', d, timeout=10))
s = send(0)
flat = []
for w in s["widgets"]:
    flat += [w] + w["items"]
ids = {w["label"] or w["kind"]: w["id"] for w in flat}
s = send(ids["Greet"], {str(ids["Your name"]): "Zoë {x}", str(ids["Shout"]): True})
assert any(w["value"] == "HELLO ZOË {X}!" or w["value"] == "HELLO ZOë {X}!" for w in s["widgets"]), s
s = send(ids["canvas"], {}, [10, 20])
assert [w for w in s["widgets"] if w["kind"] == "canvas"][0]["ops"][0][:3] == ["circle", 10, 20], s
try:
    urllib.request.urlopen(url.replace('testkey', 'wrong'), timeout=10); raise SystemExit("wrong address accepted")
except urllib.error.HTTPError as e:
    assert e.code == 404
assert s["error"] == ""
P
echo "PASS pixels"
