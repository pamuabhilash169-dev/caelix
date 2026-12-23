#!/bin/sh
# Local-time behavior in a time zone with daylight saving (US Eastern, as a POSIX TZ rule).
ROOT=$(cd "$(dirname "$0")/.." && pwd)
CAELIX=${CAELIX_BIN:-$ROOT/caelix}
T=$(mktemp -d) || exit 1
trap 'rm -rf "$T"' EXIT
cat > "$T/t.clx" <<'V'
use date
display date.format(0, "%Y-%m-%d %H:%M")
a = date.make(2024, 3, 9, 12, 0)
b = date.add(a, "days", 1)
display date.format(b, "%F %H:%M"), date.diff(a, b, "hours")
display date.format(date.add(a, "hours", 24), "%F %H:%M")
try
  date.make(2024, 3, 10, 2, 30)
catch e
  display e
display date.format(date.make(2024, 7, 1, 9, 0), "%H:%M"), date.parts(date.make(2024, 7, 1, 9, 0)).hour
V
expected='1969-12-31 19:00
2024-03-10 12:00 23.0
2024-03-10 13:00
date.make: that local time does not exist (daylight-saving gap)
09:00 9'
out=$(TZ='EST5EDT,M3.2.0,M11.1.0' "$CAELIX" "$T/t.clx" 2>&1)
if [ "$out" = "$expected" ]; then echo "PASS date_tz"; else echo "FAIL date_tz"; printf '%s\n' "$out"; exit 1; fi
