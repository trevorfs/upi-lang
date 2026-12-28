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
upi packages                   # list installed packages
upi remove greet               # remove one
```

Installing copies the package into `./upi_modules/<name>/` and
records it under `dependencies` in `./upi.json`. Commit `upi.json`;
`upi_modules/` can be recreated by installing again.

Installing by name looks in `$UPI_REGISTRY` (default `./registry`):
a directory whose subfolders are packages. There is no central
registry yet, so nothing is ever downloaded; share packages as
folders (for example in a git repository) and point `UPI_REGISTRY`
at a checkout of it.

`use "name"` resolves in this order:

1. `upi_modules/name/` — the `main` file from its manifest
2. `name.upi` next to the including file, then `./name.upi`
3. `stdlib/name.upi` (also `$UPI_HOME/stdlib/name.upi`)

`use "lib/helpers.upi"` loads a plain relative file. Each file is
loaded once per program, so cycles and repeated `use` lines are
harmless. `use` must be a top-level line. Packages are native only;
the playground reports a clear error.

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
complete consumer project is in `examples/package-demo`.
