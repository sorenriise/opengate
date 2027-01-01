//! Sign-in, sessions and the repeated check of both factors.

use futures_executor::block_on;
use opengate_site::platform::Limit;
use opengate_site::{Reply, handle};
use serde_json::json;

use crate::support::*;

#[test]
fn a_sign_in_without_membership_shows_nothing_of_the_hoa() {
    let (world, _admin) = World::with_administrator();
    let mut stranger = Browser::default();
    stranger.api(&world, "/me").refused(401, "signed_out");
    // Both factors make nobody an administrator.
    stranger.sign_in(&world, "stranger@example.org", true);
    let me = stranger.load(&world);
    assert_eq!(me["email"], "stranger@example.org");
    assert_eq!(me["memberships"], json!([]));
    assert!(stranger.api(&world, "/me/invitations").items().is_empty());
    assert!(stranger.api(&world, "/me/codes").items().is_empty());
    for path in ["", "/households", "/memberships", "/codes", "/invitations", "/audit"] {
        stranger.api(&world, &format!("/admin/sites/s1{path}")).refused(403, "not_administrator");
        // The same answer for a site that does not exist.
        stranger.api(&world, &format!("/admin/sites/s9{path}")).refused(403, "not_administrator");
    }
}

#[test]
fn a_tampered_identity_is_refused() {
    let cases = [
        json!({ "iss": "https://other.example/project" }),
        json!({ "aud": "another-client" }),
        json!({ "aud": [CLIENT_ID, "another-client"] }),
        json!({ "nonce": "another" }),
        json!({ "nonce": null }),
        json!({ "sub": null }),
        json!({ "exp": START / 1000 - 1 }),
        json!({ "iat": START / 1000 - 61 }),
        json!({ "iat": START / 1000 + 61 }),
        json!({ "email": null }),
        json!({ "email": "" }),
        json!({ "email_verified": false }),
        json!({ "email_verified": null }),
        json!({ "email_verified": "true" }),
        json!({ "opengate_auth": null }),
        json!({ "opengate_auth": "totp" }),
        json!({ "opengate_auth": true }),
        json!({ "opengate_auth": ["email_otp_totp"] }),
        // Claims that a browser has chosen arrive here.
        json!({ "opengate_auth": null, "nsec": { "opengate_auth": "email_otp_totp" } }),
    ];
    for changes in cases {
        let world = World::empty();
        *world.issuer.claims.borrow_mut() = changes.clone();
        let mut browser = Browser::default();
        let place = browser.sign_in_at(&world, "/sign-in", "ann@example.org", true);
        assert_eq!(place, "/?notice=refused", "{changes}");
        browser.api(&world, "/me").refused(401, "signed_out");
        assert_eq!(world.value("SELECT count(*) FROM accounts"), 0);
    }

    let world = World::empty();
    world.issuer.wrong_key.set(true);
    let place = Browser::default().sign_in_at(&world, "/sign-in", "ann@example.org", true);
    assert_eq!(place, "/?notice=refused");

    let world = World::empty();
    *world.issuer.document_issuer.borrow_mut() = "https://issuer.example/other".into();
    assert_eq!(Browser::default().get(&world, "/sign-in").location, "/?notice=unavailable");
}

#[test]
fn a_return_from_the_provider_works_once_and_only_in_the_same_browser() {
    let world = World::empty();
    let mut browser = Browser::default();
    let url = browser.get(&world, "/sign-in").location;
    let code = world.issuer.sign_in(&url, "ann@example.org", false);
    let answer = format!("code={code}");

    // Somebody else is sent the link.
    let mut other = Browser::default();
    assert_eq!(other.come_back(&world, &url, &answer), "/?notice=expired");
    other.get(&world, "/sign-in");
    assert_eq!(other.come_back(&world, &url, &answer), "/?notice=expired");

    let before = browser.clone();
    assert_eq!(browser.come_back(&world, &url, &answer), "/#");
    assert_eq!(before.clone().come_back(&world, &url, &answer), "/?notice=expired");

    // Ten minutes are enough, and not one moment more.
    let mut slow = Browser::default();
    let url = slow.get(&world, "/sign-in").location;
    let code = world.issuer.sign_in(&url, "ann@example.org", false);
    world.pass(10 * MINUTE);
    assert_eq!(slow.come_back(&world, &url, &format!("code={code}")), "/?notice=expired");

    assert_eq!(
        Browser::default().get(&world, "/auth/callback?code=x").location,
        "/?notice=expired"
    );
}

#[test]
fn stopping_or_an_unreachable_provider_changes_nothing() {
    let (world, mut admin) = World::with_administrator();
    for (error, notice) in [
        ("access_denied", "cancelled"),
        ("login_required", "cancelled"),
        ("server_error", "unavailable"),
    ] {
        let url = admin.get(&world, "/auth/confirm").location;
        let place = admin.come_back(&world, &url, &format!("error={error}"));
        assert_eq!(place, format!("/?notice={notice}"));
        admin.api(&world, "/admin/sites/s1").ok();
    }
    world.issuer.down.set(true);
    assert_eq!(admin.get(&world, "/auth/confirm").location, "/?notice=unavailable");
    assert_eq!(admin.get(&world, "/sign-in").location, "/?notice=unavailable");
    admin.api(&world, "/admin/sites/s1").ok();
}

#[test]
fn a_new_sign_in_leaves_nothing_of_the_old_one() {
    let (world, mut admin) = World::with_administrator();
    let old = admin.clone();
    admin.sign_in(&world, "admin@hoa.example", false);
    assert_eq!(admin.load(&world)["both_factors"], false);
    admin.api(&world, "/admin/sites/s1").refused(403, "mfa_required");
    old.clone().api(&world, "/me").refused(401, "signed_out");
    assert_eq!(world.value("SELECT count(*) FROM sessions"), 1);
}

#[test]
fn a_session_ends_when_idle_after_twelve_hours_or_by_signing_out() {
    let world = World::empty();
    let mut browser = Browser::default();
    browser.sign_in(&world, "ann@example.org", false);
    world.pass(30 * MINUTE - 1);
    browser.api(&world, "/me").ok();
    world.pass(30 * MINUTE);
    browser.api(&world, "/me").refused(401, "signed_out");

    browser.sign_in(&world, "ann@example.org", false);
    for _ in 0..35 {
        world.pass(20 * MINUTE);
        browser.api(&world, "/me").ok();
    }
    world.pass(20 * MINUTE);
    browser.api(&world, "/me").refused(401, "signed_out");

    browser.sign_in(&world, "ann@example.org", false);
    let copy = browser.clone();
    let request = http::Request::post(format!("{ORIGIN}/auth/sign-out"))
        .header("origin", ORIGIN)
        .header("x-csrf-token", &browser.csrf);
    browser.send(&world, request, Vec::new()).ok();
    assert!(browser.cookies.is_empty());
    copy.clone().api(&world, "/me").refused(401, "signed_out");
}

#[test]
fn both_factors_count_for_five_minutes_from_the_start_of_the_sign_in() {
    let (world, mut admin) = World::with_administrator();
    let household = add_household(&world, &mut admin, "12");
    let invite = json!({
        "email": "second@hoa.example", "household_id": household,
        "role": "administrator", "area_ids": ["main"],
    });
    let path = "/admin/sites/s1/invitations";

    // Four minutes of them are spent at the provider.
    let url = admin.get(&world, "/auth/confirm").location;
    let code = world.issuer.sign_in(&url, "admin@hoa.example", true);
    world.pass(4 * MINUTE);
    assert_eq!(admin.come_back(&world, &url, &format!("code={code}")), "/#");
    world.pass(MINUTE);
    admin.post(&world, path, &invite).refused(403, "recent_mfa_required");
    admin.api(&world, path).ok();

    admin.confirm(&world, "admin@hoa.example");
    world.pass(5 * MINUTE - 1);
    admin.post(&world, path, &invite).ok();
}

#[test]
fn only_the_same_person_with_both_factors_can_confirm() {
    let (world, mut admin) = World::with_administrator();
    world.pass(10 * MINUTE);
    let recent = |admin: &mut Browser| {
        admin.load(&world)["recent_mfa_until"].as_i64().unwrap() > world.now.get()
    };

    let place = admin.sign_in_at(&world, "/auth/confirm", "other@hoa.example", true);
    assert_eq!(place, "/?notice=other_account");
    assert_eq!(admin.load(&world)["email"], "admin@hoa.example");
    assert!(!recent(&mut admin));
    assert_eq!(world.value("SELECT count(*) FROM accounts WHERE email LIKE 'other%'"), 0);

    // The same address, but another account at the provider.
    *world.issuer.claims.borrow_mut() = json!({ "sub": "somebody else" });
    let place = admin.sign_in_at(&world, "/auth/confirm", "admin@hoa.example", true);
    assert_eq!(place, "/?notice=other_account");
    *world.issuer.claims.borrow_mut() = json!({});

    let place = admin.sign_in_at(&world, "/auth/confirm", "admin@hoa.example", false);
    assert_eq!(place, "/?notice=mfa_missing");
    assert!(!recent(&mut admin));
    admin.api(&world, "/admin/sites/s1").ok();

    let old = admin.clone();
    admin.confirm(&world, "admin@hoa.example");
    assert!(recent(&mut admin));
    old.clone().api(&world, "/me").refused(401, "signed_out");
}

#[test]
fn an_account_is_the_identity_and_not_the_address() {
    let (world, mut admin) = World::with_administrator();
    // A new account at the provider with the administrator's address.
    *world.issuer.claims.borrow_mut() = json!({ "sub": "new account" });
    let mut other = Browser::default();
    other.sign_in(&world, "admin@hoa.example", true);
    assert_eq!(other.load(&world)["memberships"], json!([]));
    // The administrator's account with a new address.
    *world.issuer.claims.borrow_mut() = json!({ "email": "new@hoa.example" });
    admin.sign_in(&world, "admin@hoa.example", true);
    assert_eq!(admin.load(&world)["email"], "new@hoa.example");
    admin.api(&world, "/admin/sites/s1").ok();
}

#[test]
fn changes_need_the_page_of_the_website_itself() {
    let (world, admin) = World::with_administrator();
    let attempts: [(&str, &str); 4] = [
        ("https://evil.example", &admin.csrf),
        ("null", &admin.csrf),
        (ORIGIN, ""),
        (ORIGIN, "AAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAA"),
    ];
    for (origin, token) in attempts {
        let request = http::Request::post(format!("{ORIGIN}/api/v1/admin/sites/s1/households"))
            .header("origin", origin)
            .header("x-csrf-token", token)
            .header("content-type", "application/json")
            .header("idempotency-key", "0123456789abcdef");
        let body = br#"{"reference":"1","label":"One"}"#.to_vec();
        admin.clone().send(&world, request, body).refused(403, "csrf");
    }
}

#[test]
fn requests_are_limited() {
    let (world, mut admin) = World::with_administrator();
    world.exhausted.borrow_mut().push(Limit::Sensitive);
    admin.api(&world, "/me").ok();
    admin.post(&world, "/admin/sites/s1/households", &json!({})).refused(429, "too_many_requests");
    world.exhausted.borrow_mut().push(Limit::Account);
    admin.api(&world, "/me").refused(429, "too_many_requests");
    world.exhausted.borrow_mut().push(Limit::SignIn);
    assert_eq!(admin.get(&world, "/sign-in").location, "/?notice=too_many");
}

#[test]
fn only_the_right_address_and_known_paths_answer() {
    let world = World::empty();
    let ask = |method: &str, url: &str| {
        let request = http::Request::builder().method(method).uri(url).body(Vec::new()).unwrap();
        match block_on(handle(&world, &world.config(), &request)) {
            Reply::File => "file".to_owned(),
            Reply::Answer(answer) => {
                let header = |name| answer.headers().get(name).map(|value| value.to_str().unwrap());
                if let Some(place) = header("location") {
                    return place.to_owned();
                }
                assert_eq!(header("content-type"), Some("application/json; charset=utf-8"));
                answer.status().as_u16().to_string()
            }
        }
    };
    assert_eq!(ask("GET", "https://opengate.example/"), "file");
    assert_eq!(ask("GET", "https://opengate.example/app.js"), "file");
    assert_eq!(ask("GET", "https://opengate.example/apish"), "file");
    assert_eq!(ask("POST", "https://opengate.example/"), "405");
    assert_eq!(
        ask("GET", "http://opengate.example/sign-in?next=x"),
        "https://opengate.example/sign-in"
    );
    assert_eq!(ask("GET", "http://evil.example/"), "421");
    assert_eq!(ask("GET", "https://opengate-web.someone.workers.dev/"), "421");
    assert_eq!(ask("GET", "https://opengate.example:8443/sign-in"), "421");
    assert_eq!(ask("GET", "https://opengate.example/api"), "404");
    assert_eq!(ask("GET", "https://opengate.example/api/v1/nothing"), "404");
    assert_eq!(ask("GET", "https://opengate.example/auth/nothing"), "404");
    assert_eq!(ask("POST", "https://opengate.example/sign-in"), "405");
}

#[test]
fn settings_are_checked() {
    let world = World::empty();
    let wrong = |name: &str, value: &str| {
        let mut settings = world.settings.borrow().clone();
        settings.insert(name.into(), value.into());
        opengate_site::config::Config::read(|name| settings.get(name).cloned()).err().map(|e| e.0)
    };
    for (name, value) in [
        ("OIDC_REDIRECT_URI", "http://opengate.example/auth/callback"),
        ("OIDC_REDIRECT_URI", "https://opengate.example/callback"),
        ("OIDC_ISSUER", "http://issuer.example/project"),
        ("OIDC_ISSUER", "https://api.descope.com/REPLACE_WITH_PROJECT_ID"),
        ("OIDC_CLIENT_SECRET", ""),
        ("SESSION_KEY", "c2hvcnQ="),
        ("CREDENTIAL_KEYS", &key(1)),
        ("LOOKUP_KEYS", &format!("a:{},a:{}", key(1), key(2))),
    ] {
        assert_eq!(wrong(name, value), Some(name), "{value}");
    }
    assert_eq!(wrong("OIDC_REDIRECT_URI", "http://localhost:8787/auth/callback"), None);
}
