# REQ-ARCHIVE-NODE.md — Stub Logger / Archive Node (v0.1)

## 1. Purpose and scope

The v1 logger is a small independent C++17 service on the Raspberry Pi 5, using the shared native configuration and MQTT adapters in [IMPLEMENTATION-PLAN.md](IMPLEMENTATION-PLAN.md). It subscribes to a configured list of MQTT topics or topic filters and appends the JSON objects it receives to a local log file. It does not evaluate access, trigger actuation, maintain gate state, interpret particular event schemas, or require any producer to know that a logger is running. It may be run natively on macOS/Linux for tests.

This is a best-effort, local logging stub, not a tamper-evident audit system, centralized log database, or guaranteed delivery mechanism. No remote upload, query API, dashboard, automatic rotation or retention/purge policy is required in v1. Monitor disk usage and arrange external retention/rotation before long-running deployment. Other nodes must operate normally if the logger is absent, disconnected or unable to write.

## 2. Configuration

Use the common Pi application JSON schema in [REQ-NODE-CONFIGURATION.md](REQ-NODE-CONFIGURATION.md), role `logger`, with recommended installed file `/etc/opengate/logger.json` and the standard `--config <path>` override.

| Field | Type | Default / entry policy | Sample value |
| --- | --- | --- | --- |
| `site` | String (1–128 printable UTF-8 bytes, no control characters) | Installer supplied | `"hoa-demo"` |
| `log_topics` | Nonempty array of unique MQTT topic filter strings | Installer supplied | `["hoa/gate/main/audit/keycode","hoa/gate/main/actuator/cmd/open","hoa/gate/main/actuator/result","hoa/gate/main/log/+"]` |
| `log_file` | Absolute filesystem path | Installer supplied | `"/var/log/opengate/main.jsonl"` |

`site` identifies the installation/site for downstream log consumers, independently of MQTT `area`. One site may have multiple gate areas. V1 logger instances are scoped to one configured area; deploy a separate instance for another area if needed (with unique client ID and separate output file; the site value may be shared). Topic filters are literal MQTT filters, not templates; use the actual configured area in the filter. Support exact topics and standard MQTT `+` and `#` wildcards. Reject malformed, duplicate, out-of-area or credential-bearing filters as defined in §3. Use the file path exactly as configured; do not derive it from a received message or its site field. No hardcoded subscription list: the example is the recommended starter list for the current nodes. If `log_topics` omits a topic, the logger does not subscribe to it by default.

Example configuration (placeholder credentials only):

```json
{
  "schema_version": 1,
  "role": "logger",
  "area": "main",
  "node_id": "logger-main",
  "client_id": "main-logger-main",
  "mqtt_brokers": [{"host": "127.0.0.1", "port": 1883}],
  "mqtt_username": "opengate",
  "mqtt_password": "REPLACE_MQTT_PASSWORD",
  "site": "hoa-demo",
  "log_topics": [
    "hoa/gate/main/audit/keycode",
    "hoa/gate/main/actuator/cmd/open",
    "hoa/gate/main/actuator/result",
    "hoa/gate/main/log/+"
  ],
  "log_file": "/var/log/opengate/main.jsonl"
}
```

## 3. MQTT subscriptions and data handling

* Connect using the configured independent broker credentials, a clean/nonpersistent session, retained online/offline status on the logger's own status topic, and QoS 1 subscriptions for each configured filter. Re-subscribe after reconnect. No acknowledgement from the logger is required for a gate command or validation decision; do not publish operational events, commands, decisions or provisioning updates. No offline application queue or historical backfill.
* Use actual topic matching as a guard before logging. Log only deliveries matching the configured filters. Exact delivery duplicates and retained deliveries on explicitly subscribed allowed JSON topics are logged as received, including retained snapshots received again on reconnect. The stub does not deduplicate or infer whether a retained record represents a new event.
* The broker does not restrict the logger's topics in v1 (shared site login, no ACL; see [REQ-MQTT-BROKER.md](REQ-MQTT-BROKER.md) §2), so the logger itself must subscribe only to its configured filters and publish only its own status. Treat subscription refusal as a local fault; continue receiving the other filters and do not broaden subscriptions. For all v1 logger instances, reject filters that match the credential-management subtree `hoa/gate/<area>/auth/#`, raw keypad submissions `hoa/gate/<area>/keypad/event`, or raw QR/ALPR input events (`qr/event`, `alpr/event`, future scope). In particular a root wildcard such as `hoa/gate/main/#` is not permitted. Apply the exclusion again to the actual received topic. Logs must not become a credential database.
* Use the Validator's credential-free `audit/keycode` message for decisions, not the raw keypad input. All producers of loggable topics must omit access codes, passwords, RF keys, tokens, credential blocks, inventory hashes and other secrets. Do not log raw malformed messages, credentials or config dumps in diagnostic events. See [REQ-KEYCODE-VALIDATOR.md](REQ-KEYCODE-VALIDATOR.md) §5 and the [OWASP Logging Cheat Sheet](https://cheatsheetseries.owasp.org/cheatsheets/Logging_Cheat_Sheet.html), data to exclude. The logger remains schema-agnostic; source producers and broker/filter selection establish what is safe to archive.
* Accept UTF-8 JSON objects only. A JSON array, scalar, raw text (including existing plain `online` / `offline` status payloads), invalid JSON/UTF-8 or an object with ambiguous duplicate member names is not a log record; skip it, increment a local diagnostic counter and continue without copying the raw input into diagnostics. Do not infer a JSON wrapper for non-JSON status or state messages. Bound parsing by the deployment's supported MQTT maximum packet size; oversized input must be rejected safely. Standard JSON objects with unknown fields are valid and must be preserved.

## 4. Output format and site enrichment

Use a UTF-8 JSON Lines file (one complete JSON object per line, newline terminated, no enclosing array). For each received permitted JSON object:

1. Parse the object.
2. If the top-level member `site` is absent, insert `"site": <configured site>`.
3. If it is present, preserve its original value exactly, even if different from the configured value or null. Do not replace, normalize or infer a site from the topic.
4. Serialize the resulting object as a single compact JSON line and append it to the configured file.

Preserve all original field names, values, types and nested structures; do not rename, remove or add fields other than missing top-level `site`. The serialized bytes, whitespace and key order need not be identical to the input. Keep original timestamps, event IDs and identifiers without converting them or adding a logger receipt timestamp. Do not add a topic or envelope field. A message containing a newline in a JSON string must remain one escaped JSON line on disk.

Example: a diagnostic object received on `hoa/gate/main/log/keypad-main`:

```json
{"node_id":"keypad-main","timestamp":1797638400000,"level":"info","event":"boot","message":"Node started"}
```

With configured site `hoa-demo`, append this line:

```json
{"node_id":"keypad-main","timestamp":1797638400000,"level":"info","event":"boot","message":"Node started","site":"hoa-demo"}
```

An incoming object already containing `"site":"other-site"` keeps that value.

Open the output file in append mode, create it if missing, and never clear prior complete records on restart. Ensure the parent directory is provisioned for the logger service and the file is readable/writable only by the service account and authorized administrators (e.g., mode 0600). One writer per configured file. Flush completed records promptly; no per-record power-loss durability guarantee. If a crash leaves an unterminated final partial record, report and remove only that incomplete tail before appending; do not change complete records. If opening/writing/flushing fails (e.g., disk full), report locally without the payload, discard the affected delivery, and retry opening/writing on later deliveries; do not build an unbounded in-memory backlog, rewrite existing complete records, or block any other node. If a partial write occurred, repair the incomplete tail before further appends. Use bounded processing/queueing and report dropped records locally. QoS retries, broker outages, logger outages and disk errors may produce duplicates or gaps. Neither a PUBACK nor a logged command confirms physical gate movement.

## 5. Common node diagnostic topic

All operational application nodes (ESP32 Keypad/Actuator and Pi Validator/Code Manager; future nodes may use the same contract) have a dedicated diagnostic publication topic:

`hoa/gate/<area>/log/<node_id>`

The configured node ID is the final topic level. Use QoS 1, non-retained JSON objects; each node publishes only on **its own** topic in its area (a role rule; the broker does not enforce it in v1). The logger may subscribe to `hoa/gate/<area>/log/+` as one configured filter. This topic is for operational observations, not commands or authorization. A node need not know which topics are currently logged. It may publish useful diagnostics without modifying existing functional message contracts.

| Field | Type | Requirement |
| --- | --- | --- |
| `node_id` | String | Required; configured publishing node ID, matches topic suffix. |
| `timestamp` | Integer UTC Unix epoch milliseconds | Include when synchronized wall time is valid; omit when unavailable. Never fabricate a wall clock from uptime. |
| `level` | String | Required; `debug`, `info`, `warning` or `error`. |
| `event` | String | Required; nonempty stable diagnostic name, e.g. `boot`, `storage_fault`, `mqtt_reconnected`. |
| `message` | String | Required; nonempty human-readable short description without secrets. |
| `details` | JSON object | Optional structured context, e.g. reset cause or error code, but never credentials/raw payloads. |
| `uptime_ms` | Nonnegative integer | Optional monotonic milliseconds since boot, useful when wall clock is invalid. |
| `site` | String | Optional; if already supplied, logger preserves it. Most nodes can omit it and let logger use its configured site. |

For v1 emit one logical `boot` diagnostic on the first successful MQTT connection after each process/device boot once configuration is valid (regardless of wall-clock readiness); include known reset reason in `details` if available. MQTT may retransmit it within the active session; do not emit another boot event just because of a reconnect. Additionally emit diagnostics for significant locally detected faults and relevant recoveries at the node's discretion (e.g. storage failure, repeated network failure once connected again, hardware fault, restart/reset reason). Rate-limit/coalesce repeated conditions to avoid flooding. If MQTT is down, the node cannot reliably deliver a log message; report locally and optionally emit a new recovery summary when connected. Do not block scanning, timing, authorization, or reboot waiting for logs, and do not maintain a durable or unbounded outbound log queue. A diagnostic without NTP is permitted; it never authorizes actuation. Logging uses the existing common MQTT client and config; no new per-node log publisher settings are required.

The logger reports its own file/parse/config faults via local stderr/service diagnostics and counters, not by publishing them to its subscribed log topic, to avoid feedback loops.

## 6. Tests and acceptance

* **Unit (C++17, host):** validate config, exact and wildcard topic matching, area boundaries and credential-subtree exclusions (including overly broad filters); site absent/present/different/null/nested-only; preserve nested types, strings with embedded newlines, integers and Unicode; accept arbitrary valid object fields; reject malformed JSON, duplicate member names, non-object payloads, invalid UTF-8 and oversized input without logging them. Verify each written line parses independently and no envelope/topic/timestamp field is added.
* **File tests:** append to existing file, restart and preserve previous records, create a missing file, recover a partial final line, handle unwritable file/disk-write failure with no unbounded queue, and recover later. Use temporary directories.
* **MQTT integration (isolated local broker):** verify the configured filter list alone controls subscriptions, multiple allowed topics and nodes, each node publishes diagnostics on its own topic only, the logger rejects filters for raw credential input/provision/inventory topics and never publishes commands, site insertion/preservation, reconnect and re-subscribe, QoS duplicates and retained JSON replay, plain status ignored, boot log on first connect and not every reconnect, diagnostics with no valid wall clock, node and broker restart, and gate path still operates when logger is stopped or its output is unavailable.
* **End-to-end:** accepted/rejected Validator audit records contain no access code, command/result correlate via existing IDs, boot/error events from both node types appear as JSON Lines if configured, and logger output contains no secrets. Record actual test results; no live gate needed for these tests.
