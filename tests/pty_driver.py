# Drives the REPL through a pseudo-terminal (test tooling only; Caelix itself has no Python dependency).
import os, pty, select, sys, time, tempfile

caelix = sys.argv[1]
home = tempfile.mkdtemp()
env = dict(os.environ, TERM="xterm", HOME=home)
env.pop("NO_COLOR", None)
pid, fd = pty.fork()
if pid == 0:
    os.execve(caelix, [caelix], env)

def read_until(token, timeout=5.0):  # token defaults to the prompt marker below
    buf = b""
    end = time.time() + timeout
    while time.time() < end:
        r, _, _ = select.select([fd], [], [], 0.1)
        if r:
            try:
                data = os.read(fd, 4096)
            except OSError:
                break
            if not data:
                break
            buf += data
            if token in buf:
                return buf
    return buf



def send(s):
    os.write(fd, s)

PROMPT = b"\x1b[K\r\x1b[4C"     # an empty prompt redraw: the REPL is waiting for input
failures = []
def check(name, cond, extra=b""):
    if not cond:
        failures.append(name + (": " + extra.decode(errors="replace") if extra else ""))

out = read_until(PROMPT)
check("banner", b"exit()" in out and b">>> " in out, out)

send(b'display "hi", 1 + 1\r')
out = read_until(PROMPT)
check("runs a statement", b"hi 2" in out, out)
check("colors keyword while typing", b"\x1b[1;36mdisplay" in out, out)
check("colors string while typing", b"\x1b[32m" in out, out)

CONT = b"\x1b[90m... "           # the dim continuation prompt (only drawn on continuation lines)
send(b"if 1 == 1\r")
out = read_until(CONT)
check("continuation prompt", b"... " in out, out)
check("indentation is pre-filled", b"\x1b[0m  \x1b[K" in out, out)
send(b'display "inside"\r')               # typed after the pre-filled indentation
read_until(CONT)
send(b"\r")                                # an empty line ends the block
out = read_until(PROMPT)
check("block runs", b"inside" in out, out)

send(b"40 + 2\r")
out = read_until(PROMPT)
check("expression value shown", b"42" in out, out)

send(b"\x1b[A\r")                     # Up arrow recalls "40 + 2"
out = read_until(PROMPT)
check("history recall", b"42" in out, out)

send(b"abc\x1b[D\x1b[DX\r")            # edit in the middle: abXc  -> undefined variable error
out = read_until(PROMPT)
check("cursor editing", b"abXc" in out or b"undefined variable" in out, out)

send(b"display 1\x03")                      # Ctrl-C discards the line
out = read_until(PROMPT)
check("ctrl-c", b"^C" in out, out)

send(b"display 5\r")
out = read_until(PROMPT)
check("still alive after ctrl-c", b"5" in out, out)

send(b"exit()\r")
time.sleep(0.3)
_, status = os.waitpid(pid, 0)
check("exit() quits with code 0", os.WIFEXITED(status) and os.WEXITSTATUS(status) == 0, str(status).encode())

hist = os.path.join(home, ".caelix_history")
check("history saved", os.path.exists(hist) and b"40 + 2" in open(hist, "rb").read())

if failures:
    print("FAIL pty:\n  " + "\n  ".join(failures))
    sys.exit(1)
print("PASS pty")
