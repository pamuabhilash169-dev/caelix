# Caelix Language Reference (3.0)

File extension `.clx`. Statements end at a newline. Blocks are made by **indentation** (see below): no `end`, no
braces, no semicolons. Comments: `// line` and `/* block */`.

## Blocks and indentation
A line that opens a block (`if`, `elif`, `else`, `while`, `for`, `repeat`, `forever`, `function`, `class`, `try`,
`catch`, `finally`) is followed by the block's lines, **indented by exactly 2 spaces more**. The block ends at the first line
that is indented less. `elif`, `else`, `catch` and `finally` go at the same indentation as their `if` / `try`.

    if x == 5
      display "Done"
    elif x > 5
      display "Over"
    else
      display "Under"

Rules (each breaks with a clear syntax error that shows the line):
- Indent with **spaces only**, **2 per level**. Tabs in indentation are an error (a tab inside a line is fine).
- Go one level deeper at a time: 2 more spaces than the block header, not 4.
- A block header must be followed by an indented line. For a deliberately empty block write `pass` on an indented line.
- No `:` after the header, and `else if` on one line is an error (write `elif`).
- Blank lines and comment-only lines may be indented any way; they never affect blocks. Line endings may be `\n` or `\r\n`.
- Inside `( )`, `[ ]` and `{ }` a statement may continue over several lines with any indentation.
- Statements after a block simply go back to the outer indentation: there is nothing to close.

## Values
`String`, `Int` (64-bit, overflow is an error), `Float`, `Bool`, `Null`, `List`, `Map` (String keys,
insertion-ordered), plus functions, classes and instances. `type(x)` returns the name (the class name for instances).
Falsy: `null`, `false`, `0`, `0.0`, `""`, `[]`, `{}`. Everything else is truthy.

## Statements
```
// every header above is followed by its block, indented 2 spaces, for example:
//   forever
//     display "Running..."
//     if done
//       stop
display a, b, c                  // print, values joined by one space (was "say" before 1.3.1)
display a, b sep = "-"           // choose the separator ("" joins them with nothing)
x = ask "Prompt: "           // read a line (String); null at end of input
n = ask (int) "Age: "       // read and convert: (int) (float) (bool) (str); a bad answer is an error
x = 5    x += 1              // = += -= *= /=   (also on items: list[0] += 1, obj.field -= 2)
age: Int = 14                // typed declaration (checked at declaration only)
if c / elif c / else         // each followed by its indented block
while c
for i in a, b                // inclusive range, Int only
for i in a, b, step          // step may be negative, never 0
for x in collection          // list items, string bytes, map keys
repeat n times
forever                      // infinite loop; leave with stop
stop    skip                 // break / continue (loops only)
pass                         // does nothing: an empty block
function f(a, b)             // body indented; use  give v  to return
class C                      // body: field = value lines and functions
class D extends C            // single inheritance; super.method(...) inside methods
try / catch e                // e is the error message (String)
use name                     // module (see below)
add list, v   add map, k, v   remove list, v   remove map, k   read "file"   fail "message"
x++    x--                   // same as x += 1 / x -= 1 (statements only)
try / finally                  // finally always runs: after success, an error, give, stop or skip
try / catch e / finally        // catch first, then finally
```

## Expressions
Precedence, low to high: `or`, `and`, `not`, comparisons (`== != < > <= >= in`, `not in`), `|`, `^`, `&`,
`<< >>`, `+ -`, `* / % $`, unary `- ~`, `**` (right-assoc; `-2 ** 2` is `-4`), then calls `f()`, indexing `x[i]`, members `x.name`.
- Bitwise `& | ^ << >> ~` work on Int only (anything else is an error). They use 64-bit two's complement, bind tighter than
  comparisons (`x & 1 == 1` means `(x & 1) == 1`), and shifts drop bits that fall off the left (no overflow error); the shift count must be 0 to 63.
  `>>` keeps the sign. Integer literals can be written `0xFF` or `0b1010`.
- `/` always gives Float. `%` is floor-modulo. `Int ** non-negative Int` stays Int.
- `+` joins text if either side is a String (`"n=" + 5`), concatenates two Lists, else adds numbers.
- `String * Int` repeats. Indexes may be negative (`list[-1]`).
- `and` / `or` / `not` yield Bool and short-circuit.
- Strings: `"..."` or `'...'`, escapes `\n \t \r \" \' \\ \{ \} \/`, the newline escape `/n/` (write `\/n/` for the literal text /n/), interpolation `"{expr}"` (only when the braces hold a valid expression; otherwise `{` is plain text, and `\{` always forces plain text).

## ask with a type
`ask "Prompt: "` returns the line as a String (`null` at end of input), exactly as before. Put a type in parentheses
right after `ask` to convert the answer before it is assigned:

    name   = ask "Enter name: "            // String (same as (str))
    age    = ask (int) "Enter age: "       // Int
    price  = ask (float) "Enter price: "   // Float
    active = ask (bool) "Active? "         // Bool
    count  = ask (int)                     // no prompt

| type | accepts (surrounding spaces ignored) | result |
|---|---|---|
| `(str)` or none | anything, kept as typed (spaces too) | String |
| `(int)` | a whole number such as `42`, `-7`, `+3` (no decimals, no hex) | Int |
| `(float)` | decimal numbers such as `3.14`, `7`, `-2.5e2` (no `nan`, `inf` or hex) | Float |
| `(bool)` | `true false yes no y n 1 0 on off`, any letter case | Bool |

Anything else raises a runtime error that quotes the bad text, for example
`ask (int): "forty" is not a whole number (for example 42 or -7)`. It can be caught with `try`/`catch`; the program
does not ask again by itself. At end of input a typed `ask` is an error (`no input available`), while the plain
`ask` still returns `null`. `(int)`, `(float)`, `(bool)` and `(str)` are only recognized as exactly one word in
parentheses directly after `ask`; `ask ("Name: ")` and `ask (prompt_text)` still mean a parenthesized prompt, and an
unknown word such as `ask (integer) "x"` is a syntax error that lists the valid types. Because of this rule, a
variable named `int`, `float`, `bool` or `str` cannot be used as a bare `ask (int)` prompt.

## Floor division
`a $ b` divides and rounds toward negative infinity: `7 $ 2` is `3`, `-7 $ 2` is `-4`, `7.5 $ 2` is `3.0`. Integers give an integer, a float
on either side gives a float. It binds like `*` and `/`, and `$=` works (`x $= 5`). `/` always gives a float, `%` is the matching remainder
(`a == (a $ b) * b + a % b`). Dividing by zero is an error, and so is `Int.min $ -1` (overflow). `//` is still a comment; `$` inside a string is plain text.

## String operations
Text is transformed with operators written like a call, the value in parentheses:

    uppercase(name)     lowercase("PAMU")     capitalize("hello world")     shred("  hello  ")
    reverse("Caelix")   ridiculous("simple")

Operators chain with `;`, applied right to left, the last one to the value: `capitalize;reverse("abc")` is `capitalize(reverse("abc"))`,
which is `Cba`. They bind like a call, so `uppercase("a") + "b"` is `"A" + "b"`. `capitalize` upper-cases only the first letter; `shred` trims;
`ridiculous` alternates case. An operator needs text and raises a catchable error otherwise (`uppercase expects a String but got Int`).

`length(x)` is an ordinary function (text, lists, maps), not an operator. If your program defines its own function with one of the operator
names, calls to it after the definition are ordinary calls; a variable with such a name is still a variable.
The older form `uppercase."text"` / `uppercase.{expr}` was removed in 3.5.0: write `uppercase("text")`.

## Scoping
Every block (`if`, loop body, function, try/catch) has its own scope. Assigning to a name that already
exists in an enclosing scope updates it; otherwise a new variable is created in the current scope.
Functions are closures. Built-in names can be shadowed but never overwritten globally.

## Classes
Fields are evaluated fresh for each instance. Methods reach the instance through `self`. If a method named
`init` exists, `C(args)` calls it. `class D extends C` inherits fields and methods (fields are set parent-first, so
children can override defaults); `super.name(args)` calls the parent's method; `is_a(x, C)` tests the class and its
ancestors. Single inheritance only.

## Built-in functions
`length(x)`, `type(x)`, `number(x)`, `string(x)`, `add`, `remove`, `keys(map)`, `has(container, item)`,
`read(path)`, `fail(message)`, `is_a(obj, Class)`, `exit([code])` / `quit([code])` (leave the program or the REPL).

## Modules
`use name` resolves, in order: built-in module; `name.clx` next to the script or in `./`;
`clx_modules/name/main.clx`; `./stdlib/name.clx`; `$CAELIX_STDLIB`; the install-time stdlib directory.
A file module's top-level variables and functions become members of the module value.

| module | contents |
|---|---|
| `math` | `sqrt pow abs floor ceil round min max sin cos tan exp log random randint`, `pi`, `e` |
| `files` | `read write append exists read_bytes write_bytes chmod` |
| `time` | `now` (Float seconds), `sleep(seconds)` |
| `system` | `exit([code])`, `getenv(name)`, `args()` (script arguments as a List), `gc()` (forces a collection, returns live object count), `run(command)` (runs a shell command, returns `{"code": exit status, "output": text printed}`), `set_depth(n)` (recursion limit, default 2000, up to the system maximum) |
| `core` | text and list utilities: `split join replace trim upper lower starts_with ends_with index_of slice chars ord chr bytes from_bytes wadd wsub wmul pad_left pad_right sort sort_by reverse pop insert sum range unique min max copy values assert` |
| `network` | TCP: `connect listen accept port send recv recv_line timeout close resolve hostname` |
| `database` | embedded tables: `open close save create_table drop_table tables insert get all find count update delete` |
| `json` | `parse(text)`, `stringify(value)` |
| `http` | `get(url)`, `post(url, body[, type])`, `request(method, url[, body[, type]])`; HTTP, and HTTPS when built with OpenSSL (`http.tls`); returns `{status, body, headers}` |
| `date` | `now today parts parts_utc make make_utc format format_utc parse parse_utc add add_utc diff diff_utc is_leap days_in_month` (details in the README) |
| `util` (stdlib file) | `clamp(x, lo, hi)` |

Details for `core`, `network` and `database` are in the README.

## Errors
Syntax errors stop the program before it runs (exit code 65). Uncaught runtime errors print the message and
source line (exit code 70). Recursion deeper than 2000 calls is a catchable error.

## Bytes
Caelix has no separate byte type: bytes are a List of Ints from 0 to 255. `core.bytes("text")` gives the UTF-8 bytes of a String,
`core.from_bytes(list)` builds a String back (a String cannot hold a 0 byte), and `files.read_bytes(path)` / `files.write_bytes(path, list)`
read and write binary files. `core.wadd`, `core.wsub` and `core.wmul` add, subtract and multiply with 64-bit wrap-around instead of an overflow error
(for hashes and checksums). `files.chmod(path, mode)` sets permissions (mode as a number, for example `493` for 0o755).

## Maps
Keys are Strings. Lookup is a scan for up to 8 entries and a hash index above that; insertion order is kept.

## Compiling
`caelix build prog.clx -o prog` makes a native executable that behaves like `caelix prog.clx` (see the README for
options). Syntax errors stop the build (exit code 65); runtime errors in the executable exit with code 70.

## Memory
Strings, lists, maps, functions, classes and instances are garbage collected (mark-and-sweep, run between
statements). Scopes captured by closures are not reclaimed.
