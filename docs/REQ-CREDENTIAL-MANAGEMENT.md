# HOA credential management and website implementation plan

**Proposed post-v1 requirements, draft 0.4.** These website phases are separate from the [original milestones](IMPLEMENTATION-PLAN.md). Leave M5, v1 wire formats and the [Pi stub](REQ-CODE-MANAGER.md) unchanged.

| Phase | Deliverable | Requirements |
| --- | --- | --- |
| 1A | Deployable website at `opengate.page`, administrator PIN management and members viewing their own codes | [Cloudflare deployment and accounts](REQ-WEB-DEPLOYMENT-ACCOUNTS.md) and [website §§1–3](REQ-RESIDENT-APPLICATION.md) |
| 1B | Single Raspberry Pi 5 Code Manager, immediate block updates and 15-minute index repair | [Code distribution](REQ-CODE-DISTRIBUTION.md) |
| 1C | Two Heltec boards linked by LoRa for the Internet bridge and offline gate manager | [LoRa split](REQ-CODE-MANAGER-LORA.md) |
| 2 | Visitor invitations and signed QR presentation | [Website §4](REQ-RESIDENT-APPLICATION.md), [visitor passes](REQ-VISITOR-PASS.md) and [signed credential](REQ-SIGNED-QR-CREDENTIAL.md) |
| 2 | Gate-side QR access, independent of PIN distribution | [QR reader](REQ-QR-READER.md) and [Pi 5 QR Validator](REQ-QR-VALIDATOR.md) |
| 2, optional | Save to phone Wallet and request a fallback PIN | [Wallet integration](REQ-WALLET-INTEGRATION.md) and [visitor passes §4](REQ-VISITOR-PASS.md) |

**Status, 2027-01-01.** 1A is written and tested with a local database and a test sign-in service, in [`web/`](../web/README.md). It has not yet run at Cloudflare or with Descope. [INSTALL-WEBSITE.md](INSTALL-WEBSITE.md) lists what its owner has to provide and the staging test that completes it. Nothing of the other phases exists yet.

## 1. Delivery order and responsibilities

1. **1A.** Deliver the Rust Worker, D1 migrations, responsive UI, Descope OIDC sign-in, invitation-only HOA membership and audit. Store desired PIN changes and durable distribution work. Use simulated gate confirmations only in tests. In production show pending installation until a real manager reports it.
2. **1B.** Run the connected C++17 module in one Pi 5 Code Manager process with direct Wi-Fi Internet access and local MQTT. No firmware or split is required. Verify prompt pushes, missed-update recovery and end-to-end installation reporting on a private broker. This is a usable deployment for a connected gate.
3. **1C.** Port the Code Manager to two Heltec ESP32-S3 + SX1262 boards. Split cloud access and local MQTT between the Internet bridge and gate board. Qualify LoRa transfer and local timekeeping at a gate without Internet. Retain the same website API, table layout and managed MQTT protocol. Sites with Internet can keep 1B.
4. **Phase 2.** Keep all QR features in this phase. Prove issuer and validator interoperability with the shared fixture. Integrate the reader, shared actuator and keypad indication on an isolated bench. Enable visitor passes only for commissioned gates. Add the optional capabilities independently.

The management service owns HOA records and exposes HTTPS interfaces. Admission remains local during a website outage. On the private broker, the Code Manager alone synchronizes PIN blocks with the Keycode Validator. The separate QR Validator checks signed tokens offline. Both publish the existing open command. No browser, public API, Wallet or messaging service receives broker credentials or issues commands.

## 2. Accounts and permissions

Use Descope for passwordless email verification and administrator MFA. Bind a verified OIDC identity to active memberships granted by an HOA administrator. OpenGate checks the role and site scope in D1 on every request. Support more than one household per site and more than one resident per household. Derive scope on the server for every read, write, download and export. Deny by default, including requests using another household's object IDs. Check individual ownership even within a household.

| Principal | Phase 1 | Phase 2 additions |
| --- | --- | --- |
| HOA administrator | Manage assigned sites' households, memberships and PINs. Inspect audit and installation status. | Configure gate mappings and visitor policy, inspect and revoke site passes. |
| HOA member | List and reveal only PINs assigned to that individual. No mutations or exports. | Create, share and revoke their own visitor passes within policy. |
| Visitor | No access | Access only the invited pass and enabled options. |
| Area Code Manager | Obtain only its area's PIN blocks and report installed state. | Same boundary, including optional fallback blocks. |

Use HTTPS, established identity/session libraries, administrator MFA, rate-limited sign-in and recovery, and secure, HttpOnly, SameSite session cookies with CSRF protection for writes. End sessions on logout or disablement. Require recent MFA for resident-code replacement or changes to privileges. Never accept a self-assigned role. Use the [1A account lifecycle](REQ-WEB-DEPLOYMENT-ACCOUNTS.md) for administrator bootstrap, invitation acceptance, account recovery and offboarding.

## 3. Records and allocation

| Record | Required meaning |
| --- | --- |
| Site and area | Stable site ID, local IANA time zone, area ID matching the gate configuration, public gate label, expected Validator ID |
| Household and membership | Site, household, account, role, allowed areas, lifecycle state |
| Credential | Opaque ID, site, area, household, owner, exact PIN string, opaque metadata, creation time, revocation time, assigned block and slot, revision |
| Distribution | Desired revision per area and block, last confirmed revision, digest and observation time, errors |
| Audit | Actor, operation, affected opaque IDs, time, outcome and revision. Keep access decisions separate from administrative changes. |

Use UTC epoch milliseconds for service records. Phase 1 PINs remain installed until replaced or removed. Disabling a membership ends website access immediately and requests removal of its PINs. In Phase 2 also revoke sponsored passes. Restoring membership never resurrects revoked credentials.

Generate new PINs server-side as six uniformly random decimal digits using an OS-backed random generator. Preserve leading zeroes. Import existing 4–6 digit resident codes only after checking scope and collisions. Use a transaction and uniqueness constraints on area within site plus exact code, and separately on site, area and slot. Prevent overlapping concurrent assignments. Never use a PIN a second time in the same area, neither for a new random code nor for an import. An old copy could otherwise grant access again. Refuse the bench system's codes `1882` and `111222`, which are printed in the public repository. Report code-space or slot exhaustion explicitly. Reclaim a slot after confirmed removal, independently of code reuse.

Protect recoverable codes at rest with keys outside the database. Never log codes, QR content, invite URLs, signing keys, credential tables or request bodies containing them. Audit credential reveals and edits by ID. Use synthetic data in tests. Document backup, restore, secret rotation and the site's audit retention policy before deployment.

## 4. Delivering changes to the gate

1. Commit the authorized change, audit entry and durable work item in one transaction. Assign increasing revisions per area. Retries of the same operation must produce the same result.
2. Project each PIN to a stable slot using the [Validator's packing rules](REQ-KEYCODE-VALIDATOR.md) §2. Preserve 50 blocks of 50 big-endian words, 200 bytes per block, and fill unused slots with zero words. The 10-bit `entry_meta` remains opaque. Never encode a household identity or expiration there. The value to send is open until [1B](REQ-CODE-DISTRIBUTION.md) §6. Reject allocation beyond 2,500 slots including pending removals and any reserved pool slots.
3. With a production adapter, notify the area's authenticated Code Manager promptly. It must also pull missing changes on restart, reconnection and periodic reconciliation. Follow the [1B index and revision rules](REQ-CODE-DISTRIBUTION.md) for change detection and ordering. Verify the complete authenticated content before installation.
4. Track changes per affected block. Accept confirmation only from the configured area and Validator through the manager, when a fresh installation report matches the expected block content for the desired revision. Ignore stale confirmations. A newer confirmation can cover an earlier change only if the newer applied state contains its effect. Report one status for each change as defined in the [website API](REQ-RESIDENT-APPLICATION.md) §2.2. Display the last confirmation time and show stale or missing reports explicitly.

The management adapter correlates revisions with observed block contents. The static v1 deployment is unchanged. The managed 1B/1C profile explicitly adds a local index, revision checks and correlated inventory responses to the Keycode Validator. Stub fixtures cannot confirm website changes. Until replacement or removal is confirmed, warn that the preceding PIN may still open the gate. Never route signed QR passes through this pipeline.

## 5. Acceptance tests

Use the exit tests in each linked specification as the completion criteria for that part. The following checks span the releases.

- Run 1A without gate hardware, device credentials or Phase 2 services. Exercise administrator setup, membership changes, code import, issue, replacement, revocation and member viewing.
- Test direct requests across sites and between members of the same household, stale sessions, forged roles, modified owner IDs and stale revisions. Audit all reveals and changes without leaking secrets.
- Test leading zeroes, concurrent assignments, capacity, collisions, retries and disabled accounts. Verify exact block bytes with the [Keycode Validator fixtures](REQ-KEYCODE-VALIDATOR.md).
- Simulate disconnected distribution, mismatched reports, superseding revisions, partial confirmation and recovery. A pending removal must remain visible to the administrator.
- In Phase 2 verify that issuing or expiring an ordinary QR pass changes no PIN slot, revision or inventory and requires no Code Manager acknowledgement.
