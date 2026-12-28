# Bounty Scout, Upi + JavaScript combo

A bounty board in the same shape as a React app, split by strength:

- **Upi is the backend.** `main.upi` reads `data.txt` on every
  request, ranks and scores the bounties, and serves the page plus a
  JSON API. No other language is in the request path.
- **JavaScript is the frontend.** The page Upi serves carries inline
  JS that fetches `/api/items`, renders the ranked list, filters and
  sorts instantly in the browser, and re-checks every 20 seconds so
  new bounties appear live with a New badge — no build step, no
  framework download.

Run it from the repo root:

```sh
./native/upi examples/projects/bounty-scout/main.upi
```

Or from this folder, on another port:

```sh
cd examples/projects/bounty-scout
../../../native/upi main.upi 3000
```

Then open <http://127.0.0.1:8080/>. Stop it with Ctrl+C. It binds
127.0.0.1 only.

- `/` — live ranked list: search, minimum-reward and language
  filters, sort by score / reward / fewest comments / newest, a
  Live pill with pause, and stats for what is shown
- `/api/items` — the JSON the page renders (reward, repo, title,
  url, comments, language, updated, score, reasons)
- `/api` — `{"name":"bounty-scout","language":"upi","count":5}`

## Data

One bounty per line in `data.txt`:

```text
reward_usd|owner/repo|title|url|comments|language|updated
```

Edit the file and the page picks it up on the next 20-second check;
no restart needed. Order in the file does not matter.

## Honest limits

This is seed data checked on 2026-12-29, not a live GitHub feed.
Strings and HTTP bodies now fit 262144 characters, so a GitHub
search reply fits an Upi string and a live `http get` feed is
possible; wiring that feed in (with its rate limits and noise
filtering) is the next step, not done here. The server still
handles one request at a time, with no HTTPS server,
authentication, or static files yet, and the frontend polls
instead of using server-sent events.
