# Caelix 1.0.0 (Stable)

A small, indentation-based programming language. The VM and runtime are written in C; the compiler is also written in
Caelix and compiles itself.

```
class Counter
  total = 0
  function add_up(x)
    self.total += x

c = Counter()
for i in 1, 10
  c.add_up(i)

try
  say "Sum is {c.total}"
finally
  say "done"
```

> **This is the final release. Caelix is no longer maintained.** The prebuilt packages include their own copy of
> OpenSSL 3.5.10, which will not receive security fixes. Do not rely on Caelix's HTTPS for anything sensitive.

## Install

    pip install caelix-lang==1.0.0

Prebuilt wheels need no C compiler: Linux (x86-64, ARM64) and Android/Termux (x86-64, ARM64, 32-bit ARM, Android 7+).
Elsewhere pip builds from source and needs a C compiler. Windows: use WSL.

From source (Termux: `pkg install clang make openssl`):

    make
    make test          # slow on a phone
    make install       # Termux sets PREFIX already

## Use

    caelix                          # REPL
    caelix program.clx              # run
    caelix build program.clx        # standalone executable (C compiler if present, else native)
    caelix build program.clx --native   # machine code directly, no C compiler

The C build is the fastest. The native build sits between it and the VM. Neither is as fast as C++.
The language is described in `docs/LANGUAGE.md`.

## pixels: small GUIs

```
use pixels

name = pixels.input("Your name")
out = pixels.text("")

function greet()
  out.value = "Hello {name.value}"

pixels.button("Greet", greet)
pixels.show()
```

![pixels demo](https://raw.githubusercontent.com/pamuabhilash169-dev/caelix/main/docs/pixels.png)

It opens a window of its own where it can (Linux desktop; Android with the Termux:GUI app) and otherwise the browser.
See `docs/PIXELS.md` and `examples/pixels_demo.clx`.

## Also included

Modules `math`, `files`, `time`, `date`, `system`, `json`, `http`, `core`, `network`, `database`; the `clxpm` package
manager (no public registry); syntax highlighting and editor files (`editor/`).

## What has been tested

- The test suite passes on x86-64 Linux.
- Native code on 32-bit ARM passed its tests on an Android 10 phone.
- **Never run for real:** the GTK window and the Android (Termux:GUI) window of `pixels`.

## Known limits

- A float literal outside the normal range (`1e400`) is rejected by the compiler written in Caelix (`--native`).
- Strings are bytes, map keys are strings, there are no anonymous functions, and recursion stops at 2000 calls.
- Scopes captured by closures are never freed.

History: `CHANGELOG.md`. License: `LICENSE`.
