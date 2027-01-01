//! Everything the OpenGate website decides: who may sign in, what each person
//! may see and change, and what is stored.
//!
//! Nothing here knows about Cloudflare. The [`platform::Platform`] trait stands
//! for the clock, random numbers, the database and the connection to the sign-in
//! service, so the same code runs in the Worker and in ordinary tests.

mod codes;
pub mod config;
mod credentials;
pub mod db;
mod error;
pub mod operator;
mod people;
pub mod platform;
mod secrets;
mod session;
mod sign_in;
mod web;

use http::{Method, StatusCode};
use serde_json::{Value as Json, json};

use crate::config::{
    Config, RECENT_MFA, REQUEST_MEMORY, SESSION_IDLE_LIMIT, SESSION_LIFETIME, SIGN_IN_LIMIT,
};
use crate::db::{Row, Statement};
use crate::error::{Failure, Problem, Result, method_not_allowed, not_found};
use crate::platform::{Level, Platform};
pub use crate::web::{WebRequest, WebResponse, protective_headers};

/// What to do with a request.
pub enum Reply {
    Answer(WebResponse),
    /// Serve the public file with this path.
    File,
}

/// The website, for one request.
pub(crate) struct Site<'a, P: Platform> {
    platform: &'a P,
    config: &'a Config,
}

/// Answers a request.
pub async fn handle<P: Platform>(platform: &P, config: &Config, request: &WebRequest) -> Reply {
    let site = Site { platform, config };
    let path = request.uri().path();
    let asked = request.uri();
    let host = asked.authority().map(|host| host.as_str()).unwrap_or_default();
    let is_at = |scheme: &str| format!("{scheme}://{host}") == config.origin;
    let private = path == "/sign-in"
        || ["/auth", "/api"].iter().any(|area| {
            path.strip_prefix(area).is_some_and(|rest| rest.is_empty() || rest.starts_with('/'))
        });
    let mut response = if asked.scheme_str() == Some("http") && is_at("https") {
        // Without the query, which may already have been read by others.
        web::redirect(&format!("{}{path}", config.origin))
    } else if !asked.scheme_str().is_some_and(is_at) {
        web::problem(&Problem {
            status: 421,
            code: "wrong_address",
            message: "The website is not available at this address.",
        })
    } else if !private {
        if matches!(*request.method(), Method::GET | Method::HEAD) {
            return Reply::File;
        }
        site.failed(method_not_allowed())
    } else {
        match site.route(request).await {
            Ok(response) => response,
            Err(failure) => site.failed(failure),
        }
    };
    web::protect(&mut response, config.is_secure());
    Reply::Answer(response)
}

/// The answer while a setting is missing. It does not say which.
pub fn not_configured() -> WebResponse {
    let mut response = web::problem(&Problem {
        status: 503,
        code: "not_configured",
        message: "The website is not ready yet.",
    });
    web::protect(&mut response, true);
    response
}

/// Work that is due from time to time: forgets what has run out, and moves codes
/// to the newest keys.
pub async fn maintain<P: Platform>(platform: &P, config: &Config) {
    let site = Site { platform, config };
    let now = platform.now();
    let cleanup = site
        .write(vec![
            sql!("DELETE FROM sign_ins WHERE started_at <= ?1", now - SIGN_IN_LIMIT),
            sql!(
                "DELETE FROM sessions WHERE created_at <= ?1 OR last_seen_at <= ?2",
                now - SESSION_LIFETIME,
                now - SESSION_IDLE_LIMIT,
            ),
            sql!("DELETE FROM requests WHERE created_at <= ?1", now - REQUEST_MEMORY),
        ])
        .await;
    if let Err(failure) = cleanup {
        site.failed(failure);
    }
    match site.renew_keys().await {
        Ok(0) => platform.log(Level::Info, "maintenance: all codes use the current keys"),
        Ok(left) => {
            platform.log(Level::Info, &format!("maintenance: {left} codes still use an older key"))
        }
        Err(failure) => {
            site.failed(failure);
        }
    }
}

impl<P: Platform> Site<'_, P> {
    async fn route(&self, request: &WebRequest) -> Result<WebResponse> {
        let segments: Vec<&str> = request.uri().path().split('/').skip(1).collect();
        let (get, post, patch) = (
            request.method() == Method::GET,
            request.method() == Method::POST,
            request.method() == Method::PATCH,
        );
        match segments.as_slice() {
            ["sign-in"] if get => self.start_sign_in(request).await,
            ["auth", "confirm"] if get => self.start_confirmation(request).await,
            ["auth", "callback"] if get => self.finish_sign_in(request).await,
            ["auth", "sign-out"] if post => self.sign_out(request).await,
            ["sign-in"] | ["auth", "confirm" | "callback" | "sign-out"] => {
                Err(method_not_allowed())
            }

            ["api", "v1", "me"] if get => self.me(request).await,
            ["api", "v1", "me", "invitations"] if get => self.my_invitations(request).await,
            ["api", "v1", "me", "invitations", id, "accept"] if post => {
                self.accept_invitation(id, request).await
            }
            ["api", "v1", "me", "codes"] if get => self.my_codes(request).await,
            ["api", "v1", "me", "codes", id, "reveal"] if post => {
                self.reveal_my_code(id, request).await
            }

            ["api", "v1", "admin", "sites", site, rest @ ..] => {
                let admin = self.require_administrator(request, site).await?;
                match rest {
                    [] if get => self.admin_site(&admin).await,
                    ["households"] if get => self.list_households(&admin, request).await,
                    ["households"] if post => self.create_household(&admin, request).await,
                    ["invitations"] if get => self.list_invitations(&admin, request).await,
                    ["invitations"] if post => self.create_invitation(&admin, request).await,
                    ["invitations", id, "resend"] if post => {
                        self.resend_invitation(&admin, id, request).await
                    }
                    ["invitations", id, "cancel"] if post => {
                        self.cancel_invitation(&admin, id, request).await
                    }
                    ["memberships"] if get => self.list_memberships(&admin, request).await,
                    ["memberships", id] if get => self.show_membership(&admin, id).await,
                    ["memberships", id] if patch => {
                        self.change_membership(&admin, id, request).await
                    }
                    ["codes"] if get => self.list_codes(&admin, request).await,
                    ["codes"] if post => self.create_code(&admin, request).await,
                    ["codes", id, "reveal"] if post => self.reveal_code(&admin, id).await,
                    ["codes", id, "replace"] if post => {
                        self.replace_code(&admin, id, request).await
                    }
                    ["codes", id, "revoke"] if post => self.revoke_code(&admin, id, request).await,
                    ["audit"] if get => self.history(&admin, request).await,
                    _ => Err(not_found()),
                }
            }
            _ => Err(not_found()),
        }
    }

    /// The signed-in person with the active memberships, without any codes.
    async fn me(&self, request: &WebRequest) -> Result<WebResponse> {
        let session = self.require_session(request).await?;
        let rows = self
            .read(sql!(
                "SELECT m.id, m.role, m.admin_verified_at, s.id AS site_id, s.name AS site_name,
                   s.time_zone, h.label AS household,
                   (SELECT json_group_array(json_object('id', a.area_id, 'label', a.label))
                    FROM membership_areas p
                      JOIN areas a ON a.site_id = p.site_id AND a.area_id = p.area_id
                    WHERE p.membership_id = m.id) AS areas
                 FROM memberships m JOIN sites s ON s.id = m.site_id
                   JOIN households h ON h.id = m.household_id
                 WHERE m.account_id = ?1 AND m.state = 'active'
                 ORDER BY s.name, s.id, h.label",
                &session.account_id
            ))
            .await?;
        let memberships: Vec<Json> = rows
            .iter()
            .map(|row| {
                json!({
                    "id": row.text("id"),
                    "site": {
                        "id": row.text("site_id"),
                        "name": row.text("site_name"),
                        "time_zone": row.text("time_zone"),
                    },
                    "household": row.text("household"),
                    "role": row.text("role"),
                    "areas": row.list("areas"),
                })
            })
            .collect();
        Ok(web::ok(&json!({
            "email": session.email,
            "memberships": memberships,
            "both_factors": session.mfa_at.is_some(),
            "recent_mfa_until": session.mfa_at.map(|at| at + RECENT_MFA),
            "signed_out_at": session.created_at + SESSION_LIFETIME,
            "csrf_token": self.csrf_token(&session),
        })))
    }

    /// One statement with a result.
    async fn read(&self, statement: Statement) -> Result<Vec<Row>> {
        let results = self.platform.batch(vec![statement]).await?;
        Ok(results.into_iter().next().unwrap_or_default())
    }

    /// Several statements that succeed or fail together.
    async fn write(&self, statements: Vec<Statement>) -> Result<()> {
        self.platform.batch(statements).await?;
        Ok(())
    }

    fn failed(&self, failure: Failure) -> WebResponse {
        match failure {
            Failure::Problem(problem) => web::problem(&problem),
            Failure::Db(error) => {
                self.platform.log(Level::Error, &format!("database: {error:?}"));
                self.internal_error()
            }
            Failure::Internal(what) => {
                self.platform.log(Level::Error, &format!("internal error: {what}"));
                self.internal_error()
            }
        }
    }

    fn internal_error(&self) -> WebResponse {
        web::problem(&Problem {
            status: StatusCode::INTERNAL_SERVER_ERROR.as_u16(),
            code: "internal",
            message: "Something went wrong. Nothing was changed. Try again later.",
        })
    }
}
