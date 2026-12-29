# Status site

A tiny website with HTML pages and a JSON API. The handler uses
the `http` standard library helpers. `serve website` accepts
connections concurrently.

```sh
./native/upi examples/showcase/status-site/main.upi
# open http://127.0.0.1:8080/
# JSON: http://127.0.0.1:8080/api
```

Pass a port as the first argument to bind somewhere else:
`./native/upi examples/showcase/status-site/main.upi 3000`.
