//! Issuing, showing, replacing and revoking access codes.

use serde_json::{Value as Json, json};

use crate::support::*;

const CODES: &str = "/admin/sites/s1/codes";

struct Setting {
    world: World,
    admin: Browser,
    ann: Browser,
    ann_id: String,
    bob: Browser,
    bob_id: String,
}

/// Ann and Bob live in the same household and may use the main gate.
fn setting() -> Setting {
    let (world, mut admin) = World::with_administrator();
    let household = add_household(&world, &mut admin, "12");
    let (ann, ann_id) = add_member(&world, &mut admin, &household, "ann@example.org", &["main"]);
    let (bob, bob_id) = add_member(&world, &mut admin, &household, "bob@example.org", &["main"]);
    Setting { world, admin, ann, ann_id, bob, bob_id }
}

fn path(code: &Json, what: &str) -> String {
    format!("{CODES}/{}/{what}", text(&code["id"]))
}

fn seen(code: &Json) -> Json {
    json!({ "revision": code["revision"] })
}

#[test]
fn issue_show_replace_and_revoke() {
    let Setting { world, mut admin, mut ann, ann_id, .. } = setting();
    let issued = issue(&world, &mut admin, &ann_id, "main", None);
    assert_eq!(
        (&issued["digits"], &issued["state"], &issued["origin"]),
        (&json!(6), &json!("active"), &json!("generated"))
    );
    assert_eq!(issued["at_gate"]["status"], "awaiting_connection");
    assert_eq!(issued["at_gate"]["confirmed_at"], Json::Null);
    let shown = admin.post(&world, &path(&issued, "reveal"), &json!({})).ok();
    let first = text(&shown["code"]);
    assert_eq!(first.len(), 6);

    let mine = ann.api(&world, "/me/codes").items();
    assert_eq!(mine.len(), 1);
    assert_eq!((&mine[0]["gate"], &mine[0]["digits"]), (&json!("Main gate"), &json!(6)));
    let reveal = format!("/me/codes/{}/reveal", text(&issued["id"]));
    assert_eq!(ann.post(&world, &reveal, &json!({})).ok()["code"], first.as_str());

    world.pass(SECOND);
    let replaced = admin.post(&world, &path(&issued, "replace"), &seen(&issued)).ok();
    assert_eq!(replaced["replaces"], issued["id"]);
    let second = text(&admin.post(&world, &path(&replaced, "reveal"), &json!({})).ok()["code"]);
    assert_ne!(first, second);
    // The old one is gone here, and may still open the gate.
    ann.post(&world, &reveal, &json!({})).refused(404, "not_found");
    admin.post(&world, &path(&issued, "reveal"), &json!({})).refused(404, "not_found");
    let all = admin.api(&world, &format!("{CODES}?state=open")).items();
    assert_eq!(all.len(), 2);
    assert_eq!((&all[1]["state"], &all[1]["may_still_open"]), (&json!("replaced"), &json!(true)));
    assert_eq!(all[1]["replaced_by"], replaced["id"]);
    assert_eq!(world.value("SELECT count(DISTINCT slot) FROM credentials"), 1);

    world.pass(SECOND);
    let revoked = admin.post(&world, &path(&replaced, "revoke"), &seen(&replaced)).ok();
    assert_eq!((&revoked["state"], &revoked["may_still_open"]), (&json!("removing"), &json!(true)));
    assert!(ann.api(&world, "/me/codes").items().is_empty());
    admin.post(&world, &path(&replaced, "revoke"), &seen(&revoked)).refused(409, "not_active");
    admin.post(&world, &path(&issued, "replace"), &seen(&all[1])).refused(409, "not_active");

    let history = admin.api(&world, "/admin/sites/s1/audit").items();
    let actions: Vec<&str> =
        history.iter().take(7).map(|entry| entry["action"].as_str().unwrap()).collect();
    assert_eq!(
        actions,
        [
            "code_revoked",
            "code_shown",
            "code_replaced",
            "code_shown",
            "code_shown",
            "code_issued",
            "invitation_accepted"
        ]
    );
    assert_eq!(
        (&history[0]["actor"], &history[0]["person"]),
        (&json!("admin@hoa.example"), &json!("ann@example.org"))
    );
    // Neither code is readable anywhere.
    let everything = world.dump() + &world.log.borrow().join("\n") + &json!(history).to_string();
    assert!(!everything.contains(&first) && !everything.contains(&second));
}

#[test]
fn the_simulated_gate_moves_the_status() {
    let Setting { world, mut admin, mut ann, ann_id, bob_id, .. } = setting();
    // What the Code Manager of step 1B will record after a report of the gate.
    let report = |ok: bool| {
        world.execute(&format!(
            "UPDATE areas SET last_report_at = {now} WHERE area_id = 'main';
             UPDATE gate_blocks SET {kind}_revision = changed_revision, {kind}_at = {now} WHERE area_id = 'main'",
            now = world.now.get(),
            kind = if ok { "confirmed" } else { "failed" },
        ));
    };
    let first = issue(&world, &mut admin, &ann_id, "main", None);
    let status =
        |ann: &mut Browser| text(&ann.api(&world, "/me/codes").items()[0]["at_gate"]["status"]);
    assert_eq!(status(&mut ann), "awaiting_connection");
    report(false);
    assert_eq!(status(&mut ann), "failed");
    report(true);
    assert_eq!(status(&mut ann), "confirmed");
    assert_eq!(ann.api(&world, "/me/codes").items()[0]["at_gate"]["confirmed_at"], world.now.get());

    // A later change in the same block does not take the confirmation away.
    world.pass(SECOND);
    let second = issue(&world, &mut admin, &bob_id, "main", None);
    assert_eq!(second["at_gate"]["status"], "pending");
    assert_eq!(status(&mut ann), "confirmed");

    // An old removal may still open the gate until the gate confirms it.
    let revoked = admin.post(&world, &path(&first, "revoke"), &seen(&first)).ok();
    assert_eq!(
        (&revoked["may_still_open"], &revoked["at_gate"]["status"]),
        (&json!(true), &json!("pending"))
    );
    report(true);
    let all = admin.api(&world, CODES).items();
    let revoked = all.iter().find(|code| code["id"] == first["id"]).unwrap();
    assert_eq!(revoked["may_still_open"], false);
    assert_eq!(admin.api(&world, &format!("{CODES}?state=open")).items().len(), 1);

    world.pass(30 * MINUTE + 1);
    admin.sign_in(&world, "admin@hoa.example", true);
    assert_eq!(
        admin.api(&world, &format!("{CODES}?state=active")).items()[0]["at_gate"]["status"],
        "stale"
    );
}

#[test]
fn members_see_only_their_own_codes_and_change_none() {
    let Setting { world, mut admin, mut ann, ann_id, mut bob, .. } = setting();
    let code = issue(&world, &mut admin, &ann_id, "main", None);
    let id = text(&code["id"]);
    // Same household, same gate, and still not his.
    assert!(bob.api(&world, "/me/codes").items().is_empty());
    bob.post(&world, &format!("/me/codes/{id}/reveal"), &json!({})).refused(404, "not_found");
    let body = json!({ "membership_id": ann_id, "area_id": "main" });
    for member in [&mut ann, &mut bob] {
        member.post(&world, CODES, &body).refused(403, "not_administrator");
        for what in ["reveal", "replace", "revoke"] {
            member.post(&world, &path(&code, what), &seen(&code)).refused(403, "not_administrator");
        }
        for what in ["replace", "revoke"] {
            member
                .post(&world, &format!("/me/codes/{id}/{what}"), &seen(&code))
                .refused(404, "not_found");
        }
    }
    assert_eq!(world.value("SELECT count(*) FROM audit WHERE action = 'code_shown'"), 0);
}

#[test]
fn an_existing_code_is_taken_over_exactly() {
    let Setting { world, mut admin, ann_id, bob_id, .. } = setting();
    for code in ["0000", "01234", "001234", "1234"] {
        let imported = issue(&world, &mut admin, &ann_id, "main", Some(code));
        assert_eq!(
            (&imported["digits"], &imported["origin"]),
            (&json!(code.len()), &json!("imported"))
        );
        assert_eq!(admin.post(&world, &path(&imported, "reveal"), &json!({})).ok()["code"], code);
    }
    let mut import = |member: &str, code: Json| {
        let body = json!({ "membership_id": member, "area_id": "main", "code": code });
        admin.post(&world, CODES, &body)
    };
    import(&bob_id, json!("01234")).refused(409, "code_used");
    for code in ["123", "1234567", "12 34", "12a4", "-1234", ""] {
        import(&ann_id, json!(code)).refused(422, "code");
    }
    import(&ann_id, json!(1234)).refused(422, "fields");
    for code in ["1882", "111222"] {
        import(&ann_id, json!(code)).refused(422, "public_test_code");
    }

    // A code that was given out once is never given out again.
    let all = admin.api(&world, CODES).items();
    let old = all.iter().find(|code| code["digits"] == 5).unwrap();
    admin.post(&world, &path(old, "revoke"), &seen(old)).ok();
    let body = json!({ "membership_id": ann_id, "area_id": "main", "code": "01234" });
    admin.post(&world, CODES, &body).refused(409, "code_used");
}

#[test]
fn a_code_needs_an_active_member_who_may_use_the_gate() {
    let Setting { world, mut admin, ann_id, .. } = setting();
    let body = |member: &str, area: &str| json!({ "membership_id": member, "area_id": area });
    admin.post(&world, CODES, &body(&ann_id, "back")).refused(422, "area_id");
    admin.post(&world, CODES, &body(&ann_id, "nowhere")).refused(422, "area_id");
    admin.post(&world, CODES, &body("nobody", "main")).refused(422, "membership_id");

    // The membership ends between the check and the change.
    let member = ann_id.clone();
    world.interrupt(move |db| {
        db.execute("UPDATE memberships SET state = 'suspended' WHERE id = ?1", [member]).unwrap();
    });
    admin.post(&world, CODES, &body(&ann_id, "main")).refused(409, "changed");
    admin.post(&world, CODES, &body(&ann_id, "main")).refused(409, "not_active");
    assert_eq!(world.value("SELECT count(*) FROM credentials"), 0);
}

#[test]
fn of_two_edits_at_the_same_time_one_wins_completely() {
    let Setting { world, mut admin, ann_id, .. } = setting();
    let code = issue(&world, &mut admin, &ann_id, "main", None);
    let id = text(&code["id"]);
    world.interrupt(move |db| {
        db.execute("UPDATE credentials SET revision = revision + 1 WHERE id = ?1", [id]).unwrap();
    });
    let before = world.value("SELECT revision FROM areas WHERE area_id = 'main'");
    world.pass(SECOND);
    admin.post(&world, &path(&code, "replace"), &seen(&code)).refused(409, "changed");
    admin.post(&world, &path(&code, "revoke"), &seen(&code)).refused(409, "changed");
    assert_eq!(world.value("SELECT count(*) FROM credentials"), 1);
    assert_eq!(world.value("SELECT revision FROM areas WHERE area_id = 'main'"), before);
}

#[test]
fn a_failed_write_leaves_nothing_behind() {
    let Setting { world, mut admin, ann_id, .. } = setting();
    let code = issue(&world, &mut admin, &ann_id, "main", None);
    let before = world.dump();
    for table in ["audit", "gate_blocks", "credentials"] {
        world.execute(&format!(
            "CREATE TRIGGER broken BEFORE INSERT ON {table} BEGIN SELECT RAISE(ABORT, 'broken'); END"
        ));
        let failed = admin.post(&world, &path(&code, "replace"), &seen(&code));
        failed.refused(500, "internal");
        world.execute("DROP TRIGGER broken");
        assert_eq!(world.dump(), before, "{table}");
    }
    admin.post(&world, &path(&code, "replace"), &seen(&code)).ok();
}

#[test]
fn a_repeated_request_is_carried_out_once() {
    let Setting { world, mut admin, ann_id, bob_id, .. } = setting();
    let body = json!({ "membership_id": ann_id, "area_id": "main", "code": "4711" });
    let key = "the-same-key-0001";
    let first = admin.change_with_key(&world, "POST", CODES, &body, key).ok();
    let again = admin.change_with_key(&world, "POST", CODES, &body, key).ok();
    assert_eq!(first["id"], again["id"]);
    assert_eq!(world.value("SELECT count(*) FROM credentials"), 1);

    let other = json!({ "membership_id": bob_id, "area_id": "main", "code": "4712" });
    admin
        .change_with_key(&world, "POST", CODES, &other, key)
        .refused(409, "idempotency_key_reused");
    for key in ["", "short", "with spaces in it 12"] {
        admin.change_with_key(&world, "POST", CODES, &other, key).refused(400, "idempotency_key");
    }

    // The same request arrives twice at the same time, and the other is faster.
    let key = "the-same-key-0002";
    let mut twin = admin.clone();
    let slow = json!({ "membership_id": bob_id, "area_id": "main" });
    let winner = twin.change_with_key(&world, "POST", CODES, &slow, key).ok();
    world.execute(
        "CREATE TABLE later AS SELECT * FROM requests WHERE key = 'the-same-key-0002';
         DELETE FROM requests WHERE key = 'the-same-key-0002'",
    );
    world.interrupt(|db| db.execute_batch("INSERT INTO requests SELECT * FROM later").unwrap());
    let loser = admin.change_with_key(&world, "POST", CODES, &slow, key).ok();
    assert_eq!(winner["id"], loser["id"]);
    assert_eq!(world.value("SELECT count(*) FROM credentials"), 2);
}

#[test]
fn a_repeated_request_is_checked_again() {
    let Setting { world, mut admin, ann_id, .. } = setting();
    let code = issue(&world, &mut admin, &ann_id, "main", None);
    let key = "the-same-key-0003";
    admin.change_with_key(&world, "POST", &path(&code, "replace"), &seen(&code), key).ok();
    world.pass(5 * MINUTE);
    admin
        .change_with_key(&world, "POST", &path(&code, "replace"), &seen(&code), key)
        .refused(403, "recent_mfa_required");
}

#[test]
fn places_fill_up_from_the_start_and_a_full_gate_says_so() {
    let Setting { world, mut admin, ann_id, .. } = setting();
    let slot = |code: &Json| {
        world.value(&format!("SELECT slot FROM credentials WHERE id = '{}'", text(&code["id"])))
    };
    let first = issue(&world, &mut admin, &ann_id, "main", None);
    let second = issue(&world, &mut admin, &ann_id, "main", None);
    assert_eq!((slot(&first), slot(&second)), (json!(0), json!(1)));
    // A revoked code keeps its place until the gate has confirmed.
    admin.post(&world, &path(&first, "revoke"), &seen(&first)).ok();
    assert_eq!(slot(&issue(&world, &mut admin, &ann_id, "main", None)), 2);
    world.execute("UPDATE credentials SET state = 'removed' WHERE slot = 0");
    assert_eq!(slot(&issue(&world, &mut admin, &ann_id, "main", None)), 0);

    // Everything but the last place is taken.
    world.execute(
        "WITH RECURSIVE n (slot) AS (SELECT 3 UNION ALL SELECT slot + 1 FROM n WHERE slot < 2498)
         INSERT INTO credentials (id, site_id, area_id, membership_id, slot, digits, sealed, seal_key, lookup,
           lookup_key, origin, state, change_revision, created_at)
         SELECT 'full' || n.slot, site_id, area_id, membership_id, n.slot, digits, sealed, seal_key,
           'full' || n.slot, lookup_key, origin, 'active', change_revision, created_at
         FROM n JOIN credentials c ON c.slot = 1",
    );
    assert_eq!(admin.api(&world, "/admin/sites/s1").ok()["areas"][1]["free_slots"], 1);
    let last = issue(&world, &mut admin, &ann_id, "main", None);
    assert_eq!(slot(&last), 2499);
    assert_eq!(world.value("SELECT max(block_index) FROM gate_blocks"), 49);
    let body = json!({ "membership_id": ann_id, "area_id": "main" });
    admin.post(&world, CODES, &body).refused(409, "gate_full");
    // Replacing needs no free place.
    admin.post(&world, &path(&last, "replace"), &seen(&last)).ok();
}

#[test]
fn revisions_only_rise_even_after_a_restored_backup() {
    let Setting { world, mut admin, ann_id, .. } = setting();
    let revision =
        || world.value("SELECT revision FROM areas WHERE area_id = 'main'").as_i64().unwrap();
    assert_eq!(revision(), 1);
    issue(&world, &mut admin, &ann_id, "main", None);
    let first = revision();
    assert_eq!(first, world.now.get());
    issue(&world, &mut admin, &ann_id, "main", None);
    assert_eq!(revision(), first + 1);
    // The backup does not know the last revisions. The next one is still higher.
    world.execute("UPDATE areas SET revision = 1");
    world.pass(MINUTE);
    issue(&world, &mut admin, &ann_id, "main", None);
    assert!(revision() > first + 1);
}

#[test]
fn keys_can_be_changed_without_losing_a_code() {
    let Setting { world, mut admin, ann_id, .. } = setting();
    let code = issue(&world, &mut admin, &ann_id, "main", Some("4711"));
    let sealed = world.value("SELECT sealed FROM credentials");
    world.set("CREDENTIAL_KEYS", &format!("b:{},a:{}", key(5), key(2)));
    world.set("LOOKUP_KEYS", &format!("b:{},a:{}", key(6), key(3)));
    let reveal = |admin: &mut Browser| admin.post(&world, &path(&code, "reveal"), &json!({}));
    assert_eq!(reveal(&mut admin).ok()["code"], "4711");
    // Found as a duplicate before and after it has moved to the new key.
    let body = json!({ "membership_id": ann_id, "area_id": "main", "code": "4711" });
    admin.post(&world, CODES, &body).refused(409, "code_used");
    world.maintain();
    assert_ne!(world.value("SELECT sealed FROM credentials"), sealed);
    assert_eq!(world.log.borrow().last().unwrap(), "maintenance: all codes use the current keys");

    world.set("CREDENTIAL_KEYS", &format!("b:{}", key(5)));
    world.set("LOOKUP_KEYS", &format!("b:{}", key(6)));
    assert_eq!(reveal(&mut admin).ok()["code"], "4711");
    admin.post(&world, CODES, &body).refused(409, "code_used");

    world.set("CREDENTIAL_KEYS", &format!("b:{}", key(9)));
    reveal(&mut admin).refused(500, "internal");
}

#[test]
fn a_sealed_code_opens_only_in_its_own_record() {
    let Setting { world, mut admin, ann_id, bob_id, .. } = setting();
    let hers = issue(&world, &mut admin, &ann_id, "main", None);
    issue(&world, &mut admin, &bob_id, "main", None);
    world.execute("UPDATE credentials SET sealed = (SELECT sealed FROM credentials WHERE slot = 1) WHERE slot = 0");
    admin.post(&world, &path(&hers, "reveal"), &json!({})).refused(500, "internal");
}

#[test]
fn maintenance_forgets_what_has_run_out_and_nothing_else() {
    let Setting { world, mut admin, ann_id, .. } = setting();
    issue(&world, &mut admin, &ann_id, "main", None);
    Browser::default().get(&world, "/sign-in");
    let count =
        |table: &str| world.value(&format!("SELECT count(*) FROM {table}")).as_i64().unwrap();
    let kept = (count("audit"), count("credentials"), count("memberships"));
    world.maintain();
    assert!(count("sessions") == 3 && count("sign_ins") == 1 && count("requests") > 0);
    world.pass(DAY);
    world.maintain();
    assert!(count("sessions") == 0 && count("sign_ins") == 0 && count("requests") == 0);
    assert_eq!((count("audit"), count("credentials"), count("memberships")), kept);
}
