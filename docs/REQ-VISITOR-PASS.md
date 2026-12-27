# Visitor passes and invitation links

**Proposed post-v1 requirements, draft 0.1.** Applies to the future [management service](REQ-CREDENTIAL-MANAGEMENT.md). No change to the current Pi stub or deployment milestones.

## 1. What the visitor receives

A resident issues a time-limited, multi-entry pass for one authorized gate area. A visitor with a valid link can view it in a browser without an OpenGate account or application. The browser, [Wallet pass](REQ-WALLET-INTEGRATION.md) and [QR reader](REQ-QR-READER.md) all use the same six-digit credential. A keypad provides a fallback.

Keep these values distinct.

| Value | Example or form | Use |
| --- | --- | --- |
| Pass ID | `pass_7f32` (illustrative) | Management and audit reference. Possession grants no access. |
| Invitation | `https://gate.example/v/#<random-token>` | Secret link to the public pass page. Never encoded in the gate QR. |
| Credential | `004271` (synthetic) | Exactly six ASCII digits in the guest QR and on the keypad. |
| Presentation event ID | Fresh random ID for one physical scan | Correlates a decision and command. Never a stable pass identifier. |

A saved QR, screenshot or known code can be copied. Display a sharing warning to the issuer. The first release does not promise single use, identity verification or protection against forwarding.

## 2. Creation and lifecycle

The server records creator, household, area, credential ID, optional private visitor label, start, end, issue time, revision and revocation details. Limit the label to 80 printable characters. Keep it in the management service. Do not require a phone number. The resident chooses times in the site's displayed time zone. Reject nonexistent local times and disambiguate repeated times before submission.

The proposed defaults are a start time of now, a duration of 24 hours, a maximum duration of seven days and at most ten outstanding visitor passes per household. Administrators may set site-specific limits. Count scheduled, valid and unconfirmed grants toward that limit. Enforce limits transactionally. Reject expired requests, disallowed areas and invalid windows. Require a new pass to change the scope or extend a shared pass.

Track lifecycle separately from installation. Apply the following rows in order, using server UTC.

| Condition | Display | Visitor actions |
| --- | --- | --- |
| Revocation recorded | Revoked | No reveal, new invitation or wallet issue |
| `now >= valid_until` | Expired | Same restrictions |
| Current grant has no matching installation confirmation | Pending or failed | No sharing or reveal. Show status to issuer. |
| Confirmed and `now < valid_from` | Scheduled | May share and save ahead of travel. Show start prominently. |
| Confirmed and `valid_from <= now < valid_until` | Valid | May share, view and save |

Confirmation means that the intended grant and policy were installed as described in [Credential management §4](REQ-CREDENTIAL-MANAGEMENT.md). It is not live gate telemetry. A scheduled code is rejected at the gate until its start. A valid pass allows repeated presentations through its window. Closing a page, adding a pass to Wallet or displaying the QR never consumes a visit.

## 3. Invitation handling

1. After checking scope and eligibility, issue an opaque, unpredictable token with at least 128 random bits. Store only its digest and association with the pass, issue time, expiration and invalidation state. Expire it no later than the pass deadline.
2. Share one HTTPS link through the resident's chosen messaging application. Place the token in the URL fragment so ordinary HTTP requests and link previews omit it. The initial GET serves a generic page with no pass details and causes no authorization change.
3. In the visitor browser, remove the fragment from visible history with `replaceState` and exchange the token via a same-origin HTTPS POST. Give the browser a pass-scoped, Secure, HttpOnly, SameSite cookie with a proposed 15-minute lifetime capped at pass expiry. Revalidate pass state and invitation generation on every protected request. An expired session can be renewed by reopening a still-valid link. Opening the link on one device must not prevent Wallet use on another.
4. Use `Cache-Control: no-store`, `Referrer-Policy: no-referrer`, no indexing and no third-party scripts on sensitive pages. Exclude the routes from service-worker caches and redact both credentials and tokens from telemetry. Rate-limit failed exchanges. Give invalid, expired and revoked links the same generic unavailable page.
5. Reissuing a link invalidates older links and their sessions. This alone leaves saved copies of the gate code usable. For a compromised pass, revoke it and issue a different credential. Explain this distinction before the resident confirms.

## 4. Revocation and expiry

Revocation is idempotent and terminal. Immediately stop online reveal and wallet issue, invalidate links and sessions, request wallet updates where supported, and queue removal through the Code Manager. Report **Revoked — gate update pending** until the gate confirms removal. Show the last confirmation and an explicit warning that copies may still work during an outage. Do not claim instant recall. Never extend access to compensate for a delayed installation.

At expiry, the Validator locally denies the code even without the management service. The service schedules slot cleanup independently of page visits. A previously loaded page should hide the QR and fallback code on expiry and revalidate on return to the foreground. Browser time and wallet appearance never authorize entry.

## 5. Acceptance tests

- Create and repeat an invitation request after a lost response. Verify one pass, one slot and no duplicate distribution. Test concurrent issuance at the household limit.
- Confirm before sharing. Open a scheduled invitation from SMS on a phone without OpenGate installed. Check that previews reveal nothing and that the saved QR retains leading zeroes.
- Present at start minus 1 ms, start, end minus 1 ms and end. Expect deny, allow, allow and deny with the same results offline. Test a daylight-saving transition.
- Rotate a link, reopen its old session, then revoke during network loss. Verify the warning persists until confirmation, the old screenshot fails after installation, and reconnection cannot restore a revoked grant.
