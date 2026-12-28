# website-starter

The smallest useful Upi website: a home page, an about page, a JSON
API route and a 404, in one readable file.

```sh
./native/upi examples/projects/website-starter/main.upi
# open http://127.0.0.1:8080/
```

Add a route by adding one `when field "path" of request == "/yours":`
block in `handle`. Honest limits: one request at a time, no HTTPS
server, no static files yet - fine for learning and small tools, not
for production traffic.
