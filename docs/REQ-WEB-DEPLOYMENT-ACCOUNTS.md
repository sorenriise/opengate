# 1A · Cloudflare website and account lifecycle

Part of the [HOA implementation plan](REQ-CREDENTIAL-MANAGEMENT.md). Deliver the [administrator and member website](REQ-RESIDENT-APPLICATION.md) independently of any gate. A production deployment needs a configured identity provider and Cloudflare zone. Local tests use a test issuer and synthetic records.

## 1. Deployable application

Use a Rust Cloudflare Worker compiled to WebAssembly with `workers-rs`, Workers Static Assets for public HTML/CSS/browser JavaScript, and D1 for relational storage. Prefer a small responsive browser UI. No Python services, migrations or build scripts. The Rust choice applies to the website and its cloud APIs. Pi and ESP32 projects remain C++17 with their existing toolchains.

| Setting | Production target or example |
| --- | --- |
| Worker / custom domain | `opengate-web` / `https://opengate.page` |
| Sign-in / registered callback | `/sign-in` / `https://opengate.page/auth/callback` |
| Storage bindings | `DB` for D1, `ASSETS` for public files |
| Identity | `OIDC_ISSUER=https://identity.example.org`, `OIDC_CLIENT_ID=opengate-web`, provider-approved administrator MFA assurance value |
| Worker secrets | OIDC client secret, session and credential protection keys. Generate independently per environment. No production defaults. |
| Proposed timeouts | 7 days to accept an invitation, 30 minutes idle, 12 hours absolute session lifetime, 5 minutes for recent MFA |

Deliver a self-contained `web/` project with a locked Rust build, pinned Wrangler version and compatibility date, environment-specific Wrangler configuration, SQL migrations, synthetic seed command, bootstrap tool, automated tests and deployment runbook. Keep public assets free of protected content. Route `/auth/*`, `/api/*` and sign-in through the Worker before static fallback. Never serve the application shell as an API error. Disable public alternate production endpoints and caches for protected responses. Reject unexpected hosts and insecure production origins.

Document a clean local setup, staging and production. Use separate databases, issuers or clients, secrets and hostnames. Confirm zone control and existing routes before attaching the apex domain. Apply migrations to staging, smoke-test sign-in and the complete PIN lifecycle, back up production and document rollback of both Worker and schema. List all bindings and explain secret generation, credential backup and key rotation. A release must be reproducible from a clean checkout. No domain changes or live credentials are needed to run CI.

Use D1 uniqueness and foreign-key constraints. In one transactional batch commit each authorized mutation with its audit entry, idempotency result, affected area revisions and durable distribution work. Guard changes against concurrent membership or revision changes. A failed precondition must abort all dependent writes, including when a conditional update affects zero rows. Use primary-consistent reads for authorization and credential reveals. Protect PINs and any rendered block snapshots with authenticated encryption and versioned external keys. Use a separate keyed lookup for collision checks scoped to site and area. Never store plaintext PINs in jobs, audit records or idempotency responses.

## 2. Sign-in and enrollment

Use a managed OpenID Connect provider with verified email, MFA and account recovery. Prefer passwordless email sign-in for members. Require provider-verified MFA for administrators. Configure a trusted issuer and exact accepted assurance claims before launch. Keep all authorization in OpenGate. A provider account alone grants no membership.

1. **Bootstrap.** An authorized operator runs a one-time deployment command against the selected environment to create the HOA, timezone, gate areas and a pending invitation for a named administrator email. Allow only one outstanding bootstrap per site. Record the action. Never promote the first visitor. Expired bootstrap invitations can be replaced by the operator until the first administrator activates.
2. **Invite.** An active administrator selects a site, household, allowed gates, individual email and role. Store a pending invitation with expiry. For another administrator require recent MFA. Supply the inviter with the standard `https://opengate.page/sign-in` link to send directly. This first version needs no outbound mail integration beyond the identity provider. The link carries no secret or role.
3. **Authenticate.** Use authorization code flow with PKCE, one-use state and nonce and an exact callback URI. Use a maintained OIDC library to validate issuer, signature, audience, time, nonce and verified email. Reject missing verification and untrusted MFA claims. Match the invited address after trimming input and lowercasing the domain only. Never infer aliases from dots or plus signs.
4. **Accept.** Show matching pending invitations only to the verified intended user. Require explicit acceptance and MFA for an administrator. In one transaction check expiry, unused status, current inviter authority (or valid bootstrap), role, address and scope, consume the invitation and activate the membership. Concurrent acceptance creates one membership. Use the provider's immutable `(issuer, subject)` as the account key. Never merge two accounts or transfer an active membership on email match alone.
5. **Operate.** One account may hold multiple memberships. Require explicit selection of an active site. Recheck role, ownership and gate permissions on the server for each request. A member reads only individually assigned PINs. Rotate opaque server-managed sessions at sign-in and privilege changes. Use Secure, HttpOnly, SameSite cookies and CSRF protection. End the session on logout or timeout. Require fresh provider authentication on recovery and recent MFA for privilege changes, replacements and administrator recovery.

## 3. Changes and termination

| Action | Required effect |
| --- | --- |
| Expire, cancel or resend invitation | Pending grants give no access. Expire at the deadline. Resend creates a new record and invalidates the old one. Cancel outstanding invitations issued by a departing or demoted administrator. |
| Change role or gate scope | Require a current revision. Invalidate affected sessions. Require MFA before activating an administrator grant. Remove PINs for lost gates. Role demotion alone preserves separately authorized member access. |
| Suspend membership | Immediately deny site access, terminate affected sessions, revoke assigned PINs and enqueue their removal. In Phase 2 revoke sponsored passes subject to the [offline limits](REQ-VISITOR-PASS.md). |
| Reinstate | Recheck identity, role and scope. Require new PIN assignments. No previously revoked pass or PIN becomes valid again. |
| Move out or transfer ownership | Close the old membership permanently and apply suspension effects. Invite the new owner separately. Never transfer an existing PIN or reactivate a closed membership. Preserve audit history under the site's retention policy. |
| Lost login or changed email | Provider handles recovery for the same subject. Revoke sessions on reported compromise. A new subject requires administrator verification outside the website, closure of the old grant and a fresh invitation. Never auto-link on email change. |

Prevent removal, suspension or demotion of the last active administrator transactionally. Enroll a second administrator before handover. If all administrators are locked out, require documented operator verification of HOA authority, audited replacement enrollment with MFA and revocation of compromised access. Keep emergency recovery outside the public application. Never offer a public bootstrap route.

## 4. Exit tests

- Deploy a preview against isolated D1 and a test issuer. Verify an empty installation, repeatable migrations, one-time bootstrap, administrator MFA, login, logout, session expiry, recovery and rollback. No live gate, visitor routes or QR keys required.
- Exercise wrong email, unverified address, reused callback, invitation expiration, cancellation, concurrent acceptance, provider subject change, stale sessions, attempted cross-household reads and concurrent last-admin removals.
- Run the [website acceptance tests](REQ-RESIDENT-APPLICATION.md). Simulate distribution in tests only. The real 1A website reports saved changes as awaiting connection or installation. It must never claim the gate has changed.
- Check the Worker bundle, logs, browser storage, D1 audit, URLs, static assets and error responses for secrets. Race two edits and force a failed write. Verify rollback across records, audit and distribution work.

Platform references include [Rust Workers](https://developers.cloudflare.com/workers/languages/rust/), [static assets](https://developers.cloudflare.com/workers/static-assets/), [custom domains](https://developers.cloudflare.com/workers/configuration/routing/custom-domains/), [D1 batch transactions](https://developers.cloudflare.com/d1/worker-api/d1-database/) and [OpenID Connect Core](https://openid.net/specs/openid-connect-core-1_0.html).
