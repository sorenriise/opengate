# Apple Wallet and Google Wallet integration

**Website Phase 2 · optional post-v1 requirements.** Offer saved visitor passes after the browser QR works independently. Phase 1 has no Wallet dependency.

## 1. Experience and access

Offer **Add to Apple Wallet** and **Add to Google Wallet** on eligible visitor pages. The visitor explicitly saves a pass. Preserve browser access if the visitor declines, the provider is unavailable or the device is unsupported. Explain how to open Wallet manually before arrival.

The backend checks the owner or matching guest session and [pass eligibility](REQ-VISITOR-PASS.md) on each request. Keep provider signing keys separate from gate keys. The provider receives only the finished presentation data it needs. Never include a resident PIN, fallback PIN, private label, address, household ID, invitation token, gate key or MQTT configuration. Treat the pass, QR and save link as bearer secrets.

## 2. Common data contract

| Field | Rule |
| --- | --- |
| Identity | One opaque stable identifier per provider and issued pass, unique within the issuer. Persist mapping and update version. |
| QR value | The exact 47 ASCII characters of the [signed credential](REQ-SIGNED-QR-CREDENTIAL.md), including all spaces and punctuation. No URL, formatting or terminator. |
| Display | Public HOA and entrance labels, visitor designation, site-local validity and brief presentation instructions. |
| Validity | Convert both UTC endpoints to provider timestamps without losing seconds. The Pi enforces the actual interval. |
| Relevance | Zero to ten authorized entrances in configured priority order. Validate latitude from −90 to 90 and longitude from −180 to 180. Omit invalid coordinates and report errors. |

Scan the signed credential fixture from the browser and both provider renderers. Compare decoded bytes exactly. Wallet controls the physical QR rendering and may choose a different version or error correction level. Qualify actual devices before enabling each provider.

## 3. Provider adapters

### Apple Wallet

- Use an Apple Developer Pass Type ID and matching certificate. Build a generic pass with stable `passTypeIdentifier` and `serialNumber`, required issuer fields and artwork. Sign the package server-side using Apple's supported procedure. Deliver a `.pkpass` with `application/vnd.apple.pkpass` over HTTPS and disable caching.
- Use `barcodes` with `PKBarcodeFormatQR`, an exact string `message` and an ASCII-compatible encoding. Include `expirationDate` for every pass. Use `locations` and optional `relevantText` for entrance suggestions. Keep lock-screen text generic, for example “Main gate nearby. Tap for your pass.”
- Preserve identity on reissue. Where updates are enabled, authenticate pass update requests using a separate per-pass secret. Mark a revoked pass void and make updated content available. Handle duplicate device registrations and removals idempotently.

### Google Wallet

- Configure a Wallet issuer, authorized service account and approved publishing access before guest rollout. Prepare a generic class for shared presentation and a unique generic object per issued credential. Use test accounts during onboarding.
- Set `barcode.type` to `QR_CODE`, `barcode.value` to the exact signed QR text, `validTimeInterval` for the applicable window and `merchantLocations` on the object for eligible entrances. Avoid class-wide locations that suggest another area's gate.
- Use the official save flow with a server-signed JWT, preferably referencing a pre-created object by opaque ID. Never place the Google save URL in SMS or logs. Reuse object identity on retries and update its lifecycle state when revoked or expired.

Before release, confirm eligibility of this physical-access use case with each provider, including any additional approval for sensitive information. If a provider cannot be enabled, hide its action and preserve browser presentation. Track signing credential expiration and test key rotation independently of gate operation.

## 4. Arrival, offline use and invalidation

Proximity is a convenience. The phone may suggest the pass on the lock screen or show a notification requiring a tap. Google controls distance and dwell time and requires Wallet notifications and precise, always-on location permission. A vehicle may reach the reader before any suggestion. Never promise an exact radius, automatic full-screen display or automatic opening. Neither the PWA nor OpenGate servers need to track the visitor's location. Defer optional iBeacon experiments until GPS-based behavior has been measured.

A saved static QR should remain presentable without a new OpenGate request. Test airplane mode. Provide instructions to open Wallet manually in advance. Saving a pass, receiving a suggestion or tapping a notification cannot trigger an actuator command.

On revocation, stop new issuance immediately. Queue supported provider updates independently of gate operation, retry transient failures and record the last outcome without sensitive content. Never reuse an old pass identity for a replacement credential. Wallet updates can be delayed or missed. The [QR Validator](REQ-QR-VALIDATOR.md) can still admit saved copies until expiry.

## 5. Acceptance tests

- Test scheduled and active visitor issuance, expired sessions, attempted cross-pass downloads, simultaneous saves, provider failures and expired signing credentials. Inspect logs and browser caches for leaks.
- On physical iPhone and Android devices, open from SMS, save, reopen offline and scan at the gate simulator. Repeat with notifications and location denied. Confirm manual access always remains possible on supported devices.
- Approach each authorized entrance at walking and driving speed. Record device, OS, permissions, suggestion timing and misses. A missed suggestion is an observation. A wrong-area coordinate, unreadable saved QR or missing manual route is a defect.
- Revoke while one device is offline. Verify new downloads stop. Test that a saved barcode and screenshot still work within the window and both fail at expiry without a provider update.

## 6. Provider references

[Apple pass distribution](https://developer.apple.com/documentation/walletpasses/distributing-and-updating-a-pass), [Apple lock-screen relevance](https://developer.apple.com/documentation/walletpasses/showing-a-pass-on-the-lock-screen), [Google web issuance](https://developers.google.com/wallet/generic/web), [Google generic object](https://developers.google.com/wallet/reference/rest/v1/genericobject), [Google nearby notifications](https://developers.google.com/wallet/generic/use-cases/trigger-push-notifications).
