# 1A · Cloudflare website and account lifecycle

Part of the [HOA implementation plan](REQ-CREDENTIAL-MANAGEMENT.md). Deliver the [administrator and member website](REQ-RESIDENT-APPLICATION.md) independently of any gate. Use Descope as the initial managed OpenID Connect (OIDC) issuer for the production Cloudflare deployment. Local tests use a test issuer and synthetic records.

The website is in [`web/`](../web/README.md). [INSTALL-WEBSITE.md](INSTALL-WEBSITE.md) is its deployment runbook and lists what the owner has to provide. §5 says what is built and what is still to be proven with the real services.

## 1. Deployable application

Use a Rust Cloudflare Worker compiled to WebAssembly with `workers-rs`, Workers Static Assets for public HTML/CSS/browser JavaScript, and D1 for relational storage. Prefer a small responsive browser UI. No Python services, migrations or build scripts. The Rust choice applies to the website and its cloud APIs. Pi and ESP32 projects remain C++17 with their existing toolchains.

| Setting | Production target or example |
| --- | --- |
| Worker / custom domain | `opengate-web` / `https://opengate.page` |
| Sign-in / registered callback | `/sign-in` / `https://opengate.page/auth/callback` |
| Storage bindings | `DB` for D1, `ASSETS` for public files |
| `OIDC_ISSUER` | `https://api.descope.com/<PROJECT_ID>` using the Descope project's exact Issuer URL |
| `OIDC_CLIENT_ID` | `<APPLICATION_CLIENT_ID>` from the Descope confidential OIDC application |
| `OIDC_CLIENT_SECRET` | Application client secret stored as a Cloudflare Worker secret. No production default. |
| `OIDC_REDIRECT_URI` | `https://opengate.page/auth/callback` |
| `OIDC_SCOPES` | `openid email profile descope.custom_claims` |
| Other Worker secrets | `SESSION_KEY`, `CREDENTIAL_KEYS` and `LOOKUP_KEYS`, generated independently per environment with the operator tool. No production defaults. |
| Proposed timeouts | 7 days to accept an invitation, 30 minutes idle, 12 hours absolute session lifetime, 5 minutes for recent MFA |

Deliver a self-contained `web/` project with a locked Rust build, pinned Wrangler version and compatibility date, environment-specific Wrangler configuration, SQL migrations, synthetic seed command, bootstrap tool, automated tests and deployment runbook. Keep public assets free of protected content. Route `/auth/*`, `/api/*` and sign-in through the Worker before static fallback. Never serve the application shell as an API error. Disable public alternate production endpoints and caches for protected responses. Reject unexpected hosts and insecure production origins.

Document a clean local setup, staging and production. Isolate databases, secrets and hostnames. Use a separate test issuer or nonproduction Descope application for staging. Reserve the production client and callback for production. Confirm zone control and existing routes before attaching the apex domain. Apply migrations to staging, smoke-test sign-in and the complete PIN lifecycle, back up production and document rollback of both Worker and schema. List all bindings and explain secret generation, credential backup and key rotation. A release must be reproducible from a clean checkout. No domain changes or live credentials are needed to run CI.

Use D1 uniqueness and foreign-key constraints. In one transactional batch commit each authorized mutation with its audit entry, idempotency result, affected area revisions and durable distribution work. Guard changes against concurrent membership or revision changes. A failed precondition must abort all dependent writes, including when a conditional update affects zero rows. Use primary-consistent reads for authorization and credential reveals. Protect PINs and any rendered block snapshots with authenticated encryption and versioned external keys. Use a separate keyed lookup for collision checks scoped to site and area. Never store plaintext PINs in jobs, audit records or idempotency responses.

## 2. Sign-in and enrollment

Descope verifies identity and authentication factors. OpenGate owns invitations, site memberships, roles, gate permissions, sessions and PINs in D1. A Descope account or successful MFA alone grants no HOA permissions. Keep Descope-specific settings and claim mapping in the Worker authentication adapter. The gate, Code Manager and Phase 2 guest invitation exchange have no Descope dependency.

### 2.1. Configure Descope

1. Register one **Confidential** federated OIDC application for the production website. Allow only the exact production callback in Approved Redirect URLs. Copy the application client ID and secret into the Worker configuration. Never expose the secret to browser code or use a Descope management key for sign-in.
2. Discover endpoints and signing keys from `<OIDC_ISSUER>/.well-known/openid-configuration`. Pin discovery to the configured issuer and require an exact issuer match. Keep the authorization code exchange and token validation in the Rust Worker.
3. Configure a Descope-hosted flow with **Force Authentication** enabled. Require a fresh email one-time code for each login. Offer an administrator path that additionally verifies a time-based code (TOTP) from an authenticator app for the same identity. During initial administrator enrollment, require setup and a successful TOTP challenge before activating privileges. Offer the setup only to a user who has no authenticator app yet. Otherwise access to an administrator's email would be enough to replace the second factor. An existing administrator who loses that factor must use the recovery procedure in §3.
4. Configure a Descope **Custom Claims** action on each successful branch to set `opengate_auth` in the signed OIDC ID token. This is an OpenGate-defined string. Set it to `email_otp` after email verification alone and `email_otp_totp` only after both challenges succeed in this run. Never inherit an earlier value or derive it from browser input, a stored role, or enrollment status. Request `descope.custom_claims` so the Worker receives it. Do not assume that Descope session-token claims are present in the ID token.
5. Include setup and rotation instructions in the deployment runbook. Keep OTPs, authenticator seeds, authorization codes, tokens and client secrets out of logs, application-generated links and browser storage. Redact callback query parameters in request logs.

### 2.2. Enrollment and authorization

1. **Bootstrap.** An authorized operator runs a one-time deployment command against the selected environment to create the HOA, timezone, gate areas and a pending invitation for a named administrator email. Allow only one outstanding bootstrap per site. Record the action. Never promote the first visitor. Expired bootstrap invitations can be replaced by the operator until the first administrator activates.
2. **Invite.** An active administrator selects a site, household, allowed gates, individual email and role. Store a pending invitation with expiry. For another administrator require recent MFA. Supply the inviter with the standard `https://opengate.page/sign-in` link to send directly. Descope delivers the email verification code. The HOA shares the sign-in link directly. The link carries no secret or role.
3. **Authenticate.** Use the authorization code flow with PKCE (S256), a one-use state and nonce bound to the initiating browser, the configured callback and confidential client authentication. Validate the ID token with a maintained OIDC library. Check signature, issuer, audience, expiry, nonce and subject. Require a nonempty email, boolean `email_verified=true` and a recognized `opengate_auth` value. Reject missing, malformed or untrusted evidence. Match the invited address after trimming input and lowercasing the domain only. Never infer aliases from dots or plus signs.
4. **Accept.** Show matching pending invitations only to the verified intended user. Require explicit acceptance. Administrator activation and every administrator session require `email_otp_totp`. An email-only login may start the MFA flow but must never activate administrator privileges. In one transaction check expiry, unused status, current inviter authority (or valid bootstrap), role, address and scope, consume the invitation and activate the membership. Concurrent acceptance creates one membership. Use the provider's immutable `(iss, sub)` as the account key. Never merge two accounts or transfer an active membership on email match alone.
5. **Operate.** One account may hold multiple memberships. Require explicit selection of an active site. Recheck role, ownership and gate permissions on the server for each request. A member reads only individually assigned PINs. Rotate opaque server-managed sessions at sign-in and privilege changes. Use Secure, HttpOnly, SameSite cookies and CSRF protection. End the session on logout or timeout. Require fresh provider authentication on recovery and recent MFA for privilege changes, replacements and administrator recovery.

### 2.3. Recent MFA

For a new administrator invitation, role or permission change, PIN replacement or administrator recovery, require a successful two-factor transaction started less than five minutes ago. Record the start time in the Worker before redirecting. At five minutes or later require a new flow using `prompt=login`. Verify both factors again, match the current `(iss, sub)`, rotate the session and recheck the operation's permissions. A refreshed token, a later token issue time or an existing Descope session cannot extend this window. Reject a cancelled challenge or identity change without performing the action. Logout ends the OpenGate session immediately.

## 3. Changes and termination

| Action | Required effect |
| --- | --- |
| Expire, cancel or resend invitation | Pending grants give no access. Expire at the deadline. Resend creates a new record and invalidates the old one. Cancel outstanding invitations issued by a departing or demoted administrator. |
| Change role or gate scope | Require a current revision. Invalidate affected sessions. Require MFA before activating an administrator grant. Remove PINs for lost gates. Role demotion alone preserves separately authorized member access. |
| Suspend membership | Immediately deny site access, terminate affected sessions, revoke assigned PINs and enqueue their removal. In Phase 2 revoke sponsored passes subject to the [offline limits](REQ-VISITOR-PASS.md). |
| Reinstate | Recheck identity, role and scope. Require new PIN assignments. No previously revoked pass or PIN becomes valid again. |
| Move out or transfer ownership | Close the old membership permanently and apply suspension effects. Invite the new owner separately. Never transfer an existing PIN or reactivate a closed membership. Preserve audit history under the site's retention policy. |
| Lost login or changed email | Descope handles same-subject identity recovery. For a lost administrator factor, require independent HOA identity verification, revoke existing sessions and require fresh MFA after factor reset. Email alone cannot restore administrative access. Revoke sessions on reported compromise. A new subject requires administrator verification outside the website, closure of the old grant and a fresh invitation. Never auto-link on email change. |

Prevent removal, suspension or demotion of the last active administrator transactionally. Enroll a second administrator before handover. If all administrators are locked out, require documented operator verification of HOA authority, audited replacement enrollment with MFA and revocation of compromised access. Keep emergency recovery outside the public application. Never offer a public bootstrap route.

## 4. Exit tests

- Deploy a preview against isolated D1 and a test issuer. Verify an empty installation, repeatable migrations, one-time bootstrap, administrator MFA, login, logout, session expiry, recovery and rollback. No live gate, visitor routes or QR keys required.
- Before production, exercise the actual hosted Descope flow with a nonproduction client and synthetic accounts. Verify discovery, client authentication, PKCE, callback and nonce handling, verified email and both signed `opengate_auth` values. Confirm that an invited member can sign in with email OTP and an administrator can enroll and verify TOTP. Document the settings and outcomes without retaining tokens.
- Reject wrong issuer or audience, invalid signature, mismatched nonce, missing or unknown proof, email-only administrator access and an MFA-authenticated nonmember. Retry email-only sign-in after an MFA session and verify no earlier proof survives. Test a changed subject, cancellation, five-minute boundary, revoked membership and factor recovery. A failed Descope integration check blocks production sign-in rollout. Never relax the verification rules to make a test pass.
- Exercise wrong email, unverified address, reused callback, invitation expiration, cancellation, concurrent acceptance, provider subject change, stale sessions, attempted cross-household reads and concurrent last-admin removals.
- Run the [website acceptance tests](REQ-RESIDENT-APPLICATION.md). Simulate distribution in tests only. The real 1A website reports saved changes as awaiting connection or installation. It must never claim the gate has changed.
- Check the Worker bundle, logs, browser storage, D1 audit, URLs, static assets and error responses for secrets. Race two edits and force a failed write. Verify rollback across records, audit and distribution work.

## 5. As implemented

Choices that the requirements leave open. They can be changed.

* **One transaction, checked inside it.** Each change is one D1 batch. Every precondition (revision, role of the actor, state of the invitation, last administrator) is a statement of the same batch that fails when it no longer holds, and then nothing of the batch is stored. The answer is 409.
* **Recent MFA** is asked for exactly where §2.3 asks for it: inviting an administrator (also again), changing a membership and replacing a code. Issuing, taking over, revealing and revoking a code need an administrator session, which always began with both factors, but at most 12 hours ago.
* **Administrator activation.** A member who is made administrator has the new rights only after signing in with both factors. Until then the website shows this, and they do not count as the last administrator.
* **Every membership belongs to a household.** The operator tool creates one for the HOA itself, in which the first administrator is.
* **Sign-in evidence.** `opengate_auth` counts only at the top level of the ID token. Descope places claims that a browser can set elsewhere (`nsec`). The token must have been issued during this sign-in, with a tolerance of one minute, and be signed with RS256 or ES256.
* **Codes.** Encrypted with AES-256-GCM, bound to their site, gate and ID. A keyed hash finds duplicates. Old codes remain recorded, so that none is given out twice. The key lists allow a change of keys while the website runs.
* **Gate slots.** A new code takes the lowest free slot, and a replacement keeps the slot. A revoked code keeps its slot until the gate confirms, which cannot happen before 1B. Until then a gate has room for 2,500 codes including all that were ever revoked.
* **Work for the gates.** The table `gate_blocks` has one row for each block that was ever changed, with the revision of the last change. 1B sends what is not confirmed. In 1A nothing writes a confirmation. Only tests simulate it.
* **Operator.** Creating a site, adding a gate, appointing an administrator when there is none, and ending a person's sessions are commands on the operator's computer, with their own Cloudflare login (`npm run operator -- help`).

| Requirement of §4 | State |
| --- | --- |
| Rules for sign-in, invitations, memberships, codes and recovery, including wrong tokens, races and failed writes | Automated: Rust tests with SQLite, and browser tests with the built Worker and a local D1 database |
| Desktop and phone size, keyboard, cancelled sign-in, lost connection, Back after sign-out, sign-out in another tab | Automated browser tests in Chromium |
| No secret in files, logs, history, addresses and errors | Automated |
| Packages for staging and production | Built in every automatic check, never deployed from there |
| Deployment to Cloudflare, migration of a remote database, rollback and restore | **Open.** Needs the Cloudflare account |
| The real Descope flow with both values of `opengate_auth` | **Open.** Needs the Descope projects. Production waits for it. |
| Other browsers, and real phones | **Open.** Part of the staging test |

Descope configuration references include [OIDC federated applications](https://docs.descope.com/identity-federation/applications/oidc-apps), [MFA flows](https://docs.descope.com/mfa-and-step-up/mfa), [custom claims](https://docs.descope.com/flows/actions/custom-claims) and [OIDC ID token claims](https://docs.descope.com/management/token).

Platform references include [Rust Workers](https://developers.cloudflare.com/workers/languages/rust/), [static assets](https://developers.cloudflare.com/workers/static-assets/), [custom domains](https://developers.cloudflare.com/workers/configuration/routing/custom-domains/), [D1 batch transactions](https://developers.cloudflare.com/d1/worker-api/d1-database/) and [OpenID Connect Core](https://openid.net/specs/openid-connect-core-1_0.html).
