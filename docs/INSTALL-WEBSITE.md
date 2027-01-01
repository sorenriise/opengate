# INSTALL-WEBSITE.md — Installing and running the website (phase 1A, v1.0)

How to bring the website in [`web/`](../web/README.md) to `https://opengate.page`, first as a staging copy and then for real, and how to run it afterwards. What it does and why is in [REQ-WEB-DEPLOYMENT-ACCOUNTS.md](REQ-WEB-DEPLOYMENT-ACCOUNTS.md) and [REQ-RESIDENT-APPLICATION.md](REQ-RESIDENT-APPLICATION.md). To try it on your own computer you need none of this, only [`npm run dev`](../web/README.md).

**Not yet done anywhere.** The website is complete and tested with a local database and a test sign-in service. It has not yet met the real Descope and Cloudflare services. Section 5 is that test, and it comes before production.

**No gate is connected in phase 1A.** Codes that are issued, replaced or revoked here change nothing at a gate. The website says so next to every code. The connection comes with [phase 1B](REQ-CODE-DISTRIBUTION.md).

## 1. What is needed

Everything in this table has to come from the owner of the system. Nothing in it is in the repository yet.

| Needed | Where from | Goes to |
| --- | --- | --- |
| Cloudflare account with the domain `opengate.page` as an active zone | [dash.cloudflare.com](https://dash.cloudflare.com). The domain's registrar must name Cloudflare's name servers. | Your login, for `npx wrangler login` |
| Workers Paid plan (recommended) | Cloudflare, Workers & Pages, Plans | The free plan allows 10 ms of computing time for a request, which a sign-in may exceed, and restores the database only to the last 7 days instead of 30. |
| Two Descope projects, one for staging and one for production | [app.descope.com](https://app.descope.com), set up as in [section 2](#2-set-up-descope) | Project ID and Client ID of each: `web/wrangler.toml`. Client Secret of each: a Worker secret. |
| Two database IDs | Printed when you create the databases in [section 3](#3-set-up-cloudflare) | `web/wrangler.toml` |
| Name and time zone of the site | For example `Oak Hills` and `America/Los_Angeles` | `create-site` in [section 4](#4-install-staging) |
| For each gate: area, `node_id` of its Keycode Validator, name for residents | Area and `node_id` exactly as in `/etc/opengate/validator.json` on the gate's Pi. The name is free, such as `Main gate`. | `create-site` |
| Email address of the first administrator, and a second person who becomes administrator next | The second one matters: if the only administrator loses access, only the operator can help. | `create-site`, then an invitation on the website |
| How long the history is kept | A decision of the HOA. Until there is one, nothing is deleted. | [Section 7](#history-and-what-is-kept) |

Project IDs, Client IDs and database IDs are not secret and belong in `web/wrangler.toml` in the repository. The secrets never do. Keep them in a password manager.

You also need a computer with Git, [Node.js](https://nodejs.org) 22 or later and [rustup](https://rustup.rs). rustup fetches the right Rust version by itself.

```sh
git clone https://github.com/sorenriise/opengate.git
cd opengate/web
npm ci
npx wrangler login
```

All commands below run in `web/`.

## 2. Set up Descope

Do this in the staging project first. When [section 5](#5-check-staging) has passed, repeat it in the production project with the production address. Separate projects keep test people and their authenticator apps apart from real ones.

The names of menus and actions are from Descope's documentation in January 2027 and may differ a little in the console.

### The sign-in flow

Create a flow, for example with the ID `opengate`:

1. **Email code.** A screen that asks for the email address, then the action that signs up or signs in with a one-time code by email, then the screen for that code.
2. **Condition** on `user.totp`, which says whether this person has an authenticator app.
3. **If true:** ask for the code of the authenticator app and check it with *Sign In / TOTP*. Then the action **Custom Claims** with the string `opengate_auth` = `email_otp_totp`. Then the end of the flow.
4. **If false:** a screen with two buttons.
   * *Continue*: **Custom Claims** with `opengate_auth` = `email_otp`, then the end.
   * *I am an administrator*: the action *Update User / TOTP*, which shows the QR code for the app, then a check of a code from the app. Then **Custom Claims** with `opengate_auth` = `email_otp_totp`, then the end.

What must be right, because the website relies on it:

* The two values are written exactly as above, in lower case. Any other value, or none, and the website refuses the sign-in.
* `email_otp_totp` is set only at the end of a path in which both codes were entered just now.
* **A person who already has an authenticator app is never offered to set up a new one.** Otherwise somebody who can read an administrator's email could become that administrator.
* There is no other way through the flow: no password, social sign-in, passkey, text message, trusted device or skipped step.
* The claim is set by the *Custom Claims* action only. Do not also set `opengate_auth` in a JWT template, on the user, or from the browser.

### The application

**Applications**, **+ Application**, a generic **OIDC** application:

| Setting | Value |
| --- | --- |
| Client type | **Confidential** |
| Flow Hosting URL | The address with your flow: `https://auth.descope.io/<Project ID>?flow=opengate` |
| Force Authentication | On |
| Approved Redirect URLs | Exactly one. Staging: `https://staging.opengate.page/auth/callback`. Production: `https://opengate.page/auth/callback`. No wildcard. An empty list would allow any address. |
| Attribute scopes | Leave empty. Once it has entries, scopes that are not listed are refused, and the website asks for `openid email profile descope.custom_claims`. |

Note three things: the **Project ID**, which is the last part of the Issuer URL, the **Client ID** and the **Client Secret**. The website needs no management key.

## 3. Set up Cloudflare

Create the databases. `wnam` is western North America; take the [location](https://developers.cloudflare.com/workers/wrangler/commands/d1/) nearest to the site.

```sh
npx wrangler d1 create opengate-staging --location wnam
npx wrangler d1 create opengate --location wnam
```

Each command prints a `database_id`. If Wrangler offers to add it to the configuration, decline. Replace every `REPLACE_WITH_…` in `web/wrangler.toml` instead:

| In `web/wrangler.toml` | Value |
| --- | --- |
| `OIDC_ISSUER` in `[env.staging.vars]` and `[env.production.vars]` | The Issuer URL of that Descope project: `https://api.descope.com/<Project ID>` |
| `OIDC_CLIENT_ID`, in both | The Client ID of that project's application |
| `database_id`, in both | The ID that was printed |

Commit this change, so that what runs can always be built again from the repository.

Then look at the DNS records of `opengate.page`. Wrangler creates the records and certificates for `staging.opengate.page` and `opengate.page` itself, but not where a CNAME record with that name exists. If something else runs at `opengate.page` today, decide first what happens to it.

## 4. Install staging

Only invented people and codes belong here, with email addresses whose mail you can read.

```sh
npx wrangler d1 migrations apply DB --remote --env staging
npm run deploy:staging
```

The first build takes a few minutes. `https://staging.opengate.page` now answers that the website is not ready, because its secrets are missing. Create them:

```sh
npm run --silent operator -- keys > keys.staging
cat keys.staging                     # store the three lines in your password manager
npx wrangler secret bulk keys.staging --env staging
npx wrangler secret put OIDC_CLIENT_SECRET --env staging    # asks for Descope's Client Secret
rm keys.staging
```

**`CREDENTIAL_KEYS` cannot be replaced if it is lost.** Cloudflare does not show secrets again, and without this key nobody can read the codes in the database.

Create the site and the invitation for its first administrator:

```sh
npm run operator -- create-site --env staging \
  --name "Test site" --time-zone America/Los_Angeles \
  --gate "main:validator-main:Main gate" \
  --gate "pool:validator-pool:Pool gate" \
  --admin you@example.com
```

Open `https://staging.opengate.page`, sign in with that address, choose *I am an administrator*, set up the authenticator app and accept the invitation. The invitation is valid for 7 days. If it runs out, create a new one with `npm run operator -- appoint --env staging --site <ID> --admin <email>`; `npm run operator -- show --env staging` prints the ID of the site.

## 5. Check staging

This is the test with the real services that could not be done before. All of it has to work before production. If a sign-in fails, change the settings in Descope. Never make the website less strict.

| Do this | It must |
| --- | --- |
| Sign in with an address that nobody invited | End on a page without any site, household or code |
| As the invited administrator, sign in with the email code only | Say that the authenticator app is needed, and not accept the invitation |
| Sign in with both codes and accept | Show the administration of the site |
| Sign out and in again as administrator | Ask for email code **and** app code, and **not** offer to set up a new app |
| Invite a member. Sign in as this person in another browser with the email code only, and accept | Show *My codes* and no administration |
| Issue a code to the member, and take over an existing one with 4 or 5 digits and a leading zero | Show both to the member, hidden until they press *Show code* |
| Wait more than five minutes, then replace a code | Ask for both codes again, return to the same place, then replace it |
| At that question, cancel, and another time sign in as a different person | Change nothing, and say why |
| Revoke a code | Remove it from the member's list at once. The administrator still sees it as waiting for removal. |
| Invite a second administrator, and then suspend the first | Work, and sign the first one out. Suspending the last one must be refused. |
| Sign out, then press Back | Show no codes |
| Repeat the member's steps on a phone | Work in the same way |
| Look at the codes and at *History* | Say that the gate is not connected, and list every step without a code |
| In Cloudflare, open the Worker's logs | Show only lines such as `GET /auth/callback 303`, without codes, addresses or tokens |
| Practice [going back to an older version](#update-and-go-back) and [restoring the database](#backup-and-restore) | Work as described |

Write down the date, the flow's settings and the result, without any tokens or codes.

## 6. Install production

Repeat section 2 in the production project, then the same steps with `production` in place of `staging`:

```sh
npx wrangler d1 migrations apply DB --remote --env production
npm run deploy:production            # from now on https://opengate.page belongs to the website
npm run --silent operator -- keys > keys.production
cat keys.production                  # password manager. Never use staging's keys here.
npx wrangler secret bulk keys.production --env production
npx wrangler secret put OIDC_CLIENT_SECRET --env production
rm keys.production
npm run operator -- create-site --env production --name … --time-zone … --gate … --admin …
```

The operator's commands ask you to type `production` before they change anything. Afterwards invite the second administrator on the website.

Existing codes are taken over one by one: open a person who has accepted their invitation, press *Issue a code* and enter the code they have. The two test codes of the bench system, `1882` and `111222`, are refused because they are printed in this repository.

## 7. Run it

### Update and go back

```sh
git pull && npm ci
npx wrangler d1 time-travel info opengate --env production    # note the bookmark
npx wrangler d1 migrations apply DB --remote --env production
npm run deploy:production
```

Always the same on staging first. To go back to the version before, `npx wrangler rollback --env production`. That does not change the database, so a migration must keep working with the version before it: add tables and columns in one release, and remove old ones in a later one. Only if a migration itself did damage, also restore the database.

### Backup and restore

Cloudflare keeps the database's past by itself, on the paid plan for 30 days. For a copy outside Cloudflare:

```sh
npx wrangler d1 export opengate --remote --env production --output opengate-backup.sql
```

The copy contains names and email addresses in plain text, and the codes encrypted. Store it encrypted, apart from the keys, and keep the keys that were in use when it was made.

To restore, ask all administrators to make no changes, then:

```sh
npx wrangler d1 export opengate --remote --env production --output before-restore.sql
npx wrangler d1 time-travel restore opengate --env production --timestamp 2027-01-31T12:00:00Z
npm run --silent operator -- keys | grep SESSION_KEY    # enter the part after = in the next command
npx wrangler secret put SESSION_KEY --env production
```

* The new `SESSION_KEY` signs everybody out. Otherwise sessions that had ended would be valid again.
* **Revocations made after that time are undone.** Compare *History* with the audit records in `before-restore.sql` and repeat what is missing: revoked codes, suspended or closed memberships, cancelled invitations. Do this before anyone uses the website.
* From phase 1B on, no gate may receive the restored codes before this is done. That hold does not exist yet ([REQ-CODE-DISTRIBUTION.md](REQ-CODE-DISTRIBUTION.md) §6).
* `time-travel restore` prints a bookmark with which it can be undone.

### Change the keys

| Key | How |
| --- | --- |
| `SESSION_KEY` | Put a new one. Everybody has to sign in again. |
| `CREDENTIAL_KEYS`, `LOOKUP_KEYS` | These are lists, and the first key is the one in use. Get a new key from `operator -- keys`, call it `k2` and put both: `k2:<new>,k1:<old>`. Every 15 minutes the website moves 100 codes to the new key. When its log says `maintenance: all codes use the current keys`, put `k2:<new>` alone. Keep the old key as long as you have backups from that time. |
| `OIDC_CLIENT_SECRET` | Create a new one in Descope and put it. Sign-ins fail in between, and nothing else does. |

If a key may have been seen by somebody, change all of them, and replace the residents' codes as well if `CREDENTIAL_KEYS` was among them.

### Lost access

| What happened | What to do |
| --- | --- |
| A member has a new email address | If the address is changed on the same user in Descope, nothing else is needed. Otherwise check who the person is, close the old membership, invite the new address and issue new codes. Nothing moves over by itself. |
| An administrator has lost the authenticator app | Make sure, in person or by a call to a number you already know, that it is them. Another administrator changes their role to member, which ends their sessions. Remove the app from their user in Descope. They sign in, choose *I am an administrator* and set up the new app. Only when they say that it works, make them administrator again. Without these steps, their mailbox alone would be enough to become administrator. |
| The only administrator has lost it | The same check. Then run `npm run operator -- end-sessions --env production --email <email>`, remove the app in Descope, and stay on the line until they have set up the new one. |
| An account was taken over | Another administrator suspends the membership, which ends its sessions and revokes its codes. Then repair the account in Descope. |
| Nobody can sign in as administrator any more | The operator checks who may act for the HOA, then appoints somebody: `npm run operator -- appoint --env production --site <ID> --admin <email> --reason "<why>" --close <membership ID>`. `--close` ends the membership of the administrator who is gone, with sessions and codes. The reason is recorded in the history, so name no private details. |

Whoever can log in to the Cloudflare account can do all of this. Protect that account with two factors, and the Descope account too.

### History and what is kept

The website records every change and every time a code was shown, without the code. It deletes expired sessions, sign-ins and repeated-request records by itself. It does not delete the history, old memberships or old codes: an old code stays recorded, encrypted, so that it is never given out again. If the HOA sets a period for the history, a later release has to apply it.

Cloudflare keeps the log lines for a few days. They contain method, path and status, and what failed, but no codes, email addresses or sign-in data. Do not turn on invocation logs in `web/wrangler.toml`: they would record the address of `/auth/callback` with its one-time code.

## 8. What is where

| Worker | Staging | Production |
| --- | --- | --- |
| Name, address | `opengate-web-staging`, `staging.opengate.page` | `opengate-web`, `opengate.page` |
| `DB` | D1 database `opengate-staging` | D1 database `opengate` |
| `ASSETS` | The public files in `web/public` | The same |
| `SIGN_IN_LIMIT`, `ACCOUNT_LIMIT`, `SENSITIVE_LIMIT` | 30 sign-in steps per minute and address, 300 requests and 60 changes or shown codes per minute and person | The same |
| Variables | `OIDC_ISSUER`, `OIDC_CLIENT_ID`, `OIDC_REDIRECT_URI`, `OIDC_SCOPES` in `web/wrangler.toml` | The same |
| Secrets | `OIDC_CLIENT_SECRET`, `SESSION_KEY`, `CREDENTIAL_KEYS`, `LOOKUP_KEYS` | The same names, other values |
| Schedule | Every 15 minutes: cleanup and change of keys | The same |

The addresses at `workers.dev` are turned off. A request for any other host name is refused.

## 9. If something does not work

| Message | Reason |
| --- | --- |
| "The website is not ready yet." | A setting is missing, or still says `REPLACE_WITH_…`. The Worker's log names it. |
| "The sign-in service does not answer at the moment." | `OIDC_ISSUER` is wrong, or Descope is not available. The log says which step failed. |
| "The sign-in could not be verified." | The log says why. Usually the Client Secret is wrong, or `opengate_auth` is missing: check the *Custom Claims* action on **each** path of the flow, and the scope `descope.custom_claims`. |
| "You did not confirm with your authenticator app" | The flow went along the path for the email code only. |
| Descope shows an error before the code is asked for | The address in Approved Redirect URLs is not exactly the one in `OIDC_REDIRECT_URI`, or the application has attribute scopes. |
| Codes cannot be shown after a change of keys | The old key is missing from `CREDENTIAL_KEYS`. Put it back at the end of the list. |
