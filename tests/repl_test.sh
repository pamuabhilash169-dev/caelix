#!/bin/sh
# Pipes input into the REPL and checks stdout.
cd "$(dirname "$0")/.." || exit 1
out=$(printf 'x = 5\nx * 2\nfunction f(a)\n  give a + 1\n\nf(x)\nif x > 1\n  display "big"\n\n[1, "a"]\n' | ./caelix 2>&1)
expected='10
6
big
[1, "a"]'
if [ "$out" = "$expected" ]; then echo "PASS repl"; else echo "FAIL repl"; printf '%s\n' "$out"; exit 1; fi
out=$(printf 'nope\n1 + 1\n' | ./caelix 2>&1)
case "$out" in *"undefined variable 'nope'"*2) echo "PASS repl_recovers";; *) echo "FAIL repl_recovers"; printf '%s\n' "$out"; exit 1;; esac

out=$(printf 'display 1\nexit()\ndisplay 2\n' | ./caelix 2>&1)
[ "$out" = "1" ] || { echo "FAIL repl_exit"; printf '%s\n' "$out"; exit 1; }
out=$(printf 'display 1\nexit\ndisplay 2\n' | ./caelix 2>&1)
[ "$out" = "1" ] || { echo "FAIL repl_exit_bare"; printf '%s\n' "$out"; exit 1; }
printf 'quit()\n' | ./caelix; [ $? -eq 0 ] || { echo "FAIL repl_quit"; exit 1; }
printf 'exit(3)\n' | ./caelix; [ $? -eq 3 ] || { echo "FAIL repl_exit_code"; exit 1; }
echo "PASS repl_exit"

out=$(printf 'n = ask (int) "N: "\n41\nn + 1\nok = ask (bool)\nmaybe\nn\n' | ./caelix 2>&1)
case "$out" in *"N: "*) ;; *) echo "FAIL repl_ask_prompt"; printf '%s\n' "$out"; exit 1;; esac
case "$out" in *"42"*) ;; *) echo "FAIL repl_ask_int"; printf '%s\n' "$out"; exit 1;; esac
case "$out" in *'ask (bool): "maybe" is not a valid yes/no answer'*) ;; *) echo "FAIL repl_ask_error"; printf '%s\n' "$out"; exit 1;; esac
case "$out" in *"41"*) ;; *) echo "FAIL repl_survives_ask_error"; printf '%s\n' "$out"; exit 1;; esac
echo "PASS repl_ask"

out=$(printf 'x = 1\nx + 1\nif x == 1\n  display "block"\n\nexit()\n' | ./caelix -u -p 2>&1)
case "$out" in *">>> "*"... "*"block"*) ;; *) echo "FAIL repl_prompts_flag"; printf '%s\n' "$out"; exit 1;; esac
printf 'x + 1\n' | ./caelix 2>&1 | grep -q ">>>" && { echo "FAIL repl_no_prompts_without_flag"; exit 1; }
printf 'use system\ndisplay system.args()\n' > caelix_args_$$.clx
[ "$(./caelix -p -u caelix_args_$$.clx a b 2>&1)" = '["a", "b"]' ] || { echo "FAIL flags_before_script"; rm -f caelix_args_$$.clx; exit 1; }
rm -f caelix_args_$$.clx
echo "PASS repl_flags"
