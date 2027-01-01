//! What the operator does from the command line.

use opengate_site::operator::{
    Appointment, Area, add_area, appoint_administrator, end_sessions, render,
};
use serde_json::json;

use crate::support::*;

fn appoint(world: &World, id: &str, reason: Option<&str>, close: &[String]) -> bool {
    let wanted =
        Appointment { invitation: id, site: "s1", email: "new@hoa.example", reason, close };
    world.run(appoint_administrator(&wanted, world.now.get()).unwrap()).is_ok()
}

#[test]
fn the_first_administrator_is_the_invited_one() {
    let world = World::empty();
    world.create_site("s1", "admin@hoa.example");
    let mut first = Browser::default();
    first.sign_in(&world, "first@example.org", true);
    assert!(first.api(&world, "/me/invitations").items().is_empty());

    // The invitation has run out, so the operator sends a new one.
    world.pass(7 * DAY);
    assert!(appoint(&world, "inv-2", None, &[]));
    assert!(appoint(&world, "inv-3", None, &[]));
    assert_eq!(
        world.value("SELECT group_concat(id) FROM invitations WHERE state = 'pending'"),
        "inv-3"
    );
    let mut admin = Browser::default();
    admin.sign_in(&world, "new@hoa.example", true);
    admin.accept_invitation(&world);
    assert_eq!(admin.load(&world)["memberships"][0]["areas"].as_array().unwrap().len(), 2);
    // From now on administrators invite administrators.
    assert!(!appoint(&world, "inv-4", None, &[]));
}

#[test]
fn a_recovery_closes_the_old_administrator_and_is_recorded() {
    let (world, mut admin) = World::with_administrator();
    let old = text(&admin.load(&world)["memberships"][0]["id"]);
    issue(&world, &mut admin, &old, "main", None);
    assert!(!appoint(&world, "inv-2", Some("Board decision"), &["nobody".into()]));
    assert!(appoint(&world, "inv-2", Some("Board decision"), &[old]));
    admin.api(&world, "/me").refused(401, "signed_out");
    admin.sign_in(&world, "admin@hoa.example", true);
    admin.api(&world, "/admin/sites/s1").refused(403, "not_administrator");

    let mut new = Browser::default();
    new.sign_in(&world, "new@hoa.example", true);
    new.accept_invitation(&world);
    let codes = new.api(&world, "/admin/sites/s1/codes").items();
    assert_eq!(codes[0]["state"], "removing");
    let history = new.api(&world, "/admin/sites/s1/audit").ok().to_string();
    assert!(history.contains("administrator_appointed") && history.contains("Board decision"));
}

#[test]
fn gates_are_added_with_the_names_of_the_gate_configuration() {
    let (world, mut admin) = World::with_administrator();
    let area = |id: &str| Area {
        id: id.into(),
        label: "Pool".into(),
        validator_id: "validator-pool".into(),
    };
    for id in ["", "a/b", "a b", "+", &"x".repeat(65)] {
        assert!(add_area("s1", &area(id), START).is_err(), "{id}");
    }
    world.run(add_area("s1", &area("pool"), START).unwrap()).unwrap();
    assert!(world.run(add_area("s1", &area("pool"), START).unwrap()).is_err());
    assert!(world.run(add_area("s9", &area("pool"), START).unwrap()).is_err());
    assert_eq!(admin.api(&world, "/admin/sites/s1").ok()["areas"].as_array().unwrap().len(), 3);
}

#[test]
fn all_sessions_of_a_person_can_be_ended() {
    let (world, mut admin) = World::with_administrator();
    world.run(end_sessions("admin@hoa.example", START).unwrap()).unwrap();
    admin.api(&world, "/me").refused(401, "signed_out");
}

#[test]
fn statements_are_written_out_for_the_command_line() {
    let statements = vec![
        opengate_site::sql!(
            "INSERT INTO t VALUES (?1, ?2, ?10)",
            "it's ?2",
            5,
            0,
            0,
            0,
            0,
            0,
            0,
            0,
            None::<i64>
        ),
        opengate_site::sql!("SELECT 1"),
    ];
    assert_eq!(render(&statements), "INSERT INTO t VALUES ('it''s ?2', 5, NULL);\nSELECT 1;\n");

    // The text does the same as the statements.
    let world = World::empty();
    let area = Area { id: "main".into(), label: "O'Hara ?1".into(), validator_id: "v".into() };
    let ids = opengate_site::operator::NewIds {
        site: "s1".into(),
        household: "h".into(),
        invitation: "i".into(),
    };
    let site = opengate_site::operator::create_site(
        &ids,
        "Oak; Hills--",
        "UTC",
        &[area],
        "a@b.example",
        START,
    );
    world.execute(&render(&site.unwrap()));
    assert_eq!(world.value("SELECT label FROM areas"), json!("O'Hara ?1"));
    assert_eq!(world.value("SELECT count(*) FROM invitation_areas"), 1);
}
