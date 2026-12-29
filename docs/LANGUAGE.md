# Upi language reference

Upi 1.0 freezes core syntax; see the compatibility contract in
[SPEC.md](SPEC.md). Programs are
sentences, one per line. Blocks are indented; blank lines and `#`
comment lines never end a block. The native interpreter tokenizes,
parses to an AST, compiles to bytecode, and runs a stack VM
(`--tree` runs the older tree executor with identical results).
The formal grammar, precedence, and runtime rules are in
[SPEC.md](SPEC.md).

## Values

Numbers, text (`"hello"`, with `\n` escapes), lists, records,
`nothing` (JSON null), dates/times, and `true`/`false` (1/0).
Lists and records have value semantics: assignment shares them
copy-on-write, and the first mutation makes a private copy, so
changing one variable never changes another.

## Variables and output

```
let name be "lopan"
let age as number be 30
let balance be 100
let balance be balance + 50
show "balance" then balance
ask guess
show arguments
```

Types are optional. Write `as TYPE` after a name when you want
`upi check` to validate it: `number`, `text`, `nothing`, `date`,
`list`, `list of number`, `record`, or
`record with name as text and age as number`. Unannotated programs
keep the usual dynamic behavior.

`arguments` is the list of text arguments after the program file
(empty in the playground). Builtin words are contextual: `length`,
`date`, `item`, `text`, `list`, `record`, `field` and friends can
be variable names when the builtin phrase is not being used
(`let length be 7` then `show length`), while `length of name`
still means the builtin. Connector words (`be`, `and`, `then`,
`times`, `each`, `in`, `with`, `from`, `by`, `many`) and the
operators `and` / `or` / `not` are also contextual, so they can be
names when they are not filling that role (`let then be 1`). Core
statement words (`let`, `show`, `when`, `to`, `give`, …) and the
literals `true` / `false` stay reserved.

```
global counter be 0
to bump amount:
    let counter be counter + amount
    give counter
show bump 5
show counter
exit with 3
```

`global name be value` declares a variable whose writes inside
functions persist; ordinary parameters and locals never leak, and a
parameter with a global's name still shadows it. `exit` stops the
program with status 0, `exit with 3` with status 3 (0 to 255). A
bare call runs a function for its effect: `greet "lopan"`.

## Expressions

`+ - * / %`, comparisons `== != > < >= <=`, parentheses, unary
minus, `not`, text joined with `+`, and `and` / `or` combining
conditions (`when score > 80 and score < 90:`). `or` binds loosest,
then `and`, then `not`, then comparisons, so `not 1 == 0` means
`not (1 == 0)` and prints `1`. The result is 1 or 0 and both
`and`/`or` short-circuit, so guarding works:
`i <= length of xs and item i of xs == 1` only reads the item when
the index is in range. Mix `and` and `or` only with parentheses;
`upi check` warns when they are mixed without them. Precedence is
the usual one: `show 2 + 1 > 10` prints `0`. Integer arithmetic is exact up to
9007199254740991; beyond that is a clear error, never a rounded
value. Division by zero is a clear error.

## Choices and loops

```
when score >= 90:
    show "great"
otherwise when score >= 80:
    show "good"
otherwise:
    show "keep practicing"

while guess != 7:
    ask guess

repeat 3 times:
    show "Upi lives"

for each score in scores:
    show score
```

`while` has no hidden iteration cap. `break` leaves the innermost
loop and `continue` jumps to its next iteration; both are errors
outside a loop.

## Errors

```
try:
    let x be 1 / 0
otherwise error:
    show "caught" then error
```

`try:` runs its block; a runtime error inside it (including inside
functions it calls) jumps to the `otherwise` block. If the handler
names a variable (`otherwise error:` or `otherwise problem:`), that
name holds the error message text. Plain `otherwise:` binds
nothing. `exit` is not caught. Uncaught errors print the file, line,
column, message, and a call stack with file, line, and column on
every frame.

## Functions

```
to add a and b:
    give a + b

to add_typed a as number and b as number giving number:
    give a + b

show add(2, 3)
show greet "lopan"
```

Call syntax is unambiguous: a 0-argument call is `tick` or `tick()`,
a 1-argument call is `greet "lopan"` or `greet("lopan")`, and two or
more arguments always need parentheses (`add(2, 3)`). The old
sentence form `add 2 and 3` is a clear error with line and column,
never a silent guess, because `and` is also the boolean operator.

Up to 8 parameters, recursion, `give` returns immediately. A last
parameter written `many numbers` is variadic: it collects every
extra argument into a list.

```
to total many numbers:
    let sum be 0
    for each number in numbers:
        let sum be sum + number
    give sum

to greet name and many words:
    give name + ": " + join words with " "

show total
show total 5
show total(1, 2, 3)
show greet("lopan", "hi", "there")
```

Too few fixed arguments is a clear error. At most 64 arguments per
call.
Scoping is lexical: parameters and locals never leak, a function
reads its own locals first, then module (top-level) variables and
globals, and never a caller's locals. Writes inside a function are
local (including mutating a top-level list, which works on a local
copy) unless the name was declared `global`. There are no closures
yet: a function defined inside another function still only sees
module scope, not the enclosing locals. A function must be
defined before it is called at run time; definitions are collected
from the whole program (including `use`d files) before parsing.

## Lists

```
let scores be list of 10 and 20 and 30
let empty be empty list
add 40 to scores
remove first from scores
remove last from scores
remove item 2 from scores
set item 1 of scores to 5
show length of scores then first of scores then last of scores
show item 2 of scores
when scores contains 30:
    show "has 30"
show scores + list of 50
```

Items count from 1. Out-of-range indexes are clear errors.

## Text

```
show length of name
show uppercase of name then lowercase of "UPI"
let clean be trim name
when name contains "pan":
    show "yes"
when name starts with "lo":
    show "yes"
when name ends with "pan":
    show "yes"
show replace "lopan" with "upi" in name
let parts be split "red,green,blue" by ","
show join parts with " + "
show first of name then last of name then item 2 of name
show byte 1 of name
show substring of name from 2 to 4
show number of "42" + 8
show text of 42 + "!"
when email matches "^[^@]+@[^@]+$":
    show "looks like an email"
show find "\\d+" in "ab12"
show find all "\\d+" in "a1b2"
show extract "(\\w+)@(\\w+)" from "lopan@upi"
show replace matching "\\s+" with " " in "a   b"
```

`matches` tests the whole text. `find` gives the first match or
`nothing`. `extract` gives a record with `match` and `groups`.
An invalid pattern is a clear error. See [SPEC.md](SPEC.md) for
the regex dialect.

## Records and JSON

```
let user be parse json "{\"name\": \"lopan\", \"age\": 30}"
show field "name" of user
set field "age" of user to 31
remove field "age" from user
show json of user
let made be record with name "upi" and version 4
let blank be empty record
show fields of user then length of user
when user contains "name":
    show "yes"
for each key in user:
    show key
```

JSON objects become records, arrays lists, `true`/`false` become
`1`/`0`, `null` becomes `nothing`. Nested access nests:
`field "city" of field "address" of data`. A missing field is a
clear error. Invalid JSON fails with the character position.

## Dates and times

Always UTC, whole seconds, years 0001 to 9999.

```
let start be date "2026-12-28"
let meeting be moment "2026-12-28 20:55:18"
let deadline be start + 7 days
show weekday of start then month name of start
show days between start and deadline
show date of meeting then time of meeting
show year of start then month of start then day of start
show hour of meeting then minute of meeting then second of meeting
show timestamp of start
show moment at timestamp 0
let current be now
let day_start be today
add 7 days to start
```

Durations are seconds in words: `7 days`, `2 hours`, `30 minutes`,
`1 weeks`. Moment plus/minus duration moves it; moment minus moment
is seconds; moments compare with `<`, `>`, `==`. Real calendar dates
only: `date "2026-02-30"` is an error.

## Files

```
write "hello\n" to file "note.txt"
append "second line\n" to file "note.txt"
let text be read file "note.txt"
let lines be read lines from file "note.txt"
when file "note.txt" exists:
    show "there"
```

Paths are relative to where you run `upi`. `read file` reads at most
262144 characters; use `read lines from file` for bigger files. The
playground uses virtual in-memory files instead.

## HTTP and HTTPS (native only)

```
let reply be http get "https://example.com/hello"
show field "status" of reply then field "body" of reply
let saved be http post json "https://example.com/echo" with user
let echo be http post "http://127.0.0.1:8765/echo" with "hello"
let headed be http get "https://example.com" with headers (record with Accept "application/json")
```

The result record has `status`, `ok` (1 for 200-299), `body`, and
`headers` (lowercased names). Non-2xx is a normal result. Redirects
are followed up to 5 times; `Authorization` is never forwarded to a
different host; a redirect from https down to http is refused.
HTTPS (default `make` build, OpenSSL, TLS 1.2+) always verifies the
certificate against the system CA store (or `UPI_CA_FILE` for a
private CA) and the host name. A `make TLS=0` build rejects https
URLs clearly. Bodies over 262144 characters and requests over
10 seconds are clear errors.

## Websites (native only)

```upi
to handle request:
    when field "path" of request == "/":
        give "<h1>Hello from Upi</h1>"
    give record with status 404 and body "not here" and type "text/plain; charset=utf-8"

serve website on port 8080 with handle
```

Run it with `./native/upi program.upi`, open
`http://127.0.0.1:8080/`, and stop it with Ctrl+C. A complete example
with `/`, `/about`, `/api`, and `POST /echo` is in
`examples/website.upi`; it takes an optional port argument.

The handler is an ordinary function with one argument. The request
record has `method`, `path`, `query`, `body`, and `headers` (field
names lowercased; `path` and `query` are not percent-decoded). Give
back HTML text for `200 text/html`, or a record with `status`
(100-599), `body`, `type`, and optional `headers` fields. Port `0`
picks a free port and prints it. The port may be a number or numeric
text, which makes program arguments easy to use.

By default the server binds `127.0.0.1` only. To listen on every
interface, say so explicitly:
`serve website on port 8080 at "0.0.0.0" with handle`.

Honest limits: one request at a time, connection closes after each
response, request and response bodies are text of at most 262144
characters (the Upi string limit), chunked request bodies are
refused, and there is no HTTPS server, authentication, static file
serving, or concurrency yet. A runtime error inside the handler is a 500 response and the
server keeps serving. Put a real reverse proxy in front before exposing it to
the internet. The playground cannot listen on a port, and the
self-hosting compiler does not compile `serve website` yet; both say
so clearly.

## Packages (native only)

```
use "greet"
use "lib/helpers.upi"
```

See [PACKAGES.md](PACKAGES.md). Each file loads once; `use` is
top-level only.

## Limits

Exceeding a limit is a clear error with line and column, never overflow or
silent truncation: 8192 lines, 2048 characters per line, 512 tokens
per line, 16384 AST nodes, 128 nesting levels per expression, 4096
variables, 256 functions, 8 parameters, 63-character names,
262144-character strings, 8192 list items, 1024 record fields, 64 JSON
nesting levels, 512 nested calls, 128 included files, HTTP bodies of
262144 characters, 5 redirects, 10-second HTTP timeout, website request
bodies of 262144 characters. A string literal in source is bounded by
the 2048-character line; longer text is built by concatenation, read
from a file, or received over HTTP.

## Command line

```sh
upi [--tree] [file.upi] [arguments...]
upi init [name]
upi install [package-path-or-git-url]
upi packages
upi remove <name>
upi check <file.upi>...
upi fmt [--write|--check] <file.upi>...
upi --version
upi --help
```

With no file, the program is read from standard input.

`upi check` loads a program with its `use "..."` files, parses,
compiles, and type-checks it, and never runs a statement: no file
writes, no http, no website, no program exit code. Syntax, compile,
and type errors fail with the usual line and column; tab
indentation, trailing spaces, and indent that is not a multiple of
4 are warnings. Unknown variable names are still a run-time error,
so check does not catch those yet. The VS Code extension starts a
language server for diagnostics, hover, and go-to-definition.

`upi fmt` prints a formatted program; `--write` rewrites in place
and `--check` exits 1 listing files that would change. Formatting
is safe and idempotent: leading tabs become 4 spaces, trailing
spaces go, runs of spaces outside text and comments collapse to
one, 2+ blank lines become one, and the file ends with one newline.
It never reindents a block and never touches text inside `"..."`
or after `#`.
