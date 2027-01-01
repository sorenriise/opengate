# Signed visitor QR credential

**Website Phase 2 · proposed post-v1 requirements.** The [management service](REQ-CREDENTIAL-MANAGEMENT.md) issues this credential. The [QR Validator](REQ-QR-VALIDATOR.md) verifies it locally on the Pi 5. The [reader](REQ-QR-READER.md) transports the exact text. The SMS link is a separate invitation to a web page.

## 1. Symbol budget

Render one standard QR Code **Version 3, error correction Q** in a single alphanumeric segment. The 29 × 29 symbol needs a clear white border of at least four modules on every side (37 × 37 including that border). Use black on white, integer-sized modules, no overlays, no ECI or FNC1, and no appended newline. Size for the available screen and test the actual reader under glare.

Version 3-Q holds 47 alphanumeric characters or 32 bytes in byte mode. The text is exactly `OG` followed by [RFC 9285 Base45](https://www.rfc-editor.org/rfc/rfc9285) of the 30 binary bytes below. Fifteen pairs give 45 characters, leaving exactly two for `OG`. No delimiter, URL, JSON, padding or additional characters fit. A 48th alphanumeric character would require at least Version 4 at Q. See the [QR capacity table](https://www.qrcode.com/en/about/version.html).

Preserve spaces (including a final space), punctuation and case through all transports. Never trim, percent-decode or normalize the token. Require the exact length, prefix and alphabet. Reject Base45 triples above 65535 and any encoding that fails a decode/re-encode equality check. Wallet providers may select their own symbol parameters. Require the same decoded text and qualify each renderer separately.

## 2. Wire format

All fields are unsigned. Multi-byte integers use network byte order. The wire version is independent of the QR symbol version.

| Offset | Bytes | Field | Interpretation |
| --- | ---: | --- | --- |
| 0 | 1 | `version_key` | High nibble 1, low nibble site key ID 0–15 |
| 1 | 1 | `gate_id` | 0 invalid, 1 all gates in this HOA, 2–255 one configured gate |
| 2–3 | 2 | `entry_meta` | Low 10 bits carry the opaque metadata reference used for audit. Upper six must be zero. |
| 4–7 | 4 | `valid_from` | Inclusive UTC Unix second |
| 8–11 | 4 | `expires_at` | Exclusive UTC Unix second |
| 12–13 | 2 | `sequence` | Unique per HOA and UTC date of `valid_from`, 0–65535 |
| 14–29 | 16 | `tag` | Full AES-128-CMAC over ASCII `OG` followed by bytes 0–13 |

Allocate the sequence transactionally across all gates and keys for that start date. Never recycle it on cancellation, wrap it or mint a new pass on an idempotent retry. Fail issuance on exhaustion. Keep the mapping to the management record server-side. No name, phone number, PIN, slot or household ID is required in the symbol.

Accept only whole seconds with `0 <= valid_from < expires_at <= 4294967295`. Convert both endpoints to milliseconds using checked 64-bit multiplication by 1000 for comparisons with MQTT times. Never round or extend a window for clock skew. The earliest valid instant is the start and the first invalid instant is the end. Keep timestamps in UTC across time zone and daylight-saving changes.

## 3. Authentication and key management

Use a maintained library implementing [AES-CMAC](https://www.rfc-editor.org/rfc/rfc4493) and constant-time tag verification. This shared-key authenticator provides integrity and authenticity. The contents are visible and copies work throughout the validity window. Anyone holding a verification key could also issue passes. Restrict keys to the protected server signer and authorized QR Validator processes.

Provision independent random keys per HOA through a protected channel outside MQTT. Never reuse a broker password, RF key, invitation secret or Wallet key. Install a new key on all targeted validators before selecting it for issuance. Keep the previous key until its last pass expires, then remove it. Do not reuse an ID while an earlier key is still needed. Emergency removal invalidates all passes under that key on updated validators. Reject unknown keys and versions without fallback.

## 4. Interoperability fixture

Synthetic test data only. Key ID 0 uses the public test key `000102030405060708090a0b0c0d0e0f` (hex). Gate 1, metadata 42, start 1800000000, end 1800086400 and sequence 9 produce the following values.

| Item | Expected value |
| --- | --- |
| Header in hex | `1001002a6b49d2006b4b23800009` |
| Tag in hex | `c74d10258a7c8add60c883220ca4ab39` |
| Decoded QR text | `OG212.00FPDUOQHPD/L4900 8P%12$MH:OHQAC0QG-Q13TL` |

Check the literal space between `900` and `8P`. Test independent issuer and Pi implementations against this vector. Assert the rendered version, level and single segment. Test leading zero bytes, a final Base45 space, invalid triples, wrong lengths, altered fields, altered tag, unknown keys, foreign HOA, reserved bits, gate zero, empty intervals, maximum timestamps and exhausted sequences. Use valid tags on semantic rejection fixtures to exercise field checks.
