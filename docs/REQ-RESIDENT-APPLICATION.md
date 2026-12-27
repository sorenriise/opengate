# Resident application and HOA administration website

**Proposed post-v1 requirements, draft 0.1.** This is a management website with an installable resident Progressive Web App (PWA). The existing ESP32 provisioning pages remain local equipment controls. No changes to the [original plan](IMPLEMENTATION-PLAN.md) are required.

## 1. Users and navigation

Serve a responsive HTTPS site. Support ordinary browsers without installation, a home-screen launch with a web app manifest and a standalone display mode, and a public visitor page. A visitor needs no OpenGate login. Residents and HOA administrators sign in under the [membership and session rules](REQ-CREDENTIAL-MANAGEMENT.md). Display the active site, role and area prominently. If multiple memberships exist, require explicit selection before a write.

| View | Required actions |
| --- | --- |
| My access | Show the signed-in resident's own credentials by gate, masked initially. Reveal a code or QR deliberately, show validity and offer eligible Wallet passes. |
| Visitor passes | Create a pass, filter by status, view the private label and validity, see gate confirmation, share or replace an invitation, revoke and confirm the result. |
| HOA administration | Invite, suspend and restore residents, assign households and gate areas, set visitor limits, issue or replace resident codes and revoke access. Show the impact of suspension before applying it. |
| Gate synchronization | Show desired and last confirmed revisions, confirmation age and failures per area. Distinguish pending removal from confirmed removal. Offer a retry of the same change. |
| History | Show authorized administrative changes by time, actor, household and outcome. Display credential-free gate decisions only when an approved feed exists. Distinguish acceptance from gate movement. |

Keep credential values out of lists, URLs and notifications. Never offer an actuator control. Give all controls accessible labels, support keyboard navigation, announce errors and use text alongside color. Make the QR and numeric fallback easy to enlarge on a narrow screen.

## 2. Resident workflow

1. Choose **Create visitor pass**. Select an allowed area, optional private label and validity window. Show the site time zone, effective limits and a summary before confirmation.
2. Submit once with a unique operation key. Display pending installation and allow the user to leave and return. Do not enable sharing until the [visitor lifecycle](REQ-VISITOR-PASS.md) permits it. Show a clear recovery action on failure.
3. Prepare a link through an explicit action, then offer **Share** on a user gesture. Use the device share sheet where supported. Provide **Copy link** and selectable text as fallbacks. Let the resident choose Messages, email or another target. The first release has no SMS gateway or required address book access.
4. Suggest “Your visitor pass for Main Gate is ready. Open this link and save the pass before you travel.” Append the invitation URL. Do not include the code, private label, home address or provider signing link. Cancelling the share sheet changes no permissions. Never claim delivery based on opening it.
5. Offer **Revoke pass** separately from **Replace invitation link**. Explain what happens to screenshots and saved passes. Confirm the area and expiration before revocation and show gate synchronization progress.

## 3. Visitor page

Use the [invitation exchange](REQ-VISITOR-PASS.md) before disclosing any pass-specific data. Show the public HOA and entrance names, validity in local time with zone, QR with a clear border, exact keypad digits and instructions, optional directions and [Wallet buttons](REQ-WALLET-INTEGRATION.md). For a six-digit code, enter all six digits without a trailing `#`. For an eligible shorter resident code, follow the [keypad rules](REQ-KEYPAD-ESP32.md).

Render QR locally from the code without sending it to an external image service. If rendering fails, keep the numeric fallback. Explain how to open Wallet manually and advise visitors to save before traveling. Location permission is never a condition for displaying a pass. Offer a safe unavailable page with instructions to contact the host.

## 4. Application interface

The following operations define the minimum behavior for the proposed API. All authenticated operations check membership, scope and permissions server-side. Use opaque IDs. Do not trust selected roles or household IDs from the client.

| Operation | Inputs and result |
| --- | --- |
| `GET /api/v1/me` | Authorized memberships, allowed areas and effective policy. No codes. |
| `GET /api/v1/passes` | Scoped, paginated list of pass IDs, labels, validity and confirmation status. No bearer links. |
| `POST /api/v1/passes` | Area, optional label, `valid_from`, `valid_until`. Return created pass ID, status and revision. |
| `POST /api/v1/passes/{id}/reveal` | Recheck permission and eligibility. Return exact digits and display fields with caching disabled. |
| `POST /api/v1/passes/{id}/invitations` | Visitor passes only. Create or explicitly replace the current link. Return the new URL once. |
| `POST /api/v1/passes/{id}/revoke` | Return terminal lifecycle status and separate installation state. |
| `POST /api/v1/visitor/exchange` | Exchange invitation token in the request body for a single-pass session. |
| `GET /api/v1/visitor/pass` | Return the eligible guest presentation and its opaque pass ID for Wallet requests. |
| `POST /api/v1/passes/{id}/wallet/{provider}` | Check signed-in owner or matching guest session. Return an Apple pass or Google save action. |

For administrative operations apply the same validation, audit and error conventions. Specify exact administrative routes and schemas before backend coding. Use JSON and UTC epoch milliseconds, except for binary downloads. Require an idempotency key for creates and changes. Persist the operation outcome with the change. Replaying the same key and body in the same account scope returns the same operation identity. Reject a conflicting body with HTTP 409. If an invitation response is lost, report that the link was created and offer explicit replacement, since its token cannot be recovered. Reject stale edits by revision. Use 401 for sign-in required, 403 for denied operations, 404 for inaccessible objects, 422 for invalid fields and 429 for throttling. Keep errors credential-free.

## 5. Connectivity and acceptance

Cache only versioned public application assets. Exclude protected API responses, invitations, codes, QR images, signed passes and account data from persistent browser caches. Mask secrets on backgrounding and clear private views on logout or account change. Recheck permission before redisplay. Offline, show a clear status and directions to an already saved Wallet pass. Never queue an administrative change offline.

Test the browser and installed PWA on iPhone and Android, plus desktop administration. Exercise keyboard-only navigation, a narrow screen, unavailable sharing and clipboard APIs, cancelled sharing, interrupted requests and expired sessions. Verify role isolation with direct API calls, a user switch on a shared phone, and the browser Back button. Check that the service worker cannot replay a prior visitor's response. Verify no automatic app installation, location prompt or login is needed to show the visitor QR.
