# HOA administration and member website

**Proposed post-v1 requirements, draft 0.4.** Follow the [two-phase plan](REQ-CREDENTIAL-MANAGEMENT.md). Deliver a responsive HTTPS website for desktop and mobile. Installation as a PWA is optional. Neither release requires a native app.

## 1. Phase 1A screens

- **Sign in.** Start at `/sign-in` and redirect to Descope for a one-time code sent by email. Administrators also verify an authenticator-app code. Descope handles code entry. After the Worker validates the callback, show eligible invitations for explicit acceptance. A verified user with no active membership or invitation gets no HOA data.
- **Account and site.** Identify the active site and member, offer authorized site switching and logout, and recheck membership server-side on every operation. Require administrator MFA before showing administrator data. For sensitive operations prompt again when the five-minute MFA window expires. Follow the [1A enrollment and recovery rules](REQ-WEB-DEPLOYMENT-ACCOUNTS.md).
- **My codes.** List only the signed-in member's assigned, non-revoked PINs, grouped by site and gate. Display gate label, masked PIN, distribution status and last confirmation time. Reveal on an explicit action. Preserve leading zeros. Show a separate instruction to press `#` for 4–5 digits and to enter six digits without a terminator. Provide clear empty, pending and unavailable states. Members cannot edit codes or manage other accounts.
- **Administration.** Within the selected site, find a household and member, invite an individual, resend or cancel a pending invitation, maintain memberships and allowed gates, and inspect masked assignments. Issue, import, explicitly reveal, replace or revoke a code. Confirm the owner and gate before changes. Show the status at the gate (§2.2) separately from the website record. Warn about unconfirmed removals. Provide a credential-free change history.
- Keep all visitor passes, visitor invitations, QR and Wallet controls and endpoints out of Phase 1. Invitations to become a member or administrator are part of it. Never expose MQTT or a remote open action. Before [1B](REQ-CODE-DISTRIBUTION.md) connects a live manager, display changes as saved and awaiting gate connection. No simulated installation in production.

## 2. Phase 1A API

All paths are relative to `/api/v1`. Use opaque IDs and JSON. Require server-side authorization independent of UI visibility. Scope admin routes to sites the administrator manages. Derive the member from the session for all personal views.

| Method and route | Behavior |
| --- | --- |
| `GET /me/invitations` | Only pending, unexpired invitations for the authenticated verified email. No PINs. |
| `POST /me/invitations/{id}/accept` | Accept the specified invitation once after verifying address, scope, current authority and required MFA. |
| `GET /me` | Active memberships, roles and allowed areas. No codes. |
| `GET /me/codes` | Only the caller's masked assignments and distribution state. |
| `POST /me/codes/{id}/reveal` | Recheck site, ownership, membership and current assignment. Audit and return exact digits with caching disabled. |
| `GET /admin/sites/{site}` | Name and time zone of the site, and its gates with the number of free places for codes. |
| `GET /admin/sites/{site}/households` | Paginated list of site households. |
| `POST /admin/sites/{site}/households` | Create a household with a site-unique reference and display label. |
| `GET /admin/sites/{site}/invitations` | Scoped invitation list with expiry and status. |
| `POST /admin/sites/{site}/invitations/{id}/resend` | Invalidate and replace a pending invitation. Return sign-in instructions to share. |
| `POST /admin/sites/{site}/invitations/{id}/cancel` | Invalidate a pending invitation immediately. |
| `GET /admin/sites/{site}/memberships` | Paginated household and membership search. |
| `GET /admin/sites/{site}/memberships/{id}` | One membership with its current revision. |
| `POST /admin/sites/{site}/invitations` | Create a pending invitation with an email, household, role and allowed areas. Return the invitation ID, expiry and standard sign-in link. No immediate membership. |
| `PATCH /admin/sites/{site}/memberships/{id}` | Update scope, role or state under the lifecycle rules. Require recent administrator MFA and verify the promoted user’s MFA before enabling administrator access. Suspend, reinstate or close membership and handle loss of scope. |
| `GET /admin/sites/{site}/codes` | Filter by owner, area or state. Return masked assignments, revisions and installation history. |
| `POST /admin/sites/{site}/codes` | Supply owner membership and allowed area. Generate six digits, or validate an explicit imported string. Return ID, revision and distribution state. |
| `POST /admin/sites/{site}/codes/{id}/reveal` | Reauthorize and audit an explicit administrator reveal. |
| `POST /admin/sites/{site}/codes/{id}/replace` | Retire the old assignment and create a replacement for the same member and gate atomically. Track the change until confirmed. |
| `POST /admin/sites/{site}/codes/{id}/revoke` | Hide the PIN immediately and request removal. Keep removal status visible to administrators. |
| `GET /admin/sites/{site}/audit` | Paginated administrative history without credentials. |

Use integer UTC epoch milliseconds for API timestamps. Require a revision on updates to existing records and an idempotency key for mutations. Commit the outcome with the change. Reauthorize retries and return the same operation identity for the same actor, scope, key and body. Reject mismatched bodies and stale revisions with 409. Return 401 for missing authentication, 403 for denied operations, 404 for inaccessible objects, 422 for invalid fields and 429 for throttling. Keep errors credential-free.

### 2.1. Form of requests and answers

| Item | Form |
| --- | --- |
| Session | Cookie `__Host-opengate-session`, set at sign-in. Sign-in and sign-out are outside the API: `GET /sign-in`, `GET /auth/confirm` to repeat both factors, `GET /auth/callback`, `POST /auth/sign-out`. |
| Every `POST` and `PATCH` | `Origin` of the website and the header `X-CSRF-Token` with the value `csrf_token` from `GET /me` |
| Every change | Header `Idempotency-Key`: 16 to 64 letters, digits or hyphens, new for each change and the same when it is repeated. Remembered for 24 hours. Revealing a code needs none, because every time it is recorded. |
| Change of an existing record | Field `revision` with the revision that was shown |
| Lists | `{"items": […], "next_cursor": …}` with 50 entries. The next page is `?cursor=<next_cursor>`. |
| Errors | `{"error": {"code": "…", "message": "…"}}`. The code is for programs, the message for people. |
| Recent MFA missing | 403 `recent_mfa_required`. Go to `/auth/confirm?next=<page>`, then repeat. |
| Site that does not exist or that the caller does not administer | The same answer for both: 403 `not_administrator` |

### 2.2. Status of a code at the gate

The website's own record and the state at the gate are two things. `at_gate.status` says what is known about the gate. Anything but `confirmed` means that the previous code may still open it.

| Status | Meaning | Possible in 1A |
| --- | --- | --- |
| `awaiting_connection` | No Code Manager has ever reported for this gate. | Always |
| `pending` | The gate has reported, but not yet this change. | No |
| `failed` | The gate reported other contents for a revision that includes this change. | No |
| `confirmed` | The gate reported that it has this change. | No |
| `stale` | Confirmed earlier, and no report for more than 30 minutes, which is two missed intervals. | No |

## 3. Phase 1A acceptance

Cache only versioned public application assets. Exclude protected API responses, codes and account data from persistent browser caches. Mask secrets on backgrounding and clear private views on logout or account change. Recheck permission before redisplay. Offline, show a clear status. Never queue an administrative change offline.

Test sign-in through the hosted Descope flow, cancelled MFA, return to the original site after reauthentication and failure of the identity service. Keep new logins and operations requiring fresh MFA unavailable during an outage. Verify that website sign-in failure produces no gate updates. Test desktop, narrow mobile screens, keyboard navigation, interrupted requests, expired sessions, Back navigation after logout and account switching on one device. Verify direct API isolation between two members of one household and another site. Test every member write attempt, removal of an administrator's privileges and duplicate submissions. Complete issue → reveal → replace → revoke with a simulated distribution adapter and no Phase 2 dependencies.

## 4. Phase 2 visitor experience and API

Add **Visitor passes** for eligible members. Choose all permitted gates in the HOA or one gate, start and end to the second in site time, and an optional private label. Require site-wide permission for all gates. Show the authorized scope, time zone, status and consequences of sharing or revoking. Follow the [visitor lifecycle](REQ-VISITOR-PASS.md).

Offer the system share sheet with SMS where available and an explicit copy-link alternative. Share only the invitation URL. Handle cancellation and unavailable APIs. A visitor opens the page without a resident account, installation or location permission. Show public gate labels, validity, instructions and the [V3-Q QR](REQ-SIGNED-QR-CREDENTIAL.md). Render locally without a third-party image service. Offer supported [Wallet actions](REQ-WALLET-INTEGRATION.md) and, only if enabled, an explicit request for a fallback PIN. Never allocate one on a page load.

| Method and route | Behavior |
| --- | --- |
| `GET /passes` | Scoped list of visitor passes with label, window and status. No bearer links. |
| `POST /passes` | Gate scope, optional label, `valid_from` and `expires_at` in milliseconds divisible by 1000. Return pass ID, status and revision. |
| `POST /passes/{id}/invitations` | Create or explicitly replace the link. Return it once. A lost response requires explicit replacement. |
| `POST /passes/{id}/revoke` | Stop further distribution and report the residual validity of saved copies. |
| `POST /visitor/exchange` | Exchange a token in the request body for a pass-scoped session. |
| `GET /visitor/pass` | Return eligible presentation, exact signed token and opaque ID only for the current guest session. |
| `POST /visitor/fallback` | Optional online request for a PIN for one authorized gate. |
| `POST /passes/{id}/wallet/{provider}` | Check owner or matching guest session and eligibility before issuing a provider response. |

Exclude invitations, QR text, images and passes from service-worker caches and telemetry. Test scheduled, expired and revoked links, cancelled sharing, failed rendering and expired guest sessions. Offline, direct visitors to an already saved pass. Confirm no earlier visitor's response can be replayed by the service worker.
