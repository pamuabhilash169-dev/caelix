# Caelix: engines, stability, and the road to self-hosting

## The three engines

One front end (lexer, parser) and one runtime library feed three independent ways of running a program:

| Command | Engine | Pipeline |
|---|---|---|
| `caelix prog.clx` | **IR virtual machine** (default) | parse, resolve + lower to IR, optimize, run on `src/vm.c` |
| `caelix build prog.clx` | **native compiler** | the same IR, then `src/cgen.c` emits C, then the system C compiler |
| `caelix dev_ops -tree_walk_int prog.clx` | **AST tree-walking interpreter** | parse, then `eval`/`exec` over the syntax tree (`src/runtime_glue.c`) |

The tree-walker is kept on purpose, as a fully working engine and as the independent reference for the other two: it
shares nothing with them except the parser and the runtime library, so a disagreement between it and the IR engines
points at the resolver or the IR. Every test program runs on all three (`make test`), and `tests/fuzz_test.sh` compares
all three on random programs.

The IR engines share one definition of what each instruction does: both call the same runtime functions and the same
inline operations in `include/caelix.h` (`vyc_*`), so the VM and the compiled code cannot drift apart.

## Stable interfaces (what a self-hosted compiler can rely on)

1. **The language** (`docs/LANGUAGE.md`), including the scoping rule that `x = v` updates the nearest variable that
   exists at that moment.
2. **The token stream**: `caelix --tokens file.clx`, one token per line: `LINE:COL TYPE [value]`.
3. **The syntax tree**: `caelix --ast file.clx`, an indented tree: `KIND @line [name="..."] [type="..."] [value=N] [let] [op=T_..] [params=[..]]`,
   children labelled `a:`/`b:`/`c:`/`d:` or listed in order. (`tests/ast/*.tokens`, `*.ast` are the golden files.)
4. **The IR**: `docs/IR.md`; `caelix build file.clx --emit-ir`.

To check a lexer or parser written in Caelix, diff its output for every file in `tests/cases` against (2) and (3).

## Language features a self-hosted compiler needs (all present)

Bitwise operators and `0x` / `0b` literals, wrapping arithmetic (`core.wadd/wsub/wmul`), bytes and binary files
(`core.bytes`, `files.read_bytes/write_bytes`, `files.chmod`), `system.run` (invoke the C compiler/assembler), hashed maps,
a configurable recursion limit (`system.set_depth`), `let` / `mut`, `x++` as an expression.

## Roadmap to self-hosting

1. **Lexer in Caelix: DONE.** `compiler/lexer.clx` is a direct port of `src/lexer.c` (about 330 lines). Run it with
   `caelix compiler/lexer.clx file.clx`; it prints exactly what `caelix --tokens file.clx` prints, including lexical errors (message, source line,
   caret, exit status 65). `tests/lexer_test.sh` checks every `.clx` file of the project (and it was also fuzzed with 400 randomly corrupted programs,
   203 of them with lexical errors, with no difference). It runs on all three engines; compiled with `caelix build` it lexes its own source in 6 ms.
   (In `--tokens`, a float's value is printed as its source text, so the check does not depend on how a float is formatted.)
2. **Parser in Caelix: DONE.** `compiler/parse.clx` (about 800 lines) is a port of `src/parser.c`, on top of the lexer module `compiler/lex.clx`.
   `caelix compiler/parser.clx file.clx` prints exactly what `caelix --ast file.clx` prints: the same tree and, for invalid programs, the same
   error message, source line, caret and exit status. It covers expressions and precedence, every statement, classes, the string operators, string
   escapes and `{...}` interpolation (including the silent fallback to plain text), and the "did you mean" hints. `tests/parser_test.sh` checks every
   `.clx` file of the project, and it was fuzzed with 1,150 corrupted programs (line deletion/duplication/swaps, indentation changes, planted keywords
   and operators, token soup) that produced 43 different syntax-error messages, with no difference. It runs on all three engines; compiled natively it
   parses a 966-line file in 64 ms. Other compiler stages can use it as a library: `use parse`, then `parse.parse_source(file, text)` returns the tree
   (a node is a map: `kind line name tname i f op params a b c d items`).
   (In `--ast`, a float's value is printed the way Caelix displays a float, which the Caelix parser reproduces exactly.)
3. **Resolver + lowering in Caelix: DONE.** `compiler/lower.clx` (the scope analysis and lowering, a port of `src/lower.c`), `compiler/ir.clx` (the IR as
   data and its text dump) and `compiler/iropt.clx` (the optimizer, a port of `src/iropt.c`), driven by `compiler/lowerer.clx`, which also finds and
   lowers the modules a program uses, like `caelix build`. `caelix compiler/lowerer.clx file.clx` prints exactly what `caelix build file.clx --emit-ir`
   prints, and with `--no-opt` exactly `--emit-ir --no-opt`: the same frames, functions, instructions and the same register, label, frame, function and
   declaration numbers (those depend on the exact order of every allocation). `tests/lowerer_test.sh` compares both modes on every `.clx` file of the project
   (146 comparisons); the resolver was also fuzzed with 450 random scoping-heavy programs (raw and optimized) and 39 mutated-but-valid programs, with no
   difference. Mutations of the port (wrong pass-1 oracle, wrong allocation order) are caught. It runs on all three engines.
   (In the IR dump a float constant is shown the way Caelix displays a float.) It is about 70 times slower than the C lowering (1.5 s for a 29,000-line IR even
   compiled): most of the time is the allocation of a map per syntax node and per instruction, so the next speed-up is a cheaper representation. Output the IR text (`--emit-ir` format). Needs an IR text *parser* in C
   (not written yet) so the C backend can consume IR produced by Caelix code.
4. **C backend and driver in Caelix: DONE.** `compiler/cgen.clx` is a port of `src/cgen.c`; `compiler/front.clx` is the front end shared with
   `lowerer.clx`; `compiler/main.clx` is the driver (writes the C and runs `cc` with `system.run`). `tests/cgen_test.sh` compares `--emit-c`
   with `caelix build`, optimized and `--no-opt`, on every `.clx` file of the project.
   Known gap: a float literal outside the normal range (`1e400`, subnormals) is rejected, because `number()` rejects it.
5. **Stage 1 (works):** `caelix build compiler/main.clx -o caelixc1` compiles the Caelix-written compiler with the C compiler.
6. **Stage 2 (works):** `caelixc1 build compiler/main.clx -o caelixc2`. Stage 1, 2 and 3 emit byte-identical C.
7. **Native backend** (assembly or object files calling the C runtime) replaces the C backend; the IR does not change.

Known gaps before step 3: lambdas / first-class function literals, Int-keyed maps, and speed (the VM runs the benchmark in
about 1s, native in 0.25s; a compiler written in Caelix should be compiled, not interpreted).

## Stability policy

Between releases, the three engines must agree on every program; a change that makes them disagree is a bug in the
newer code. The language, the token and AST dump formats, and the IR instruction set are changed only deliberately,
with the golden files (`tests/ast`, `tests/ir`) updated in the same commit.
