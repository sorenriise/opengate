//! Settings of the Worker, read from its variables and secrets.

use url::Url;

use crate::secrets::{CodeVault, KeyRing, parse_key};

pub const MINUTE: i64 = 60 * 1000;
pub const HOUR: i64 = 60 * MINUTE;
pub const DAY: i64 = 24 * HOUR;

pub const INVITATION_LIFETIME: i64 = 7 * DAY;
pub const SESSION_IDLE_LIMIT: i64 = 30 * MINUTE;
pub const SESSION_LIFETIME: i64 = 12 * HOUR;
pub const RECENT_MFA: i64 = 5 * MINUTE;
/// How long a person may take at the sign-in service.
pub const SIGN_IN_LIMIT: i64 = 10 * MINUTE;
/// How long a repeated request is recognized.
pub const REQUEST_MEMORY: i64 = DAY;

pub struct Config {
    /// Scheme and host of the website, for example `https://opengate.page`.
    pub origin: String,
    pub issuer: String,
    pub client_id: String,
    pub client_secret: String,
    pub redirect_uri: String,
    pub scopes: Vec<String>,
    pub session_key: [u8; 32],
    pub vault: CodeVault,
}

/// Names the setting that is missing or wrong, never its value.
#[derive(Debug, PartialEq)]
pub struct ConfigError(pub &'static str);

impl Config {
    pub fn read(get: impl Fn(&str) -> Option<String>) -> Result<Self, ConfigError> {
        let setting = |name: &'static str| {
            get(name)
                .filter(|value| !value.is_empty() && !value.contains("REPLACE"))
                .ok_or(ConfigError(name))
        };
        let redirect_uri = setting("OIDC_REDIRECT_URI")?;
        let redirect = secure_url(&redirect_uri).ok_or(ConfigError("OIDC_REDIRECT_URI"))?;
        if redirect.path() != "/auth/callback" || redirect.query().is_some() {
            return Err(ConfigError("OIDC_REDIRECT_URI"));
        }
        let issuer = setting("OIDC_ISSUER")?;
        secure_url(&issuer).ok_or(ConfigError("OIDC_ISSUER"))?;
        let ring = |name| KeyRing::parse(&setting(name)?).ok_or(ConfigError(name));
        Ok(Self {
            origin: redirect.origin().ascii_serialization(),
            issuer,
            client_id: setting("OIDC_CLIENT_ID")?,
            client_secret: setting("OIDC_CLIENT_SECRET")?,
            redirect_uri,
            scopes: setting("OIDC_SCOPES")?.split_whitespace().map(str::to_owned).collect(),
            session_key: parse_key(&setting("SESSION_KEY")?).ok_or(ConfigError("SESSION_KEY"))?,
            vault: CodeVault {
                seal_keys: ring("CREDENTIAL_KEYS")?,
                lookup_keys: ring("LOOKUP_KEYS")?,
            },
        })
    }

    pub fn is_secure(&self) -> bool {
        self.origin.starts_with("https://")
    }
}

/// Accepts https, and http only on this same computer.
fn secure_url(text: &str) -> Option<Url> {
    let url = Url::parse(text).ok()?;
    let local = matches!(url.host_str(), Some("localhost" | "127.0.0.1"));
    (url.scheme() == "https" || (url.scheme() == "http" && local)).then_some(url)
}
