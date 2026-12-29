# Upi packages

A package is a folder of `.upi` files with a manifest. Other
developers install it into their project and load it with one line:

```
use "greet"
show greet "lopan"
```

## Using packages

```sh
upi init myapp                 # create upi.json and main.upi
upi install ./path/to/greet    # install from a local directory
upi install greet              # install by name from a local registry
upi install https://github.com/example/greet.git
upi install file:///path/to/greet.git#v1
upi install                    # reinstall from upi-lock.json
upi packages                   # list installed packages
upi remove greet               # remove one
```

Installing copies the package into `./upi_modules/<name>/`,
records it under `dependencies` in `./upi.json`, and writes
`./upi-lock.json` with the source, optional Git ref, resolved
commit SHA, and a content SHA-256. Commit `upi.json` and
`upi-lock.json`; `upi_modules/` can be recreated by installing
again.

`upi install` with no arguments reinstalls every locked package
and **fails** if the clone, the lockfile hash, or the installed
tree does not match. That is the tamper check.

Installing by name looks in `$UPI_REGISTRY` (default `./registry`):
a directory whose subfolders are packages. There is no central
registry.

Git URLs may be `https://...`, `http://...`, or `file://...` (the
last is for offline and hermetic installs). Append `#ref` for a
tag, branch, or commit. The installer shells out to the system
`git` binary and never follows package-internal symlinks.

`use "name"` resolves in this order:

1. `upi_modules/name/` — the `main` file from its manifest
2. `name.upi` next to the including file, then `./name.upi`
3. `stdlib/name.upi` (also `$UPI_HOME/stdlib/name.upi`)

`use "lib/helpers.upi"` loads a plain relative file. Each file is
loaded once per program, so cycles and repeated `use` lines are
harmless. `use` must be a top-level line. Packages are native only;
the playground reports a clear error.

## Lockfile

`upi-lock.json` looks like:

```json
{
  "lockfileVersion": 1,
  "packages": {
    "greet": {
      "version": "0.1.0",
      "source": "file:///path/to/greet.git",
      "ref": "v1",
      "commit": "0123456789abcdef0123456789abcdef01234567",
      "sha256": "…64 hex digits…"
    }
  }
}
```

The SHA-256 covers every regular file in the package (sorted
relative paths and bytes), skipping `.git/` and `upi_modules/`.
A later `upi install` of a Git package checks out the locked
commit, not a moving branch tip.

## Writing a package

```
greet/
  upi-package.json
  greet.upi
```

`upi-package.json`:

```json
{"name": "greet", "version": "0.1.0", "main": "greet.upi",
 "description": "Friendly greetings for Upi programs"}
```

- `name`: letters, digits, `-`, `_`, `.` (no spaces, no slashes).
- `version`: like `0.1.0`. Bump it when behavior changes.
- `main`: the file loaded by `use "greet"`, relative to the package.
  It may `use` sibling files with relative paths.
- Keep the public surface small: a few functions with sentence-like
  names. Prefix private helpers with the package name to avoid
  collisions, since all loaded functions share one namespace for now.
- Add an example program and say in the description what it does.
- Limits while installing: at most 512 files, 4 MB per file, 8
  levels deep; symlinks are refused. `upi_modules/` and `.git/`
  inside a package are not copied.

Working samples are in `packages/greet` and `packages/mathx`; a
complete consumer project is in `examples/package-demo`. Offline
Git install tests live in `tests/git_packages.sh`.
