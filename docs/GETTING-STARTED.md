# Getting started with Upi

This walkthrough takes you from installing Upi to a first script, a
compiled native binary, and a small website. Each step is meant to
be typed and run. The same first programs also work in the
[playground](../playground/index.html): pick **start: hello**, then
**start: choices**, **start: lists**, and **start: functions**.

Upi 1.0 keeps the core syntax stable. A program that runs on 1.0
keeps running on later 1.x releases.

## 1. Install Upi

Prebuilt release binaries include HTTPS and need no compiler:

```sh
curl -fsSL https://raw.githubusercontent.com/trevorfs/upi-lang/main/install-release.sh | sh
upi --version
```

You should see `Upi 1.0 (https)`.

From a source checkout:

```sh
./install.sh        # -> ~/.local/bin/upi, no sudo
# or, without installing:
make
./native/upi --version
```

The default source build needs OpenSSL (`libssl-dev` on
Debian/Ubuntu). `make TLS=0` builds an http-only binary; `https://`
then fails with a clear error.

No install at all? Open `playground/index.html` and press Run.
The playground cannot do HTTP or packages, and says so clearly.

## 2. Your first script

Create `hello.upi`:

```
let name be "lopan"
show "Hello" then name
```

Run it:

```sh
upi hello.upi
```

Output:

```text
Hello lopan
```

- `let name be "lopan"` creates a variable.
- `show ... then ...` prints values separated by spaces.
- One sentence per line. `#` starts a comment.
- Blocks are indented with 4 spaces.

Check it without running: `upi check hello.upi`.

## 3. Choices, lists, and functions

```
when 5 > 3:
    show "five wins"
otherwise:
    show "no"

let scores be list of 10 and 20 and 30
add 40 to scores
show length of scores

to sum a and b:
    give a + b

show sum(2, 3)
```

Work through `examples/beginner/` in order. Each file prints its
matching `.out` file.

## 4. Compile a fast native binary

`upi build` compiles a program through C. You need a C compiler
(`cc`, `gcc`, or `clang`):

```sh
upi build hello.upi -o hello
./hello
```

The binary prints the same output as `upi hello.upi`. Typed
`number` functions can run close to C speed; see
`examples/typed.upi`. `upi build` works from a release tarball
or any working directory: the runtime is embedded in the `upi`
binary and is also packaged next to it.

## 5. Serve a small website

Create `site.upi`:

```
to handle request:
    give "<h1>Hello from Upi</h1>"

serve website on port 8080 with handle
```

```sh
upi site.upi
```

Open http://127.0.0.1:8080/ and stop the server with Ctrl+C.
A fuller site with HTML routes and a JSON API is
`examples/showcase/status-site/`.

## 6. JSON, HTTPS, and packages

```
let user be parse json "{\"name\": \"lopan\", \"age\": 30}"
show field "name" of user

let reply be http get "https://example.com"
show field "status" of reply
```

HTTPS always verifies the server certificate.

Install a package from a local folder or a Git URL:

```sh
upi init myapp
upi install ./packages/greet
upi install https://github.com/example/greet.git#v1
upi install          # reinstall from upi-lock.json and verify hashes
```

Then in `main.upi`:

```
use "greet"
show greet "lopan"
```

Details: [PACKAGES.md](PACKAGES.md).

## 7. When something goes wrong

Errors name the file, line, and column, and uncaught errors print a
call stack. `upi check` reports type mistakes in annotated programs
without running them. The formal language rules are in
[SPEC.md](SPEC.md); the shorter reference is [LANGUAGE.md](LANGUAGE.md).

## Next steps

- [Showcase apps](../examples/showcase/) — CLI, website, packages
- [STDLIB.md](STDLIB.md) — `cli`, `http`, `test`, `mathx`
- [INSTALL.md](INSTALL.md) — prefixes, embedding, CMake
- [CONTRIBUTING.md](../CONTRIBUTING.md) — build and test
