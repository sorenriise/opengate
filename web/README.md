# The website

Administrators of a homeowners association manage members and access codes here, and members see their own codes. This is phase 1A: no gate is connected yet, and the website says so next to every code.

| To | Read |
| --- | --- |
| install it, and run it afterwards | [INSTALL-WEBSITE.md](../docs/INSTALL-WEBSITE.md) |
| know what it must do | [REQ-WEB-DEPLOYMENT-ACCOUNTS.md](../docs/REQ-WEB-DEPLOYMENT-ACCOUNTS.md), [REQ-RESIDENT-APPLICATION.md](../docs/REQ-RESIDENT-APPLICATION.md) §§1–3 |

## Try it on your computer

You need [Node.js](https://nodejs.org) 22 or later and [rustup](https://rustup.rs), on macOS or Linux, and no account anywhere.

```sh
cd web
npm ci
npm run dev
```

The first start builds the Worker and takes a few minutes. Then open `http://localhost:8787`. A test sign-in page takes the place of Descope: choose any address and which codes were "entered". `admin@example.test` with both has the invitation to administer an invented site. Every other address is a stranger until you invite it.

The records are in `.wrangler/` and the local keys in `.dev.vars`. Delete both to start again. Ctrl+C stops everything.

## Test it

```sh
npx playwright install chromium      # once
npm test
```

* **Rules** (`cargo test`, in `crates/site/tests`): every request with a real SQLite database, a simulated clock and a simulated sign-in service that can also lie. They cover sign-in, invitations, roles, codes, races and failed writes.
* **The whole website** (`tests/website.test.js`): the built Worker in Wrangler's local runtime with a D1 database, used through Chromium at desktop and phone size.

The [automatic checks](../.github/workflows/ci.yml) run the same on every pull request, with `cargo fmt`, `cargo clippy` and a build of the packages for staging and production. Nothing is deployed from there.

## How it is built

A Rust [Cloudflare Worker](https://developers.cloudflare.com/workers/languages/rust/) answers every request. It stores its records in a D1 database, which is SQLite. The pages are plain HTML, CSS and JavaScript without a build step.

| Part | Contents |
| --- | --- |
| `crates/site` | All rules and all answers. It knows nothing of Cloudflare: time, random numbers, database and network come through the `Platform` trait, so that the tests can supply their own. |
| `crates/worker` | Connects `site` to Cloudflare |
| `crates/operator` | `npm run operator -- help`: what only the operator may do, such as creating a site |
| `migrations` | The database, with a description of every table |
| `public` | The pages. They contain nothing private and decide nothing. |
| `tests` | Browser tests, the test sign-in service and `npm run dev` |
| `wrangler.toml` | The settings for local use, staging and production |

Two rules to keep when changing it:

* **A change is one batch.** Everything that belongs together (the record, the history, the work for the gate and the memory of the request) goes into one call of `write`, which succeeds or fails as a whole. Whatever must still be true at that moment is a statement on the table `guard` in the same batch, not a query before it.
* **Nothing secret leaves its place.** Codes are in the database only encrypted, and are in no log, error, history or stored answer. Log lines never contain anything that came from a request.
