//! Requests and answers.

use http::{HeaderValue, Request, Response, StatusCode, header};
use serde::de::DeserializeOwned;
use serde_json::{Value as Json, json};

use crate::error::{Problem, Result, bad_request, invalid};

pub type WebRequest = Request<Vec<u8>>;
pub type WebResponse = Response<Vec<u8>>;

const MAX_BODY: usize = 16 * 1024;
const PAGE_SIZE: usize = 50;

pub fn header<'a>(request: &'a WebRequest, name: &str) -> Option<&'a str> {
    request.headers().get(name)?.to_str().ok()
}

/// Value of a cookie. A name that occurs twice counts as absent.
pub fn cookie(request: &WebRequest, name: &str) -> Option<String> {
    let mut found = None;
    for line in request.headers().get_all(header::COOKIE) {
        for pair in line.to_str().ok()?.split(';') {
            if let Some((key, value)) = pair.trim().split_once('=')
                && key == name
                && found.replace(value.to_owned()).is_some()
            {
                return None;
            }
        }
    }
    found
}

/// The first value of a query parameter, if it is not empty.
pub fn query(request: &WebRequest, name: &str) -> Option<String> {
    url::form_urlencoded::parse(request.uri().query()?.as_bytes())
        .find(|(key, _)| key == name)
        .map(|(_, value)| value.into_owned())
        .filter(|value| !value.is_empty())
}

pub fn read_json<T: DeserializeOwned>(request: &WebRequest) -> Result<T> {
    let media_type = header(request, "content-type").unwrap_or_default();
    if media_type.split(';').next().unwrap_or_default().trim() != "application/json" {
        return Err(bad_request("not_json", "Send the request as JSON."));
    }
    if request.body().len() > MAX_BODY {
        return Err(bad_request("too_large", "The request is too large."));
    }
    serde_json::from_slice(request.body())
        .map_err(|_| invalid("fields", "A field is missing, unknown or has the wrong type."))
}

/// A part of a long list. The cursor is the number of entries before it.
pub struct Page {
    pub offset: i64,
}

impl Page {
    pub fn read(request: &WebRequest) -> Result<Self> {
        let offset = match query(request, "cursor") {
            None => 0,
            Some(text) => text
                .parse::<u32>()
                .map_err(|_| invalid("cursor", "The cursor is not valid."))?
                .into(),
        };
        Ok(Self { offset })
    }

    /// One more than is shown, to see whether there is a next page.
    pub fn limit(&self) -> i64 {
        PAGE_SIZE as i64 + 1
    }

    pub fn answer(&self, mut items: Vec<Json>) -> WebResponse {
        let more = items.len() > PAGE_SIZE;
        items.truncate(PAGE_SIZE);
        let next = more.then(|| (self.offset + PAGE_SIZE as i64).to_string());
        answer(StatusCode::OK, &json!({ "items": items, "next_cursor": next }))
    }
}

pub fn answer(status: StatusCode, body: &Json) -> WebResponse {
    let mut response = Response::new(body.to_string().into_bytes());
    *response.status_mut() = status;
    response
        .headers_mut()
        .insert(header::CONTENT_TYPE, HeaderValue::from_static("application/json; charset=utf-8"));
    response
}

pub fn ok(body: &Json) -> WebResponse {
    answer(StatusCode::OK, body)
}

pub fn problem(problem: &Problem) -> WebResponse {
    let status = StatusCode::from_u16(problem.status).unwrap_or(StatusCode::INTERNAL_SERVER_ERROR);
    let mut response =
        answer(status, &json!({ "error": { "code": problem.code, "message": problem.message } }));
    if problem.status == 429 {
        response.headers_mut().insert(header::RETRY_AFTER, HeaderValue::from_static("60"));
    }
    response
}

pub fn redirect(location: &str) -> WebResponse {
    let mut response = Response::new(Vec::new());
    *response.status_mut() = StatusCode::SEE_OTHER;
    response.headers_mut().insert(
        header::LOCATION,
        HeaderValue::from_str(location).unwrap_or(HeaderValue::from_static("/")),
    );
    response
}

/// Sets a cookie that only this host gets, only over https, and that no script
/// can read. An age of 0 removes it.
pub fn set_cookie(response: &mut WebResponse, name: &str, value: &str, max_age: i64) {
    let cookie = format!(
        "{name}={value}; Path=/; Secure; HttpOnly; SameSite=Lax; Max-Age={}",
        max_age / 1000
    );
    response.headers_mut().append(
        header::SET_COOKIE,
        HeaderValue::from_str(&cookie).expect("cookies here are plain ASCII"),
    );
}

/// Headers for every answer, whether it is a page or data.
pub fn protective_headers(https: bool) -> Vec<(&'static str, &'static str)> {
    let mut headers = vec![
        ("x-content-type-options", "nosniff"),
        ("referrer-policy", "no-referrer"),
        (
            "content-security-policy",
            "default-src 'none'; script-src 'self'; style-src 'self'; img-src 'self'; \
             connect-src 'self'; base-uri 'none'; form-action 'none'; frame-ancestors 'none'",
        ),
        ("permissions-policy", "camera=(), microphone=(), geolocation=(), payment=()"),
        ("cross-origin-opener-policy", "same-origin"),
        ("cross-origin-resource-policy", "same-origin"),
    ];
    if https {
        headers.push(("strict-transport-security", "max-age=31536000"));
    }
    headers
}

/// Adds those headers to an answer that nobody may store.
pub fn protect(response: &mut WebResponse, https: bool) {
    let private = [("cache-control", "no-store")];
    for (name, value) in protective_headers(https).into_iter().chain(private) {
        response.headers_mut().insert(name, HeaderValue::from_static(value));
    }
}
