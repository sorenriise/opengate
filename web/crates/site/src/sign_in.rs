//! Sign-in through Descope, or any other OpenID Connect provider that proves the
//! email address and sets the claim `opengate_auth`.
//!
//! The provider only says who somebody is and how that was proven. What a person
//! may do is decided by the memberships in the database.

use chrono::{DateTime, Utc};
use openidconnect::core::{
    CoreAuthDisplay, CoreAuthPrompt, CoreAuthenticationFlow, CoreClientAuthMethod,
    CoreErrorResponseType, CoreGenderClaim, CoreJsonWebKey, CoreJweContentEncryptionAlgorithm,
    CoreJwsSigningAlgorithm, CoreProviderMetadata, CoreRevocableToken, CoreRevocationErrorResponse,
    CoreTokenIntrospectionResponse, CoreTokenType,
};
use openidconnect::{
    AdditionalClaims, AuthType, AuthorizationCode, Client, ClientId, ClientSecret, CsrfToken,
    EmptyExtraTokenFields, EndpointMaybeSet, EndpointNotSet, EndpointSet, HttpRequest,
    IdTokenFields, IssuerUrl, Nonce, PkceCodeChallenge, PkceCodeVerifier, RedirectUrl,
    RequestTokenError, Scope, StandardErrorResponse, StandardTokenResponse, TokenResponse,
};
use serde::{Deserialize, Serialize};
use serde_json::{Value as Json, json};

use crate::config::{MINUTE, SIGN_IN_LIMIT};
use crate::error::{Result, changed, signed_out};
use crate::people::normalize_email;
use crate::platform::{FetchError, Level, Limit, Platform};
use crate::secrets::{base64url, keyed_hash, new_id, new_token};
use crate::session::{SESSION_COOKIE, Session};
use crate::web::{WebRequest, WebResponse, cookie, header, query, redirect, set_cookie};
use crate::{Site, sql};

/// Ties a sign-in to the browser that started it.
const SIGN_IN_COOKIE: &str = "__Host-opengate-sign-in";
/// Tolerated difference between the clocks of the provider and of this service.
const CLOCK_DIFFERENCE: i64 = MINUTE;

/// The claim that OpenGate's own flow at the provider sets, at the top level of
/// the ID token. Descope puts claims that a browser has chosen under `nsec`;
/// those are not looked at.
#[derive(Debug, Clone, Serialize, Deserialize)]
struct Proof {
    #[serde(default)]
    opengate_auth: Option<Json>,
}
impl AdditionalClaims for Proof {}

type Fields = IdTokenFields<
    Proof,
    EmptyExtraTokenFields,
    CoreGenderClaim,
    CoreJweContentEncryptionAlgorithm,
    CoreJwsSigningAlgorithm,
>;
type Provider = Client<
    Proof,
    CoreAuthDisplay,
    CoreGenderClaim,
    CoreJweContentEncryptionAlgorithm,
    CoreJsonWebKey,
    CoreAuthPrompt,
    StandardErrorResponse<CoreErrorResponseType>,
    StandardTokenResponse<Fields, CoreTokenType>,
    CoreTokenIntrospectionResponse,
    CoreRevocableToken,
    CoreRevocationErrorResponse,
    EndpointSet,
    EndpointNotSet,
    EndpointNotSet,
    EndpointNotSet,
    EndpointMaybeSet,
    EndpointMaybeSet,
>;

/// Why a sign-in did not work. The name is shown on the start page.
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
enum Notice {
    /// The person stopped at the provider.
    Cancelled,
    /// Too late, already used, or started in another browser.
    Expired,
    /// The provider cannot be reached or does not work.
    Unavailable,
    /// The provider's answer does not prove what it must.
    Refused,
    /// The authenticator app was needed and not used.
    MfaMissing,
    /// A different person confirmed.
    OtherAccount,
}

impl Notice {
    fn name(self) -> &'static str {
        match self {
            Self::Cancelled => "cancelled",
            Self::Expired => "expired",
            Self::Unavailable => "unavailable",
            Self::Refused => "refused",
            Self::MfaMissing => "mfa_missing",
            Self::OtherAccount => "other_account",
        }
    }
}

/// What a valid ID token says.
struct Identity {
    issuer: String,
    subject: String,
    email: String,
    /// Email code and authenticator app, both in this sign-in.
    both_factors: bool,
}

/// Secrets of one sign-in. They follow from the value in the browser's cookie,
/// so the database never holds them.
struct Transaction {
    browser: String,
    nonce: Nonce,
    verifier: PkceCodeVerifier,
}

fn when(milliseconds: i64) -> DateTime<Utc> {
    DateTime::from_timestamp_millis(milliseconds).unwrap_or_default()
}

/// Where to go on the website afterwards: a page after the `#`, nothing else.
fn page_after(request: &WebRequest) -> String {
    query(request, "next")
        .filter(|next| {
            next.len() <= 100
                && next.bytes().all(|byte| byte.is_ascii_alphanumeric() || b"/_-".contains(&byte))
        })
        .unwrap_or_default()
}

impl<P: Platform> Site<'_, P> {
    fn transaction(&self, browser: String) -> Transaction {
        let derive = |purpose| {
            base64url(&keyed_hash(&self.config.session_key, purpose, &[browser.as_bytes()]))
        };
        Transaction {
            nonce: Nonce::new(derive("nonce")),
            verifier: PkceCodeVerifier::new(derive("pkce")),
            browser,
        }
    }

    fn secret_hash(&self, purpose: &str, secret: &str) -> String {
        base64url(&keyed_hash(&self.config.session_key, purpose, &[secret.as_bytes()]))
    }

    async fn call_provider(
        &self,
        request: HttpRequest,
    ) -> std::result::Result<http::Response<Vec<u8>>, FetchError> {
        // The provider's own document names the other addresses. They must be
        // as well protected as the configured one.
        if self.config.issuer.starts_with("https:") && request.uri().scheme_str() != Some("https") {
            return Err(FetchError("the provider names an address without https".into()));
        }
        self.platform.fetch(request).await
    }

    /// Reads the provider's addresses and signing keys.
    async fn provider(&self) -> std::result::Result<Provider, Notice> {
        let unavailable = |what: &str| {
            self.platform.log(Level::Error, &format!("sign-in: {what}"));
            Notice::Unavailable
        };
        let issuer = IssuerUrl::new(self.config.issuer.clone())
            .map_err(|_| unavailable("OIDC_ISSUER is not a URL"))?;
        let redirect = RedirectUrl::new(self.config.redirect_uri.clone())
            .map_err(|_| unavailable("OIDC_REDIRECT_URI is not a URL"))?;
        // This also requires that the document names exactly this issuer.
        let metadata =
            CoreProviderMetadata::discover_async(issuer, &|request| self.call_provider(request))
                .await
                .map_err(|_| unavailable("the provider's configuration or keys cannot be read"))?;
        let basic = metadata
            .token_endpoint_auth_methods_supported()
            .is_none_or(|methods| methods.contains(&CoreClientAuthMethod::ClientSecretBasic));
        Ok(Client::from_provider_metadata(
            metadata,
            ClientId::new(self.config.client_id.clone()),
            Some(ClientSecret::new(self.config.client_secret.clone())),
        )
        .set_redirect_uri(redirect)
        .set_auth_type(if basic { AuthType::BasicAuth } else { AuthType::RequestBody }))
    }

    /// `GET /sign-in`: sends the browser to the provider.
    pub async fn start_sign_in(&self, request: &WebRequest) -> Result<WebResponse> {
        self.send_to_provider(request, None).await
    }

    /// `GET /auth/confirm`: repeats both factors for a person who is signed in.
    pub async fn start_confirmation(&self, request: &WebRequest) -> Result<WebResponse> {
        match self.find_session(request).await? {
            Some(session) => self.send_to_provider(request, Some(&session)).await,
            None => self.send_to_provider(request, None).await,
        }
    }

    async fn send_to_provider(
        &self,
        request: &WebRequest,
        session: Option<&Session>,
    ) -> Result<WebResponse> {
        let address = header(request, "cf-connecting-ip").unwrap_or("unknown");
        if !self.platform.allow(Limit::SignIn, address).await {
            return Ok(redirect("/?notice=too_many"));
        }
        // The time counts from here, before anything is proven.
        let started_at = self.platform.now();
        let provider = match self.provider().await {
            Ok(provider) => provider,
            Err(notice) => return Ok(back(notice)),
        };
        let state = new_token(self.platform);
        let transaction = self.transaction(new_token(self.platform));
        let (sent_state, sent_nonce) = (state.clone(), transaction.nonce.clone());
        let (url, _, _) = provider
            .authorize_url(
                CoreAuthenticationFlow::AuthorizationCode,
                move || CsrfToken::new(sent_state),
                move || sent_nonce,
            )
            // The library adds `openid` itself.
            .add_scopes(
                self.config.scopes.iter().filter(|s| *s != "openid").cloned().map(Scope::new),
            )
            .add_prompt(CoreAuthPrompt::Login)
            .set_pkce_challenge(PkceCodeChallenge::from_code_verifier_sha256(&transaction.verifier))
            .url();
        self.write(vec![sql!(
            "INSERT INTO sign_ins (state_hash, browser_hash, session_hash, next, started_at)
             VALUES (?1, ?2, ?3, ?4, ?5)",
            self.secret_hash("state", &state),
            self.secret_hash("browser", &transaction.browser),
            session.map(|session| &session.token_hash),
            page_after(request),
            started_at,
        )])
        .await?;
        let mut response = redirect(url.as_str());
        set_cookie(&mut response, SIGN_IN_COOKIE, &transaction.browser, SIGN_IN_LIMIT);
        Ok(response)
    }

    /// `GET /auth/callback`: the browser comes back from the provider.
    pub async fn finish_sign_in(&self, request: &WebRequest) -> Result<WebResponse> {
        let address = header(request, "cf-connecting-ip").unwrap_or("unknown");
        if !self.platform.allow(Limit::SignIn, address).await {
            return Ok(redirect("/?notice=too_many"));
        }
        let (Some(state), Some(browser)) =
            (query(request, "state"), cookie(request, SIGN_IN_COOKIE))
        else {
            return Ok(back(Notice::Expired));
        };
        // Deleting it is what makes it valid only once.
        let rows = self
            .read(sql!(
                "DELETE FROM sign_ins WHERE state_hash = ?1 AND browser_hash = ?2 AND started_at > ?3
                 RETURNING session_hash, next, started_at",
                self.secret_hash("state", &state),
                self.secret_hash("browser", &browser),
                self.platform.now() - SIGN_IN_LIMIT,
            ))
            .await?;
        let Some(row) = rows.first() else {
            return Ok(back(Notice::Expired));
        };
        let started_at = row.int("started_at");
        let outcome = match query(request, "code") {
            Some(code) => self.identify(code, self.transaction(browser), started_at).await,
            None => Err(match query(request, "error").as_deref() {
                Some("server_error" | "temporarily_unavailable") => Notice::Unavailable,
                _ => Notice::Cancelled,
            }),
        };
        let mut response = match outcome {
            Err(notice) => back(notice),
            Ok(identity) => match row.opt_text("session_hash") {
                Some(confirmed) => {
                    self.confirm(request, &identity, &confirmed, started_at, &row.text("next"))
                        .await?
                }
                None => self.sign_in(request, &identity, started_at, &row.text("next")).await?,
            },
        };
        set_cookie(&mut response, SIGN_IN_COOKIE, "", 0);
        Ok(response)
    }

    /// Exchanges the code and checks the ID token.
    async fn identify(
        &self,
        code: String,
        transaction: Transaction,
        started_at: i64,
    ) -> std::result::Result<Identity, Notice> {
        let refused = |why: &str| {
            self.platform.log(Level::Error, &format!("sign-in refused: {why}"));
            Notice::Refused
        };
        let provider = self.provider().await?;
        let tokens = provider
            .exchange_code(AuthorizationCode::new(code))
            .map_err(|_| refused("the provider has no token address"))?
            .set_pkce_verifier(transaction.verifier)
            .request_async(&|request| self.call_provider(request))
            .await
            .map_err(|error| match error {
                RequestTokenError::ServerResponse(_) => refused("the provider rejected the code"),
                RequestTokenError::Parse(..) => refused("the provider's answer is malformed"),
                _ => {
                    self.platform
                        .log(Level::Error, "sign-in: the provider's token address does not answer");
                    Notice::Unavailable
                }
            })?;
        let token = tokens.id_token().ok_or_else(|| refused("no ID token"))?;
        let now = self.platform.now();
        let verifier = provider
            .id_token_verifier()
            // Only signatures with a public key, never with a shared secret.
            .set_allowed_algs([
                CoreJwsSigningAlgorithm::RsaSsaPkcs1V15Sha256,
                CoreJwsSigningAlgorithm::EcdsaP256Sha256,
            ])
            .set_time_fn(move || when(now))
            .set_issue_time_verifier_fn(move |issued| {
                let issued = issued.timestamp_millis();
                if issued < started_at - CLOCK_DIFFERENCE || issued > now + CLOCK_DIFFERENCE {
                    return Err("not issued during this sign-in".into());
                }
                Ok(())
            });
        // Checks signature, issuer, audience, times and nonce.
        let claims = token
            .claims(&verifier, &transaction.nonce)
            .map_err(|_| refused("the ID token is not valid"))?;
        let email = claims
            .email()
            .filter(|_| claims.email_verified() == Some(true))
            .and_then(|email| normalize_email(email))
            .ok_or_else(|| refused("no verified email address"))?;
        let both_factors =
            match claims.additional_claims().opengate_auth.as_ref().and_then(Json::as_str) {
                Some("email_otp") => false,
                Some("email_otp_totp") => true,
                _ => return Err(refused("the claim opengate_auth is missing or unknown")),
            };
        Ok(Identity {
            issuer: claims.issuer().to_string(),
            subject: claims.subject().to_string(),
            email,
            both_factors,
        })
    }

    /// Starts a new session. Nothing of an earlier one in this browser remains.
    async fn sign_in(
        &self,
        request: &WebRequest,
        identity: &Identity,
        started_at: i64,
        next: &str,
    ) -> Result<WebResponse> {
        let now = self.platform.now();
        let token = new_token(self.platform);
        let old = cookie(request, SESSION_COOKIE).map(|old| self.token_hash(&old));
        let mfa_at = identity.both_factors.then_some(started_at);
        let mut statements = vec![
            sql!(
                "INSERT INTO accounts (id, issuer, subject, email, created_at, last_sign_in_at)
                 VALUES (?1, ?2, ?3, ?4, ?5, ?5)
                 ON CONFLICT (issuer, subject) DO UPDATE
                 SET email = excluded.email, last_sign_in_at = excluded.last_sign_in_at",
                new_id(self.platform, "acc"), &identity.issuer, &identity.subject, &identity.email, now,
            ),
            sql!("DELETE FROM sessions WHERE token_hash = ?1", old),
            sql!(
                "INSERT INTO sessions (token_hash, account_id, email, mfa_at, created_at, last_seen_at)
                 SELECT ?1, id, ?2, ?3, ?4, ?4 FROM accounts WHERE issuer = ?5 AND subject = ?6",
                self.token_hash(&token), &identity.email, mfa_at, now, &identity.issuer, &identity.subject,
            ),
            sql!(
                "INSERT INTO audit (at, actor_id, action, outcome, detail)
                 SELECT ?1, id, 'sign_in', 'done', ?2 FROM accounts WHERE issuer = ?3 AND subject = ?4",
                now, json!({ "both_factors": identity.both_factors }).to_string(),
                &identity.issuer, &identity.subject,
            ),
        ];
        if identity.both_factors {
            // A member who was made an administrator has now proven both factors.
            const WAITING: &str =
                "role = 'administrator' AND state = 'active' AND admin_verified_at IS NULL
                AND account_id = (SELECT id FROM accounts WHERE issuer = ?2 AND subject = ?3)";
            statements.push(sql!(
                format!(
                    "INSERT INTO audit (at, site_id, actor_id, action, target_id, revision, outcome)
                     SELECT ?1, site_id, account_id, 'administrator_activated', id, revision + 1, 'done'
                     FROM memberships WHERE {WAITING}"
                ),
                now, &identity.issuer, &identity.subject,
            ));
            statements.push(sql!(
                format!(
                    "UPDATE memberships SET admin_verified_at = ?1, changed_at = ?1, revision = revision + 1
                     WHERE {WAITING}"
                ),
                now, &identity.issuer, &identity.subject,
            ));
        }
        self.write(statements).await?;
        let mut response = redirect(&format!("/#{next}"));
        self.give_session(&mut response, &token);
        Ok(response)
    }

    /// Records that the signed-in person has just proven both factors again.
    /// If anything is wrong the session stays as it was.
    async fn confirm(
        &self,
        request: &WebRequest,
        identity: &Identity,
        session_hash: &str,
        started_at: i64,
        next: &str,
    ) -> Result<WebResponse> {
        let session =
            self.find_session(request).await?.filter(|session| session.token_hash == session_hash);
        let Some(session) = session else {
            return Ok(back(Notice::Expired));
        };
        let now = self.platform.now();
        let rows = self
            .read(sql!(
                "SELECT id FROM accounts WHERE id = ?1 AND issuer = ?2 AND subject = ?3",
                &session.account_id,
                &identity.issuer,
                &identity.subject,
            ))
            .await?;
        if rows.is_empty() {
            self.write(vec![sql!(
                "INSERT INTO audit (at, actor_id, action, outcome) VALUES (?1, ?2, 'confirmed_as_other', 'refused')",
                now, &session.account_id,
            )])
            .await?;
            return Ok(back(Notice::OtherAccount));
        }
        if !identity.both_factors {
            return Ok(back(Notice::MfaMissing));
        }
        // The full sign-in above counts as a new one, with a new lifetime.
        match self.sign_in(request, identity, started_at, next).await {
            Ok(response) => Ok(response),
            Err(_) if self.find_session(request).await?.is_none() => Err(signed_out()),
            Err(_) => Err(changed()),
        }
    }
}

fn back(notice: Notice) -> WebResponse {
    redirect(&format!("/?notice={}", notice.name()))
}
