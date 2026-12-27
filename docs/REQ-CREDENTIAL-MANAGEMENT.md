# Credential management for HOA administrators and residents

**Proposed post-v1 requirements, draft 0.1.** Start here for the management extension. These five documents describe future work. They leave the [original milestones](IMPLEMENTATION-PLAN.md), v1 wire formats and [Pi stub](REQ-CODE-MANAGER.md) unchanged.

| Document | Owns |
| --- | --- |
| This specification | Identity, access control, credential allocation and installation at the gate |
| [Visitor passes](REQ-VISITOR-PASS.md) | Pass lifecycle, invitation security and revocation |
| [Resident application](REQ-RESIDENT-APPLICATION.md) | Browser workflows, administrator screens and API operations |
| [Wallet integration](REQ-WALLET-INTEGRATION.md) | Signed passes and optional location suggestions |
| [QR reader](REQ-QR-READER.md) | Scan behavior, MQTT observations and Validator integration |

## 1. Responsibilities and trust

The management service holds the authoritative HOA records. It exposes an authenticated HTTPS API to the website and a restricted invitation interface for guests. The gate continues to make admission decisions locally. Losing the management service must not prevent use of installed, locally valid credentials.

Follow the [gate architecture](HOA_Gate_Architecture.md). The Code Manager is the sole authority for the desired table on its area's private MQTT network. It obtains remote changes, publishes replacements and reconciles the Validator's installed inventory. The Validator knows only local provisions and its clock. The Actuator receives the existing short-lived commands. No browser, wallet, public server or SMS gateway receives MQTT credentials, connects to the private broker or issues an open command.

## 2. Accounts and permissions

Bind a verified sign-in identity to active memberships granted by an HOA administrator. Support more than one household per site and more than one resident per household. Derive scope on the server for every read, write, download and export. Deny by default, including requests using another household's object IDs.

| Principal | Permitted actions |
| --- | --- |
| HOA administrator | Manage memberships, households, gates, policies and credentials within assigned sites. Suspend or revoke access, inspect audit records and gate synchronization. |
| Resident | View their own resident credentials. Create, view, share and revoke their own guest passes within household area permissions and limits. No access to other residents' codes by default. |
| Visitor | With a valid invitation, view that pass and request its wallet formats only. |
| Area Code Manager | Obtain only its area's exported credentials and policy, report applied state. No account or household records. |

Use HTTPS, established identity/session libraries, administrator MFA, rate-limited sign-in and recovery, and secure, HttpOnly, SameSite session cookies with CSRF protection for writes. End sessions on logout or disablement. Require recent authentication for resident-code replacement or changes to privileges. Never accept a self-assigned role. Bootstrap the first administrator through a documented operator action.

## 3. Records and allocation

| Record | Required meaning |
| --- | --- |
| Site and area | Stable site ID, local IANA time zone, area ID matching the gate configuration, public gate label, optional entrance coordinates, expected Validator ID |
| Household and membership | Site, household, account, role, allowed areas, enabled state |
| Credential | Opaque ID, site, area, household, owner, resident or visitor kind, exact digit string, start and optional end, revocation time, assigned block and slot, revision |
| Distribution | Desired revision per area and block, last confirmed revision, digest and observation time, errors |
| Audit | Actor, operation, affected opaque IDs, time, outcome and revision. Keep access decisions separate from administrative changes. |

Use integer UTC epoch milliseconds for service timestamps. Keep all intervals start-inclusive and end-exclusive. The server rejects non-positive windows. Resident credentials may be open-ended. Visitor credentials always expire. Suspending a membership invalidates its sessions and requests revocation of its resident and sponsored visitor credentials. Restoring membership must not resurrect revoked credentials.

Generate new codes server-side as six uniformly random decimal digits using an OS-backed random generator. Preserve leading zeroes. Import existing 4–6 digit resident codes only after checking scope and collisions. Use a transaction and uniqueness constraints on area within site plus exact code, and separately on area plus slot. Prevent overlapping concurrent assignments. Never automatically recycle a previously shared code in this first design. A screenshot could otherwise admit a different visitor. Report code-space or slot exhaustion explicitly. Reclaim a slot after confirmed removal, independently of code reuse.

Protect recoverable codes at rest with keys outside the database. Never log codes, QR content, invite URLs, signing keys, credential tables or request bodies containing them. Audit credential reveals and edits by ID. Use synthetic data in tests. Document backup, restore, secret rotation and the site's audit retention policy before deployment.

## 4. Delivering changes to the gate

1. Commit the authorized change, audit entry and durable work item in one transaction. Assign increasing revisions per area. Retries of the same operation must produce the same result.
2. Project each credential to a stable slot using the [Validator's packing rules](REQ-KEYCODE-VALIDATOR.md) §2. Preserve 50 blocks of 50 big-endian words, 200 bytes per block, and zero unused slots. The 10-bit `entry_meta` remains opaque. Never encode a household identity or expiration there. Reject allocation beyond 2,500 slots including scheduled and removal-pending entries.
3. Notify the area's authenticated Code Manager promptly. It must also pull missing changes on restart, reconnection and periodic reconciliation. The planned compact index of partial SHA values can identify candidate changes. A policy-only edit must change the revision even if every code byte is unchanged. Verify the complete authenticated content before installation.
4. Track changes per affected block. Accept confirmation only from the configured area and Validator through the manager, for the expected installed revision and matching content. Ignore stale confirmations. A newer confirmation can cover an earlier change only if the newer applied state contains its effect. Report pending, confirmed or failed for each area. Display the last confirmation time and show stale or missing reports explicitly.

### 4.1. Required extension for time-limited access

The existing block has no dates. Removing a code remotely at its deadline cannot enforce expiry through an outage. **Require a managed, time-aware Validator before issuing time-limited credentials.**

For a managed area, pair each replacement block with a policy record for every occupied slot. Bind the area, block index, increasing revision, canonical block digest and per-slot validity windows in a single logical revision. Require a verified complete pair before activation. Reject older revisions and conflicting content at the same revision. Identical retries are harmless. Persist the pair atomically and recover it together. A missing, mismatched or damaged policy must never make a code unlimited. Retain a previous verified pair during an incomplete update, subject to its original deadlines. With no verified pair, deny that block. Use the same check for keypad and QR input.

The Validator must enforce the window locally at decision time and recheck before publishing an open command. A scan or keypad submission made before the start must also be denied, even if it arrives during the window. Deny time-dependent access when UTC is unavailable. No command can be recalled once sent. Revocation during an outage may lag until delivery. Report that lag to the operator. An expired entry is invalid even before its slot is cleared.

Keep the current full SHA-256 inventory and 30-minute reconciliation for the original bytes. Its digest alone cannot confirm policy installation. Add separate revision and policy confirmation in the future managed protocol. Never let an older provision or a v1 stub overwrite a managed area. Pin the area to the managed profile after migration.

### 4.2. Implementation boundary

Before connecting live gates, specify the versioned policy encoding, authenticated transport, acknowledgments, ordering across restart, migration and rollback compatibility. Include shared test vectors and a capability check for the installed firmware. These decisions remain open for the future Heltec and LoRa work. Use a simulated manager and Validator for management development meanwhile. Before migration, isolate the stub, replace its synthetic grants and verify the resulting inventory. Never mix test grants with resident access.

## 5. Acceptance tests

- Attempt cross-site, cross-household and role escalation operations, including direct API calls. Disable a member mid-session and check revocation work and audit output.
- Race two allocations for one slot, repeat a timed-out request, exhaust all slots, and restore a backup with older revisions. Verify no duplicate grant or silent rollback.
- Round-trip `004271` with its six-digit length. Verify a policy-only change, missing policy, mixed revisions, power loss during install, stale inventory, wrong Validator and duplicate acknowledgments.
- Disconnect upstream before a scheduled start and across expiry. Test both input paths at each boundary, unavailable UTC, outstanding revocation and reconciliation after reconnect.
- Confirm that management failure leaves other valid local entries usable and no raw credentials reach logs, traces or exported audits.
