# GitHub Linguist PR package for Upi — prepared, NOT submitted

Status on 2026-12-29: **do not open this PR yet.** The usage gate is not met.

## Why it would be closed today

Linguist's CONTRIBUTING.md ("Language extension and filename usage
requirements", checked 2026-12-29 at
https://github.com/github-linguist/linguist/blob/HEAD/CONTRIBUTING.md)
requires, for an extension expected to occur more than once per repo:

- at least **2000 files** with the extension indexed in the last year,
  excluding forks;
- a reasonable distribution across unique `:user/:repo` combinations;
  heavy use by the language owner is filtered out with `-user:<username>`;
- very new or hobby languages are not accepted and such PRs are closed.

Upi today: one public repo, https://github.com/trevorfs/upi-lang, with
69 `.upi` files (~94.7 KB) in this source tree, all by the owner.
That is roughly 69 of the required 2000 files, from 1 repo instead of a
wide distribution. Opening the PR now would almost certainly get it
closed for insufficient usage, so nothing has been submitted.

Re-check before submitting: run the GitHub code search in PR-BODY.md,
confirm >= 2000 non-fork `.upi` files from many users in the last year,
and only then follow the checklist below.

## What is prepared here

- `grammar-repo/` — a standalone MIT-licensed grammar repo ready to
  publish (Linguist's `script/add-grammar <repo-url>` pulls the grammar
  from its own repository; it cannot take a loose file from this tree):
  - `syntaxes/upi.tmLanguage.json` — TextMate grammar, scope
    `source.upi`, covering `#` comments, strings with escapes, function
    definitions (`to name ...:`), control/declaration/logical keywords,
    builtins (lists, text, records/JSON, dates, files, HTTP, website),
    constants (`true`, `false`, `nothing`, `now`, `today`,
    `arguments`), numbers, duration units, and operators.
  - `package.json` — VS Code extension manifest registering `.upi`
    and the grammar, so the same repo works in VS Code and Linguist.
  - `language-configuration.json` — `#` line comments, brackets,
    indent after `to`/`when`/`while`/`repeat`/`for each` blocks.
  - `LICENSE` — MIT, copied from the Upi repo (Linguist only accepts
    grammars whose license permits redistribution).
- `linguist/languages.yml-entry.yml` — the `languages.yml` entry:
  type programming, color `#a3e635` (the lime dot in the Upi logo),
  extension `.upi`, `tm_scope: source.upi`, `ace_mode: text`, and no
  `language_id` (generated later with `script/update-ids`).
- `linguist/samples/Upi/` — three real samples copied unchanged from
  this repo, all MIT-licensed (see PR-BODY.md for source links):
  `expense-tracker.upi` (37 lines), `website.upi` (25 lines),
  `mathx.upi` (13 lines, the stdlib helpers). No hello-world sample;
  CONTRIBUTING.md rejects tutorial examples.
- `PR-BODY.md` — the PR description, filled in honestly, including the
  usage search link and sample licenses. Update the usage numbers
  before submitting.

## Checklist for when usage is enough

1. Publish `grammar-repo/` as its own public repo (suggested name
   `vscode-upi`), MIT license intact, and fix the `repository` URL in
   its `package.json` to that repo.
2. Fork/clone github-linguist/linguist (Codespaces is recommended;
   Docker is required for grammar work).
3. Insert `linguist/languages.yml-entry.yml` into
   `lib/linguist/languages.yml` in alphabetical position.
4. Run `script/add-grammar https://github.com/<owner>/vscode-upi` and
   fix anything its analysis reports in the grammar repo first.
5. Copy `linguist/samples/Upi/` to `samples/Upi/` in the Linguist
   checkout.
6. Run `script/update-ids` (only `--update` behaviour; never hand-edit
   `language_id`).
7. Run the tests (`bundle exec rake test`) or let GitHub Actions do it.
8. Open the PR using the official template, with the updated PR-BODY.md
   content: usage search link showing >= 2000 files, sample licenses
   and source links. PRs that do not use the template are not reviewed.

## Until then

`.gitattributes` in the Upi repo already declares
`*.upi linguist-language=Upi` and marks `selfhost/bootstrap.c` as
generated. The declaration only takes effect once Upi exists in
Linguist upstream; the generated marking already keeps the ~190 KB
generated C out of the language stats.
