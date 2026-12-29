# Installing Upi

Upi 1.0 (see `VERSION`). Two ways in: a prebuilt
release binary (no compiler, no sudo), or building from the source
tree (one command, needs only a C compiler, never needs sudo or
the network). There is no published package-manager release yet;
`packaging/homebrew/upi.rb` is a template for a future tap.

## Prebuilt release binary

```sh
curl -fsSL https://raw.githubusercontent.com/trevorfs/upi-lang/main/install-release.sh | sh
# pin a version:  UPI_VERSION=0.5 sh install-release.sh
# other prefix:   UPI_PREFIX=/usr/local sh install-release.sh
```

That downloads the tarball for your OS/architecture from GitHub
Releases, verifies its published SHA-256, and installs `bin/upi`
plus `share/upi/stdlib/` under `~/.local` (override with
`UPI_PREFIX`). Release assets are always named
`upi-<version>-<os>-<arch>.tar.gz` with `<os>` = `linux` or
`macos` and `<arch>` = `x86_64` or `arm64`:

| File | Platform |
| --- | --- |
| `upi-<version>-linux-x86_64.tar.gz` | Linux, Intel/AMD 64-bit |
| `upi-<version>-linux-arm64.tar.gz` | Linux, ARM 64-bit |
| `upi-<version>-macos-arm64.tar.gz` | macOS, Apple Silicon |
| `upi-<version>-macos-x86_64.tar.gz` | macOS, Intel |

Each tarball contains `upi`, `stdlib/`, `native/` runtime sources
for `upi build`, `README.md`, and `LICENSE` under a top-level
`upi-<version>-<os>-<arch>/` directory, with a matching
`.tar.gz.sha256` next to it. `upi build` also works from the
embedded runtime if only the binary is copied. To install by hand:

```sh
sha256sum -c upi-<version>-linux-x86_64.tar.gz.sha256  # shasum -a 256 -c on macOS
tar -xzf upi-<version>-linux-x86_64.tar.gz
cd upi-<version>-linux-x86_64
./upi --version
```

Run from the extracted directory so `./stdlib` is found, or point
`UPI_HOME` at the extracted directory. Release binaries are built
with TLS: `http://` and verified `https://` both work, and
`upi --version` prints `https`. OpenSSL is linked statically into
the binary, so you do not need to install `libssl` to run it. HTTPS
still verifies the server certificate against the system CA store
(or the PEM file named by `UPI_CA_FILE`). A source build with
`make TLS=0` remains http-only.
(The `make dist` source tarball is a different file:
`upi-<version>.tar.gz`, no OS/arch suffix.)

## From source: one command

```sh
./install.sh            # installs to ~/.local
PREFIX=/usr/local ./install.sh
```

`install.sh` builds with HTTPS when the OpenSSL development files are
present (`libssl-dev` on Debian/Ubuntu, `openssl-devel` on Fedora,
`brew install openssl` on macOS) and http-only otherwise — https
URLs then fail with a clear error, never a silent downgrade.

What lands where (under the prefix):

- `bin/upi` — the interpreter
- `lib/libupi.a`, `lib/libupi.so` — the embed library ([EMBEDDING.md](EMBEDDING.md))
- `include/upi.h` — the embed API header
- `lib/pkgconfig/upi.pc` — so `pkg-config --cflags --libs upi` works
- `share/upi/` — standard library, docs, and examples

`use "mathx"` finds the installed standard library automatically on
Linux (relative to the `upi` binary). On other systems, or if you
move the binary alone, set `UPI_HOME` to the `share/upi` directory.

## By hand / packagers

```sh
make                    # or: make TLS=0   (http-only)
make install PREFIX=/usr/local
make install DESTDIR=/tmp/stage PREFIX=/usr   # staged install
make uninstall PREFIX=/usr/local
make dist               # build/upi-<version>.tar.gz source tarball
```

CMake works too, both standalone and as a subdirectory of your
project (`add_subdirectory(upi-lang)`, then link `upi::upi`):

```sh
cmake -S . -B build-cmake && cmake --build build-cmake
```

## JavaScript

The playground engine is a plain UMD module with TypeScript types
(`package.json`, `index.d.ts`). From a checkout:

```js
const Upi = require('./upi-lang');        // or the published package name
console.log(Upi.run('show "Hello" then 2 + 3').output);  // "Hello 5\n"
```

In a browser, load `playground/upi.js` and use the global `Upi`.
The JS engine has no HTTP/HTTPS, websites, or packages; those are
clear errors there. Files are virtual and returned in `result.files`.

## Upgrading

See [UPGRADING.md](UPGRADING.md). Short version: re-run
`install-release.sh` for a prebuilt binary, or unpack the new
source tree and run `./install.sh` again. Your `.upi` programs and
`upi_modules/` are never touched.
