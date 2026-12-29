# Upi Language Support for VS Code

Syntax highlighting, snippets, and a lightweight language server for
[Upi](https://github.com/trevorfs/upi-lang), a simple experimental
programming language that reads like English sentences.

## What you get

- Highlighting for `.upi` files: comments, strings, functions, keywords,
  builtins, numbers and operators.
- Snippets: type `to`, `show`, `let`, `when`, `repeat`, `foreach` or
  `website` and press Tab.
- Bracket matching and `#` line comments.
- Language server (`server/lsp-server.js`) for:
  - diagnostics from parse and type/check errors, with ranges
  - hover for functions, variables, parameters, type annotations, and builtins
  - go-to-definition for functions, variables, parameters, and `use` modules

```upi
let name as text be "lopan"
show "Hello" then name

to add a as number and b as number giving number:
    give a + b

show add(2, 3)
```

## Configuration

| Setting | Default | Meaning |
| --- | --- | --- |
| `upi.executablePath` | `upi` | Native `upi` binary used for `upi check` diagnostics. Point this at `native/upi` in a source checkout if `upi` is not on `PATH`. |

The language server starts automatically for `.upi` files. It prefers
the native checker when the binary is available, and otherwise uses
the playground engine for parse and type diagnostics.

## Install from a .vsix

This extension is not on the Marketplace yet. To try it now, build or
download `upi-lang-0.7.0.vsix`, then in VS Code run
**Extensions: Install from VSIX...** from the command palette and pick
the file. See [PUBLISHING.md](PUBLISHING.md) for how it gets published
once a publisher account exists.

## Build it yourself

```sh
cd tools/vscode-upi
npx @vscode/vsce package   # produces upi-lang-0.7.0.vsix
```

Language-server tests (no VS Code required):

```sh
node tests/lsp_test.js
```

The grammar in `syntaxes/upi.tmLanguage.json` is the same one prepared
for GitHub Linguist, so editor highlighting and (eventually) GitHub
highlighting stay in sync.
