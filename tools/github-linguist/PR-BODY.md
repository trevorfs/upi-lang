<!-- Draft only. Do NOT submit until the usage requirement below is met.
     Paste into the official Linguist PR template and update every number. -->

## Description

Add Upi, a programming language that reads like English sentences
(`let name be "lopan"`, `show add 2 and 3`, `when score >= 80:`).
Source files use the `.upi` extension, which is not currently listed
in `languages.yml` for any other language.

- Language entry: type programming, color `#a3e635` (from the project
  logo), extension `.upi`, `tm_scope: source.upi`, `ace_mode: text`.
  `language_id` generated with `script/update-ids`.
- Grammar: MIT-licensed TextMate grammar (`source.upi`) from
  https://github.com/<owner>/vscode-upi (publish grammar-repo/ first),
  added with `script/add-grammar`.
- Samples in `samples/Upi/`, all MIT-licensed, copied unchanged from
  https://github.com/trevorfs/upi-lang (MIT, Copyright (c) 2026 lopan):
  - `expense-tracker.upi` — examples/expense-tracker.upi
  - `website.upi` — examples/website.upi
  - `mathx.upi` — stdlib/mathx.upi

## Usage evidence (REQUIRED — update before submitting)

GitHub code search for `.upi` files, excluding forks:

https://github.com/search?q=path%3A*.upi+-is%3Afork&type=code

As of 2026-12-29 this does **not** meet the requirement of at least
2000 indexed `.upi` files in the last year with a reasonable
distribution across unique user/repo combinations: Upi has one public
repo (trevorfs/upi-lang) with 69 `.upi` files. This PR must wait until
the search above shows the required usage, including after filtering
out the owner's own repositories with `-user:trevorfs`.
