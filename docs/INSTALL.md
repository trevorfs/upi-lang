# Installing Upi

Upi is experimental (see `VERSION`). There is no package-manager
release yet; you install from the source tree. That is one command,
needs only a C compiler, and never needs sudo or the network.

## One command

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

See [UPGRADING.md](UPGRADING.md). Short version: unpack the new
source tree and run `./install.sh` again. Your `.upi` programs and
`upi_modules/` are never touched.
