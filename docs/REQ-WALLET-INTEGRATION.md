# Apple Wallet and Google Wallet integration

**Proposed post-v1 requirements, draft 0.1.** Issue optional QR passes from the [resident and visitor website](REQ-RESIDENT-APPLICATION.md). This work does not require a native OpenGate app or changes to the M5 firmware.

## 1. Experience and access

Offer **Add to Apple Wallet** and **Add to Google Wallet** on eligible presentations. A visitor opens the invitation in a browser and explicitly saves a pass. The platform may require its own account or approval. Keep the browser QR and numeric entry available if the user declines, the provider is unavailable or the device is unsupported.

The management backend issues and signs the pass. Check the authenticated owner or pass-scoped guest session on every issuance, including retries. Visitor eligibility follows [Visitor passes §2](REQ-VISITOR-PASS.md). A resident may save their own active, confirmed credential. Never put a resident's permanent credential on a guest pass. Provider credentials, private keys and signing operations stay on the server.

Each pass displays the public HOA and gate names, resident or visitor designation, validity in site time, a readable numeric fallback and one QR. Include short arrival instructions. Never include a resident address, contact details, household ID, private label, invitation token, database key or MQTT configuration. Treat the complete pass, its barcode and provider save link as secrets. Warn that forwarding or screenshots can share access.

## 2. Common data contract

| Field | Rule |
| --- | --- |
| Provider identity | One opaque stable identifier per provider and issued credential, unique within the issuer. Persist mapping and update version. |
| QR value | The exact ASCII digit string from the credential. No URL, JSON, spaces or terminator. Use the same value as the browser. |
| Display code | Preserve leading zeroes and length. Show `#` as a separate keypad instruction only for 4–5 digits. |
| Validity | Convert service UTC milliseconds to the provider's timestamp format. Always supply the visitor end. Omit the end only for genuinely open-ended resident credentials. |
| Relevance | Zero to ten entrances belonging to the authorized area, in configured priority order. Validate finite latitude from −90 to 90 and longitude from −180 to 180. Omit invalid points and report configuration errors. |

Use a synthetic pass with code `004271` as a shared test vector. Decoding the QR on the website, Apple Wallet and Google Wallet must produce the same six bytes, hexadecimal `30 30 34 32 37 31`. Scan an actual rendered pass during acceptance testing.

## 3. Provider adapters

### Apple Wallet

- Use an Apple Developer Pass Type ID and matching certificate. Build a generic pass with stable `passTypeIdentifier` and `serialNumber`, required issuer fields and artwork. Sign the package server-side using Apple's supported procedure. Deliver a `.pkpass` with `application/vnd.apple.pkpass` over HTTPS and disable caching.
- Use `barcodes` with `PKBarcodeFormatQR`, an exact string `message` and an ASCII-compatible encoding. Include `expirationDate` for bounded passes. Use `locations` and optional `relevantText` for entrance suggestions. Keep lock-screen text generic, for example “Main gate nearby. Tap for your pass.”
- Preserve identity on reissue. Where updates are enabled, authenticate pass update requests using a separate per-pass secret. Mark a revoked pass void and make updated content available. Handle duplicate device registrations and removals idempotently.

### Google Wallet

- Configure a Wallet issuer, authorized service account and approved publishing access before guest rollout. Prepare a generic class for shared presentation and a unique generic object per issued credential. Use test accounts during onboarding.
- Set `barcode.type` to `QR_CODE`, `barcode.value` to the exact code, `validTimeInterval` for the applicable window and `merchantLocations` on the object for eligible entrances. Avoid class-wide locations that suggest another area's gate.
- Use the official save flow with a server-signed JWT, preferably referencing a pre-created object by opaque ID. Never place the Google save URL in SMS or logs. Reuse object identity on retries and update its lifecycle state when revoked or expired.

Before release, confirm eligibility of this physical-access use case with each provider, including any additional approval for sensitive information. If a provider cannot be enabled, hide its action and preserve browser presentation. Track signing credential expiration and test key rotation independently of gate operation.

## 4. Arrival, offline use and invalidation

Proximity is a convenience. The phone may suggest the pass on the lock screen or show a notification requiring a tap. Google controls distance and dwell time and requires Wallet notifications and precise, always-on location permission. A vehicle may reach the reader before any suggestion. Never promise an exact radius, automatic full-screen display or automatic opening. Neither the PWA nor OpenGate servers need to track the visitor's location. Defer optional iBeacon experiments until GPS-based behavior has been measured.

A saved static QR should remain presentable without a new OpenGate request. Test airplane mode. Provide instructions to open Wallet manually in advance. Saving a pass, receiving a suggestion or tapping a notification cannot trigger an actuator command.

On revocation, stop new issuance immediately. Queue supported provider updates separately from gate removal, retry transient failures and record the last outcome without sensitive content. Never reuse an old pass identity for a replacement credential. Wallet updates can be delayed or missed. [Local validation](REQ-CREDENTIAL-MANAGEMENT.md) controls entry even for old copies.

## 5. Acceptance tests and provider references

- Test visitor and resident issuance, expired sessions, attempted cross-pass downloads, simultaneous saves, provider failures and expired signing credentials. Inspect logs and browser caches for leaks.
- On physical iPhone and Android devices, open from SMS, save, reopen offline and scan at the gate simulator. Repeat with notifications and location denied. Confirm manual access always remains possible on supported devices.
- Approach each authorized entrance at walking and driving speed. Record device, OS, permissions, suggestion timing and misses. A missed suggestion is an observation. A wrong-area coordinate, unreadable saved QR or missing manual route is a defect.
- Revoke while one device is offline. Verify that after gate confirmation both that device's old barcode and a screenshot are denied. Verify automatic expiry at the gate without a provider update.

## 6. Provider references

[Apple pass distribution](https://developer.apple.com/documentation/walletpasses/distributing-and-updating-a-pass), [Apple lock-screen relevance](https://developer.apple.com/documentation/walletpasses/showing-a-pass-on-the-lock-screen), [Google web issuance](https://developers.google.com/wallet/generic/web), [Google generic object](https://developers.google.com/wallet/reference/rest/v1/genericobject), [Google nearby notifications](https://developers.google.com/wallet/generic/use-cases/trigger-push-notifications).
