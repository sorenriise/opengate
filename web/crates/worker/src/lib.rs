//! Connects the website (`opengate-site`) to Cloudflare: requests, the D1
//! database, rate limits, public files and the scheduled maintenance.

use opengate_site::config::Config;
use opengate_site::db::{DbError, Row, Statement, Value};
use opengate_site::platform::{FetchError, Level, Limit, Platform};
use opengate_site::{Reply, WebResponse, handle, maintain, not_configured, protective_headers};
use worker::{
    Context, Env, Fetch, Headers, Method, Request, RequestInit, RequestRedirect, Response, Result,
    ScheduleContext, ScheduledEvent, console_error, console_log, event, wasm_bindgen::JsValue,
};

/// Far more than any request of the website.
const MAX_BODY: usize = 16 * 1024;

struct Cloudflare {
    env: Env,
}

/// Reads the settings, or logs the name of the one that is missing or wrong.
fn configuration(env: &Env) -> Option<Config> {
    let value = |name: &str| env.var(name).ok().map(|value| value.to_string());
    Config::read(value)
        .inspect_err(|error| console_error!("the setting {} is missing or not valid", error.0))
        .ok()
}

#[event(fetch)]
async fn fetch(request: Request, env: Env, _context: Context) -> Result<Response> {
    let (method, path) = (request.method(), request.path());
    let response = answer(request, env).await?;
    // Without the query, which contains the sign-in code on /auth/callback.
    console_log!("{} {} {}", method.as_ref(), path, response.status_code());
    Ok(response)
}

async fn answer(mut request: Request, env: Env) -> Result<Response> {
    let Some(config) = configuration(&env) else {
        return to_cloudflare(not_configured());
    };
    let length = request.headers().get("content-length")?.and_then(|text| text.parse().ok());
    let body = match request.method() {
        Method::Get | Method::Head => Vec::new(),
        _ if length.is_some_and(|length: usize| length <= MAX_BODY) => request.bytes().await?,
        _ => return Response::error("The request is too large or does not state its length.", 413),
    };
    let Some(portable) = from_cloudflare(&request, body) else {
        return Response::error("The request is malformed.", 400);
    };
    let platform = Cloudflare { env };
    match handle(&platform, &config, &portable).await {
        Reply::Answer(response) => to_cloudflare(response),
        Reply::File => {
            let file = platform.env.assets("ASSETS")?.fetch_request(request).await?;
            let headers = file.headers().clone();
            for (name, value) in protective_headers(config.is_secure()) {
                headers.set(name, value)?;
            }
            Ok(file.with_headers(headers))
        }
    }
}

#[event(scheduled)]
async fn scheduled(_event: ScheduledEvent, env: Env, _context: ScheduleContext) {
    if let Some(config) = configuration(&env) {
        maintain(&Cloudflare { env }, &config).await;
    }
}

fn from_cloudflare(request: &Request, body: Vec<u8>) -> Option<http::Request<Vec<u8>>> {
    let mut builder = http::Request::builder()
        .method(request.method().as_ref())
        .uri(request.url().ok()?.as_str());
    for (name, value) in request.headers() {
        builder = builder.header(name, value);
    }
    builder.body(body).ok()
}

fn to_cloudflare(response: WebResponse) -> Result<Response> {
    let headers = Headers::new();
    for (name, value) in response.headers() {
        // `append`, because there may be several cookies.
        headers.append(name.as_str(), value.to_str().unwrap_or_default())?;
    }
    let status = response.status().as_u16();
    Ok(Response::from_bytes(response.into_body())?.with_status(status).with_headers(headers))
}

fn database_error(error: &worker::Error) -> DbError {
    DbError::from_message(&error.to_string())
}

impl Platform for Cloudflare {
    fn now(&self) -> i64 {
        worker::Date::now().as_millis() as i64
    }

    fn random(&self, buffer: &mut [u8]) {
        getrandom::fill(buffer).expect("the Worker has a random generator");
    }

    /// D1 runs a batch as one transaction. Without a D1 session every query goes
    /// to the primary database, so a right that was taken away is gone at once.
    async fn batch(
        &self,
        statements: Vec<Statement>,
    ) -> std::result::Result<Vec<Vec<Row>>, DbError> {
        let database = self.env.d1("DB").map_err(|error| database_error(&error))?;
        let prepared = statements
            .into_iter()
            .map(|Statement { sql, params }| {
                let params: Vec<JsValue> = params
                    .iter()
                    .map(|value| match value {
                        Value::Null => JsValue::NULL,
                        // Times and revisions are far below 2^53.
                        Value::Int(number) => JsValue::from_f64(*number as f64),
                        Value::Text(text) => JsValue::from_str(text),
                    })
                    .collect();
                database.prepare(sql).bind(&params)
            })
            .collect::<Result<Vec<_>>>()
            .map_err(|error| database_error(&error))?;
        let results = database.batch(prepared).await.map_err(|error| database_error(&error))?;
        results
            .iter()
            .map(|result| match result.error() {
                Some(message) => Err(DbError::from_message(&message)),
                None => {
                    let rows = result.results::<serde_json::Map<_, _>>();
                    Ok(rows.map_err(|error| database_error(&error))?.into_iter().map(Row).collect())
                }
            })
            .collect()
    }

    async fn fetch(
        &self,
        request: http::Request<Vec<u8>>,
    ) -> std::result::Result<http::Response<Vec<u8>>, FetchError> {
        call(request).await.map_err(|error| FetchError(error.to_string()))
    }

    async fn allow(&self, limit: Limit, key: &str) -> bool {
        let binding = match limit {
            Limit::SignIn => "SIGN_IN_LIMIT",
            Limit::Account => "ACCOUNT_LIMIT",
            Limit::Sensitive => "SENSITIVE_LIMIT",
        };
        let outcome = match self.env.rate_limiter(binding) {
            Ok(limiter) => limiter.limit(key.to_owned()).await,
            Err(error) => Err(error),
        };
        match outcome {
            Ok(outcome) => outcome.success,
            // The limits are a second line of defense; the website works without.
            Err(_) => {
                console_error!("the rate limit {binding} does not work");
                true
            }
        }
    }

    fn log(&self, level: Level, line: &str) {
        match level {
            Level::Info => console_log!("{line}"),
            Level::Error => console_error!("{line}"),
        }
    }
}

/// Calls the sign-in service.
async fn call(request: http::Request<Vec<u8>>) -> Result<http::Response<Vec<u8>>> {
    let headers = Headers::new();
    for (name, value) in request.headers() {
        headers.set(name.as_str(), value.to_str().unwrap_or_default())?;
    }
    let mut init = RequestInit::new();
    init.with_method(Method::from(request.method().to_string()))
        .with_headers(headers)
        .with_redirect(RequestRedirect::Manual);
    if !request.body().is_empty() {
        init.with_body(Some(worker::js_sys::Uint8Array::from(request.body().as_slice()).into()));
    }
    let request = Request::new_with_init(&request.uri().to_string(), &init)?;
    let mut response = Fetch::Request(request).send().await?;
    let mut answer = http::Response::builder().status(response.status_code());
    if let Some(media_type) = response.headers().get("content-type")? {
        answer = answer.header("content-type", media_type);
    }
    let body = response.bytes().await?;
    answer.body(body).map_err(|error| worker::Error::RustError(error.to_string()))
}
