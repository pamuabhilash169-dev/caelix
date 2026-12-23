# The Caelix IR

`caelix build` is a pipeline with one stable interface in the middle:

    source --parse--> AST --resolve + lower (src/lower.c)--> IR (include/ir.h) --backend (src/cgen.c)--> C --cc--> executable

The IR is what a backend consumes. A backend never sees the AST and never sees a variable *name*: every variable use
is already a slot, every jump is a label, every environment push/pop and GC root is explicit. The C backend is about
400 lines. A native-code backend, or a compiler written in Caelix, only has to implement the same small contract.

`caelix build prog.clx --emit-ir` prints the IR of a program (format below). `tests/ir/*.ir` are golden files.

## Data model

- A **program** is a list of **functions**, a list of **frames** (variable layouts), a list of **declarations**
  (the function/field/class objects that exist when the program starts) and the **modules** bundled into it.
- A **function** is a flat list of instructions. Kinds: `main`, `module`, `func`, `try-body`, `catch`, `field`
  (a class field initializer: returns a value). Every function receives one argument, its *entry environment*.
- **Registers** `rN` are virtual registers, each holding one Caelix value. They are mutable (this is not SSA).
- **Labels** `Ln` are positions in a function. Jumps stay inside one function.
- Every instruction carries its source **line**; runtime error messages use it.
- **Frames.** A frame is the set of variables of one scope: a fixed list of named slots. A slot is *unset* until it is
  assigned. At run time a frame is an `Env` whose `vals[]` are indexed by slot (see `vyc_frame_new`).
  A **variable reference** `^d.s` means: go up `d` frames from the innermost environment at that instruction, take slot `s`.
- **Environments.** The *entry environment* of a function is created by whoever runs it (the caller, using the
  function's frame). `envpush eN = frame K` creates a child frame of the current innermost one and makes it the
  innermost; `envpop eN` releases it. The trailing `; env eN` in the dump shows the innermost environment at an
  instruction (none = the entry environment).

## Scoping, and why slots are exact

In Caelix, `x = v` assigns the nearest enclosing `x` that exists *at that moment*, and creates `x` in the current scope
only if there is none. The resolver (`lower.c`) reproduces this exactly:

1. Every function, module, block, loop iteration and catch clause is a scope. A scope **declares** the variables it may
   create. A scope that declares nothing gets no frame at all.
2. Two analysis passes. Pass 1 declares every assigned name (a safe superset). Pass 2 tracks *definitely assigned*
   facts (parameters; earlier statements of the same or an enclosing scope; function/class/`use` names) and uses
   pass 1 to check that no other scope could hold the name. An assignment to a name that is definitely assigned in an
   enclosing scope cannot create a variable, so it declares nothing (this is what lets loop bodies run without a frame).
   Every variable use is annotated with the innermost scope that definitely holds it.
3. Lowering turns each use into a list of **candidates**, innermost first, ending at the scope known to hold the
   variable. `load` yields the first candidate that is set; `store` assigns the first candidate that is set, and
   when none is set creates the variable in the **first** candidate. When facts prove the first candidate is set,
   the list has one entry and no check is generated.

Because facts only grow (a slot never becomes unset while its frame lives) and are discarded at every branch, loop and
`try` boundary, a closure may rely on whatever was definitely assigned at its definition point.

## Instructions

`d`, `a`, `b`, `c` are registers; `^d.s` is a slot reference; `s` a string; `#n` a per-function id.

| Group | Instruction | Meaning |
|---|---|---|
| constants | `cint d, n` `cflt d, x` `cstr d, "s"` `cbool d, b` `cnull d` `mov d, a` | |
| variables | `load d, "x" [^0.1 ^2.0] (+dyn) (+cur)` | first set candidate; `+dyn`: otherwise look `x` up by name (built-ins); `+cur`: reading the current value for `x += 1` |
| | `loaddyn d, "x"` | look `x` up by name through the whole chain (class field initializers) |
| | `store "x", a [^0.1 ^1.3]` | the assignment rule above |
| | `set ^d.s, a` | define: the slot gets `a` (parameters, loop variables, typed variables, `use`) |
| | `typed d, a as T for "x"` | check/convert `a` for a variable declared `x: T` |
| operators | `bin d, a <op> b` `un d, <op> a` `truthy d, a` `strop d, "name" a` | `<op>` is a Caelix operator token |
| data | `list d` `listadd d, a` `map d` `mapset d, "k", a` | `list`/`map` leave the new object rooted until the matching `rootrestore` |
| | `index d, a[b]` `setindex a[b], c` `member d, a.name` `setmember a.name, b` `super d, super.name` | |
| strings | `bufbegin #n` `buflit #n, "s"` `bufval #n, a` `bufend d, #n` | string interpolation, built piece by piece |
| io | `ask d, [prompt a \| noprompt] [as T]` `dspbegin #n, k parts` `dsppart #n[i], a` `dspend #n [, sep a]` | `display` |
| calls | `call d, a(args...)` | |
| defs | `deffunc ^d.s, decl N` `defclass ^d.s, decl N [extends P]` `use ^d.s, "mod"` | closures capture the innermost environment |
| control | `label` `jmp L` `br a, Lt, Lf` | `br` tests truthiness |
| | `setret a` `return none\|give\|stop\|skip` | `give` = value set by `setret`; `stop`/`skip` leave the function when no loop is open |
| | `try d, body fN, catch fM` | runs function `fN` in the current frame; on error, `fM`; `d` = the signal it returned |
| | `brsig d, give Lg, stop Ls, skip Lk` | dispatch on that signal; `none` falls through |
| loops | `rngchk a, b, step c` `rngtest d, i=a limit=b step=c` `rngstep a += c, else L` | `for i in a, b[, step]` |
| | `iterchk a, len d` `iternext d, a at b len c, end L` | `for x in collection` |
| | `repchk a` | `repeat a times` |
| scopes, GC | `envpush eN = frame K` `envpop eN` | |
| | `rootmark mN` `rootpush a` `rootrestore mN` | a value that lives only in a register across a call must be rooted |
| | `safepoint` | statement boundary: the only place a collection may start |
| fields | `retv a` | return value of a field initializer |

### Control signals

`try` bodies and catch clauses are separate functions so that the error handling (`setjmp`/`longjmp`) behaves exactly
as in the interpreter. A `give`, `stop` or `skip` inside one returns a signal; `brsig` in the parent routes it.

### GC rule

A collection can start only at a `safepoint`, and a safepoint is reached only through a call. So the lowering roots a
register only when a call can happen while it is live (`rootmark`/`rootpush`/`rootrestore` around calls, around a
binary operation whose right operand contains a call, around list/map literals). A backend that keeps registers in
machine registers or on a stack must keep these roots visible to the collector.

## Writing a backend

1. Walk `IrProgram.fns`; for each function emit code for its instructions.
2. Create frames with `vyc_frame_new(parent, &frame)` at `envpush`; release with `env_release` at `envpop`.
3. Implement each instruction with the matching `vyc_*` / `rt_*` function of the runtime (`include/caelix.h`); `cgen.c` is the
   reference for the exact call each instruction makes.
4. Build the declarations (`vyc_decl_func`, `vyc_decl_field`, `vyc_decl_class`) and register modules before running `main`.

`ir_verify` checks that a program is well formed (registers in range, labels defined and unique, valid function and
declaration ids, candidates present). `caelix build` runs it on every build.

## Known deviation from the interpreter

`x += 1` where `x` exists only as a built-in cannot create a local variable; it raises an error. (A built-in is a
function, so this program already fails in the interpreter in practice.)

## What is deliberately not done yet

- Blocks that declare variables get their own frame, even when no closure can capture it. A later IR pass can place
  such variables in the enclosing frame (slot sharing; `unset` is reserved for it).
- Values are still dynamically typed. Type-specialised instructions (`addi`, unboxed integers) belong in a later pass.
- One IR text format is printed; it is not parsed back yet. A parser would let a Caelix-written front end feed the C backend.

## Who consumes the IR

- **`src/vm.c`** interprets the instruction array directly (`caelix prog.clx`, the REPL, and `use` of modules at run time).
- **`src/cgen.c`** turns it into C (`caelix build`).

Both call the same runtime functions and the same inline operations in `include/caelix.h`, so an instruction means the same
thing in both. `src/iropt.c` cleans the IR before either sees it (`--no-opt` / `CAELIX_NO_OPT=1` disables it).
The AST tree-walking interpreter (`caelix dev_ops -tree_walk_int`) does not use the IR at all.
