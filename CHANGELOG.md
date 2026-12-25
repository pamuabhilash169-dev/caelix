# Changelog

## Caelix 1.0.0 Stable (final release)
The first release marked stable. It follows 3.16.0 (the numbering starts again) and contains everything below.
No further releases are planned.

## 3.16.0
- `pixels` opens its own window on Android through Termux:GUI (`pip install termuxgui`), else the browser.

## 3.15.0
- `pixels` opens its own window on a Linux desktop: GTK (WebKit) if installed, else a Chromium app window, else the browser.

## 3.14.0
- `use pixels`: GUIs in the browser (text, buttons, inputs, checkbox, slider, select, canvas, rows, timers). See
  `docs/PIXELS.md` and `examples/pixels_demo.clx`.
- `network.accept` flushes printed output before it waits.

## 3.13.0
- `caelix` is built with link-time optimisation (not `libcaelix.a`). With gcc on x86-64, function-heavy programs run about
  10-25% faster on the VM and in native builds. `make LTO=0` (or `CAELIX_LTO=0` for pip) turns it off.
- `bench/`: benchmarks; `sh bench/run.sh` times them on the VM, a native build and a C build.

## 3.12.0
- Native builds do integer add, subtract and comparisons, constants, local variables, branches and counting loops directly in
  machine code (x86-64, ARM64, ARMv7). On x86-64 an integer loop is about twice as fast as before. Everything else still
  calls the runtime. `CAELIX_NO_INLINE=1 caelix build ...` turns this off.
- CI also runs the native tests on 32-bit ARM under QEMU.

## 3.11.0
- `finally`: runs after `try`/`catch` however they end; `catch` is optional when `finally` is there. An error that was not
  caught is raised again afterwards. `give`, `stop` or `skip` inside `finally` takes over. Works in the VM, tree-walker,
  C builds and native builds. `finally` is now a reserved word.

## 3.10.0
- Wheels include HTTPS: OpenSSL 3.5.10 (Apache-2.0 licence) is built into `caelix` and `libcaelix.a`. A new OpenSSL security
  release needs new wheels. Certificates are also looked up in the usual Linux, Termux and Android places.
- A 32-bit ARM Android wheel, built with the NDK (`tools/build_android_wheel.sh`).

## 3.9.0
- The native backend supports 32-bit ARM (ARMv7), for example Termux on Android Go phones. Test it with
  `sh tests/native_test.sh` on the device; CI does not run it. Prebuilt wheels do not cover 32-bit ARM yet.

## 3.8.1
- `make test` stops at once, with the list, when the folder holds files of an older release (stale test cases made it report
  failures); `make prune` moves them aside. It also explains a `caelix` that cannot run (Android shared storage).
- 32-bit processors: `--native` says it is not supported instead of failing inside the compiler, and its test is skipped.

## 3.8.0
- **Native backend** (`caelix build --native`, `compiler/native.clx`): x86-64 and ARM64 machine code with no C compiler. It is used
  automatically when no C compiler is found. Speed is about that of the VM; the C backend is still the faster build. ARM64 is checked in CI only.
- **The C backend and compiler driver written in Caelix** (`compiler/cgen.clx`, `front.clx`, `main.clx`); stage 1, 2 and 3 emit identical C.
- **Prebuilt wheels** are built by `.github/workflows/wheels.yml` (Linux and Android, x86-64 and ARM64). They are built without HTTPS.

## 3.7.0
- **The resolver, lowering, IR and optimizer written in Caelix** (step 3 of self-hosting): `compiler/lower.clx`, `compiler/ir.clx`, `compiler/iropt.clx` and the tool
  `compiler/lowerer.clx`, which prints exactly what `caelix build FILE --emit-ir [--no-opt]` prints. New test: `tests/lowerer_test.sh`. The IR dump shows a float
  constant the way Caelix displays a float.

## 3.6.0
- **`compiler/parse.clx`: the Caelix parser, written in Caelix** (step 2 of self-hosting), with the tool `compiler/parser.clx`: it prints the same tree as
  `caelix --ast` and reports syntax errors identically. The lexer became a module (`compiler/lex.clx`) that both use; `lexer.clx` is now a thin tool on top of it.
  New tests: `tests/parser_test.sh`. `--ast` prints a float's value the way Caelix displays it.

## 3.5.0
- **Removed the old string-operator form** `uppercase."text"` / `uppercase.{expr}` (and `uppercase.reverse."x"`). Use `uppercase("text")`; chain with `;`.
  A program that still uses the old form gets a message saying so. `length(x)` is unchanged (an ordinary function).
- `lexer.clx`: the Caelix lexer, written in Caelix (step 1 of self-hosting; see docs/SELFHOST.md).

## 3.4.0
- **String operators in call form:** `uppercase(name)`, `lowercase(...)`, `capitalize(...)`, `reverse(...)` (also `shred`, `ridiculous`) take their value in
  parentheses, and chain with `;`: `capitalize;reverse("abc")` is `Cba` (right to left). They are the same `strop` IR instruction as the dot forms
  (`uppercase."x"`), so the VM, the native compiler and the tree-walker all get them. `length(x)` stays an ordinary function. A program's own
  function with one of these names, defined earlier, still wins (existing programs keep working).
- **Floor division `$`** (and `$=`): rounds toward negative infinity, ints stay ints; `//` remains a comment. New tokens `T_DOLLAR`, `T_DOLLAR_EQ`, `T_SEMI`.
- **x86 Linux build fix:** `sysutil.c` used `realpath()` with only `_POSIX_C_SOURCE`, which glibc does not accept for it (it needs `_XOPEN_SOURCE 700` or
  `_DEFAULT_SOURCE`); Ubuntu's gcc hid it at `-O2` through its fortify headers and Android's bionic declares it unconditionally, so it only failed on
  other Linux toolchains. Fixed, and `tests/portability_test.sh` compiles every file with that masking off and implicit declarations as errors.

## 3.3.0 (compiler, phase 1)
- **Three independent engines, one front end.** `caelix prog.clx` now lowers the program to the IR and runs it on a new **IR virtual machine**
  (`src/vm.c`); `caelix build` compiles the same IR; `caelix dev_ops -tree_walk_int prog.clx` keeps the original AST tree-walking
  interpreter (also available interactively). The VM and the compiled code share one definition of each instruction (the `vyc_*` runtime
  functions and inline operations), and the VM is about 25% faster than the tree-walker. All suites run on all three engines.
- **Language:** `say` is accepted everywhere `display` is; type names are case-insensitive (`x: Int`, `x: int`, `x: INT`, `Str`/`str` for String,
  also `ask (Int)`); `x++` / `x--` work inside expressions (the value is the old one); `let x = 5` declares a read-only variable (`mut x = 5` is just
  `x = 5`); `let`, `mut` and `say` are now keywords.
- **IR:** an optimizer (`src/iropt.c`: unreachable code, jumps to the next instruction, unused labels, dead definitions, repeated safepoints),
  `--no-opt` / `CAELIX_NO_OPT=1` to disable it; the REPL runs on the IR too (its top-level scope persists and grows).
- **Self-hosting preparation:** `caelix --tokens` and `caelix --ast` print stable dumps (golden-tested), `docs/SELFHOST.md` describes the engines,
  the stable interfaces and the roadmap.
- **The compiler is now a pipeline with an IR:** AST, then a resolver and lowering (`src/lower.c`), then an intermediate
  representation (`include/ir.h`, `src/ir.c`, documented in `docs/IR.md`), then a backend (`src/cgen.c`, which emits C).
  The backend sees no AST and no variable names. `caelix build prog.clx --emit-ir` prints the IR. This is the interface a
  native-code backend, or a compiler written in Caelix, will target.
- **Variables are resolved to slots at compile time.** Every use becomes `(frames up, slot)`; no name lookups at run time.
  The resolver reproduces Caelix's dynamic assignment rule exactly (see docs/IR.md): flow-sensitive "definitely assigned"
  facts decide where a block really needs a frame and where checks can be dropped.
- Compiled call frames are slot arrays (`vyc_frame_new`, `V_UNSET` marks an unassigned slot); name lookups still work on them
  (class parents, error suggestions, module exports).
- Tests: `tests/ir_test.sh` (every test program must lower to verified IR; golden IR files in `tests/ir`),
  `tests/fuzz_test.sh` (random scoping-heavy programs must behave identically interpreted and compiled), and
  `52_resolver_edge_cases` (dynamic-scoping corner cases). Speed: the benchmark below went from 0.5s to 0.2s.
- **Bitwise operators** `& | ^ << >> ~` (Int only, Python precedence), and `0x` / `0b` integer literals.
- **Bytes and binary files:** `core.bytes`, `core.from_bytes`, `files.read_bytes`, `files.write_bytes`, `files.chmod`; wrapping arithmetic
  `core.wadd`, `core.wsub`, `core.wmul`.
- **`system.run(cmd)`** (returns `{code, output}`) and **`system.set_depth(n)`** (recursion limit). Programs now run on a large stack and the
  interpreter checks real stack use, so very deep recursion ends with a catchable "stack overflow" error instead of a crash.
- **Maps** with more than 8 entries use a hash index (lookups were a linear scan).
- **Speed:** scopes are cheaper (inline storage for the first 6 variables, recycled, hashed names), so the interpreter is about 30% faster.
  Compiled programs also skip scopes that cannot be observed, use inline Int/Float arithmetic and comparisons, and skip GC rooting that cannot matter:
  fib(32) plus a 10M-iteration loop: 2.0s with the first compiler build, 0.5s with these, 0.2s with slot-resolved variables.
- **Termux/Android:** with a POSIX rule `TZ` (for example `EST5EDT,M3.2.0,M11.1.0`), Android's libc picks the wrong offset for times before its first
  daylight-saving change (the epoch showed 20:00 instead of 19:00). `date.c` now computes such times 28k years later, where the calendar repeats
  exactly, and shifts them back. Named zones and an unset `TZ` still use the system's data.
- Build: `-lpthread` is added (the big stack runs on a thread).
- **`caelix build prog.clx -o prog` produces a native executable.** The compiler (`src/compiler.c`) walks the same AST
  as the interpreter and emits C, then runs the system C compiler and links `libcaelix.a`, the runtime (values, GC,
  strings, lists, maps, classes, modules, errors). The program runs with no interpreter and no source file needed.
- Compiled programs behave exactly like interpreted ones: same evaluation order, GC rooting, scoping, error messages,
  line numbers and exit codes (65 syntax error at build time, 70 uncaught runtime error). `use` of built-in modules,
  stdlib and your own `.clx` modules found at build time is bundled; `system.args()` receives the program's arguments.
- `--emit-c` prints the generated C; `--keep-c` keeps it; `CC`, `CAELIX_CFLAGS` and `CAELIX_SDK` choose the compiler,
  extra flags and the SDK folder.
- New runtime API for generated code (`vyc_*` in `include/caelix.h`, implemented in `interpreter.c` on top of the same helpers
  the interpreter uses). The statement-result type `Sig` moved to the header. The interpreter itself is unchanged.
- Build: `make` now also produces `libcaelix.a`; `make install` and `pip install` install `include/caelix.h` and
  `lib/libcaelix.a` under `share/caelix/` so `caelix build` works from an installed copy. `vy_exe_dir` moved to `src/sysutil.c`.
- Tests: `tests/compile_test.sh` builds every `tests/cases/*.clx` natively and requires the same output as the interpreter
  (also run with GC stress); new case `49_control_flow_matrix` covers stop/skip/give across try/catch, closures and `super`.
  `tests/pip_test.sh` also compiles a program with the installed copy.
- Not yet: the generated code still uses dynamic values and name-based scopes. Slot-resolved variables and typed fast paths are the next step.

## 3.0.0 (breaking: new block syntax)
- Blocks are made by indentation: no `end`. Exactly 2 spaces per level, spaces only (tabs in indentation are an error).
- `loop` is now `forever`. New `pass` statement for empty blocks. `else if` stays an error (use `elif`).
- Ranges are unchanged: `for i in 1, 5` and `for i in 0, 100, 5`. `++` / `--`, strings and everything else are unchanged.
- The REPL ends a block at an empty line, pre-fills the indentation, and Backspace removes 2 spaces of indentation at a time.
- Clear errors for the old habits: leftover `end`, `loop`, `else if`, a trailing `:`, `1..3`, missing or wrong indentation.
- `tools/migrate_to_indent.py` converts old programs (verified on this project's own test suite); it leaves new-style files alone.
- Highlighting (REPL, `--highlight`, nano, vim, VS Code) updated for the new keywords.
- New interpreter options `-u` / `--unbuffered` and `-p` / `--prompts` (output flushed immediately, prompts printed on piped input).
- Tests: 14 new programs for indentation rules and errors, migration test, REPL and terminal-session tests updated.

## 2.1.0
- Installable with pip: `pip install caelix-lang` builds the C interpreter and installs `caelix` and `clxpm`
  (`setup.py`, `pyproject.toml`, `MANIFEST.in`, helper module `caelix_lang`). Works from a source package or a wheel.
- The binary now finds its standard library at `<its folder>/../share/caelix/stdlib`, so installs work from any
  prefix or virtual environment without environment variables.
- Added an MIT `LICENSE` (copyright holder is a placeholder: "The Caelix authors"; edit it to your name).
- New test `tests/pip_test.sh`.

## 2.0.0
- Renamed from Veyra to Caelix: command `caelix`, package manager `clxpm`, file extension `.clx`, and all related
  folder, file and environment-variable names (table in the README). No language changes; version 2.0.0 marks the
  breaking rename. Entries below describe the same project under its earlier name, Veyra.

## 1.4.0
- `ask (int|float|bool|str) "prompt"`: optional type cast with clear, catchable conversion errors. Plain `ask` unchanged.
- Highlighting for the type word in the REPL, `--highlight`, nano, vim and VS Code.

## 1.3.1
- `say` renamed to `display` (same behavior; `say` now gives a "renamed" hint). All tests, examples, docs and editor files updated.
- String operations: `uppercase.{x}`, `lowercase."X"`, `capitalize`, `shred`, `reverse`, `length`, `ridiculous`.
- `display a, b sep = "-"` custom separator.
- `/n/` newline escape inside strings (`\/n/` for the literal text); `\n` still works.

## 1.3.0
- HTTPS in the `http` module (OpenSSL, optional at build time; certificate and host-name verification; `http.tls`).
- `date` module: parts, make, format, parse, add, diff (local and `_utc` variants), calendar-aware.
- Inheritance: `class D extends C`, `super.method()`, `is_a(obj, Class)`.
- `in` / `not in` operators and `x++` / `x--` statements.
- Error hints: missing commas, words from other languages, keyword typos, "did you mean" for names, keys, fields.
- Fixed: `make test` now actually runs the highlight, pty and time-zone tests.

## 1.2.0
- REPL line editor with live syntax highlighting, history (`~/.caelix_history`), cursor editing and colored results.
- `exit()` / `quit()` (also bare `exit`) leave the REPL; `exit(code)` also works in scripts.
- `caelix --highlight file.clx`; `NO_COLOR` is honored.
- Editor support files for nano, vim and VS Code in `editor/`.
- New tests: highlight (text is never altered), pty-driven REPL session, REPL exit.

## 1.1.0
- New modules: `core` (text/list utilities), `network` (TCP sockets), `database` (embedded JSON-file tables).
- `system.args()` returns the script's command-line arguments.
- `examples/todo.clx`; tests for all new modules (also under GC stress and AddressSanitizer).

## 1.0.1
- `else if` now works as a synonym for `elif`.
- A `{` in a string is literal unless its contents parse as an expression, so JSON-like text needs no `\{`.

## 1.0.0
- Garbage collector (mark-and-sweep; stress-tested; `system.gc()`, `CAELIX_GC_STRESS`, `CAELIX_GC_STATS`).
- `http` module (plain HTTP client: get, post, request).
- CLXPM registry support: `clxpm install name[@version]`, `clxpm pack`, `$CLXPM_REGISTRY` (http/https/file), checksum
  verification and unsafe-path rejection; `clxpm update` follows the registry.

## 0.9.0
- CLXPM: `clxpm create | install | remove | update | list` for local package directories; `use` finds `clx_modules/`.
- `make install` / `make uninstall` (installs `caelix`, `clxpm`, stdlib; honors `PREFIX` and `DESTDIR`).
- Documentation: `docs/LANGUAGE.md`.

## 0.5.0
- REPL, source-line error snippets, `json` module.

## 0.4.0
- Classes, `use`, try/catch, modules, typed declarations.

## 0.1 to 0.3
- Lexer, parser, expressions, conditions, all loop forms, functions, lists, maps, interpolation.
