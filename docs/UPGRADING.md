# Upgrading Upi

Upi is experimental: syntax and behavior may still change between
versions. This page is the promise that makes upgrading boring.

## How to upgrade

Prebuilt binary (asset `upi-<version>-<os>-<arch>.tar.gz`, see
[INSTALL.md](INSTALL.md)):

```sh
curl -fsSL https://raw.githubusercontent.com/trevorfs/upi-lang/main/install-release.sh | sh
upi --version           # confirm the new version
```

From source:

```sh
# unpack the new source tree, then:
./install.sh            # same prefix as before
upi --version           # confirm the new version
```

Reinstalling replaces the binary, library, header, standard
library, and docs under the prefix. It never touches your `.upi`
programs, your `upi.json`, or your `upi_modules/`. To roll back,
pin the older release (`UPI_VERSION=<old> sh install-release.sh`)
or run `./install.sh` from the older source tree.

If you embed Upi, rebuild your program against the new
`libupi`/`upi.h` (or re-copy the vendored `native/upi.c`) and run
your tests; `upi_version()` tells you what you linked.

## What may change, and how you will hear about it

- Every release lists its changes in `CHANGELOG.md`, newest first,
  including anything that breaks existing programs, called out
  explicitly.
- While the version is `0.x`, a minor bump (0.5 -> 0.6) may change
  syntax or behavior; a patch-level fix never should.
- The embed API (`include/upi.h`) and the JS `Upi.run` shape follow
  the same rule. Removed or renamed API is called out in the
  changelog, never silent.
- Package manifests (`upi.json`, `upi-package.json`) only gain
  optional fields within `0.x`; old manifests keep working.

## Migration notes (unreleased)

- Multi-argument calls need parentheses: write `add(2, 3)` instead of
  `add 2 and 3`, and `total(1, 2, 3)` instead of `total 1 and 2 and 3`.
  One-argument sentence calls such as `greet "lopan"` still work.
  The old form fails with a line and column and a hint to use
  parentheses.
- `not 1 == 0` now means `not (1 == 0)`. If you relied on the old
  tighter `not`, write `(not 1) == 0`.
- `and`, `or`, `not`, and connector words such as `then` and `times`
  may now be used as names when they are not acting as keywords.

## Before you upgrade a real project

1. Read the new `CHANGELOG.md` entries since your version.
2. Run your programs' tests on the new binary
   (`upi your-test.upi`), or `make test` in the source tree to check
   the interpreter itself (native, `--tree`, playground, embed).
3. Keep the old source tree until the new one passes; rollback is
   one `./install.sh` away.
