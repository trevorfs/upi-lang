# Upi language specification

This document describes Upi as implemented on the current tree
(`VERSION` 1.1.2). The reference implementation is the native interpreter in
[`native/upi.c`](../native/upi.c). The self-hosted compiler in
[`selfhost/compiler.upi`](../selfhost/compiler.upi) compiles the
same language to C, with the differences listed at the end.
[`docs/LANGUAGE.md`](LANGUAGE.md) is the shorter tutorial-style
reference; this file is the formal one.

## Compatibility contract (v1.0)

Upi 1.0 freezes the core syntax and the observable behavior of
unannotated programs. After 1.0:

- A program that ran on 1.0 keeps running on later 1.x releases.
- Core sentence forms (`let`, `show`, `to` / `give`, `when`,
  loops, lists, records, JSON, files, `try` / `otherwise`, `use`)
  keep their meaning.
- Optional type annotations stay optional. Unannotated programs
  keep dynamic behavior.
- New standard-library helpers may be added. Existing documented
  forms are not removed in 1.x.
- Backends may gain speed or diagnostics. They may not change the
  printed result of a conforming 1.0 program.

When the implementation and this spec disagree, the implementation
and the test suite win, and the spec must be updated in the same
change. `tests/59-v1-frozen.upi` and `tests/v1_compat.sh` lock the
core results across the native VM, `--tree`, `upi build`, the
self-hosted compiler, and the playground.

A conforming native program is a sequence of source lines accepted
by the loader, tokenizer, and parser in `native/upi.c`, then
executed by the bytecode VM (default) or the `--tree` executor.
Those two engines must produce identical stdout, stderr, and exit
status.

## 1. Source files and lexical structure

### 1.1 Files and lines

A program is UTF-8 text, conventionally in a `.upi` file. Lines are
separated by `\n`; a trailing `\r` is stripped. Source lines and the number of lines grow with the program; allocation
failure is `out of memory`.

With no file argument, the native binary reads the program from
standard input.

### 1.2 Indentation and blocks

Each line's indent is the leading whitespace, counting a space as 1
and a tab as 4. Blocks are determined only by that indent number:

- A statement that opens a block (`when`, `otherwise`, `while`,
  `repeat`, `for each`, `to`, `try`) is followed by a body whose
  lines have a strictly greater indent.
- The body ends at the first later non-blank line whose indent is
  less than or equal to the opening line's indent.
- Blank lines and comment-only lines never start or end a block.
- An unexpected indent (deeper than the current block, with no
  opener) is a syntax error.

`upi check` warns when a line uses tab indentation, trailing
spaces, or an indent that is not a multiple of 4. Those are style
warnings, not parse errors: the parser accepts any consistent
indent depth.

### 1.3 Comments

`#` starts a comment that runs to the end of the line. `#` inside a
string is ordinary text. A line whose first non-whitespace
character is `#` is a comment line.

### 1.4 Tokens

After indent is removed, a line is tokenized left to right.
Whitespace between tokens is ignored.

| Kind | Form |
| --- | --- |
| Number | See §1.6 |
| String | `"..."` with escapes, see §1.6 |
| Identifier | `[A-Za-z_][A-Za-z0-9_]*`, at most 63 characters |
| Operators | `+` `-` `*` `/` `%` `>` `<` `==` `!=` `>=` `<=` |
| Punctuation | `(` `)` `,` `:` |

Any other character is a syntax error (`unexpected character`).
An unterminated string is a syntax error. A name longer than 63
characters is an error. A line may contain at most 512 tokens.

### 1.5 Identifiers, reserved words, and contextual words

Identifiers are case-sensitive.

**Reserved words** cannot be used as variable, parameter, or
function names:

```
let show ask when otherwise repeat while to give
true false for exit global try break continue use serve wait
```

**Contextual words** are keywords only when they fill that role.
Otherwise they are ordinary names (`let then be 1`, `let length be 7`,
`let text be "hello"`):

- Connectors: `be`, `then`, `times`, `each`, `in`, `with`, `from`,
  `by`, `many`, `of`, `to` (the preposition in `add … to` is the
  reserved statement word `to` only at the start of a line)
- Boolean operators: `and`, `or`, `not`
- Builtins and constructors: `length`, `first`, `last`, `item`,
  `list`, `empty`, `record`, `field`, `fields`, `uppercase`,
  `lowercase`, `trim`, `split`, `join`, `replace`, `contains`,
  `starts`, `ends`, `matches`, `find`, `extract`, `parse`, `json`, `http`, `read`, `file`,
  `arguments`, `now`, `today`, `date`, `moment`, `time`, `year`,
  `month`, `day`, `hour`, `minute`, `second`, `weekday`,
  `timestamp`, `number`, `text`, `substring`, `byte`, `nothing`
- Duration units: `second(s)`, `minute(s)`, `hour(s)`, `day(s)`,
  `week(s)`

`true` and `false` are reserved literals, not contextual names.
`wait` is reserved.

A line that is not a statement must start with a word. The parser
reports `cannot understand '<word>'` for an unknown leading word.

### 1.6 Literals

**Numbers.** A number starts with a digit, or with `.` followed by
a digit. The token is parsed with C `strtod`, so decimals and
exponents (`1.5`, `1e3`) are accepted. A non-finite or overflowing
literal is `number too large`. An *integer* literal (no `.` or
exponent) whose value is greater than 9007199254740991 (2^53 − 1)
is `number too large to represent exactly`. Decimal and exponent
literals keep IEEE-754 double semantics.

**Strings.** A string is delimited by `"`. Inside a string, `\`
starts an escape: `\n` is newline, `\t` is tab, and `\` followed by
any other character yields that character (`\"` is a quote, `\\` is
a backslash). There is no `\u` escape in source. A source string is
bounded by the line length.

**Booleans.** `true` is the number `1`. `false` is the number `0`.

**Nothing.** `nothing` is the null value (JSON `null`).

## 2. Types and values

Every runtime value has one of these kinds:

| Kind | Examples | Display (`show`) |
| --- | --- | --- |
| Number | `0`, `1.5`, `true` | decimal text |
| Text | `"hello"` | the characters, unquoted |
| List | `list of 10 and 20`, `empty list` | JSON-like, spaced |
| Record | `record with name "lopan"`, `empty record` | JSON-like, spaced |
| Nothing | `nothing` | `nothing` |
| Date/time | `date "2026-12-28"`, `now` | `YYYY-MM-DD HH:MM:SS UTC` |

Lists, records, and runtime text grow until memory is exhausted.
Allocation failure is `out of memory`, never silent truncation.

### 2.1 Truthiness

Used by `when`, `while`, `not`, `and`, and `or`:

| Value | Truthy? |
| --- | --- |
| number `0` | no |
| any other number | yes |
| empty text `""` | no |
| non-empty text | yes |
| empty list or empty record | no |
| non-empty list or record | yes |
| `nothing` | no |
| any date/time | yes |

### 2.2 Equality and order

`==` and `!=` compare values of the same kind. Two `nothing` values
are equal. Records compare equal when they have the same fields and
values, regardless of field order. Lists compare item by item.
A date/time equals only another date/time with the same instant.

`<`, `>`, `<=`, `>=` order two numbers, or two texts (byte
`strcmp`), or two date/times. Ordering lists, records, or
`nothing` is an error. Comparing text with a number is an error.
Comparing a date/time with another kind is an error.

### 2.3 Arithmetic and concatenation

`+` `-` `*` `/` `%` on two numbers produce a number. Integer
results beyond 2^53 − 1 are `number too large to represent exactly`.
Division or remainder by zero is `division by zero`. `%` uses C
`fmod`.

`+` also concatenates:

- text `+` any value, or any value `+` text: both sides become
  display text and join
- list `+` list: a new list of the items
- record `+` record: a new record; the right side wins on a shared
  field name

Adding a single value to a list or record is an error. Adding two
date/times is an error. Date/time `+` or `-` a number treats the
number as seconds. Date/time `-` date/time yields seconds.

Unary `-` and `+` apply only to numbers.

### 2.4 Copy-on-write

Assignment, argument passing, and `give` share list and record
storage. The first mutation of a shared list or record copies it,
so changing one variable never changes another. Observable
semantics are value semantics.

### 2.5 Coercion

There is no implicit conversion between text and numbers in
arithmetic or comparison. Explicit conversions:

- `number of text` parses text as a number (leading/trailing
  whitespace allowed). A number argument is returned unchanged.
  Invalid text is an error.
- `text of value` converts any value to its display text
  (`nothing` becomes `"nothing"`).

`ask name` reads one line from standard input. If the whole line
parses as a number, the variable becomes that number; otherwise it
becomes the text of the line.

## 3. Expressions and operator precedence

Parsing an expression has no side effects. Calls, file I/O, and
HTTP happen only when the expression is evaluated.

### 3.1 Precedence (loosest to tightest)

```
or_expr         := and_expr ('or' and_expr)*
and_expr        := not_expr ('and' not_expr)*
not_expr        := 'not' not_expr | comparison
comparison      := additive (comp_op additive)*
additive        := multiplicative (('+' | '-') multiplicative)*
multiplicative  := unary (('*' | '/' | '%') unary)*
unary           := ('-' | '+') unary | postfix
postfix         := primary [duration_unit]
primary         := number | string | '(' expr ')' | literal_word
                 | builtin_phrase | call | name
```

`comp_op` is `==`, `!=`, `>`, `<`, `>=`, `<=`, `contains`,
`starts with`, or `ends with`.

Consequences, matching the current parser and tests:

- `show 2 + 1 > 10` prints `0` (comparison is looser than `+`).
- `and` binds tighter than `or`: `true or false and false` is
  `true or (false and false)`.
- Comparisons bind tighter than `not`: `not 1 == 0` means
  `not (1 == 0)` and prints `1`. `(not 1) == 0` prints `0`.
- `not` is right-associative: `not not 0` is allowed.
- `*` `/` `%` bind tighter than `+` `-`. Unary minus binds tighter
  than `*`: `3 * -2` is `-6`.
- Binary `-` is left-associative: `10 - 2 - 3` is `5`.
- Comparisons chain left to right: `1 < 2 < 3` is `(1 < 2) < 3`.
- `and` and `or` short-circuit. `0 and 1 / 0` prints `0` and does
  not divide. `1 or 1 / 0` prints `1`.
- Mixing `and` and `or` without parentheses is legal;
  `upi check` warns.

A duration unit after a primary multiplies it by seconds:
`7 days` is `604800`, `2 hours` is `7200`. Singular and plural
both work.

### 3.2 Calls

A function must already be known from the program's function
headers (headers are collected before bodies are parsed). Call
syntax is unambiguous:

| Arity | Forms |
| --- | --- |
| 0 | `tick` or `tick()` |
| 1 | `greet "lopan"` or `greet("lopan")` |
| 2 or more | parentheses only: `add(2, 3)` |

The old sentence form `add 2 and 3` is a syntax error with line and
column: `function 'add' needs parentheses for its arguments, like
add(...)`. It is never treated as a boolean `and`.

Inside parentheses, arguments are full expressions separated by
commas. A 1-argument sentence call takes a *call argument*: a
leading `not` is allowed (`assert_false name and not condition`
is not this form; `show not 1` is a `show` of a `not` expression).
A 1-argument sentence call argument stops at additive precedence
unless parenthesized, so comparisons in a sentence argument need
parentheses or a parenthesized call.

A variadic function (`to total many numbers:`) may be called with
zero extra arguments (`total`), one sentence argument (`total 5`),
or a parenthesized list (`total(1, 2, 3)`). Several sentence
arguments (`total 1 and 2`) are an error; use parentheses.

At most 64 arguments per call. Too few or too many arguments is an
error. A function that falls off the end without `give` returns
`0`.

### 3.3 Builtin phrases

Builtins are phrases, not ordinary calls. When the phrase is not
present, the word is a name.

**Lists and records**

- `empty list`, `empty record`
- `list of a and b and c` — items are call arguments; `and`
  separates them
- `record with name "lopan" and age 30` — keys are bare words or
  strings; values are call arguments
- `length of x`, `first of x`, `last of x`, `item i of x`
- `fields of record`, `field key of record`
- `length of record` is the field count
- indexes are 1-based; out of range is an error

**Text**

- `uppercase of t`, `lowercase of t`, `trim t`
- `t contains u`, `t starts with u`, `t ends with u`
- `replace a with b in t`
- `split t by sep`, `join list with sep`
- `substring of t from a to b` — 1-based, inclusive
- `byte i of t` — byte/character code of text `t` at 1-based index `i`
- `number of t`, `text of v`

**Regex** (same dialect on native, `--tree`, self-host, and playground)

- `text matches pattern` — `1` if `pattern` matches the whole text, else `0`
- `find pattern in text` — first match text, or `nothing`
- `find all pattern in text` — list of non-overlapping match texts
- `extract pattern from text` — `nothing`, or a record with `match` and `groups` (unmatched groups are `nothing`)
- `replace matching pattern with replacement in text` — `$0`..`$9` insert groups, `$$` is a literal `$`

The dialect is byte-oriented on the native runtime (`.` is one byte, classes are bytes) and UTF-16 code-unit-oriented in the playground JavaScript engine. Patterns support literals, `.` (not newline), `^`, `$`, `*`, `+`, `?`, `{n}`, `{n,}`, `{n,m}`, `|`, capturing `()`, `[abc]` / `[^abc]` / `[a-z]`, and escapes `\n \t \r \d \D \w \W \s \S` plus escaped punctuation. There are no backreferences or lookaheads. An invalid pattern is a clear error. At most 9 capturing groups.

**JSON**

- `parse json text`
- `json of value` — compact JSON; `nothing` writes as `null`;
  date/times write as `"YYYY-MM-DDTHH:MM:SSZ"`

JSON objects become records, arrays become lists, `true`/`false`
become `1`/`0`, `null` becomes `nothing`. Invalid JSON is an error
with the character position. JSON nesting is limited to 64.

**Files**

- `read file path`
- `read lines from file path`
- `file path exists` — `1` or `0`

**Dates and times** (always UTC, whole seconds, years 0001–9999)

- `date "YYYY-MM-DD"`, `moment "YYYY-MM-DD HH:MM:SS"` (also
  `HH:MM` and `YYYY-MM-DDTHH:MM:SSZ`)
- `now`, `today`
- `year of t`, `month of t`, `day of t`, `hour of t`, `minute of t`,
  `second of t`, `weekday of t`, `month name of t`
- `date of t` (`YYYY-MM-DD` text), `time of t` (`HH:MM:SS` text)
- `timestamp of t`, `moment at timestamp n`
- `days between a and b` (also `hours`, `minutes`, `seconds`,
  `weeks`)
- Invalid calendar dates such as `2026-02-30` are errors, never
  rolled into the next month

**HTTP** (native only)

- `http get url`
- `http get url with headers record`
- `http post url with body`
- `http post url with body and headers record`
- `http post json url with value`

The result is a record with `status`, `ok` (`1` for 200–299),
`body`, and `headers` (lowercased names). A non-2xx status is a
normal result. Query strings (`/path?x=1` and `?x=1` with no path)
are sent to the server. A caller `Accept` or `User-Agent` header
replaces the default. Redirects (301, 302, 303, 307, 308) are
followed at most 5 times. `Authorization` is not forwarded to a
different host.
A redirect from `https://` to `http://` is refused. Requests longer
than 10 seconds are errors. Response bodies grow with the reply, up
to the HTTP safety cap in §7.

- `http get all urls` — `urls` is a list of text URLs. The result is
  a list of response records, in the same order. The requests run
  concurrently.
- `start http get url` — starts a GET and gives a task record.
- `finish task` — waits for that task and gives the response record.

HTTPS requires a TLS build (`-DUPI_WITH_TLS`). TLS 1.2 or newer is
required. The server certificate is always verified against the
system CA store (or the PEM file in `UPI_CA_FILE`) and must match
the host name. There is no insecure mode. A build without TLS
rejects `https://` with a clear error and never downgrades to
`http://`.

**GPU** (CUDA when present, CPU fallback)

- `gpu available` — `1` when a CUDA device is usable, else `0`
- `gpu info` — record with `available`, `backend`, `name`,
  `memory_mb`, `major`, `minor`
- `gpu add a and b`, `gpu multiply a and b` — element-wise
  arithmetic on flat lists of numbers of equal length
- `gpu dot a and b`, `gpu sum a` — reductions to one number
- `gpu relu a` — element-wise `max(0, x)`
- `gpu matmul a and b` — product of two lists of row lists

Call-style aliases `gpu_available()`, `gpu_info()`,
`gpu_add(a, b)`, `gpu_mul(a, b)`, `gpu_dot(a, b)`, `gpu_sum(a)`,
`gpu_relu(a)`, and `gpu_matmul(a, b)` mean the same phrases.
Arithmetic is float32. Without a CUDA GPU, or below the size
threshold where transfer overhead dominates, the same phrases
compute on the CPU. `UPI_GPU=1` forces the GPU path when a device
is present; `UPI_GPU=0` forces the CPU path. See
[GPU.md](GPU.md).

**Other**

- `arguments` — list of text arguments after the program file
  (empty when the program is read from stdin or run in the
  playground)

## 4. Statements

One statement per line. Extra words after a complete statement are
`unexpected extra words at end of line`.

### 4.1 Variables

```
let name be expr
let name as TYPE be expr
global name be expr
global name as TYPE be expr
ask name
ask name as TYPE
```

Optional type annotations use `as TYPE`. Unannotated names stay
fully dynamic. Annotated bindings are checked statically after
parse, including by `upi check`. A mismatch or unknown type is an
error with file, line, and column.

`let` assigns in the current scope. Inside a function, writes are
local unless the name was declared `global`. A function reads its
own locals first, then module (top-level) variables and globals.
It never reads a caller's locals. Parameters shadow globals of the
same name.

There are no closures. A function defined at top level sees module
scope only. Nested function definitions are rejected by the
self-hosted compiler; the native interpreter treats a nested `to`
as a statement in the enclosing body and still registers a global
function header.

An unknown name is a runtime error in the native interpreter
(`unknown name '…'`). `upi check` does not catch unknown names.

### 4.2 Output and control

```
show expr then expr then expr
when expr:
    ...
otherwise when expr:
    ...
otherwise:
    ...
while expr:
    ...
repeat expr times:
    ...
for each name in expr:
    ...
break
continue
```

`show` prints each value, separated by spaces, then a newline.

`when` / `otherwise when` / `otherwise` is an if / else-if / else
chain. `otherwise` without a matching `when` is an error.

`repeat` needs a whole number ≥ 0. `while` has no hidden iteration
cap. `for each` walks list items or record field names; any other
kind is `for each needs a list or a record`. The sequence is
snapshotted, so mutating the source during the loop does not change
the remaining iterations.

`break` leaves the innermost loop. `continue` starts its next
iteration. Either outside a loop is a parse error.

### 4.3 Functions

```
to name:
    ...
to name a and b:
    ...
to name many items:
    ...
to name a and many rest:
    ...
to name a as TYPE and b as TYPE giving TYPE:
    ...
give expr
bare_call
```

A function header ends with `:`. Parameters are separated by `and`.
Optional annotations use `as TYPE` on a parameter and `giving TYPE`
before the colon.
At most 8 parameters. `many name` must be last and collects extra
arguments into a list. A function body must be non-empty.

Headers are collected from the whole program, including `use`d
files, before parsing, so a function may call itself or a function
defined later. A function becomes callable when its `to` statement
executes.

`give` returns immediately. `give` outside a function is an error.

A line that starts with a known function name is a call statement,
evaluated for its effect.

Functions must be defined at top level in the self-hosted compiler.

### 4.4 Mutation

```
add expr to name
remove first from name
remove last from name
remove item expr from name
remove field expr from name
set item expr of name to expr
set field expr of name to expr
add expr to date_name          # date/time plus a duration in seconds
```

`add … to` on a list appends. On a date/time it adds seconds.
`set field` creates the field if it is missing.

### 4.5 Files

```
write expr to file expr
append expr to file expr
```

Paths are relative to the process working directory. `write`
replaces the file. `read file` reads the whole file as text.

### 4.6 Errors

```
try:
    ...
otherwise name:
    ...
otherwise:
    ...
```

`try` must be followed by an `otherwise` block at the same indent.
If `otherwise` is followed by a name, that name is bound to the
error message text. Plain `otherwise:` binds nothing. The handler
name may be any non-reserved identifier (`otherwise problem:`);
`error` is conventional, not required. A runtime error in the `try`
body, including inside functions it calls, jumps to the handler.
Inside a function the handler name is a local. `exit` is not
caught. Nested `try` forms nest. Invalid JSON and invalid regex
are runtime errors and can be caught.

Uncaught errors print:

```
error line L column C in file: message
  called from fn at line L column C in file
```

Column is 1-based. Every stack frame includes file, line, and
column. Load-time `use` errors may omit the column.
The process exits with status 1.

### 4.10 Optional types

Types are optional. The type names follow Upi's data model:
`number`, `text`, `nothing`, `date`, `list`, `list of TYPE`,
`record`, and `record with FIELD as TYPE { and FIELD as TYPE }`.

```
let name as text be "lopan"
to add a as number and b as number giving number:
    give a + b
```

`as` and `giving` are contextual: they are keywords only in
annotation position. Unannotated programs keep the v0.6 dynamic
behavior. `upi check` reports unknown types and mismatches.

### 4.7 Exit

```
exit
exit with expr
```

`exit` stops with status 0. `exit with` needs a whole number from
0 to 255. In the embedding API, `exit` returns that status to the
host instead of killing the process.

### 4.8 Modules

```
use "name"
use "lib/helpers.upi"
```

`use` is recognized at load time, only at indent 0, and only as
`use "…"`. The named file is spliced in place of the `use` line.
Each file is loaded once, so cycles are harmless. At most 128
included files.

Resolution for a bare name:

1. `upi_modules/<name>/` using `upi-package.json` `"main"`
   (default `main.upi`)
2. `upi_modules/<name>/<name>.upi` or `main.upi`
3. `<name>.upi` next to the including file, then in `.`, then in
   `stdlib/`
4. The installed stdlib next to the `upi` binary, or `$UPI_HOME`

A name containing `/` or ending in `.upi` is a path, tried as
given and relative to the including file.

### 4.9 Websites (native only)

```
serve website on port expr with handler
serve website on port expr at expr with handler
```

The handler is a function of one argument. It receives a request
record (`method`, `path`, `query`, `body`, `headers`) and gives
back HTML text or a record with `status`, `body`, `type`, and
optional `headers`. Default bind is `127.0.0.1`. The server is
sequential HTTP, not HTTPS. A runtime error in the handler becomes
a 500 response and the server keeps serving.

## 5. Program structure and evaluation

1. Load the main file and splice `use` files.
2. Collect function headers.
3. Parse the whole program into an AST. Syntax errors are reported
   before anything runs.
4. Compile the AST to bytecode and run the VM, or walk the AST
   with `--tree`.

Evaluation is left to right. `and` / `or` skip the right side when
the left side already decides the result.

`arguments` is set from the command line before the program runs.

Top-level statements run in order. The program's exit status is 0
unless `exit` or an uncaught error occurs.

## 6. Standard library

The standard library is Upi source in [`stdlib/`](../stdlib/). Load
a module with `use "test"`, `use "cli"`, `use "http"`, or
`use "mathx"`. All loaded functions share one namespace, so modules
use prefixes (`cli_`, `http_`, `test_`, `assert_`). Details and
call forms are in [`docs/STDLIB.md`](STDLIB.md).

| Module | Role |
| --- | --- |
| `mathx` | `clamp`, `average` |
| `test` | asserts, summary, `test_finish` |
| `cli` | flag parsing over `arguments` |
| `http` | website response helpers and a small router |

Regex is a language builtin (`matches`, `find`, `extract`,
`replace matching`), not a `use` module, so playground programs
can use it too. Details are in §3.

Package commands (`upi init`, `upi install`, `upi packages`,
`upi remove`) are documented in [`docs/PACKAGES.md`](PACKAGES.md).
`upi install` accepts a local directory, a registry name, or a Git
URL (`https://`, `http://`, `file://`, optional `#ref`). The
lockfile `upi-lock.json` records the resolved commit and a content
SHA-256; reinstall verifies those hashes.

### 4.11 Concurrent I/O

```
wait expr
```

`wait` pauses for a number of seconds. Duration units work:
`wait 1 second`. A negative wait is an error.

`http get all`, `start http get`, and `finish` are described in §3.3.

`serve website` accepts connections concurrently. Request I/O runs
on worker threads. The Upi handler runs under a VM lock, so handler
semantics stay the same as a sequential server.

## 7. Limits

Program size, variables, functions, lists, records, and strings grow
with the workload. Allocation failure is `out of memory`. Remaining
safety caps:

| Limit | Value |
| --- | --- |
| Expression nesting | 128 |
| Parameters | 8 |
| Name length | 63 |
| JSON nesting | 64 |
| Nested calls | 512 |
| Included files | 128 |
| HTTP URL / header value | 8192 |
| HTTP request headers | 1024 |
| HTTP body safety cap | 64 MiB |
| HTTP redirects | 5 |
| HTTP timeout | 10 seconds |
| Exact integer magnitude | 2^53 − 1 |

## 8. Tools

```
upi [--tree] [file.upi] [arguments...]
upi check <file.upi>...
upi fmt [--write|--check] <file.upi>...
upi build <file.upi> [-o <output>]
upi --version
upi --help
```

`upi build` compiles a program to a standalone native binary through
C, using the system C compiler (`cc`, `gcc`, or `clang`). It finds
the compiled runtime next to the source tree, next to the `upi`
executable, or from sources embedded in the `upi` binary, so a
release tarball works from any working directory. Typed
`number` functions and loops emit unboxed `double` code, and
`list of number` indexing uses fast get/set helpers. The compiled
runtime reference-counts heap values and reclaims remaining objects
at shutdown.

`upi check` loads, parses, compiles, and type-checks annotated
programs, and never runs a statement. `upi fmt` is whitespace-only
and idempotent: it does not rewrite syntax.

A lightweight language server for `.upi` files lives in
[`tools/vscode-upi/`](../tools/vscode-upi/). It provides
diagnostics, hover, and go-to-definition.

`upi --version` prints `https` in a TLS build and
`http only, built without TLS` otherwise.

## 9. Implementation differences

These differences are real on the current tree. They are bugs or
known limits, not alternative dialects.

### 9.1 Native VM and `--tree`

The bytecode VM is the default. `--tree` walks the AST. Tests
require identical stdout, stderr, and exit status.

### 9.2 Self-hosted compiler (`selfhost/compiler.upi`)

The compiler emits C. Compiled programs must print what the
interpreter prints. Known differences:

- `serve website` is rejected with a clear error.
- Nested functions are rejected (`nested functions are not
  supported yet`).
- Unknown names that lexical scoping can prove at compile time are
  compile-time errors; the interpreter reports them at run time.
  The message text is the same.
- Argument evaluation order in generated C follows the C compiler
  for operands with side effects. The interpreter is left to
  right. `and` / `or` still short-circuit left to right.
- `try` uses `setjmp` / `longjmp`. Do not rely on a register local
  assigned in the `try` body and read in the handler.
- Package resolution at compile time does not read `$UPI_HOME` or
  `$UPI_REGISTRY`. It searches `upi_modules/`, sibling files, and
  `stdlib/` next to the program or the working directory.
- The generated runtime does not garbage-collect; memory is leaked
  on purpose for short-lived programs.
- The compiler compiles `.upi` files to C. It does not implement
  `upi check`, `upi fmt`, or the package install commands.

`compiler.upi` itself is written in an older call style so earlier
seeds can still compile it. The language it *accepts* is the
current language, including parenthesized multi-argument calls and
the `not` / comparison precedence in §3.1.

### 9.3 Playground JavaScript engine

The playground cannot make HTTP requests, listen on a port, or
load packages; those are clear errors. Files are virtual and
in-memory for one run. Regex is available; `.` and character
classes match UTF-16 code units rather than bytes.

### 9.4 `upi.py`

The original Python prototype is kept for reference. It is not a
conforming implementation of this spec.

## 10. Grammar sketch

This sketch is informative. The recursive-descent parser in
`native/upi.c` is authoritative.

```
program     := { use_line | line }
use_line    := 'use' string
line        := statement | call_stmt
block       := indented lines of the same body

statement   := let_stmt | global_stmt | ask_stmt | show_stmt
             | add_stmt | remove_stmt | set_stmt
             | write_stmt | give_stmt | exit_stmt
             | when_stmt | while_stmt | repeat_stmt | for_stmt
             | break_stmt | continue_stmt | try_stmt
             | func_stmt | serve_stmt | wait_stmt

let_stmt    := 'let' name [ 'as' type ] 'be' expr
global_stmt := 'global' name [ 'as' type ] 'be' expr
ask_stmt    := 'ask' name [ 'as' type ]
show_stmt   := 'show' expr { 'then' expr }
give_stmt   := 'give' expr
exit_stmt   := 'exit' [ 'with' expr ]
when_stmt   := 'when' expr ':' block
               { 'otherwise' 'when' expr ':' block }
               [ 'otherwise' ':' block ]
while_stmt  := 'while' expr ':' block
repeat_stmt := 'repeat' expr 'times' ':' block
for_stmt    := 'for' 'each' name 'in' expr ':' block
try_stmt    := 'try' ':' block 'otherwise' [ name ] ':' block
func_stmt   := 'to' name [ params ] [ 'giving' type ] ':' block
params      := [ 'many' ] param { 'and' param } [ 'and' 'many' param ]
param       := name [ 'as' type ]
type        := 'number' | 'text' | 'nothing' | 'date' | 'list'
             | 'list' 'of' type
             | 'record'
             | 'record' 'with' name 'as' type { 'and' name 'as' type }
serve_stmt  := 'serve' 'website' 'on' 'port' additive
               [ 'at' additive ] 'with' name
wait_stmt   := 'wait' expr
```

Expression grammar is §3.1 plus the builtin phrases in §3.3.
