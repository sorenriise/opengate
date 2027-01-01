//! Households, invitations and memberships.

use http::StatusCode;
use serde::Deserialize;
use serde_json::{Value as Json, json};

use crate::config::INVITATION_LIFETIME;
use crate::credentials::{Ending, end_codes};
use crate::db::{Row, Statement};
use crate::error::{Failure, Result, conflict, denied, invalid, not_found};
use crate::platform::Platform;
use crate::secrets::new_id;
use crate::session::{Administrator, AuditEntry, Begin, check_revision};
use crate::web::{Page, WebRequest, WebResponse, answer, ok, query, read_json};
use crate::{Site, sql};

/// An invitation `i` that can still be accepted at the time `?1`: the person who
/// issued it must still be an administrator.
const OPEN_INVITATION: &str = "i.state = 'pending' AND i.expires_at > ?1
    AND (i.invited_by IS NULL OR EXISTS (
      SELECT 1 FROM memberships b WHERE b.id = i.invited_by
        AND b.role = 'administrator' AND b.state = 'active' AND b.admin_verified_at IS NOT NULL))";

#[derive(Debug, Clone, Copy, PartialEq, Eq, Deserialize)]
#[serde(rename_all = "snake_case")]
enum Role {
    Member,
    Administrator,
}

impl Role {
    fn name(self) -> &'static str {
        match self {
            Self::Member => "member",
            Self::Administrator => "administrator",
        }
    }
}

#[derive(Debug, Clone, Copy, PartialEq, Eq, Deserialize)]
#[serde(rename_all = "snake_case")]
enum State {
    Active,
    Suspended,
    Closed,
}

impl State {
    fn name(self) -> &'static str {
        match self {
            Self::Active => "active",
            Self::Suspended => "suspended",
            Self::Closed => "closed",
        }
    }
}

#[derive(Deserialize)]
#[serde(deny_unknown_fields)]
struct NewHousehold {
    reference: String,
    label: String,
}

#[derive(Deserialize)]
#[serde(deny_unknown_fields)]
struct NewInvitation {
    email: String,
    household_id: String,
    role: Role,
    area_ids: Vec<String>,
}

#[derive(Deserialize)]
#[serde(deny_unknown_fields)]
struct Seen {
    revision: i64,
}

#[derive(Deserialize)]
#[serde(deny_unknown_fields)]
struct MembershipChange {
    revision: i64,
    role: Option<Role>,
    area_ids: Option<Vec<String>>,
    state: Option<State>,
}

/// An address as it is compared: without surrounding space and with the domain
/// in lower case. The part before the @ stays exactly as it was entered.
pub fn normalize_email(text: &str) -> Option<String> {
    let (name, domain) = text.trim().rsplit_once('@')?;
    let printable = |part: &str| {
        !part.is_empty() && !part.chars().any(|c| c.is_whitespace() || c.is_control() || c == '@')
    };
    let email = format!("{name}@{}", domain.to_lowercase());
    (printable(name) && printable(domain) && email.len() <= 254).then_some(email)
}

/// Text for people: trimmed, not empty, limited, on one line.
pub fn clean_text(text: &str, longest: usize) -> Option<String> {
    let text = text.trim();
    let fits = !text.is_empty() && text.chars().count() <= longest;
    (fits && !text.chars().any(char::is_control)).then(|| text.to_owned())
}

fn json_list(ids: &[String]) -> String {
    Json::from(ids).to_string()
}

/// A search text as a pattern for LIKE ... ESCAPE '\'.
fn pattern(request: &WebRequest) -> Option<String> {
    let text = query(request, "q")?;
    let escaped = text.trim().replace('\\', "\\\\").replace('%', "\\%").replace('_', "\\_");
    Some(format!("%{escaped}%"))
}

fn household(row: &Row) -> Json {
    json!({
        "id": row.text("household_id"),
        "reference": row.text("household_reference"),
        "label": row.text("household_label"),
    })
}

/// Cancels what an administrator has issued and nobody has accepted yet.
fn cancel_issued_invitations(
    site: &str,
    inviter: &str,
    now: i64,
    actor: Option<&str>,
) -> Vec<Statement> {
    vec![
        sql!(
            "INSERT INTO audit (at, site_id, actor_id, action, target_id, revision, outcome)
             SELECT ?3, site_id, ?4, 'invitation_cancelled', id, revision + 1, 'done'
             FROM invitations WHERE site_id = ?1 AND invited_by = ?2 AND state = 'pending'",
            site,
            inviter,
            now,
            actor,
        ),
        sql!(
            "UPDATE invitations SET state = 'cancelled', revision = revision + 1, changed_at = ?3
             WHERE site_id = ?1 AND invited_by = ?2 AND state = 'pending'",
            site,
            inviter,
            now,
        ),
    ]
}

/// Everything that ends with a membership: its codes, the invitations it has
/// issued and the sessions of the person.
pub fn end_access(site: &str, membership: &str, now: i64, actor: Option<&str>) -> Vec<Statement> {
    let mut statements = end_codes(&Ending { site, target: membership, areas: None, now, actor });
    statements.extend(cancel_issued_invitations(site, membership, now, actor));
    statements.push(sql!(
        "DELETE FROM sessions WHERE account_id = (SELECT account_id FROM memberships WHERE id = ?1)",
        membership
    ));
    statements
}

struct InvitationDraft<'a> {
    id: &'a str,
    site: &'a str,
    household: &'a str,
    email: &'a str,
    role: Role,
    areas: &'a [String],
    /// Membership of the administrator who answers for it.
    invited_by: &'a str,
}

/// Creates an invitation. One that has run out no longer stands in the way.
fn create_invitation(draft: &InvitationDraft, now: i64) -> Vec<Statement> {
    vec![
        sql!(
            "UPDATE invitations SET state = 'replaced', revision = revision + 1, changed_at = ?4
             WHERE site_id = ?1 AND state = 'pending' AND expires_at <= ?4
               AND household_id = ?2 AND email = ?3",
            draft.site, draft.household, draft.email, now,
        ),
        sql!(
            "INSERT INTO invitations
               (id, site_id, household_id, email, role, state, invited_by, expires_at, created_at, changed_at)
             VALUES (?1, ?2, ?3, ?4, ?5, 'pending', ?6, ?7, ?8, ?8)",
            draft.id, draft.site, draft.household, draft.email, draft.role.name(), draft.invited_by,
            now + INVITATION_LIFETIME, now,
        ),
        sql!(
            "INSERT INTO invitation_areas (invitation_id, site_id, area_id)
             SELECT ?1, ?2, value FROM json_each(?3)",
            draft.id, draft.site, json_list(draft.areas),
        ),
    ]
}

/// What a database error means when an invitation is written.
fn invitation_problem(failure: Failure) -> Failure {
    match &failure {
        Failure::Db(error) if error.is("invitations.email") => conflict(
            "already_invited",
            "This address already has an open invitation for this household. Send it again or cancel it.",
        ),
        _ => failure,
    }
}

impl<P: Platform> Site<'_, P> {
    /// The site with its gate areas, for the administration pages.
    pub async fn admin_site(&self, admin: &Administrator) -> Result<WebResponse> {
        let rows = self
            .read(sql!(
                "SELECT s.name, s.time_zone, a.area_id, a.label, a.last_report_at,
                   (SELECT count(*) FROM credentials c WHERE c.site_id = a.site_id
                      AND c.area_id = a.area_id AND c.state = 'active') AS active,
                   (SELECT count(*) FROM credentials c WHERE c.site_id = a.site_id
                      AND c.area_id = a.area_id AND c.state IN ('active', 'removing')) AS taken
                 FROM sites s LEFT JOIN areas a ON a.site_id = s.id
                 WHERE s.id = ?1 ORDER BY a.label, a.area_id",
                &admin.site_id
            ))
            .await?;
        let site = rows.first().ok_or_else(not_found)?;
        let areas: Vec<Json> = rows
            .iter()
            .filter(|row| row.opt_text("area_id").is_some())
            .map(|row| {
                json!({
                    "id": row.text("area_id"),
                    "label": row.text("label"),
                    "last_report_at": row.opt_int("last_report_at"),
                    "active_codes": row.int("active"),
                    "free_slots": 2500 - row.int("taken"),
                })
            })
            .collect();
        Ok(ok(&json!({
            "id": admin.site_id,
            "name": site.text("name"),
            "time_zone": site.text("time_zone"),
            "areas": areas,
        })))
    }

    // Households

    pub async fn list_households(
        &self,
        admin: &Administrator,
        request: &WebRequest,
    ) -> Result<WebResponse> {
        let page = Page::read(request)?;
        let rows = self
            .read(sql!(
                "SELECT h.id, h.reference, h.label,
                   (SELECT count(*) FROM memberships m
                    WHERE m.household_id = h.id AND m.state = 'active') AS members
                 FROM households h
                 WHERE h.site_id = ?1
                   AND (?2 IS NULL OR h.reference LIKE ?2 ESCAPE '\\' OR h.label LIKE ?2 ESCAPE '\\')
                 ORDER BY h.reference LIMIT ?3 OFFSET ?4",
                &admin.site_id, pattern(request), page.limit(), page.offset,
            ))
            .await?;
        Ok(page.answer(
            rows.iter()
                .map(|row| {
                    json!({
                        "id": row.text("id"),
                        "reference": row.text("reference"),
                        "label": row.text("label"),
                        "members": row.int("members"),
                    })
                })
                .collect(),
        ))
    }

    pub async fn create_household(
        &self,
        admin: &Administrator,
        request: &WebRequest,
    ) -> Result<WebResponse> {
        let change = match self.begin(&admin.session, request).await? {
            Begin::Repeated(id) => return Ok(answer(StatusCode::CREATED, &json!({ "id": id }))),
            Begin::New(change) => change,
        };
        let new: NewHousehold = read_json(request)?;
        let (Some(reference), Some(label)) =
            (clean_text(&new.reference, 40), clean_text(&new.label, 80))
        else {
            return Err(invalid(
                "household",
                "Enter a reference of up to 40 characters and a name of up to 80 characters.",
            ));
        };
        let now = self.platform.now();
        let id = new_id(self.platform, "hh");
        let statements = vec![
            admin.guard(),
            sql!(
                "INSERT INTO households (id, site_id, reference, label, created_at)
                 VALUES (?1, ?2, ?3, ?4, ?5)",
                &id,
                &admin.site_id,
                reference,
                label,
                now,
            ),
            admin.audit(
                now,
                AuditEntry { action: "household_created", target_id: &id, ..Default::default() },
            ),
        ];
        match self.commit(&change, statements, &id).await {
            Ok(id) => Ok(answer(StatusCode::CREATED, &json!({ "id": id }))),
            Err(Failure::Db(error)) if error.is("households.reference") => Err(conflict(
                "reference_in_use",
                "Another household at this site already has this reference.",
            )),
            Err(other) => Err(other),
        }
    }

    // Invitations, as the administrator sees them

    async fn invitations(&self, site: &str, id: Option<&str>, page: &Page) -> Result<Vec<Json>> {
        let now = self.platform.now();
        let rows = self
            .read(sql!(
                "SELECT i.id, i.email, i.role, i.state, i.expires_at, i.revision, i.created_at,
                   i.invited_by, h.id AS household_id, h.reference AS household_reference,
                   h.label AS household_label,
                   (SELECT json_group_array(area_id) FROM invitation_areas
                    WHERE invitation_id = i.id) AS area_ids
                 FROM invitations i JOIN households h ON h.id = i.household_id
                 WHERE i.site_id = ?1 AND (?2 IS NULL OR i.id = ?2)
                 ORDER BY i.state <> 'pending', i.created_at DESC, i.id LIMIT ?3 OFFSET ?4",
                site,
                id,
                page.limit(),
                page.offset,
            ))
            .await?;
        Ok(rows
            .iter()
            .map(|row| {
                let expired = row.text("state") == "pending" && row.int("expires_at") <= now;
                json!({
                    "id": row.text("id"),
                    "email": row.text("email"),
                    "household": household(row),
                    "role": row.text("role"),
                    "area_ids": row.list("area_ids"),
                    "state": if expired { "expired".to_owned() } else { row.text("state") },
                    "expires_at": row.int("expires_at"),
                    "created_at": row.int("created_at"),
                    "revision": row.int("revision"),
                    "from_operator": row.opt_text("invited_by").is_none(),
                    "sign_in_url": format!("{}/sign-in", self.config.origin),
                })
            })
            .collect())
    }

    async fn invitation_reply(
        &self,
        status: StatusCode,
        site: &str,
        id: &str,
    ) -> Result<WebResponse> {
        let found = self.invitations(site, Some(id), &Page { offset: 0 }).await?;
        Ok(answer(status, found.first().ok_or_else(not_found)?))
    }

    pub async fn list_invitations(
        &self,
        admin: &Administrator,
        request: &WebRequest,
    ) -> Result<WebResponse> {
        let page = Page::read(request)?;
        Ok(page.answer(self.invitations(&admin.site_id, None, &page).await?))
    }

    /// Sorts the area names and checks that the site has all of them.
    async fn check_areas(&self, site: &str, ids: Vec<String>) -> Result<Vec<String>> {
        let mut ids = ids;
        ids.sort();
        ids.dedup();
        let rows = self
            .read(sql!(
                "SELECT count(*) AS known FROM areas
                 WHERE site_id = ?1 AND area_id IN (SELECT value FROM json_each(?2))",
                site,
                json_list(&ids),
            ))
            .await?;
        if rows.first().map(|row| row.int("known")) != Some(ids.len() as i64) {
            return Err(invalid("area_ids", "Choose only gates of this site."));
        }
        Ok(ids)
    }

    pub async fn create_invitation(
        &self,
        admin: &Administrator,
        request: &WebRequest,
    ) -> Result<WebResponse> {
        let new: NewInvitation = read_json(request)?;
        if new.role == Role::Administrator {
            self.require_recent_mfa(&admin.session)?;
        }
        let site = &admin.site_id;
        let change = match self.begin(&admin.session, request).await? {
            Begin::Repeated(id) => {
                return self.invitation_reply(StatusCode::CREATED, site, &id).await;
            }
            Begin::New(change) => change,
        };
        let email = normalize_email(&new.email)
            .ok_or_else(|| invalid("email", "Enter one complete email address."))?;
        let areas = self.check_areas(site, new.area_ids).await?;
        let known = self
            .read(sql!(
                "SELECT 1 AS known FROM households WHERE site_id = ?1 AND id = ?2",
                site,
                &new.household_id
            ))
            .await?;
        if known.is_empty() {
            return Err(invalid("household_id", "Choose a household of this site."));
        }
        let now = self.platform.now();
        let id = new_id(self.platform, "inv");
        let mut statements = vec![admin.guard()];
        statements.extend(create_invitation(
            &InvitationDraft {
                id: &id,
                site,
                household: &new.household_id,
                email: &email,
                role: new.role,
                areas: &areas,
                invited_by: &admin.membership_id,
            },
            now,
        ));
        statements.push(admin.audit(
            now,
            AuditEntry {
                action: "invitation_created",
                target_id: &id,
                revision: Some(1),
                detail: Some(json!({ "role": new.role.name(), "areas": areas })),
                ..Default::default()
            },
        ));
        let id = self.commit(&change, statements, &id).await.map_err(invitation_problem)?;
        self.invitation_reply(StatusCode::CREATED, site, &id).await
    }

    /// Reads an invitation that an administrator wants to change.
    async fn pending_invitation(&self, site: &str, id: &str, seen: i64) -> Result<Row> {
        let rows = self
            .read(sql!(
                "SELECT household_id, email, role, state, invited_by, revision,
                   (SELECT json_group_array(area_id) FROM invitation_areas
                    WHERE invitation_id = invitations.id) AS area_ids
                 FROM invitations WHERE site_id = ?1 AND id = ?2",
                site,
                id,
            ))
            .await?;
        let row = rows.into_iter().next().ok_or_else(not_found)?;
        check_revision(seen, row.int("revision"))?;
        if row.text("state") != "pending" {
            return Err(conflict("not_pending", "This invitation is no longer open."));
        }
        Ok(row)
    }

    fn close_invitation(&self, site: &str, id: &str, seen: i64, state: &str) -> [Statement; 2] {
        [
            sql!(
                "INSERT INTO guard (ok) SELECT 0 WHERE NOT EXISTS (
                   SELECT 1 FROM invitations
                   WHERE site_id = ?1 AND id = ?2 AND revision = ?3 AND state = 'pending')",
                site,
                id,
                seen,
            ),
            sql!(
                "UPDATE invitations SET state = ?2, revision = revision + 1, changed_at = ?3 WHERE id = ?1",
                id,
                state,
                self.platform.now(),
            ),
        ]
    }

    pub async fn cancel_invitation(
        &self,
        admin: &Administrator,
        id: &str,
        request: &WebRequest,
    ) -> Result<WebResponse> {
        let site = &admin.site_id;
        let change = match self.begin(&admin.session, request).await? {
            Begin::Repeated(id) => return self.invitation_reply(StatusCode::OK, site, &id).await,
            Begin::New(change) => change,
        };
        let seen = read_json::<Seen>(request)?.revision;
        self.pending_invitation(site, id, seen).await?;
        let mut statements = vec![admin.guard()];
        statements.extend(self.close_invitation(site, id, seen, "cancelled"));
        statements.push(admin.audit(
            self.platform.now(),
            AuditEntry {
                action: "invitation_cancelled",
                target_id: id,
                revision: Some(seen + 1),
                ..Default::default()
            },
        ));
        let id = self.commit(&change, statements, id).await?;
        self.invitation_reply(StatusCode::OK, site, &id).await
    }

    /// Replaces an open or expired invitation by a new one with the same rights.
    /// The administrator who sends it again answers for it from now on.
    pub async fn resend_invitation(
        &self,
        admin: &Administrator,
        id: &str,
        request: &WebRequest,
    ) -> Result<WebResponse> {
        let site = &admin.site_id;
        let seen = read_json::<Seen>(request)?.revision;
        let begin = self.begin(&admin.session, request).await?;
        if let Begin::Repeated(id) = &begin {
            return self.invitation_reply(StatusCode::CREATED, site, id).await;
        }
        let old = self.pending_invitation(site, id, seen).await?;
        let role =
            if old.text("role") == "administrator" { Role::Administrator } else { Role::Member };
        if role == Role::Administrator {
            self.require_recent_mfa(&admin.session)?;
        }
        if old.opt_text("invited_by").is_none() {
            return Err(conflict("from_operator", "Only the operator can renew this invitation."));
        }
        let Begin::New(change) = begin else { unreachable!("handled above") };
        let now = self.platform.now();
        let new = new_id(self.platform, "inv");
        let areas: Vec<String> =
            old.list("area_ids").iter().filter_map(Json::as_str).map(str::to_owned).collect();
        let mut statements = vec![admin.guard()];
        statements.extend(self.close_invitation(site, id, seen, "replaced"));
        statements.extend(create_invitation(
            &InvitationDraft {
                id: &new,
                site,
                household: &old.text("household_id"),
                email: &old.text("email"),
                role,
                areas: &areas,
                invited_by: &admin.membership_id,
            },
            now,
        ));
        statements.push(admin.audit(
            now,
            AuditEntry {
                action: "invitation_resent",
                target_id: &new,
                revision: Some(1),
                detail: Some(json!({ "replaces": id })),
                ..Default::default()
            },
        ));
        let id = self.commit(&change, statements, &new).await.map_err(invitation_problem)?;
        self.invitation_reply(StatusCode::CREATED, site, &id).await
    }

    // Invitations, as the invited person sees them

    pub async fn my_invitations(&self, request: &WebRequest) -> Result<WebResponse> {
        let session = self.require_session(request).await?;
        let rows = self
            .read(sql!(
                format!(
                    "SELECT i.id, i.role, i.expires_at, s.name AS site, h.label AS household,
                       (SELECT json_group_array(a.label) FROM invitation_areas ia
                          JOIN areas a ON a.site_id = ia.site_id AND a.area_id = ia.area_id
                          WHERE ia.invitation_id = i.id) AS gates
                     FROM invitations i JOIN sites s ON s.id = i.site_id
                       JOIN households h ON h.id = i.household_id
                     WHERE {OPEN_INVITATION} AND i.email = ?2 ORDER BY i.created_at"
                ),
                self.platform.now(),
                normalize_email(&session.email),
            ))
            .await?;
        let items: Vec<Json> = rows
            .iter()
            .map(|row| {
                json!({
                    "id": row.text("id"),
                    "site": row.text("site"),
                    "household": row.text("household"),
                    "role": row.text("role"),
                    "gates": row.list("gates"),
                    "expires_at": row.int("expires_at"),
                })
            })
            .collect();
        Ok(ok(&json!({ "items": items })))
    }

    pub async fn accept_invitation(&self, id: &str, request: &WebRequest) -> Result<WebResponse> {
        let session = self.require_session(request).await?;
        let change = match self.begin(&session, request).await? {
            Begin::Repeated(id) => return Ok(ok(&json!({ "membership_id": id }))),
            Begin::New(change) => change,
        };
        let now = self.platform.now();
        let email = normalize_email(&session.email);
        let rows = self
            .read(sql!(
                format!(
                    "SELECT i.site_id, i.role FROM invitations i
                     WHERE {OPEN_INVITATION} AND i.id = ?2 AND i.email = ?3"
                ),
                now,
                id,
                email.clone(),
            ))
            .await?;
        let invitation = rows.first().ok_or_else(not_found)?;
        let role = invitation.text("role");
        if role == "administrator" && session.mfa_at.is_none() {
            return Err(denied(
                "mfa_required",
                "Administrators also confirm their sign-in with an authenticator app.",
            ));
        }
        let membership = new_id(self.platform, "mem");
        let (token, rotation) = self.rotate_session(&session);
        let statements = vec![
            sql!(
                format!(
                    "INSERT INTO guard (ok) SELECT 0 WHERE NOT EXISTS (
                       SELECT 1 FROM invitations i WHERE {OPEN_INVITATION} AND i.id = ?2 AND i.email = ?3
                         AND EXISTS (SELECT 1 FROM sessions WHERE token_hash = ?4))"
                ),
                now, id, email, &session.token_hash,
            ),
            sql!(
                "INSERT INTO memberships
                   (id, site_id, household_id, account_id, role, state, admin_verified_at, created_at, changed_at)
                 SELECT ?1, site_id, household_id, ?2, role, 'active',
                   CASE role WHEN 'administrator' THEN ?3 END, ?3, ?3
                 FROM invitations WHERE id = ?4",
                &membership, &session.account_id, now, id,
            ),
            sql!(
                "INSERT INTO membership_areas (membership_id, site_id, area_id)
                 SELECT ?1, site_id, area_id FROM invitation_areas WHERE invitation_id = ?2",
                &membership, id,
            ),
            sql!(
                "UPDATE invitations SET state = 'accepted', accepted_as = ?2, revision = revision + 1, changed_at = ?3
                 WHERE id = ?1",
                id, &membership, now,
            ),
            AuditEntry {
                action: "invitation_accepted",
                target_id: &membership,
                revision: Some(1),
                detail: Some(json!({ "invitation": id, "role": role })),
                ..Default::default()
            }
            .statement(now, &invitation.text("site_id"), Some(&session.account_id)),
            rotation,
        ];
        match self.commit(&change, statements, &membership).await {
            Ok(id) => {
                let mut response = ok(&json!({ "membership_id": id }));
                self.give_session(&mut response, &token);
                Ok(response)
            }
            Err(Failure::Db(error)) if error.is("memberships.account_id") => Err(conflict(
                "already_member",
                "You already belong to this household. Ask an administrator to change your membership instead.",
            )),
            Err(other) => Err(other),
        }
    }

    // Memberships

    async fn memberships(
        &self,
        site: &str,
        id: Option<&str>,
        request: Option<&WebRequest>,
        page: &Page,
    ) -> Result<Vec<Json>> {
        let filter = |name| request.and_then(|request| query(request, name));
        let rows = self
            .read(sql!(
                "SELECT m.id, m.role, m.state, m.revision, m.created_at, m.admin_verified_at, x.email,
                   h.id AS household_id, h.reference AS household_reference, h.label AS household_label,
                   (SELECT json_group_array(area_id) FROM membership_areas
                    WHERE membership_id = m.id) AS area_ids,
                   (SELECT count(*) FROM credentials c
                    WHERE c.membership_id = m.id AND c.state = 'active') AS codes
                 FROM memberships m JOIN accounts x ON x.id = m.account_id
                   JOIN households h ON h.id = m.household_id
                 WHERE m.site_id = ?1 AND (?2 IS NULL OR m.id = ?2)
                   AND (?3 IS NULL OR m.household_id = ?3)
                   AND (?4 IS NULL OR m.state = ?4)
                   AND (?5 IS NULL OR x.email LIKE ?5 ESCAPE '\\' OR h.reference LIKE ?5 ESCAPE '\\'
                     OR h.label LIKE ?5 ESCAPE '\\')
                 ORDER BY m.state = 'closed', h.reference, x.email, m.id LIMIT ?6 OFFSET ?7",
                site, id, filter("household_id"), filter("state"), request.and_then(pattern),
                page.limit(), page.offset,
            ))
            .await?;
        Ok(rows
            .iter()
            .map(|row| {
                let administrator = row.text("role") == "administrator";
                let verified = row.opt_int("admin_verified_at").is_some();
                json!({
                    "id": row.text("id"),
                    "email": row.text("email"),
                    "household": household(row),
                    "role": row.text("role"),
                    "waiting_for_mfa": administrator && !verified && row.text("state") == "active",
                    "state": row.text("state"),
                    "area_ids": row.list("area_ids"),
                    "active_codes": row.int("codes"),
                    "created_at": row.int("created_at"),
                    "revision": row.int("revision"),
                })
            })
            .collect())
    }

    async fn membership_reply(&self, site: &str, id: &str) -> Result<WebResponse> {
        let found = self.memberships(site, Some(id), None, &Page { offset: 0 }).await?;
        Ok(ok(found.first().ok_or_else(not_found)?))
    }

    pub async fn list_memberships(
        &self,
        admin: &Administrator,
        request: &WebRequest,
    ) -> Result<WebResponse> {
        let page = Page::read(request)?;
        Ok(page.answer(self.memberships(&admin.site_id, None, Some(request), &page).await?))
    }

    pub async fn show_membership(&self, admin: &Administrator, id: &str) -> Result<WebResponse> {
        self.membership_reply(&admin.site_id, id).await
    }

    /// Changes role, gates or state of a membership, with all consequences.
    pub async fn change_membership(
        &self,
        admin: &Administrator,
        id: &str,
        request: &WebRequest,
    ) -> Result<WebResponse> {
        self.require_recent_mfa(&admin.session)?;
        let site = &admin.site_id;
        let change = match self.begin(&admin.session, request).await? {
            Begin::Repeated(id) => return self.membership_reply(site, &id).await,
            Begin::New(change) => change,
        };
        let wanted: MembershipChange = read_json(request)?;
        let rows = self
            .read(sql!(
                "SELECT role, state, revision, admin_verified_at,
                   (SELECT json_group_array(area_id) FROM membership_areas
                    WHERE membership_id = memberships.id) AS area_ids,
                   (SELECT count(*) FROM memberships o WHERE o.site_id = memberships.site_id
                      AND o.id <> memberships.id AND o.admin_verified_at IS NOT NULL) AS other_administrators
                 FROM memberships WHERE site_id = ?1 AND id = ?2",
                site, id,
            ))
            .await?;
        let current = rows.first().ok_or_else(not_found)?;
        check_revision(wanted.revision, current.int("revision"))?;

        let (old_role, old_state) = (current.text("role"), current.text("state"));
        let mut old_areas: Vec<String> =
            current.list("area_ids").iter().filter_map(Json::as_str).map(str::to_owned).collect();
        old_areas.sort();
        let state = wanted.state.map_or_else(|| old_state.clone(), |state| state.name().to_owned());
        let state = state.as_str();
        match (old_state.as_str(), state) {
            ("closed", _) => {
                return Err(conflict(
                    "closed",
                    "This membership is closed for good. Send a new invitation.",
                ));
            }
            // A person who returns gets exactly what is stated now, not
            // silently what they had before.
            ("suspended", "active") if wanted.role.is_none() || wanted.area_ids.is_none() => {
                return Err(invalid(
                    "reinstate",
                    "State the role and the gates when you reinstate a membership.",
                ));
            }
            (_, "suspended" | "closed") if wanted.role.is_some() || wanted.area_ids.is_some() => {
                return Err(invalid(
                    "state",
                    "Role and gates cannot be changed while access is suspended or closed.",
                ));
            }
            _ => {}
        }
        let role = wanted.role.map_or_else(|| old_role.clone(), |role| role.name().to_owned());
        let role = role.as_str();
        let areas = match wanted.area_ids {
            Some(ids) => self.check_areas(site, ids).await?,
            None => old_areas.clone(),
        };
        if (role, state, &areas) == (old_role.as_str(), old_state.as_str(), &old_areas) {
            return Err(invalid("nothing_to_change", "This is already the case."));
        }
        let was_administrator = current.opt_int("admin_verified_at").is_some();
        let stays_administrator = was_administrator && role == "administrator" && state == "active";
        if was_administrator && !stays_administrator && current.int("other_administrators") == 0 {
            return Err(conflict(
                "last_administrator",
                "This is the only administrator. Add another one first.",
            ));
        }

        let now = self.platform.now();
        let actor = Some(admin.session.account_id.as_str());
        let mut statements = vec![
            admin.guard(),
            sql!(
                "INSERT INTO guard (ok) SELECT 0 WHERE NOT EXISTS (
                   SELECT 1 FROM memberships WHERE site_id = ?1 AND id = ?2 AND revision = ?3)",
                site, id, wanted.revision,
            ),
            sql!(
                "UPDATE memberships SET role = ?2, state = ?3, revision = revision + 1, changed_at = ?4,
                   admin_verified_at = CASE WHEN ?5 = 1 THEN admin_verified_at END
                 WHERE id = ?1",
                id, role, state, now, i64::from(stays_administrator),
            ),
            admin.audit(
                now,
                AuditEntry {
                    action: "membership_changed",
                    target_id: id,
                    revision: Some(wanted.revision + 1),
                    detail: Some(json!({ "role": role, "state": state, "areas": areas })),
                    ..Default::default()
                },
            ),
        ];
        if areas != old_areas {
            let lost: Vec<String> =
                old_areas.iter().filter(|area| !areas.contains(area)).cloned().collect();
            statements.extend(end_codes(&Ending {
                site,
                target: id,
                areas: Some(&lost),
                now,
                actor,
            }));
            statements.push(sql!("DELETE FROM membership_areas WHERE membership_id = ?1", id));
            statements.push(sql!(
                "INSERT INTO membership_areas (membership_id, site_id, area_id)
                 SELECT ?1, ?2, value FROM json_each(?3)",
                id,
                site,
                json_list(&areas),
            ));
        }
        if state != "active" {
            statements.extend(end_access(site, id, now, actor));
        } else {
            if old_role == "administrator" && role == "member" {
                statements.extend(cancel_issued_invitations(site, id, now, actor));
            }
            statements.push(sql!(
                "DELETE FROM sessions WHERE account_id = (SELECT account_id FROM memberships WHERE id = ?1)",
                id
            ));
        }
        // Two administrators may be removing each other at this moment.
        statements.push(sql!(
            "INSERT INTO guard (ok) SELECT 0 WHERE NOT EXISTS (
               SELECT 1 FROM memberships WHERE site_id = ?1 AND admin_verified_at IS NOT NULL)",
            site
        ));
        let id = self.commit(&change, statements, id).await?;
        self.membership_reply(site, &id).await
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn only_the_domain_of_an_address_is_lowered() {
        assert_eq!(
            normalize_email(" Ann.Lee+x@Example.ORG ").as_deref(),
            Some("Ann.Lee+x@example.org")
        );
        for text in [
            "",
            "ann",
            "@example.org",
            "ann@",
            "a b@example.org",
            "a@b@example.org",
            "ann@exa\nmple.org",
        ] {
            assert_eq!(normalize_email(text), None, "{text}");
        }
    }
}
