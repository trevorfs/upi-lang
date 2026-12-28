# Upi Language Support for VS Code

Syntax highlighting and snippets for [Upi](https://github.com/trevorfs/upi-lang),
a simple experimental programming language that reads like English sentences.

## What you get

- Highlighting for `.upi` files: comments, strings, functions, keywords,
  builtins, numbers and operators.
- Snippets: type `to`, `show`, `let`, `when`, `repeat`, `foreach` or
  `website` and press Tab.
- Bracket matching and `#` line comments.

```upi
let name be "lopan"
show "Hello" then name

to add a and b:
    give a + b

show add 2 and 3
```

## Install from a .vsix

This extension is not on the Marketplace yet. To try it now, build or
download `upi-lang-0.1.0.vsix`, then in VS Code run
**Extensions: Install from VSIX...** from the command palette and pick
the file. See [PUBLISHING.md](PUBLISHING.md) for how it gets published
once a publisher account exists.

## Build it yourself

```sh
cd tools/vscode-upi
npx @vscode/vsce package   # produces upi-lang-0.1.0.vsix
```

The grammar in `syntaxes/upi.tmLanguage.json` is the same one prepared
for GitHub Linguist, so editor highlighting and (eventually) GitHub
highlighting stay in sync.
