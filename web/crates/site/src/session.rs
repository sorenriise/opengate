//! Who is asking: sessions, the protection of changes against other websites,
//! and the rights of an administrator.

use serde_json::{Value as Json, json};

use crate::config::{MINUTE, RECENT_MFA, REQUEST_MEMORY, SESSION_IDLE_LIMIT, SESSION_LIFETIME};
use crate::db::Statement;
use crate::error::{
    Failure, Result, bad_request, changed, conflict, denied, invalid, signed_out, too_many,
};
use crate::platform::{Limit, Platform};
use crate::secrets::{base64url, keyed_hash, new_token, same_secret};
use crate::web::{WebRequest, WebResponse, cookie, header, set_cookie};
use crate::{Site, sql};

pub const SESSION_COOKIE: &str = "__Host-opengate-session";

/// A signed-in person.
#[derive(Debug, Clone)]
pub struct Session {
    pub token_hash: String,
    pub account_id: String,
    /// The address that was verified at this sign-in.
    pub email: String,
    /// Start of the sign-in that proved both factors, if one did.
    pub mfa_at: Option<i64>,
    pub created_at: i64,
}

/// An administrator of one site, with both factors proven in this session.
pub struct Administrator {
    pub session: Session,
    pub site_id: String,
    pub membership_id: String,
}

/// A change that is about to be made, recognized by its `Idempotency-Key`.
pub struct Change {
    account_id: String,
    key: String,
    request_hash: String,
}

/// Whether a change is new or was already carried out.
pub enum Begin {
    New(Change),
    /// ID of the record that the first request created or changed.
    Repeated(String),
}

impl Session {
    /// Whether both factors were proven less than five minutes ago.
    pub fn has_recent_mfa(&self, now: i64) -> bool {
        self.mfa_at.is_some_and(|at| now - at < RECENT_MFA)
    }
}

impl<P: Platform> Site<'_, P> {
    pub fn token_hash(&self, token: &str) -> String {
        base64url(&keyed_hash(&self.config.session_key, "session", &[token.as_bytes()]))
    }

    /// The value that the website's own pages send with every change.
    pub fn csrf_token(&self, session: &Session) -> String {
        base64url(&keyed_hash(&self.config.session_key, "csrf", &[session.token_hash.as_bytes()]))
    }

    /// Finds the session of a request, or nothing if it has none that is valid.
    pub async fn find_session(&self, request: &WebRequest) -> Result<Option<Session>> {
        let Some(token) = cookie(request, SESSION_COOKIE) else {
            return Ok(None);
        };
        let token_hash = self.token_hash(&token);
        let now = self.platform.now();
        let rows = self
            .read(sql!(
                "SELECT account_id, email, mfa_at, created_at, last_seen_at FROM sessions
                 WHERE token_hash = ?1 AND created_at > ?2 AND last_seen_at > ?3",
                &token_hash,
                now - SESSION_LIFETIME,
                now - SESSION_IDLE_LIMIT,
            ))
            .await?;
        let Some(row) = rows.into_iter().next() else {
            return Ok(None);
        };
        // Once a minute is exact enough and saves most of the writes.
        if now - row.int("last_seen_at") >= MINUTE {
            self.write(vec![sql!(
                "UPDATE sessions SET last_seen_at = ?2 WHERE token_hash = ?1",
                &token_hash,
                now
            )])
            .await?;
        }
        Ok(Some(Session {
            token_hash,
            account_id: row.text("account_id"),
            email: row.text("email"),
            mfa_at: row.opt_int("mfa_at"),
            created_at: row.int("created_at"),
        }))
    }

    /// Requires a session. Anything but reading also has to come from one of
    /// the website's own pages.
    pub async fn require_session(&self, request: &WebRequest) -> Result<Session> {
        let session = self.find_session(request).await?.ok_or_else(signed_out)?;
        if !self.platform.allow(Limit::Account, &session.account_id).await {
            return Err(too_many());
        }
        if request.method() != http::Method::GET {
            let token = header(request, "x-csrf-token").unwrap_or_default();
            let same_origin = header(request, "origin") == Some(self.config.origin.as_str());
            if !same_origin || !same_secret(token, &self.csrf_token(&session)) {
                return Err(denied("csrf", "Load the page again, then repeat your change."));
            }
            if !self.platform.allow(Limit::Sensitive, &session.account_id).await {
                return Err(too_many());
            }
        }
        Ok(session)
    }

    /// Requires an active administrator of the site, and both factors in this
    /// session. The answer is the same for a site that does not exist.
    pub async fn require_administrator(
        &self,
        request: &WebRequest,
        site_id: &str,
    ) -> Result<Administrator> {
        let session = self.require_session(request).await?;
        let rows = self
            .read(sql!(
                "SELECT id, admin_verified_at FROM memberships
                 WHERE account_id = ?1 AND site_id = ?2
                   AND role = 'administrator' AND state = 'active'
                 ORDER BY admin_verified_at IS NULL LIMIT 1",
                &session.account_id,
                site_id,
            ))
            .await?;
        let Some(row) = rows.first() else {
            return Err(denied(
                "not_administrator",
                "Only an administrator of this site can do this.",
            ));
        };
        if session.mfa_at.is_none() || row.opt_int("admin_verified_at").is_none() {
            return Err(denied(
                "mfa_required",
                "Administrators also confirm their sign-in with an authenticator app.",
            ));
        }
        Ok(Administrator { session, site_id: site_id.to_owned(), membership_id: row.text("id") })
    }

    pub fn require_recent_mfa(&self, session: &Session) -> Result<()> {
        if session.has_recent_mfa(self.platform.now()) {
            return Ok(());
        }
        Err(denied(
            "recent_mfa_required",
            "Confirm with your authenticator app again. This is needed every five minutes for this kind of change.",
        ))
    }

    /// Looks up whether this change was already made.
    pub async fn begin(&self, session: &Session, request: &WebRequest) -> Result<Begin> {
        let key = header(request, "idempotency-key").unwrap_or_default();
        let well_formed = (16..=64).contains(&key.len())
            && key.bytes().all(|byte| byte.is_ascii_alphanumeric() || byte == b'-');
        if !well_formed {
            return Err(bad_request(
                "idempotency_key",
                "The request needs an Idempotency-Key of 16 to 64 letters, digits or hyphens.",
            ));
        }
        let change = Change {
            account_id: session.account_id.clone(),
            key: key.to_owned(),
            // Keyed, because the body may contain a code.
            request_hash: base64url(&keyed_hash(
                &self.config.session_key,
                "request",
                &[
                    request.method().as_str().as_bytes(),
                    request.uri().path().as_bytes(),
                    request.body(),
                ],
            )),
        };
        Ok(match self.find_result(&change).await? {
            Some(result_id) => Begin::Repeated(result_id),
            None => Begin::New(change),
        })
    }

    async fn find_result(&self, change: &Change) -> Result<Option<String>> {
        let rows = self
            .read(sql!(
                "SELECT request_hash, result_id FROM requests
                 WHERE account_id = ?1 AND key = ?2 AND created_at > ?3",
                &change.account_id,
                &change.key,
                self.platform.now() - REQUEST_MEMORY,
            ))
            .await?;
        let Some(row) = rows.first() else {
            return Ok(None);
        };
        if row.text("request_hash") != change.request_hash {
            return Err(conflict(
                "idempotency_key_reused",
                "This Idempotency-Key was already used for a different request.",
            ));
        }
        Ok(Some(row.text("result_id")))
    }

    /// Writes a change together with its result, all or nothing. Returns the ID
    /// of the result, which is the earlier one if the same request won a race.
    pub async fn commit(
        &self,
        change: &Change,
        mut statements: Vec<Statement>,
        result_id: &str,
    ) -> Result<String> {
        let now = self.platform.now();
        statements.insert(
            0,
            sql!(
                "DELETE FROM requests WHERE account_id = ?1 AND key = ?2 AND created_at <= ?3",
                &change.account_id,
                &change.key,
                now - REQUEST_MEMORY,
            ),
        );
        statements.insert(
            1,
            sql!(
                "INSERT INTO requests (account_id, key, request_hash, result_id, created_at)
                 VALUES (?1, ?2, ?3, ?4, ?5)",
                &change.account_id,
                &change.key,
                &change.request_hash,
                result_id,
                now,
            ),
        );
        match self.write(statements).await {
            Ok(()) => Ok(result_id.to_owned()),
            Err(Failure::Db(error)) if error.is("requests.key") => {
                self.find_result(change).await?.ok_or_else(changed)
            }
            Err(Failure::Db(error)) if error.is("constraint failed: guard") => Err(changed()),
            Err(other) => Err(other),
        }
    }

    /// A new session cookie for the same session, after a change of rights.
    pub fn rotate_session(&self, session: &Session) -> (String, Statement) {
        let token = new_token(self.platform);
        let statement = sql!(
            "UPDATE sessions SET token_hash = ?2 WHERE token_hash = ?1",
            &session.token_hash,
            self.token_hash(&token),
        );
        (token, statement)
    }

    pub fn give_session(&self, response: &mut WebResponse, token: &str) {
        set_cookie(response, SESSION_COOKIE, token, SESSION_LIFETIME);
    }

    pub async fn sign_out(&self, request: &WebRequest) -> Result<WebResponse> {
        let session = self.require_session(request).await?;
        self.write(vec![
            sql!("DELETE FROM sessions WHERE token_hash = ?1", &session.token_hash),
            sql!(
                "INSERT INTO audit (at, actor_id, action, outcome) VALUES (?1, ?2, 'sign_out', 'done')",
                self.platform.now(),
                &session.account_id,
            ),
        ])
        .await?;
        let mut response = crate::web::ok(&json!({}));
        set_cookie(&mut response, SESSION_COOKIE, "", 0);
        Ok(response)
    }
}

impl Administrator {
    /// Fails the batch unless this person is still signed in and still an
    /// administrator of the site.
    pub fn guard(&self) -> Statement {
        sql!(
            "INSERT INTO guard (ok) SELECT 0 WHERE NOT EXISTS (
               SELECT 1 FROM sessions s JOIN memberships m ON m.account_id = s.account_id
               WHERE s.token_hash = ?1 AND m.id = ?2 AND m.site_id = ?3
                 AND m.role = 'administrator' AND m.state = 'active'
                 AND m.admin_verified_at IS NOT NULL)",
            &self.session.token_hash,
            &self.membership_id,
            &self.site_id,
        )
    }

    pub fn audit(&self, now: i64, entry: AuditEntry) -> Statement {
        entry.statement(now, &self.site_id, Some(&self.session.account_id))
    }
}

/// One line of a site's history.
#[derive(Default)]
pub struct AuditEntry<'a> {
    pub action: &'a str,
    pub target_id: &'a str,
    pub area_id: Option<&'a str>,
    /// Revision of the record after the change, where it has one.
    pub revision: Option<i64>,
    pub detail: Option<Json>,
}

impl AuditEntry<'_> {
    pub fn statement(&self, now: i64, site_id: &str, actor_id: Option<&str>) -> Statement {
        sql!(
            "INSERT INTO audit (at, site_id, actor_id, action, target_id, area_id, revision, outcome, detail)
             VALUES (?1, ?2, ?3, ?4, ?5, ?6, ?7, 'done', ?8)",
            now,
            site_id,
            actor_id,
            self.action,
            self.target_id,
            self.area_id,
            self.revision,
            self.detail.as_ref().map_or_else(|| "{}".to_owned(), Json::to_string),
        )
    }
}

/// Reads a revision that a person saw before changing a record.
pub fn check_revision(seen: i64, current: i64) -> Result<()> {
    if seen < 1 {
        return Err(invalid("revision", "The revision is not valid."));
    }
    if seen != current {
        return Err(changed());
    }
    Ok(())
}
