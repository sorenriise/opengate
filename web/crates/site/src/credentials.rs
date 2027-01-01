//! Access codes of a site: issuing, showing, replacing and revoking them.

use http::StatusCode;
use serde::Deserialize;
use serde_json::{Value as Json, json};

use crate::codes::{self, GateReports, GateStatus, gate_status};
use crate::db::{Row, Statement, Value};
use crate::error::{Failure, Result, conflict, invalid, not_found};
use crate::platform::Platform;
use crate::secrets::{CodeOwner, new_id};
use crate::session::{Administrator, Begin, Change, check_revision};
use crate::web::{Page, WebRequest, WebResponse, answer, ok, query, read_json};
use crate::{Site, sql};

/// How often a new random code is drawn when it turns out to be taken.
const ATTEMPTS: usize = 20;

/// The columns that `gate_json` needs, for a code `c`, its area `a` and its block `b`.
const GATE_COLUMNS: &str =
    "a.last_report_at, b.confirmed_revision, b.confirmed_at, b.failed_revision";
const GATE_JOINS: &str = "JOIN areas a ON a.site_id = c.site_id AND a.area_id = c.area_id
    LEFT JOIN gate_blocks b ON b.site_id = c.site_id AND b.area_id = c.area_id
      AND b.block_index = c.slot / 50";

#[derive(Deserialize)]
#[serde(deny_unknown_fields)]
struct NewCode {
    membership_id: String,
    area_id: String,
    /// An existing code to take over. Without it a new one is drawn.
    code: Option<String>,
}

#[derive(Deserialize)]
#[serde(deny_unknown_fields)]
struct Seen {
    revision: i64,
}

/// Which codes to end, why does not matter here.
pub struct Ending<'a> {
    pub site: &'a str,
    /// ID of one code, or of a membership for all of its codes.
    pub target: &'a str,
    /// Only the codes for these gates, or all.
    pub areas: Option<&'a [String]>,
    pub now: i64,
    pub actor: Option<&'a str>,
}

/// Revokes active codes: the website no longer shows them, and their removal is
/// queued for the gate. Their slots stay taken until the gate confirms.
pub fn end_codes(ending: &Ending) -> Vec<Statement> {
    const CHOSEN: &str =
        "c.site_id = ?1 AND c.state = 'active' AND (c.id = ?2 OR c.membership_id = ?2)
        AND (?3 IS NULL OR c.area_id IN (SELECT value FROM json_each(?3)))";
    let statement = |sql: String, more: &[Value]| {
        let areas = ending.areas.map(|areas| Json::from(areas).to_string());
        let mut params = vec![ending.site.into(), ending.target.into(), areas.into()];
        params.extend_from_slice(more);
        Statement { sql, params }
    };
    let now = Value::from(ending.now);
    vec![
        statement(
            format!(
                "UPDATE areas SET revision = max(revision + 1, ?4)
                 WHERE site_id = ?1 AND area_id IN (SELECT c.area_id FROM credentials c WHERE {CHOSEN})"
            ),
            std::slice::from_ref(&now),
        ),
        statement(
            format!(
                "INSERT INTO gate_blocks (site_id, area_id, block_index, changed_revision, changed_at)
                 SELECT DISTINCT c.site_id, c.area_id, c.slot / 50, a.revision, ?4
                 FROM credentials c JOIN areas a ON a.site_id = c.site_id AND a.area_id = c.area_id
                 WHERE {CHOSEN}
                 ON CONFLICT (site_id, area_id, block_index) DO UPDATE
                 SET changed_revision = excluded.changed_revision, changed_at = excluded.changed_at"
            ),
            std::slice::from_ref(&now),
        ),
        statement(
            format!(
                "INSERT INTO audit (at, site_id, actor_id, action, target_id, area_id, revision, outcome)
                 SELECT ?4, c.site_id, ?5, 'code_revoked', c.id, c.area_id, a.revision, 'done'
                 FROM credentials c JOIN areas a ON a.site_id = c.site_id AND a.area_id = c.area_id
                 WHERE {CHOSEN}"
            ),
            &[now.clone(), ending.actor.into()],
        ),
        statement(
            format!(
                "UPDATE credentials AS c SET state = 'removing', ended_at = ?4, revision = revision + 1,
                   change_revision = (SELECT a.revision FROM areas a
                                      WHERE a.site_id = c.site_id AND a.area_id = c.area_id)
                 WHERE {CHOSEN}"
            ),
            &[now],
        ),
    ]
}

/// State of a code at the gate, apart from what the website has recorded.
fn gate_json(row: &Row, now: i64) -> (GateStatus, Json) {
    let status = gate_status(
        row.int("change_revision"),
        GateReports {
            last_report_at: row.opt_int("last_report_at"),
            confirmed_revision: row.opt_int("confirmed_revision"),
            failed_revision: row.opt_int("failed_revision"),
        },
        now,
    );
    let confirmed = matches!(status, GateStatus::Confirmed | GateStatus::Stale);
    (
        status,
        json!({
            "status": status.name(),
            "confirmed_at": confirmed.then(|| row.opt_int("confirmed_at")).flatten(),
            "last_report_at": row.opt_int("last_report_at"),
            "revision": row.int("change_revision"),
        }),
    )
}

/// A code that is ready to be written.
struct DraftedCode {
    id: String,
    code: String,
    lookups: Vec<String>,
}

impl<P: Platform> Site<'_, P> {
    // For the person who owns the codes

    pub async fn my_codes(&self, request: &WebRequest) -> Result<WebResponse> {
        let session = self.require_session(request).await?;
        let now = self.platform.now();
        let rows = self
            .read(sql!(
                format!(
                    "SELECT c.id, c.site_id, c.area_id, c.digits, c.change_revision, c.created_at,
                       a.label AS gate, h.label AS household, {GATE_COLUMNS}
                     FROM credentials c {GATE_JOINS}
                       JOIN memberships m ON m.id = c.membership_id
                       JOIN households h ON h.id = m.household_id
                     WHERE m.account_id = ?1 AND m.state = 'active' AND c.state = 'active'
                     ORDER BY c.site_id, a.label, h.label, c.created_at, c.id"
                ),
                &session.account_id,
            ))
            .await?;
        let items: Vec<Json> = rows
            .iter()
            .map(|row| {
                json!({
                    "id": row.text("id"),
                    "site_id": row.text("site_id"),
                    "area_id": row.text("area_id"),
                    "gate": row.text("gate"),
                    "household": row.text("household"),
                    "digits": row.int("digits"),
                    "created_at": row.int("created_at"),
                    "at_gate": gate_json(row, now).1,
                })
            })
            .collect();
        Ok(ok(&json!({ "items": items })))
    }

    pub async fn reveal_my_code(&self, id: &str, request: &WebRequest) -> Result<WebResponse> {
        let session = self.require_session(request).await?;
        let allowed = sql!(
            "INSERT INTO guard (ok) SELECT 0 WHERE NOT EXISTS (
               SELECT 1 FROM credentials c
                 JOIN memberships m ON m.id = c.membership_id
                 JOIN membership_areas p ON p.membership_id = m.id AND p.area_id = c.area_id
                 JOIN sessions s ON s.account_id = m.account_id
               WHERE c.id = ?1 AND c.state = 'active' AND m.state = 'active' AND s.token_hash = ?2)",
            id,
            &session.token_hash,
        );
        self.reveal(id, allowed, &session.account_id).await
    }

    /// Shows a code once it is recorded who asked. One transaction checks the
    /// right, writes the history and reads the code.
    async fn reveal(&self, id: &str, allowed: Statement, account: &str) -> Result<WebResponse> {
        let result = self
            .platform
            .batch(vec![
                allowed,
                sql!(
                    "INSERT INTO audit (at, site_id, actor_id, action, target_id, area_id, revision, outcome)
                     SELECT ?2, site_id, ?3, 'code_shown', id, area_id, change_revision, 'done'
                     FROM credentials WHERE id = ?1",
                    id, self.platform.now(), account,
                ),
                sql!("SELECT site_id, area_id, sealed, seal_key FROM credentials WHERE id = ?1", id),
            ])
            .await;
        let rows = match result {
            Ok(results) => results.into_iter().next_back().unwrap_or_default(),
            Err(error) if error.is("constraint failed: guard") => return Err(not_found()),
            Err(error) => return Err(error.into()),
        };
        let row = rows.first().ok_or_else(not_found)?;
        let owner =
            CodeOwner { site: &row.text("site_id"), area: &row.text("area_id"), credential: id };
        let code =
            self.config.vault.open(owner, &row.text("seal_key"), &row.text("sealed")).ok_or(
                Failure::Internal("a stored code cannot be decrypted; check CREDENTIAL_KEYS"),
            )?;
        Ok(ok(&json!({ "id": id, "code": code })))
    }

    // For administrators

    async fn codes(
        &self,
        site: &str,
        id: Option<&str>,
        request: Option<&WebRequest>,
        page: &Page,
    ) -> Result<Vec<Json>> {
        let filter = |name| request.and_then(|request| query(request, name));
        // `open`: everything that opens the gate or may still do so.
        let state = filter("state").unwrap_or_else(|| "all".to_owned());
        if !matches!(state.as_str(), "all" | "open" | "active") {
            return Err(invalid("state", "The state is one of all, open and active."));
        }
        let now = self.platform.now();
        let rows = self
            .read(sql!(
                format!(
                    "SELECT c.id, c.area_id, c.membership_id, c.digits, c.state, c.origin, c.revision,
                       c.change_revision, c.replaces, c.created_at, c.ended_at,
                       (SELECT n.id FROM credentials n WHERE n.replaces = c.id) AS replaced_by,
                       a.label AS gate, x.email, h.reference AS household_reference,
                       h.label AS household_label, {GATE_COLUMNS}
                     FROM credentials c {GATE_JOINS}
                       JOIN memberships m ON m.id = c.membership_id
                       JOIN accounts x ON x.id = m.account_id
                       JOIN households h ON h.id = m.household_id
                     WHERE c.site_id = ?1 AND (?2 IS NULL OR c.id = ?2)
                       AND (?3 IS NULL OR c.membership_id = ?3) AND (?4 IS NULL OR c.area_id = ?4)
                       AND (?5 = 'all' OR c.state = 'active' OR (?5 = 'open'
                         AND c.state <> 'removed' AND coalesce(b.confirmed_revision, 0) < c.change_revision))
                     ORDER BY c.state <> 'active', h.reference, x.email, a.label, c.created_at DESC, c.id
                     LIMIT ?6 OFFSET ?7"
                ),
                site, id, filter("membership_id"), filter("area_id"), state, page.limit(), page.offset,
            ))
            .await?;
        Ok(rows
            .iter()
            .map(|row| {
                let (status, at_gate) = gate_json(row, now);
                let active = row.text("state") == "active";
                let gone = matches!(status, GateStatus::Confirmed | GateStatus::Stale);
                json!({
                    "id": row.text("id"),
                    "membership_id": row.text("membership_id"),
                    "email": row.text("email"),
                    "household": { "reference": row.text("household_reference"), "label": row.text("household_label") },
                    "area_id": row.text("area_id"),
                    "gate": row.text("gate"),
                    "digits": row.int("digits"),
                    "origin": row.text("origin"),
                    "state": row.text("state"),
                    "may_still_open": !active && !gone && row.text("state") != "removed",
                    "replaces": row.opt_text("replaces"),
                    "replaced_by": row.opt_text("replaced_by"),
                    "created_at": row.int("created_at"),
                    "ended_at": row.opt_int("ended_at"),
                    "revision": row.int("revision"),
                    "at_gate": at_gate,
                })
            })
            .collect())
    }

    async fn code_reply(&self, status: StatusCode, site: &str, id: &str) -> Result<WebResponse> {
        let found = self.codes(site, Some(id), None, &Page { offset: 0 }).await?;
        Ok(answer(status, found.first().ok_or_else(not_found)?))
    }

    pub async fn list_codes(
        &self,
        admin: &Administrator,
        request: &WebRequest,
    ) -> Result<WebResponse> {
        let page = Page::read(request)?;
        Ok(page.answer(self.codes(&admin.site_id, None, Some(request), &page).await?))
    }

    pub async fn reveal_code(&self, admin: &Administrator, id: &str) -> Result<WebResponse> {
        let allowed = sql!(
            "INSERT INTO guard (ok) SELECT 0 WHERE NOT EXISTS (
               SELECT 1 FROM credentials c
                 JOIN memberships m ON m.id = ?3 AND m.site_id = c.site_id
                 JOIN sessions s ON s.account_id = m.account_id
               WHERE c.id = ?1 AND c.site_id = ?4 AND c.state = 'active' AND s.token_hash = ?2
                 AND m.role = 'administrator' AND m.state = 'active' AND m.admin_verified_at IS NOT NULL)",
            id, &admin.session.token_hash, &admin.membership_id, &admin.site_id,
        );
        self.reveal(id, allowed, &admin.session.account_id).await
    }

    fn draft(&self, site: &str, area: &str, code: String) -> DraftedCode {
        DraftedCode {
            id: new_id(self.platform, "code"),
            lookups: self.config.vault.lookups(site, area, &code),
            code,
        }
    }

    /// Statements that write a new active code. `old` is the code whose slot it
    /// takes over, which must have been ended before; otherwise it gets the
    /// first free slot.
    fn insert_code(
        &self,
        site: &str,
        area: &str,
        membership: &str,
        draft: &DraftedCode,
        origin: &str,
        old: Option<&str>,
    ) -> Vec<Statement> {
        let now = self.platform.now();
        let owner = CodeOwner { site, area, credential: &draft.id };
        let vault = &self.config.vault;
        vec![
            // The membership must still be allowed to have this code, and no
            // code from before a key change may be the same.
            sql!(
                "INSERT INTO guard (ok) SELECT 0 WHERE NOT EXISTS (
                   SELECT 1 FROM memberships m JOIN membership_areas p ON p.membership_id = m.id
                   WHERE m.site_id = ?1 AND p.area_id = ?2 AND m.id = ?3 AND m.state = 'active')",
                site, area, membership,
            ),
            sql!(
                "UPDATE areas SET revision = max(revision + 1, ?3) WHERE site_id = ?1 AND area_id = ?2",
                site, area, now,
            ),
            sql!(
                "INSERT INTO credentials
                   (id, site_id, area_id, membership_id, slot, digits, sealed, seal_key, lookup, lookup_key,
                    origin, state, change_revision, replaces, created_at)
                 VALUES (?1, ?2, ?3, ?4,
                   CASE WHEN ?11 IS NOT NULL THEN (SELECT slot FROM credentials WHERE id = ?11)
                   ELSE (SELECT min(free) FROM (
                       SELECT 0 AS free UNION ALL
                       SELECT slot + 1 FROM credentials
                       WHERE site_id = ?2 AND area_id = ?3 AND state IN ('active', 'removing') AND slot < 2499)
                     WHERE free NOT IN (SELECT slot FROM credentials
                       WHERE site_id = ?2 AND area_id = ?3 AND state IN ('active', 'removing')))
                   END,
                   ?5, ?6, ?7, ?8, ?9, ?10, 'active',
                   (SELECT revision FROM areas WHERE site_id = ?2 AND area_id = ?3), ?11, ?12)",
                &draft.id, site, area, membership, draft.code.len() as i64,
                vault.seal(self.platform, owner, &draft.code), vault.seal_keys.current(),
                &draft.lookups[0], vault.lookup_keys.current(), origin, old, now,
            ),
            sql!(
                "INSERT INTO gate_blocks (site_id, area_id, block_index, changed_revision, changed_at)
                 SELECT site_id, area_id, slot / 50, change_revision, ?2 FROM credentials WHERE id = ?1
                 ON CONFLICT (site_id, area_id, block_index) DO UPDATE
                 SET changed_revision = excluded.changed_revision, changed_at = excluded.changed_at",
                &draft.id, now,
            ),
        ]
    }

    /// Whether the code was ever given out for this gate, under any key.
    async fn was_used(&self, site: &str, area: &str, draft: &DraftedCode) -> Result<bool> {
        let rows = self
            .read(sql!(
                "SELECT 1 AS used FROM credentials WHERE site_id = ?1 AND area_id = ?2
                   AND lookup IN (SELECT value FROM json_each(?3)) LIMIT 1",
                site,
                area,
                Json::from(draft.lookups.clone()).to_string(),
            ))
            .await?;
        Ok(!rows.is_empty())
    }

    /// Writes a new code, and draws another one if the first is taken.
    async fn write_code(
        &self,
        change: &Change,
        place: (&str, &str),
        given: Option<String>,
        statements: impl Fn(&DraftedCode) -> Vec<Statement>,
    ) -> Result<String> {
        let (site, area) = place;
        for _ in 0..ATTEMPTS {
            let code = given.clone().unwrap_or_else(|| codes::generate(self.platform));
            let draft = self.draft(site, area, code);
            let taken = self.was_used(site, area, &draft).await?
                || {
                    match self.commit(change, statements(&draft), &draft.id).await {
                        Ok(id) => return Ok(id),
                        Err(Failure::Db(error)) if error.is("credentials.lookup") => true,
                        Err(Failure::Db(error)) if error.is("credentials.slot") => {
                            return Err(conflict(
                                "gate_full",
                                "All 2,500 places of this gate are taken. Removed codes free their place once the gate confirms.",
                            ));
                        }
                        Err(other) => return Err(other),
                    }
                };
            if taken && given.is_some() {
                return Err(conflict(
                    "code_used",
                    "This code is or was in use at this gate. Choose another one.",
                ));
            }
        }
        Err(conflict("no_free_code", "No unused code was found for this gate."))
    }

    pub async fn create_code(
        &self,
        admin: &Administrator,
        request: &WebRequest,
    ) -> Result<WebResponse> {
        let site = &admin.site_id;
        let change = match self.begin(&admin.session, request).await? {
            Begin::Repeated(id) => return self.code_reply(StatusCode::CREATED, site, &id).await,
            Begin::New(change) => change,
        };
        let new: NewCode = read_json(request)?;
        if let Some(code) = &new.code {
            if !codes::is_well_formed(code) {
                return Err(invalid("code", "A code has 4 to 6 digits."));
            }
            if codes::is_public_test_code(code) {
                return Err(invalid(
                    "public_test_code",
                    "This is a published test code. Choose another one.",
                ));
            }
        }
        let rows = self
            .read(sql!(
                "SELECT m.state, p.area_id FROM memberships m
                 LEFT JOIN membership_areas p ON p.membership_id = m.id AND p.area_id = ?3
                 WHERE m.site_id = ?1 AND m.id = ?2",
                site,
                &new.membership_id,
                &new.area_id,
            ))
            .await?;
        let owner = rows
            .first()
            .ok_or_else(|| invalid("membership_id", "Choose a person of this site."))?;
        if owner.text("state") != "active" {
            return Err(conflict("not_active", "This person has no active membership."));
        }
        if owner.opt_text("area_id").is_none() {
            return Err(invalid("area_id", "This person is not allowed to use this gate."));
        }
        let origin = if new.code.is_some() { "imported" } else { "generated" };
        let (area, membership) = (new.area_id, new.membership_id);
        let id = self
            .write_code(&change, (site, &area), new.code, |draft| {
                let mut statements = vec![admin.guard()];
                statements.extend(self.insert_code(site, &area, &membership, draft, origin, None));
                statements.push(self.audit_code(
                    admin,
                    "code_issued",
                    &draft.id,
                    json!({ "origin": origin, "member": membership }),
                ));
                statements
            })
            .await?;
        self.code_reply(StatusCode::CREATED, site, &id).await
    }

    /// History entry with the area revision that the batch has just given out.
    fn audit_code(&self, admin: &Administrator, action: &str, id: &str, detail: Json) -> Statement {
        sql!(
            "INSERT INTO audit (at, site_id, actor_id, action, target_id, area_id, revision, outcome, detail)
             SELECT ?2, site_id, ?3, ?4, id, area_id, change_revision, 'done', ?5 FROM credentials WHERE id = ?1",
            id, self.platform.now(), &admin.session.account_id, action, detail.to_string(),
        )
    }

    /// Reads an active code that an administrator wants to change.
    async fn active_code(&self, site: &str, id: &str, seen: i64) -> Result<Row> {
        let rows = self
            .read(sql!(
                "SELECT area_id, membership_id, state, revision FROM credentials WHERE site_id = ?1 AND id = ?2",
                site, id,
            ))
            .await?;
        let row = rows.into_iter().next().ok_or_else(not_found)?;
        check_revision(seen, row.int("revision"))?;
        if row.text("state") != "active" {
            return Err(conflict("not_active", "This code was already revoked or replaced."));
        }
        Ok(row)
    }

    fn guard_code(&self, site: &str, id: &str, seen: i64) -> Statement {
        sql!(
            "INSERT INTO guard (ok) SELECT 0 WHERE NOT EXISTS (
               SELECT 1 FROM credentials WHERE site_id = ?1 AND id = ?2 AND revision = ?3 AND state = 'active')",
            site, id, seen,
        )
    }

    /// Gives the same person a new code for the same gate, in the same slot.
    pub async fn replace_code(
        &self,
        admin: &Administrator,
        id: &str,
        request: &WebRequest,
    ) -> Result<WebResponse> {
        self.require_recent_mfa(&admin.session)?;
        let site = &admin.site_id;
        let change = match self.begin(&admin.session, request).await? {
            Begin::Repeated(id) => return self.code_reply(StatusCode::CREATED, site, &id).await,
            Begin::New(change) => change,
        };
        let seen = read_json::<Seen>(request)?.revision;
        let old = self.active_code(site, id, seen).await?;
        let (area, membership) = (old.text("area_id"), old.text("membership_id"));
        let new = self
            .write_code(&change, (site, &area), None, |draft| {
                let mut statements = vec![
                    admin.guard(),
                    self.guard_code(site, id, seen),
                    sql!(
                        "UPDATE credentials SET state = 'replaced', ended_at = ?2, revision = revision + 1 WHERE id = ?1",
                        id, self.platform.now(),
                    ),
                ];
                statements.extend(self.insert_code(site, &area, &membership, draft, "generated", Some(id)));
                statements.push(sql!(
                    "UPDATE credentials SET change_revision =
                       (SELECT change_revision FROM credentials WHERE id = ?2) WHERE id = ?1",
                    id, &draft.id,
                ));
                statements.push(self.audit_code(admin, "code_replaced", &draft.id, json!({ "replaces": id })));
                statements
            })
            .await?;
        self.code_reply(StatusCode::CREATED, site, &new).await
    }

    pub async fn revoke_code(
        &self,
        admin: &Administrator,
        id: &str,
        request: &WebRequest,
    ) -> Result<WebResponse> {
        let site = &admin.site_id;
        let change = match self.begin(&admin.session, request).await? {
            Begin::Repeated(id) => return self.code_reply(StatusCode::OK, site, &id).await,
            Begin::New(change) => change,
        };
        let seen = read_json::<Seen>(request)?.revision;
        self.active_code(site, id, seen).await?;
        let mut statements = vec![admin.guard(), self.guard_code(site, id, seen)];
        statements.extend(end_codes(&Ending {
            site,
            target: id,
            areas: None,
            now: self.platform.now(),
            actor: Some(&admin.session.account_id),
        }));
        let id = self.commit(&change, statements, id).await?;
        self.code_reply(StatusCode::OK, site, &id).await
    }

    /// Writes a few codes again that are protected by an older key, so that the
    /// key can be taken out of use. Returns how many are left.
    pub async fn renew_keys(&self) -> Result<i64> {
        let vault = &self.config.vault;
        let (seal_key, lookup_key) = (vault.seal_keys.current(), vault.lookup_keys.current());
        const OLD: &str = "seal_key <> ?1 OR lookup_key <> ?2";
        let rows = self
            .read(sql!(
                format!("SELECT id, site_id, area_id, sealed, seal_key FROM credentials WHERE {OLD} LIMIT 100"),
                seal_key, lookup_key,
            ))
            .await?;
        if rows.is_empty() {
            return Ok(0);
        }
        let mut statements = Vec::new();
        for row in &rows {
            let (id, site, area) = (row.text("id"), row.text("site_id"), row.text("area_id"));
            let owner = CodeOwner { site: &site, area: &area, credential: &id };
            let code = vault.open(owner, &row.text("seal_key"), &row.text("sealed")).ok_or(
                Failure::Internal("a stored code cannot be decrypted; check CREDENTIAL_KEYS"),
            )?;
            statements.push(sql!(
                "UPDATE credentials SET sealed = ?2, seal_key = ?3, lookup = ?4, lookup_key = ?5 WHERE id = ?1",
                &id, vault.seal(self.platform, owner, &code), seal_key,
                &vault.lookups(&site, &area, &code)[0], lookup_key,
            ));
        }
        self.write(statements).await?;
        let left = self
            .read(sql!(
                format!("SELECT count(*) AS left_over FROM credentials WHERE {OLD}"),
                seal_key,
                lookup_key
            ))
            .await?;
        Ok(left.first().map_or(0, |row| row.int("left_over")))
    }

    pub async fn history(
        &self,
        admin: &Administrator,
        request: &WebRequest,
    ) -> Result<WebResponse> {
        let page = Page::read(request)?;
        let rows = self
            .read(sql!(
                "SELECT u.id, u.at, u.action, u.target_id, u.area_id, u.revision, u.outcome, u.detail,
                   actor.email AS actor, a.label AS gate,
                   coalesce(i.email, person.email) AS person, h.label AS household
                 FROM audit u
                   LEFT JOIN accounts actor ON actor.id = u.actor_id
                   LEFT JOIN areas a ON a.site_id = u.site_id AND a.area_id = u.area_id
                   LEFT JOIN invitations i ON i.id = u.target_id
                   LEFT JOIN credentials c ON c.id = u.target_id
                   LEFT JOIN memberships m ON m.id = coalesce(c.membership_id, u.target_id)
                   LEFT JOIN accounts person ON person.id = m.account_id
                   LEFT JOIN households h ON h.id = coalesce(i.household_id, m.household_id, u.target_id)
                 WHERE u.site_id = ?1 ORDER BY u.id DESC LIMIT ?2 OFFSET ?3",
                &admin.site_id, page.limit(), page.offset,
            ))
            .await?;
        Ok(page.answer(
            rows.iter()
                .map(|row| {
                    json!({
                        "id": row.int("id"),
                        "at": row.int("at"),
                        "actor": row.opt_text("actor"),
                        "action": row.text("action"),
                        "target_id": row.opt_text("target_id"),
                        "person": row.opt_text("person"),
                        "household": row.opt_text("household"),
                        "gate": row.opt_text("gate"),
                        "revision": row.opt_int("revision"),
                        "outcome": row.text("outcome"),
                        "detail": serde_json::from_str::<Json>(&row.text("detail")).unwrap_or_default(),
                    })
                })
                .collect(),
        ))
    }
}
