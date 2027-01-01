//! Households, invitations and memberships.

use serde_json::{Value as Json, json};

use crate::support::*;

const INVITATIONS: &str = "/admin/sites/s1/invitations";

fn revision(record: &Json) -> Json {
    json!({ "revision": record["revision"] })
}

/// The membership as the administrator sees it now.
fn membership(world: &World, admin: &mut Browser, id: &str) -> Json {
    let all = admin.api(world, "/admin/sites/s1/memberships").items();
    all.into_iter().find(|one| one["id"] == id).unwrap()
}

fn patch(world: &World, admin: &mut Browser, id: &str, changes: Json) -> Answer {
    let mut body = revision(&membership(world, admin, id));
    for (name, value) in changes.as_object().unwrap() {
        body[name] = value.clone();
    }
    admin.change(world, "PATCH", &format!("/admin/sites/s1/memberships/{id}"), &body)
}

/// Adds a second administrator, who has accepted.
fn second_administrator(world: &World, admin: &mut Browser) -> (Browser, String) {
    let household = add_household(world, admin, "2A");
    let body = json!({
        "email": "second@hoa.example", "household_id": household,
        "role": "administrator", "area_ids": [],
    });
    admin.post(world, INVITATIONS, &body).ok();
    let mut second = Browser::default();
    second.sign_in(world, "second@hoa.example", true);
    let id = second.accept_invitation(world);
    (second, id)
}

#[test]
fn households_are_listed_searched_and_unique() {
    let (world, mut admin) = World::with_administrator();
    for number in 10..70 {
        add_household(&world, &mut admin, &number.to_string());
    }
    let path = "/admin/sites/s1/households";
    let first = admin.api(&world, path).ok();
    assert_eq!(first["items"].as_array().unwrap().len(), 50);
    let cursor = text(&first["next_cursor"]);
    let second = admin.api(&world, &format!("{path}?cursor={cursor}")).ok();
    // 60 and the household of the HOA itself.
    assert_eq!(second["items"].as_array().unwrap().len(), 11);
    assert_eq!(second["next_cursor"], Json::Null);
    assert_eq!(admin.api(&world, &format!("{path}?q=house%2012")).items().len(), 1);
    assert_eq!(admin.api(&world, &format!("{path}?q=%25")).items().len(), 0);
    admin.api(&world, &format!("{path}?cursor=-1")).refused(422, "cursor");

    let again = json!({ "reference": " 12 ", "label": "Another" });
    admin.post(&world, path, &again).refused(409, "reference_in_use");
    for body in [
        json!({ "reference": "", "label": "x" }),
        json!({ "reference": "x", "label": "a\nb" }),
        json!({ "reference": "x".repeat(41), "label": "x" }),
    ] {
        admin.post(&world, path, &body).refused(422, "household");
    }
    admin.post(&world, path, &json!({ "reference": "x" })).refused(422, "fields");
    admin
        .post(&world, path, &json!({ "reference": "x", "label": "x", "site": "s2" }))
        .refused(422, "fields");
}

#[test]
fn an_invitation_is_only_for_the_verified_address() {
    let (world, mut admin) = World::with_administrator();
    let household = add_household(&world, &mut admin, "12");
    let body = json!({
        "email": " Ann.Lee@Example.org ", "household_id": household, "role": "member", "area_ids": ["main"],
    });
    let invitation = admin.post(&world, INVITATIONS, &body).ok();
    assert_eq!(invitation["email"], "Ann.Lee@example.org");
    assert_eq!(invitation["sign_in_url"], "https://opengate.example/sign-in");
    assert_eq!(invitation["expires_at"], START + 7 * DAY);
    admin.post(&world, INVITATIONS, &body).refused(409, "already_invited");

    let accept = format!("/me/invitations/{}/accept", text(&invitation["id"]));
    for address in
        ["bob@example.org", "AnnLee@example.org", "Ann.Lee+x@example.org", "ann.lee@example.org"]
    {
        let mut other = Browser::default();
        other.sign_in(&world, address, true);
        assert!(other.api(&world, "/me/invitations").items().is_empty(), "{address}");
        other.post(&world, &accept, &json!({})).refused(404, "not_found");
    }

    let mut ann = Browser::default();
    ann.sign_in(&world, "Ann.Lee@EXAMPLE.org", false);
    let old = ann.clone();
    // Nothing is accepted by signing in.
    assert_eq!(ann.load(&world)["memberships"], json!([]));
    let open = ann.api(&world, "/me/invitations").items();
    assert_eq!(open[0]["gates"], json!(["Main gate"]));
    ann.accept_invitation(&world);
    let me = ann.load(&world);
    assert_eq!(me["memberships"][0]["areas"], json!([{ "id": "main", "label": "Main gate" }]));
    assert_eq!(me["memberships"][0]["role"], "member");
    // The session has new rights, so it has a new cookie.
    old.clone().api(&world, "/me").refused(401, "signed_out");
    ann.post(&world, &accept, &json!({})).refused(404, "not_found");
    ann.api(&world, "/admin/sites/s1").refused(403, "not_administrator");
}

#[test]
fn an_invitation_ends_by_time_cancelling_or_resending() {
    let (world, mut admin) = World::with_administrator();
    let household = add_household(&world, &mut admin, "12");
    let invite = |admin: &mut Browser, email: &str| {
        let body = json!({ "email": email, "household_id": household, "role": "member", "area_ids": ["main"] });
        admin.post(&world, INVITATIONS, &body).ok()
    };
    let open_for = |email: &str| {
        let mut browser = Browser::default();
        browser.sign_in(&world, email, false);
        browser.api(&world, "/me/invitations").items()
    };

    let cancelled = invite(&mut admin, "a@example.org");
    let path = format!("{INVITATIONS}/{}", text(&cancelled["id"]));
    admin
        .post(&world, &format!("{path}/cancel"), &json!({ "revision": 7 }))
        .refused(409, "changed");
    let after = admin.post(&world, &format!("{path}/cancel"), &revision(&cancelled)).ok();
    assert_eq!(after["state"], "cancelled");
    assert!(open_for("a@example.org").is_empty());
    admin.post(&world, &format!("{path}/resend"), &revision(&after)).refused(409, "not_pending");

    let resent = invite(&mut admin, "b@example.org");
    let path = format!("{INVITATIONS}/{}/resend", text(&resent["id"]));
    let new = admin.post(&world, &path, &revision(&resent)).ok();
    assert_ne!(new["id"], resent["id"]);
    assert_eq!(new["area_ids"], json!(["main"]));
    let open = open_for("b@example.org");
    assert_eq!((open.len(), &open[0]["id"]), (1, &new["id"]));

    // At the deadline, and not before.
    let mut late = Browser::default();
    late.sign_in(&world, "b@example.org", false);
    world.now.set(START + 7 * DAY - 1);
    assert_eq!(open_for("b@example.org").len(), 1);
    world.pass(1);
    assert!(open_for("b@example.org").is_empty());
    admin.sign_in(&world, "admin@hoa.example", true);
    let all = admin.api(&world, INVITATIONS).items();
    assert_eq!(all.iter().filter(|one| one["state"] == "expired").count(), 1);
    // An expired one can be sent again or be replaced by a new one.
    let again = admin
        .post(&world, &format!("{INVITATIONS}/{}/resend", text(&new["id"])), &revision(&new))
        .ok();
    world.pass(7 * DAY);
    admin.sign_in(&world, "admin@hoa.example", true);
    assert_ne!(invite(&mut admin, "b@example.org")["id"], again["id"]);
    assert_eq!(open_for("b@example.org").len(), 1);
}

#[test]
fn an_invitation_is_accepted_once() {
    let (world, mut admin) = World::with_administrator();
    let household = add_household(&world, &mut admin, "12");
    let body = json!({ "email": "ann@example.org", "household_id": household, "role": "member", "area_ids": [] });
    let id = text(&admin.post(&world, INVITATIONS, &body).ok()["id"]);
    let path = format!("/me/invitations/{id}/accept");
    let mut ann = Browser::default();
    ann.sign_in(&world, "ann@example.org", false);

    // Another device accepts between this request's check and its change.
    let statement = format!("UPDATE invitations SET state = 'accepted' WHERE id = '{id}'");
    world.interrupt(move |db| db.execute_batch(&statement).unwrap());
    ann.post(&world, &path, &json!({})).refused(409, "changed");
    assert_eq!(world.value("SELECT count(*) FROM memberships"), 1);
    ann.api(&world, "/me").ok();

    world.execute(&format!("UPDATE invitations SET state = 'pending' WHERE id = '{id}'"));
    ann.post(&world, &path, &json!({})).ok();
    // A second invitation to the same household adds no second membership.
    admin.post(&world, INVITATIONS, &body).ok();
    ann.load(&world);
    let open = ann.api(&world, "/me/invitations").items();
    let path = format!("/me/invitations/{}/accept", text(&open[0]["id"]));
    ann.post(&world, &path, &json!({})).refused(409, "already_member");
}

#[test]
fn an_administrator_must_prove_both_factors_first() {
    let (world, mut admin) = World::with_administrator();
    let household = add_household(&world, &mut admin, "12");
    let body = json!({ "email": "ann@example.org", "household_id": household, "role": "administrator", "area_ids": [] });
    let id = text(&admin.post(&world, INVITATIONS, &body).ok()["id"]);
    let mut ann = Browser::default();
    ann.sign_in(&world, "ann@example.org", false);
    ann.post(&world, &format!("/me/invitations/{id}/accept"), &json!({}))
        .refused(403, "mfa_required");
    assert_eq!(world.value("SELECT count(*) FROM memberships"), 1);
    ann.confirm(&world, "ann@example.org");
    ann.accept_invitation(&world);
    ann.api(&world, "/admin/sites/s1").ok();
    ann.sign_in(&world, "ann@example.org", false);
    ann.api(&world, "/admin/sites/s1").refused(403, "mfa_required");
}

#[test]
fn a_promoted_member_is_no_administrator_until_both_factors_are_proven() {
    let (world, mut admin) = World::with_administrator();
    let household = add_household(&world, &mut admin, "12");
    let (mut ann, id) = add_member(&world, &mut admin, &household, "ann@example.org", &["main"]);
    let own = text(&world.value("SELECT id FROM memberships WHERE household_id = 'hh-s1'"));

    let promoted = patch(&world, &mut admin, &id, json!({ "role": "administrator" })).ok();
    assert_eq!(promoted["waiting_for_mfa"], true);
    ann.api(&world, "/me").refused(401, "signed_out");
    ann.sign_in(&world, "ann@example.org", false);
    ann.api(&world, "/admin/sites/s1").refused(403, "mfa_required");
    // So she does not count as the second administrator yet.
    patch(&world, &mut admin, &own, json!({ "role": "member" })).refused(409, "last_administrator");

    ann.sign_in(&world, "ann@example.org", true);
    ann.api(&world, "/admin/sites/s1").ok();
    assert_eq!(membership(&world, &mut admin, &id)["waiting_for_mfa"], false);
    patch(&world, &mut admin, &own, json!({ "role": "member" })).ok();
    admin.api(&world, "/me").refused(401, "signed_out");
}

#[test]
fn the_last_administrator_stays() {
    let (world, mut admin) = World::with_administrator();
    let own = text(&admin.api(&world, "/admin/sites/s1/memberships").items()[0]["id"]);
    for change in
        [json!({ "role": "member" }), json!({ "state": "suspended" }), json!({ "state": "closed" })]
    {
        patch(&world, &mut admin, &own, change).refused(409, "last_administrator");
    }
    let (_second, id) = second_administrator(&world, &mut admin);

    // Both remove each other in the same moment.
    let other = own.clone();
    world.interrupt(move |db| {
        let sql = "UPDATE memberships SET state = 'closed', admin_verified_at = NULL WHERE id = ?1";
        db.execute(sql, [other]).unwrap();
    });
    patch(&world, &mut admin, &id, json!({ "state": "closed" })).refused(409, "changed");
    assert_eq!(
        world.value("SELECT count(*) FROM memberships WHERE admin_verified_at IS NOT NULL"),
        1
    );
}

#[test]
fn suspending_ends_access_and_codes_and_reinstating_brings_no_code_back() {
    let (world, mut admin) = World::with_administrator();
    let household = add_household(&world, &mut admin, "12");
    let (mut ann, id) =
        add_member(&world, &mut admin, &household, "ann@example.org", &["main", "back"]);
    issue(&world, &mut admin, &id, "main", None);
    issue(&world, &mut admin, &id, "back", None);
    let before = world.value("SELECT revision FROM areas WHERE area_id = 'main'");

    world.pass(MINUTE);
    patch(&world, &mut admin, &id, json!({ "state": "suspended", "role": "member" }))
        .refused(422, "state");
    let after = patch(&world, &mut admin, &id, json!({ "state": "suspended" })).ok();
    assert_eq!((&after["state"], &after["active_codes"]), (&json!("suspended"), &json!(0)));
    ann.api(&world, "/me").refused(401, "signed_out");
    ann.sign_in(&world, "ann@example.org", false);
    assert_eq!(ann.load(&world)["memberships"], json!([]));
    assert!(ann.api(&world, "/me/codes").items().is_empty());

    // The removal is queued for both gates and visible.
    let codes = admin.api(&world, "/admin/sites/s1/codes?state=open").items();
    assert_eq!(codes.len(), 2);
    assert!(codes.iter().all(|code| code["state"] == "removing" && code["may_still_open"] == true));
    let revision = world.value("SELECT revision FROM areas WHERE area_id = 'main'");
    assert!(revision.as_i64() > before.as_i64());
    assert_eq!(
        world.value("SELECT changed_revision FROM gate_blocks WHERE area_id = 'main'"),
        revision
    );
    assert_eq!(world.value("SELECT count(*) FROM audit WHERE action = 'code_revoked'"), 2);

    patch(&world, &mut admin, &id, json!({ "state": "active" })).refused(422, "reinstate");
    let back = json!({ "state": "active", "role": "member", "area_ids": ["main"] });
    patch(&world, &mut admin, &id, back).ok();
    assert!(ann.clone().api(&world, "/me").status == 401);
    ann.sign_in(&world, "ann@example.org", false);
    assert!(ann.api(&world, "/me/codes").items().is_empty());
}

#[test]
fn a_closed_membership_stays_closed() {
    let (world, mut admin) = World::with_administrator();
    let household = add_household(&world, &mut admin, "12");
    let (_ann, id) = add_member(&world, &mut admin, &household, "ann@example.org", &["main"]);
    issue(&world, &mut admin, &id, "main", None);
    patch(&world, &mut admin, &id, json!({ "state": "closed" })).ok();
    let back = json!({ "state": "active", "role": "member", "area_ids": [] });
    patch(&world, &mut admin, &id, back).refused(409, "closed");
    // The next owner, or the same person again, starts anew.
    let (_ann, new) = add_member(&world, &mut admin, &household, "ann@example.org", &["main"]);
    assert_ne!(new, id);
    assert_eq!(membership(&world, &mut admin, &new)["active_codes"], 0);
}

#[test]
fn losing_a_gate_ends_only_the_codes_for_it() {
    let (world, mut admin) = World::with_administrator();
    let household = add_household(&world, &mut admin, "12");
    let (mut ann, id) =
        add_member(&world, &mut admin, &household, "ann@example.org", &["main", "back"]);
    issue(&world, &mut admin, &id, "main", None);
    issue(&world, &mut admin, &id, "back", None);
    patch(&world, &mut admin, &id, json!({ "area_ids": ["back", "nowhere"] }))
        .refused(422, "area_ids");
    patch(&world, &mut admin, &id, json!({ "area_ids": ["back"] })).ok();
    ann.sign_in(&world, "ann@example.org", false);
    let codes = ann.api(&world, "/me/codes").items();
    assert_eq!((codes.len(), &codes[0]["gate"]), (1, &json!("Back gate")));
    patch(&world, &mut admin, &id, json!({ "area_ids": ["back"] }))
        .refused(422, "nothing_to_change");
}

#[test]
fn a_demoted_administrator_keeps_codes_but_not_the_open_invitations() {
    let (world, mut admin) = World::with_administrator();
    let (mut second, id) = second_administrator(&world, &mut admin);
    patch(&world, &mut admin, &id, json!({ "area_ids": ["main"] })).ok();
    second.sign_in(&world, "second@hoa.example", true);
    issue(&world, &mut admin, &id, "main", None);
    let household = add_household(&world, &mut second, "12");
    let body = json!({ "email": "ann@example.org", "household_id": household, "role": "member", "area_ids": [] });
    second.post(&world, INVITATIONS, &body).ok();

    let mut ann = Browser::default();
    ann.sign_in(&world, "ann@example.org", false);
    assert_eq!(ann.api(&world, "/me/invitations").items().len(), 1);
    patch(&world, &mut admin, &id, json!({ "role": "member" })).ok();
    assert!(ann.api(&world, "/me/invitations").items().is_empty());
    assert_eq!(
        world.value("SELECT state FROM invitations WHERE email = 'ann@example.org'"),
        "cancelled"
    );

    second.api(&world, "/me").refused(401, "signed_out");
    second.sign_in(&world, "second@hoa.example", true);
    assert_eq!(second.api(&world, "/me/codes").items().len(), 1);
    second.api(&world, "/admin/sites/s1").refused(403, "not_administrator");
}

#[test]
fn sensitive_changes_need_a_recent_confirmation() {
    let (world, mut admin) = World::with_administrator();
    let household = add_household(&world, &mut admin, "12");
    let (_ann, id) = add_member(&world, &mut admin, &household, "ann@example.org", &["main"]);
    let code = issue(&world, &mut admin, &id, "main", None);
    world.pass(5 * MINUTE);
    patch(&world, &mut admin, &id, json!({ "state": "suspended" }))
        .refused(403, "recent_mfa_required");
    let replace = format!("/admin/sites/s1/codes/{}/replace", text(&code["id"]));
    admin.post(&world, &replace, &revision(&code)).refused(403, "recent_mfa_required");
    let body = json!({ "email": "x@example.org", "household_id": household, "role": "administrator", "area_ids": [] });
    admin.post(&world, INVITATIONS, &body).refused(403, "recent_mfa_required");
    admin.confirm(&world, "admin@hoa.example");
    admin.post(&world, INVITATIONS, &body).ok();
    admin.post(&world, &replace, &revision(&code)).ok();
}

#[test]
fn administrators_of_one_site_see_nothing_of_another() {
    let (world, mut admin) = World::with_administrator();
    let household = add_household(&world, &mut admin, "12");
    let (_ann, member) = add_member(&world, &mut admin, &household, "ann@example.org", &["main"]);
    let code = text(&issue(&world, &mut admin, &member, "main", None)["id"]);
    world.create_site("s2", "other@hoa.example");
    let mut other = Browser::default();
    other.sign_in(&world, "other@hoa.example", true);
    other.accept_invitation(&world);

    let one = json!({ "revision": 1 });
    for path in ["", "/households", "/memberships", "/codes", "/invitations", "/audit"] {
        other.api(&world, &format!("/admin/sites/s1{path}")).refused(403, "not_administrator");
    }
    // The IDs of site 1 under the other administrator's own site.
    for path in [
        format!("codes/{code}/reveal"),
        format!("codes/{code}/revoke"),
        format!("codes/{code}/replace"),
    ] {
        other.post(&world, &format!("/admin/sites/s2/{path}"), &one).refused(404, "not_found");
    }
    let path = format!("/admin/sites/s2/memberships/{member}");
    other
        .change(&world, "PATCH", &path, &json!({ "revision": 1, "state": "closed" }))
        .refused(404, "not_found");
    let body = json!({ "membership_id": member, "area_id": "main" });
    other.post(&world, "/admin/sites/s2/codes", &body).refused(422, "membership_id");
    let body = json!({ "email": "x@example.org", "household_id": household, "role": "member", "area_ids": [] });
    other.post(&world, "/admin/sites/s2/invitations", &body).refused(422, "household_id");
    assert!(!other.api(&world, "/admin/sites/s2/audit").ok().to_string().contains("ann@"));
}
