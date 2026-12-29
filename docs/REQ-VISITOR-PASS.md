# Visitor passes and invitations

**Website Phase 2 · proposed post-v1 requirements.** Members share access through the [website](REQ-RESIDENT-APPLICATION.md). No invitation, QR or visitor PIN is part of Phase 1.

## 1. What the visitor receives

| Item | Purpose |
| --- | --- |
| Invitation | A private HTTPS link that opens one pass in a browser. Share by SMS or another chosen channel. |
| Signed QR | A reusable, time-bounded [V3-Q credential](REQ-SIGNED-QR-CREDENTIAL.md) shown to the gate reader. The same text can be saved in [Wallet](REQ-WALLET-INTEGRATION.md). |
| Presentation event ID | A new random ID assigned by the reader per physical presentation, independent of the pass. |
| Optional fallback PIN | A separately requested daily keypad code for one gate, subject to §4. |

QR issuance consumes no PIN, code-block slot or installation acknowledgement. The [QR Validator](REQ-QR-VALIDATOR.md) uses local keys, scope and time. A screenshot or printed copy can be presented repeatedly within the window. Warn the issuer about forwarding and the limits of revocation before sharing.

## 2. Creation and lifecycle

The server records creator, site, household, gate scope, opaque pass ID, sequence, key ID, metadata, optional private visitor label, start, end, issue time, revision and revocation details. Limit the label to 80 printable characters. Keep it in the management service. Do not require a phone number. The resident chooses times in the site's displayed time zone. Reject nonexistent local times and disambiguate repeated times before submission.

The proposed defaults are a start time of the current whole UTC second, a duration of 24 hours, a maximum duration of seven days and at most ten outstanding visitor passes per household. Administrators may set site-specific limits. Count scheduled and valid passes toward that limit. Enforce limits transactionally. Reject expired requests, disallowed areas and invalid windows. Require a new pass to change the scope or extend a shared pass.

For each HOA map numeric IDs 2–255 to specific commissioned entrances. Use 1 for all gates in the HOA only when authorized, including for future gates accepting that key. Never use 0 or encode a subset as all gates. Verify the intended validators are provisioned for the issuing key before enabling that scope. Allocate and authenticate the immutable pass once. Repeated downloads return identical text. Protect stored credentials like PINs.

Evaluate in order using server UTC. Use whole seconds for credential endpoints and compare to current time without a grace period.

| Condition | Display | Visitor actions |
| --- | --- | --- |
| Revocation recorded | Revoked | No new viewing, sharing or Wallet issue through the service |
| `now >= expires_at` | Expired | Same restrictions |
| `now < valid_from` | Scheduled | May share, display and save ahead of travel. Show start prominently. |
| Otherwise | Valid | May share, view, save and present repeatedly until expiry. |

Gate admission requires both the scan and decision inside the window. Opening the page or saving a pass never triggers admission.

## 3. Invitation handling

1. After checking scope and eligibility, issue an opaque, unpredictable token with at least 128 random bits. Store only its digest and association with the pass, issue time, expiration and invalidation state. Expire it no later than the pass deadline.
2. Share one HTTPS link through the resident's chosen messaging application. Place the token in the URL fragment so ordinary HTTP requests and link previews omit it. The initial GET serves a generic page with no pass details and causes no authorization change.
3. In the visitor browser, remove the fragment from visible history with `replaceState` and exchange the token via a same-origin HTTPS POST. Give the browser a pass-scoped, Secure, HttpOnly, SameSite cookie with a proposed 15-minute lifetime capped at pass expiry. Revalidate pass state and invitation generation on every protected request. An expired session can be renewed by reopening a still-valid link. Opening the link on one device must not prevent Wallet use on another.
4. Use `Cache-Control: no-store`, `Referrer-Policy: no-referrer`, no indexing and no third-party scripts on sensitive pages. Exclude the routes from service-worker caches and redact both credentials and tokens from telemetry. Rate-limit failed exchanges. Give invalid, expired and revoked links the same generic unavailable page.
5. Replacing an invitation invalidates all earlier links and guest sessions for that pass. Revoking the pass also blocks new invitations and downloads and requests supported Wallet updates. A copied QR can still open the gate until expiry. The offline validator has no per-pass revocation feed in this phase. Never report immediate gate revocation. Reissuing a pass cannot invalidate existing copies.

## 4. Optional just-in-time keypad fallback

Keep this feature disabled unless the HOA accepts the differences below and a live Code Manager can confirm pool installation. A QR-only deployment needs no pool.

- Prepare a daily pool of random six-digit PINs per area, disjoint from resident codes and other assignments. Use reserved slots within the existing table and the regular Code Manager synchronization path. Verify the correct area, local date, expected block contents and fresh confirmation before offering a code. Block allocation on stale, failed, missing or exhausted pools.
- Require an explicit online request from an active pass session during its window. Check policy and scope again. For an all-gates pass select one entrance. Atomically allocate at most one PIN per pass and site-local date, binding the chosen gate. Repeated requests return the same assignment. Reject a different gate for that day's assignment. Never disclose unused inventory or put a PIN into the QR, invitation or Wallet.
- Explain before allocation that **one allocation does not mean one use**. Installed pool entries are technically usable even before disclosure. An allocated PIN allows repeat entry and may outlast QR expiry or revocation. If policy requires the exact QR window, disable fallback.
- At the next midnight in the site's IANA zone, replace the old daily slots through normal block updates. Stop showing yesterday's PIN. Track confirmation, alert on failure and withhold fresh allocations until reconciled. Old PINs may continue working during a failed rollover. The Pi performs no per-PIN expiration or first-use invalidation.

## 5. Acceptance tests

- Issue a scheduled pass, save in advance, present twice, and verify start and exclusive end to one second with the website unavailable. Test both sides of a daylight-saving change, unauthorized scope and concurrent household limits.
- Verify previews and GET requests cause no allocation. Test stale links, replacement, multiple devices, expired sessions, link revocation and a saved QR that remains valid until expiry. Confirm no block updates on the QR path.
- Race fallback requests, including requests for different entrances. Check one allocation, pool exhaustion, disabled feature, stale confirmation, local midnight, missed updates, late recovery and no reuse of an old code.
