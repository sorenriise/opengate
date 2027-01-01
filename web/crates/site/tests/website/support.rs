//! A place to run the website in, browsers that use it, and a sign-in service.

use std::cell::{Cell, RefCell};
use std::collections::BTreeMap;
use std::sync::atomic::{AtomicU32, Ordering};

use base64::Engine;
use base64::engine::general_purpose::{STANDARD, URL_SAFE_NO_PAD};
use futures_executor::block_on;
use opengate_site::config::Config;
use opengate_site::db::{DbError, Row, Statement, Value};
use opengate_site::operator::{Area, NewIds, create_site};
use opengate_site::platform::{FetchError, Level, Limit, Platform};
use opengate_site::{Reply, WebResponse, handle, maintain};
use p256::ecdsa::{Signature, SigningKey, signature::Signer};
use rusqlite::Connection;
use rusqlite::types::{Value as SqlValue, ValueRef};
use serde_json::{Value as Json, json};
use sha2::{Digest, Sha256};

pub const ORIGIN: &str = "https://opengate.example";
pub const ISSUER: &str = "https://issuer.example/project";
pub const CLIENT_ID: &str = "website";
const CLIENT_SECRET: &str = "a secret with : and %";
pub const START: i64 = 1_800_000_000_000;
pub const SECOND: i64 = 1000;
pub const MINUTE: i64 = 60 * SECOND;
pub const HOUR: i64 = 60 * MINUTE;
pub const DAY: i64 = 24 * HOUR;

const MIGRATION: &str = include_str!("../../../../migrations/0001_accounts_and_codes.sql");

type Interruption = Box<dyn FnOnce(&Connection)>;

/// Stands for Cloudflare.
pub struct World {
    pub db: RefCell<Connection>,
    pub now: Cell<i64>,
    pub log: RefCell<Vec<String>>,
    pub issuer: Issuer,
    /// Runs just before the next change is written, like a second Worker.
    pub interruption: RefCell<Option<Interruption>>,
    /// Limits that are used up.
    pub exhausted: RefCell<Vec<Limit>>,
    pub settings: RefCell<BTreeMap<String, String>>,
}

pub fn key(seed: u8) -> String {
    STANDARD.encode([seed; 32])
}

impl World {
    pub fn empty() -> Self {
        let db = Connection::open_in_memory().unwrap();
        db.execute_batch("PRAGMA foreign_keys = ON").unwrap();
        db.execute_batch(MIGRATION).unwrap();
        let settings = [
            ("OIDC_ISSUER", ISSUER),
            ("OIDC_CLIENT_ID", CLIENT_ID),
            ("OIDC_CLIENT_SECRET", CLIENT_SECRET),
            ("OIDC_REDIRECT_URI", "https://opengate.example/auth/callback"),
            ("OIDC_SCOPES", "openid email profile descope.custom_claims"),
            ("SESSION_KEY", &key(1)),
            ("CREDENTIAL_KEYS", &format!("a:{}", key(2))),
            ("LOOKUP_KEYS", &format!("a:{}", key(3))),
        ];
        Self {
            db: RefCell::new(db),
            now: Cell::new(START),
            log: RefCell::default(),
            issuer: Issuer::new(),
            interruption: RefCell::default(),
            exhausted: RefCell::default(),
            settings: RefCell::new(
                settings.map(|(name, value)| (name.to_owned(), value.to_owned())).into(),
            ),
        }
    }

    /// Site `s1` with the gates `main` and `back`, and the administrator
    /// admin@hoa.example signed in with both factors.
    pub fn with_administrator() -> (Self, Browser) {
        let world = Self::empty();
        world.create_site("s1", "admin@hoa.example");
        let mut admin = Browser::default();
        admin.sign_in(&world, "admin@hoa.example", true);
        admin.accept_invitation(&world);
        (world, admin)
    }

    pub fn create_site(&self, id: &str, email: &str) {
        let ids = NewIds {
            site: id.into(),
            household: format!("hh-{id}"),
            invitation: format!("inv-{id}"),
        };
        let area = |id: &str, label: &str| Area {
            id: id.into(),
            label: label.into(),
            validator_id: "validator-main".into(),
        };
        let areas = [area("main", "Main gate"), area("back", "Back gate")];
        let statements =
            create_site(&ids, "Oak Hills", "America/Los_Angeles", &areas, email, self.now.get())
                .unwrap();
        self.run(statements).unwrap();
    }

    pub fn run(&self, statements: Vec<Statement>) -> Result<Vec<Vec<Row>>, DbError> {
        block_on(self.batch(statements))
    }

    pub fn config(&self) -> Config {
        let settings = self.settings.borrow();
        Config::read(|name| settings.get(name).cloned()).unwrap()
    }

    pub fn set(&self, name: &str, value: &str) {
        self.settings.borrow_mut().insert(name.into(), value.into());
    }

    pub fn pass(&self, milliseconds: i64) {
        self.now.set(self.now.get() + milliseconds);
    }

    pub fn maintain(&self) {
        block_on(maintain(self, &self.config()));
    }

    /// One value from the database.
    pub fn value(&self, sql: &str) -> Json {
        let db = self.db.borrow();
        db.query_row(sql, [], |row| Ok(from_sqlite(row.get_ref(0)?))).unwrap()
    }

    pub fn execute(&self, sql: &str) {
        self.db.borrow().execute_batch(sql).unwrap();
    }

    /// Everything in the database as text, to look for secrets.
    pub fn dump(&self) -> String {
        let db = self.db.borrow();
        let mut text = String::new();
        let mut tables = db.prepare("SELECT name FROM sqlite_schema WHERE type = 'table'").unwrap();
        let names: Vec<String> =
            tables.query_map([], |row| row.get(0)).unwrap().map(Result::unwrap).collect();
        for name in names {
            let mut all = db.prepare(&format!("SELECT * FROM {name}")).unwrap();
            let columns = all.column_count();
            let mut rows = all.query([]).unwrap();
            while let Some(row) = rows.next().unwrap() {
                for column in 0..columns {
                    text += &format!("{}|", from_sqlite(row.get_ref(column).unwrap()));
                }
                text.push('\n');
            }
        }
        text
    }

    pub fn interrupt(&self, with: impl FnOnce(&Connection) + 'static) {
        *self.interruption.borrow_mut() = Some(Box::new(with));
    }
}

fn from_sqlite(value: ValueRef) -> Json {
    match value {
        ValueRef::Null => Json::Null,
        ValueRef::Integer(number) => number.into(),
        // D1 hands over numbers of both kinds the same way.
        ValueRef::Real(number) => number.into(),
        ValueRef::Text(text) => String::from_utf8(text.to_vec()).unwrap().into(),
        ValueRef::Blob(_) => panic!("no column holds bytes"),
    }
}

impl Platform for World {
    fn now(&self) -> i64 {
        self.now.get()
    }

    fn random(&self, buffer: &mut [u8]) {
        getrandom::fill(buffer).unwrap();
    }

    async fn batch(&self, statements: Vec<Statement>) -> Result<Vec<Vec<Row>>, DbError> {
        if statements.iter().any(|statement| statement.sql.contains("INSERT INTO requests"))
            && let Some(interruption) = self.interruption.take()
        {
            interruption(&self.db.borrow());
        }
        let error = |error: rusqlite::Error| DbError::from_message(&error.to_string());
        let mut db = self.db.borrow_mut();
        let transaction = db.transaction().map_err(error)?;
        let mut results = Vec::new();
        for Statement { sql, params } in statements {
            let mut statement = transaction.prepare(&sql).unwrap_or_else(|e| panic!("{e}: {sql}"));
            let names: Vec<String> = statement.column_names().map(str::to_owned).collect();
            // D1 binds every number as a JavaScript number.
            let params = params.into_iter().map(|value| match value {
                Value::Null => SqlValue::Null,
                Value::Int(number) => SqlValue::Real(number as f64),
                Value::Text(text) => SqlValue::Text(text),
            });
            let mut rows = statement.query(rusqlite::params_from_iter(params)).map_err(error)?;
            let mut result = Vec::new();
            while let Some(row) = rows.next().map_err(error)? {
                let columns = names.iter().enumerate();
                result.push(Row(columns
                    .map(|(index, name)| (name.clone(), from_sqlite(row.get_ref(index).unwrap())))
                    .collect()));
            }
            results.push(result);
        }
        transaction.commit().map_err(error)?;
        Ok(results)
    }

    async fn fetch(
        &self,
        request: http::Request<Vec<u8>>,
    ) -> Result<http::Response<Vec<u8>>, FetchError> {
        self.issuer.answer(&request, self.now.get())
    }

    async fn allow(&self, limit: Limit, _key: &str) -> bool {
        !self.exhausted.borrow().contains(&limit)
    }

    fn log(&self, _level: Level, line: &str) {
        self.log.borrow_mut().push(line.to_owned());
    }
}

/// Answers at the sign-in page and the parameters of the request.
type SignedIn = (Json, BTreeMap<String, String>);

/// An OpenID Connect provider, and whatever a test wants it to do wrong.
pub struct Issuer {
    key: SigningKey,
    /// By authorization code.
    codes: RefCell<BTreeMap<String, SignedIn>>,
    count: Cell<u32>,
    pub down: Cell<bool>,
    /// Issuer that the provider's document names.
    pub document_issuer: RefCell<String>,
    /// Signs with a key that is not in the published set.
    pub wrong_key: Cell<bool>,
    /// Claims to change or, with null, to leave out.
    pub claims: RefCell<Json>,
}

impl Issuer {
    fn new() -> Self {
        Self {
            key: SigningKey::from_slice(&[7; 32]).unwrap(),
            codes: RefCell::default(),
            count: Cell::new(0),
            down: Cell::new(false),
            document_issuer: RefCell::new(ISSUER.into()),
            wrong_key: Cell::new(false),
            claims: RefCell::new(json!({})),
        }
    }

    /// Somebody signs in at the provider's page. Returns the code.
    pub fn sign_in(&self, url: &str, email: &str, both_factors: bool) -> String {
        let url = url::Url::parse(url).unwrap();
        assert_eq!(url.as_str().split('?').next(), Some("https://issuer.example/authorize"));
        let asked: BTreeMap<String, String> = url.query_pairs().into_owned().collect();
        assert_eq!(asked["response_type"], "code");
        assert_eq!(asked["client_id"], CLIENT_ID);
        assert_eq!(asked["redirect_uri"], format!("{ORIGIN}/auth/callback"));
        assert_eq!(asked["prompt"], "login");
        assert_eq!(asked["code_challenge_method"], "S256");
        assert_eq!(asked["scope"], "openid email profile descope.custom_claims");
        self.count.set(self.count.get() + 1);
        let code = format!("code-{}", self.count.get());
        let person = json!({
            "sub": format!("subject of {}", email.to_lowercase()),
            "email": email,
            "email_verified": true,
            "opengate_auth": if both_factors { "email_otp_totp" } else { "email_otp" },
        });
        self.codes.borrow_mut().insert(code.clone(), (person, asked));
        code
    }

    fn answer(
        &self,
        request: &http::Request<Vec<u8>>,
        now: i64,
    ) -> Result<http::Response<Vec<u8>>, FetchError> {
        if self.down.get() {
            return Err(FetchError("connection refused".into()));
        }
        let (status, body) = match request.uri().to_string().as_str() {
            "https://issuer.example/project/.well-known/openid-configuration" => (
                200,
                json!({
                    "issuer": *self.document_issuer.borrow(),
                    "authorization_endpoint": "https://issuer.example/authorize",
                    "token_endpoint": "https://issuer.example/token",
                    "jwks_uri": "https://issuer.example/keys",
                    "response_types_supported": ["code"],
                    "subject_types_supported": ["public"],
                    "id_token_signing_alg_values_supported": ["ES256", "HS256", "none"],
                }),
            ),
            "https://issuer.example/keys" => {
                let point = self.key.verifying_key().to_sec1_point(false);
                let part = |range| URL_SAFE_NO_PAD.encode(&point.as_bytes()[range]);
                let (x, y) = (part(1..33), part(33..65));
                (
                    200,
                    json!({ "keys": [{ "kty": "EC", "crv": "P-256", "use": "sig", "kid": "1", "x": x, "y": y }] }),
                )
            }
            "https://issuer.example/token" => self.exchange(request, now),
            other => panic!("unexpected call to {other}"),
        };
        Ok(http::Response::builder()
            .status(status)
            .header("content-type", "application/json")
            .body(body.to_string().into_bytes())
            .unwrap())
    }

    fn exchange(&self, request: &http::Request<Vec<u8>>, now: i64) -> (u16, Json) {
        let encode = |text: &str| -> String {
            url::form_urlencoded::byte_serialize(text.as_bytes()).collect()
        };
        let login = STANDARD.encode(format!("{}:{}", encode(CLIENT_ID), encode(CLIENT_SECRET)));
        assert_eq!(request.headers()["authorization"], format!("Basic {login}"));
        let form: BTreeMap<String, String> =
            url::form_urlencoded::parse(request.body()).into_owned().collect();
        let refused = (400, json!({ "error": "invalid_grant" }));
        let Some((person, asked)) = self.codes.borrow_mut().remove(&form["code"]) else {
            return refused;
        };
        let challenge = URL_SAFE_NO_PAD.encode(Sha256::digest(form["code_verifier"].as_bytes()));
        if challenge != asked["code_challenge"] || form["redirect_uri"] != asked["redirect_uri"] {
            return refused;
        }
        let mut claims = json!({
            "iss": ISSUER, "aud": CLIENT_ID, "iat": now / 1000, "exp": now / 1000 + 600,
            "nonce": asked["nonce"],
        });
        for changes in [&person, &*self.claims.borrow()] {
            for (name, value) in changes.as_object().unwrap() {
                claims[name] = value.clone();
            }
        }
        claims.as_object_mut().unwrap().retain(|_, value| !value.is_null());
        let part = |value: Json| URL_SAFE_NO_PAD.encode(value.to_string());
        let signed = format!("{}.{}", part(json!({ "alg": "ES256", "kid": "1" })), part(claims));
        let wrong = SigningKey::from_slice(&[8; 32]).unwrap();
        let key = if self.wrong_key.get() { &wrong } else { &self.key };
        let signature: Signature = key.sign(signed.as_bytes());
        let token = format!("{signed}.{}", URL_SAFE_NO_PAD.encode(signature.to_bytes()));
        (200, json!({ "access_token": "unused", "token_type": "Bearer", "id_token": token }))
    }
}

/// What came back.
#[derive(Debug)]
pub struct Answer {
    pub status: u16,
    pub body: Json,
    pub location: String,
}

impl Answer {
    /// Requires success and returns the data.
    #[track_caller]
    pub fn ok(self) -> Json {
        assert!((200..300).contains(&self.status), "{self:?}");
        self.body
    }

    /// Requires this refusal.
    #[track_caller]
    pub fn refused(self, status: u16, code: &str) {
        assert_eq!(
            (self.status, self.body["error"]["code"].as_str()),
            (status, Some(code)),
            "{self:?}"
        );
    }

    pub fn items(self) -> Vec<Json> {
        self.ok()["items"].as_array().unwrap().clone()
    }
}

/// A browser with its cookies.
#[derive(Default, Clone)]
pub struct Browser {
    pub cookies: BTreeMap<String, String>,
    pub csrf: String,
}

impl Browser {
    pub fn send(
        &mut self,
        world: &World,
        request: http::request::Builder,
        body: Vec<u8>,
    ) -> Answer {
        let cookies: Vec<String> =
            self.cookies.iter().map(|(name, value)| format!("{name}={value}")).collect();
        let request = request.header("cookie", cookies.join("; ")).body(body).unwrap();
        let Reply::Answer(response) = block_on(handle(world, &world.config(), &request)) else {
            panic!("{} is a file", request.uri());
        };
        self.keep_cookies(&response);
        assert_eq!(response.headers()["cache-control"], "no-store");
        Answer {
            status: response.status().as_u16(),
            location: response
                .headers()
                .get("location")
                .map(|value| value.to_str().unwrap().to_owned())
                .unwrap_or_default(),
            body: serde_json::from_slice(response.body()).unwrap_or_default(),
        }
    }

    fn keep_cookies(&mut self, response: &WebResponse) {
        for cookie in response.headers().get_all("set-cookie") {
            let cookie = cookie.to_str().unwrap();
            assert!(cookie.starts_with("__Host-"), "{cookie}");
            for attribute in ["; Path=/", "; Secure", "; HttpOnly", "; SameSite=Lax"] {
                assert!(cookie.contains(attribute), "{cookie}");
            }
            let (name, value) = cookie.split(';').next().unwrap().split_once('=').unwrap();
            if cookie.contains("Max-Age=0") {
                self.cookies.remove(name);
            } else {
                self.cookies.insert(name.into(), value.into());
            }
        }
    }

    pub fn get(&mut self, world: &World, path: &str) -> Answer {
        self.send(world, http::Request::get(format!("{ORIGIN}{path}")), Vec::new())
    }

    pub fn api(&mut self, world: &World, path: &str) -> Answer {
        self.get(world, &format!("/api/v1{path}"))
    }

    /// A change as the website's own pages send it, with a new request key.
    pub fn change(&mut self, world: &World, method: &str, path: &str, body: &Json) -> Answer {
        static REQUESTS: AtomicU32 = AtomicU32::new(0);
        let key = format!("request-key-{:08}", REQUESTS.fetch_add(1, Ordering::Relaxed));
        self.change_with_key(world, method, path, body, &key)
    }

    pub fn change_with_key(
        &mut self,
        world: &World,
        method: &str,
        path: &str,
        body: &Json,
        key: &str,
    ) -> Answer {
        let request = http::Request::builder()
            .method(method)
            .uri(format!("{ORIGIN}/api/v1{path}"))
            .header("origin", ORIGIN)
            .header("content-type", "application/json")
            .header("x-csrf-token", &self.csrf)
            .header("idempotency-key", key);
        self.send(world, request, body.to_string().into_bytes())
    }

    pub fn post(&mut self, world: &World, path: &str, body: &Json) -> Answer {
        self.change(world, "POST", path, body)
    }

    /// Goes to the provider and back. Returns where the website sends it then.
    pub fn sign_in_at(
        &mut self,
        world: &World,
        start: &str,
        email: &str,
        both_factors: bool,
    ) -> String {
        let url = self.get(world, start).location;
        let code = world.issuer.sign_in(&url, email, both_factors);
        self.come_back(world, &url, &format!("code={code}"))
    }

    /// Returns from the provider to the website with this answer.
    pub fn come_back(&mut self, world: &World, url: &str, answer: &str) -> String {
        let state = url::Url::parse(url)
            .unwrap()
            .query_pairs()
            .find(|(name, _)| name == "state")
            .unwrap()
            .1
            .into_owned();
        let answer = self.get(world, &format!("/auth/callback?{answer}&state={state}"));
        assert_eq!(answer.status, 303);
        self.load(world);
        answer.location
    }

    pub fn sign_in(&mut self, world: &World, email: &str, both_factors: bool) {
        assert_eq!(self.sign_in_at(world, "/sign-in", email, both_factors), "/#");
    }

    /// Repeats both factors, as before a sensitive change.
    pub fn confirm(&mut self, world: &World, email: &str) {
        assert_eq!(self.sign_in_at(world, "/auth/confirm?next=/codes", email, true), "/#/codes");
    }

    /// Loads the page, which fetches the token for changes.
    pub fn load(&mut self, world: &World) -> Json {
        let me = self.api(world, "/me").body;
        self.csrf = me["csrf_token"].as_str().unwrap_or_default().to_owned();
        me
    }

    /// Accepts the only open invitation. Returns the membership.
    pub fn accept_invitation(&mut self, world: &World) -> String {
        let open = self.api(world, "/me/invitations").items();
        assert_eq!(open.len(), 1, "{open:?}");
        let path = format!("/me/invitations/{}/accept", open[0]["id"].as_str().unwrap());
        let accepted = self.post(world, &path, &json!({})).ok();
        self.load(world);
        accepted["membership_id"].as_str().unwrap().to_owned()
    }
}

pub fn text(value: &Json) -> String {
    value.as_str().unwrap_or_else(|| panic!("not a text: {value}")).to_owned()
}

/// Creates a household. Returns its ID.
pub fn add_household(world: &World, admin: &mut Browser, reference: &str) -> String {
    let body = json!({ "reference": reference, "label": format!("House {reference}") });
    text(&admin.post(world, "/admin/sites/s1/households", &body).ok()["id"])
}

/// Invites somebody to a household and lets them accept.
pub fn add_member(
    world: &World,
    admin: &mut Browser,
    household: &str,
    email: &str,
    areas: &[&str],
) -> (Browser, String) {
    let body =
        json!({ "email": email, "household_id": household, "role": "member", "area_ids": areas });
    admin.post(world, "/admin/sites/s1/invitations", &body).ok();
    let mut member = Browser::default();
    member.sign_in(world, email, false);
    let membership = member.accept_invitation(world);
    (member, membership)
}

/// Gives a member a code. Returns the record.
pub fn issue(
    world: &World,
    admin: &mut Browser,
    membership: &str,
    area: &str,
    code: Option<&str>,
) -> Json {
    let mut body = json!({ "membership_id": membership, "area_id": area });
    if let Some(code) = code {
        body["code"] = code.into();
    }
    admin.post(world, "/admin/sites/s1/codes", &body).ok()
}
