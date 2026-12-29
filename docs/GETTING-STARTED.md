# Getting started with Upi

Upi is a small, experimental programming language that reads like
English sentences. This guide takes you from zero to a working
program with packages in about ten minutes.

## 1. Install it (or just build it)

```sh
./install.sh        # -> ~/.local/bin/upi, no sudo
upi --version
```

See [INSTALL.md](INSTALL.md) for prefixes, CMake, JavaScript, and
embedding Upi in your own program ([EMBEDDING.md](EMBEDDING.md)).
Prebuilt release binaries include HTTPS. Prefer not to install?
Build in place.

You need a C compiler. The default build has HTTPS support and needs
the OpenSSL development files (`libssl-dev` on Debian/Ubuntu,
`openssl-devel` on Fedora, `brew install openssl` on macOS):

```sh
make
./native/upi --version
```

No OpenSSL? `make TLS=0` builds everything except `https://` support;
https URLs then fail with a clear error instead of silently becoming
http. On macOS with Homebrew OpenSSL:
`make OPENSSL_PREFIX=$(brew --prefix openssl)`.

Prefer not to build? Open `playground/index.html` in a browser and
press Run. The playground cannot do HTTP/HTTPS or load packages, and
says so clearly; everything else in this guide works there.

## 2. Your first program

Create `hello.upi`:

```
let name be "lopan"
show "Hello" then name
```

Run it:

```sh
./native/upi hello.upi
```

Output:

```text
Hello lopan
```

Things to notice:

- `let name be "lopan"` creates a variable.
- `show ... then ...` prints values separated by spaces.
- There are no semicolons. One sentence per line.
- Lines starting with `#` are comments.

## 3. Numbers, choices, and loops

```
let balance be 100
let balance be balance + 250 - 90
show "balance" then balance

when balance > 200:
    show "healthy"
otherwise:
    show "tight"

repeat 3 times:
    show "Upi lives"
```

Blocks are indented (4 spaces). Blank lines and comment lines never
end a block.

## 4. Lists and functions

```
let scores be list of 10 and 20 and 30
add 40 to scores
show "count" then length of scores

to add a and b:
    give a + b

show add(2, 3)
```

Functions are defined with `to`, return with `give`, and a call with
two or more arguments uses parentheses: `add(2, 3)`. A one-argument
call can still read like a sentence: `greet "lopan"`. Parameters and
local variables never leak into the caller. Recursion works.

Work through `examples/beginner/` in order (01 to 10); each file is
short, runnable, and prints exactly its matching `.out` file.

## 5. Text, JSON, and dates

```
let name be "lopan"
show uppercase of name

let user be parse json "{\"name\": \"lopan\", \"age\": 30}"
show field "name" of user then field "age" of user
show json of user

let start be date "2026-12-28"
let deadline be start + 7 days
show date of deadline
```

Dates are always UTC, so results are the same on every machine.

## 6. Files and arguments

```
write "hello\n" to file "note.txt"
let text be read file "note.txt"
show text
show arguments
```

Arguments after the program file are the `arguments` list:
`./native/upi main.upi one two` makes `item 2 of arguments` be
`"two"`. Ask the user for input with `ask guess`.

## 7. HTTP and HTTPS

Native only:

```
let reply be http get "https://api.github.com/zen"
show field "status" of reply then field "body" of reply
```

The result is a record with `status`, `ok`, `body`, and `headers`.
HTTPS always verifies the server certificate; there is no insecure
mode. For a private CA, set `UPI_CA_FILE` to its PEM file. See
`examples/http.upi` (local test server) and `examples/https.upi`.

## 8. Packages

Start a project and install a package from this repo:

```sh
mkdir myapp && cd myapp
/path/to/upi init myapp
/path/to/upi install /path/to/upi-lang/packages/greet
/path/to/upi packages
```

Then in `main.upi`:

```
use "greet"
show greet "lopan"
```

`use "name"` looks in `upi_modules/name`, next to your program, and
in `stdlib/`. Installing by name (`upi install greet`) works from a
local registry directory (`$UPI_REGISTRY`, default `./registry`);
there is no central registry yet and nothing is downloaded. Writing
your own package is covered in [PACKAGES.md](PACKAGES.md). A complete
demo is in `examples/package-demo`.

## 9. When something goes wrong

Errors name the line and say what is wrong, for example
`error line 2: unknown name "balanc"`. Exceeding a limit (string
length, list size, call depth, and so on) is always a clear error,
never a crash or a silently wrong result. The full language
reference, including every limit, is in [LANGUAGE.md](LANGUAGE.md).

## Next steps

- `examples/expense-tracker.upi` — a small real program.
- `docs/LANGUAGE.md` — the whole language on a few pages.
- `docs/PACKAGES.md` — publish a package other people can install.
- `CONTRIBUTING.md` — build, test, and send a change.
