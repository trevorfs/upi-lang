# Upi standard library

The standard library is plain Upi code in `stdlib/`. Load a module
with one top-level line:

```
use "test"
use "cli"
use "http"
use "mathx"
use "gpu"
```

Run programs from the repo root so `stdlib/` is found
(`./native/upi examples/stdlib-test.upi`), or point `UPI_HOME` at a
checkout. A file named `<name>.upi` next to your program shadows
`stdlib/<name>.upi`, which is why `examples/stdlib-http.upi` loads
`../stdlib/http.upi` explicitly: `examples/http.upi` would win
otherwise. All loaded functions share one namespace for now, so
module functions carry a prefix (`cli_`, `http_`, `test_`, `assert_`).

| Module | Load | What it is for |
| --- | --- | --- |
| `mathx` | `use "mathx"` | Small math helpers |
| `gpu` | `use "gpu"` | GPU compute helpers (CUDA, CPU fallback) |
| `test` | `use "test"` | Assert helpers with a pass/fail summary |
| `cli` | `use "cli"` | Flag parsing from `arguments` |
| `http` | `use "http"` | Website response helpers and a small router |

Regex is not a `use` module. `matches`, `find`, `find all`,
`extract`, and `replace matching` are language builtins, so they
work in the native interpreter, `--tree`, the self-hosted compiler,
and the playground. Details are in [SPEC.md](SPEC.md).

## mathx

```
use "mathx"
show clamp(15, 0, 10)
show average list of 10 and 20 and 30
```

- `clamp value and low and high` — `value` kept inside `low`..`high`.
- `average numbers` — mean of a non-empty list of numbers.

## test — assert helpers

Each assert prints `ok - <name>` or `FAIL - <name>`, updates the
`test_passed` / `test_failed` counters, and gives back `1` (passed)
or `0` (failed).

| Call | Passes when |
| --- | --- |
| `assert_true(name, condition)` | `condition` is true (non-zero) |
| `assert_false(name, condition)` | `condition` is false (zero) |
| `assert_equal(name, actual, expected)` | `actual == expected`; on failure also prints `expected … got …` |
| `assert_not_equal(name, actual, unexpected)` | `actual != unexpected` |
| `assert_contains(name, container, needle)` | text contains text, or a list contains the item |
| `test_record(name, passed)` | the shared core the asserts use; records one result |
| `test_reset` | zeroes both counters, gives back `0` |
| `test_summary` | prints `summary: <p> passed, <f> failed`, gives back the failure count |
| `test_finish` | prints the summary, then exits `1` if anything failed, else `0` |

Call asserts with parentheses when an argument is a comparison, so
the comparison stays inside the call instead of comparing the
assert's result:

```
use "test"
use "mathx"

assert_equal("clamp caps at the high end", clamp(15, 0, 10), 10)
assert_true("average is positive", average(list of 10 and 20 and 30) > 0)
assert_contains("greeting mentions upi", "hello upi", "upi")

test_finish
```

`examples/stdlib-test.upi` is a complete program; it prints one
`ok - …` line per assert, then `summary: 6 passed, 0 failed`, and
exits with status 0. Put `test_finish` last so a failing assert
makes the whole program exit with status 1, which scripts and CI
can gate on. Use `test_summary` instead when the program should
keep running after the summary.

## cli — flag parsing

Every function takes the argument list explicitly; pass the
built-in `arguments` list.

| Call | Gives back |
| --- | --- |
| `cli_is_flag token` | `1` when `token` is `-` plus at least one character |
| `cli_has_flag args and flag` | `1` when `flag` appears, bare or as `--flag=value` |
| `cli_flag_value args and flag and fallback` | the flag's value, or `fallback` |
| `cli_positionals args and valued_flags` | list of positional arguments |

```
use "cli"

show "verbose:" then cli_has_flag(arguments, "--verbose")
show "name:" then cli_flag_value(arguments, "--name", "anonymous")
let valued_flags be list of "--name" and "--port"
show "files:" then cli_positionals(arguments, valued_flags)
```

```sh
./native/upi examples/stdlib-cli.upi --verbose --name=lopan notes.txt --port 8080 draft.txt
```

prints `verbose: 1`, `name: lopan`, `port: 8080`, and
`files: ["notes.txt", "draft.txt"]`. With no arguments the defaults
show up instead: `verbose: 0`, `name: anonymous`, `files: []`.

The rules, exactly:

- Flags match exactly as typed, dashes included: `"--verbose"`,
  `"-v"`. `--name` does not match `--namex` or `--namex=1`, and
  combined short flags are not split (`-vq` is one unknown flag).
- A valued flag may be written `--name value` or `--name=value`.
  The value may itself contain `=` (`--eq=a=b` gives `a=b`), and
  `--name=` is an explicit empty value, not the fallback.
- The first occurrence that has a value wins. A flag with no value
  (last argument, or followed by another flag) gives the fallback;
  a later occurrence with a value is still found. Write
  `--offset=-5` for a value that starts with `-`.
- `cli_positionals` skips flags and their values. Name the flags
  that take a separate value in `valued_flags` so `--name lopan`
  does not leave `lopan` behind as a positional; pass `empty list`
  when every valued flag uses the `--flag=value` form.
- A bare `--` ends flag parsing: everything after it is positional,
  even text starting with `-`, and flags after it are not seen by
  `cli_has_flag` or `cli_flag_value`. A lone `-` is positional.

## http — website helpers and router

Response helpers build the record a `serve website` handler gives
back (`status`, `body`, `type`, optional `headers`); see
[LANGUAGE.md](LANGUAGE.md#websites-native-only) for the handler
contract and its limits (text bodies of at most 262144 characters, a
runtime error in the handler stops the server).

| Call | Response |
| --- | --- |
| `http_response status and body and type` | the record itself, for any status |
| `http_html body` | `200`, `text/html; charset=utf-8` |
| `http_text body` | `200`, `text/plain; charset=utf-8` |
| `http_json value` | `200`, `application/json`, body is `json of value` |
| `http_not_found body` | `404`, `text/plain; charset=utf-8` |
| `http_method_not_allowed body` | `405`, `text/plain; charset=utf-8` |
| `http_redirect location` | `302`, empty body, `Location` header |
| `http_is_get(request)` | `1` for `GET` and `HEAD`, else `0` |
| `http_is_post(request)` | `1` for `POST`, else `0` |
| `http_route(request)` | the router below |

`http_route` is a small ready-made handler:

| Request | Response |
| --- | --- |
| `GET` or `HEAD` `/` | `200` HTML page linking to `/api` |
| `GET` or `HEAD` `/api` | `200` JSON `{"name":"upi","status":"ok","path":"/api"}` |
| other method on `/` or `/api` | `405` `method not allowed` |
| anything else | `404` `not found` |

The request `path` never contains the query string, so `/api?x=1`
still routes to `/api`. Note that `true`/`false` become `1`/`0` in
records, so `http_json` sends a bare `1` for them; send text like
`"ok"` when the JSON must not contain one.

Serve the router directly, or handle your own paths first and fall
through to it:

```
use "http"

to handle request:
    let is_get be http_is_get(request)
    when is_get and field "path" of request == "/hello":
        give http_text "hello from a custom route"
    give http_route(request)

serve website on port 8080 with handle
```

A handler is an ordinary function, so it can be tested without
serving: call it with a request record (`method`, `path`, `query`,
`body`, `headers`) and check the response record's fields.
`examples/stdlib-http.upi` does exactly that for `/`, `/api`,
`/hello`, and an unknown path, and prints each status, type, and
body; uncomment its last line to serve the same handler.

## gpu — GPU compute helpers

The gpu phrases (`gpu available`, `gpu info`, `gpu add a and b`,
`gpu multiply a and b`, `gpu dot a and b`, `gpu sum a`,
`gpu relu a`, `gpu matmul a and b`) are native builtins, not
module functions. They compute in float32 on an NVIDIA GPU when
one is present and on the CPU otherwise, with the same results.
The module adds `gpu_backend` (`"cuda"` or `"cpu"`), `gpu_name`,
and `gpu_scale numbers and factor`. Full detail, thresholds, and
limits are in [GPU.md](GPU.md).
