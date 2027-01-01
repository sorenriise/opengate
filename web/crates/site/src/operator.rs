//! What only the operator does, from the command line and never through the
//! website: create a site, add a gate, and appoint an administrator when there is
//! none who could do it.

use serde_json::json;

use crate::config::INVITATION_LIFETIME;
use crate::db::{Statement, Value};
use crate::people::{clean_text, end_access, normalize_email};
use crate::session::AuditEntry;
use crate::sql;

pub struct Area {
    pub id: String,
    pub label: String,
    pub validator_id: String,
}

/// Random IDs for the new records, from the caller's random generator.
pub struct NewIds {
    pub site: String,
    pub household: String,
    pub invitation: String,
}

/// An area name or node ID as the gate's own configuration allows it.
pub fn is_node_name(text: &str) -> bool {
    (1..=64).contains(&text.len())
        && text.bytes().all(|byte| byte.is_ascii_alphanumeric() || b"_-".contains(&byte))
}

fn checked_email(email: &str) -> Result<String, String> {
    normalize_email(email).ok_or_else(|| format!("not an email address: {email}"))
}

fn checked_text(text: &str, what: &str) -> Result<String, String> {
    clean_text(text, 80).ok_or_else(|| format!("{what} must have 1 to 80 characters"))
}

fn insert_area(site: &str, area: &Area, now: i64) -> Result<Statement, String> {
    if !is_node_name(&area.id) || !is_node_name(&area.validator_id) {
        return Err(format!(
            "area and validator names have 1 to 64 letters, digits, _ or -: {} {}",
            area.id, area.validator_id
        ));
    }
    Ok(sql!(
        "INSERT INTO areas (site_id, area_id, label, validator_id, created_at) VALUES (?1, ?2, ?3, ?4, ?5)",
        site,
        &area.id,
        checked_text(&area.label, "the name of a gate")?,
        &area.validator_id,
        now
    ))
}

/// A new site with its gates, a household for the HOA itself, and the invitation
/// for its first administrator, who may use all gates.
pub fn create_site(
    ids: &NewIds,
    name: &str,
    time_zone: &str,
    areas: &[Area],
    email: &str,
    now: i64,
) -> Result<Vec<Statement>, String> {
    let email = checked_email(email)?;
    let mut statements = vec![sql!(
        "INSERT INTO sites (id, name, time_zone, created_at) VALUES (?1, ?2, ?3, ?4)",
        &ids.site,
        checked_text(name, "the name of the site")?,
        time_zone,
        now
    )];
    for area in areas {
        statements.push(insert_area(&ids.site, area, now)?);
    }
    statements.push(sql!(
        "INSERT INTO households (id, site_id, reference, label, created_at) VALUES (?1, ?2, 'HOA', 'HOA administration', ?3)",
        &ids.household,
        &ids.site,
        now
    ));
    let entry = AuditEntry { action: "site_created", target_id: &ids.site, ..Default::default() };
    statements.push(entry.statement(now, &ids.site, None));
    statements.extend(appoint(&ids.invitation, &ids.site, &email, "first administrator", now));
    Ok(statements)
}

pub fn add_area(site: &str, area: &Area, now: i64) -> Result<Vec<Statement>, String> {
    let entry = AuditEntry {
        action: "gate_added",
        target_id: &area.id,
        area_id: Some(&area.id),
        ..Default::default()
    };
    Ok(vec![insert_area(site, area, now)?, entry.statement(now, site, None)])
}

/// The invitation for an administrator of the HOA's own household, who may use
/// all gates of the site. Earlier ones from the operator no longer count.
fn appoint(invitation: &str, site: &str, email: &str, reason: &str, now: i64) -> Vec<Statement> {
    vec![
        sql!(
            "UPDATE invitations SET state = 'replaced', revision = revision + 1, changed_at = ?3
             WHERE site_id = ?1 AND state = 'pending' AND (invited_by IS NULL OR email = ?2)",
            site,
            email,
            now
        ),
        sql!(
            "INSERT INTO invitations
               (id, site_id, household_id, email, role, state, expires_at, created_at, changed_at)
             SELECT ?1, site_id, id, ?3, 'administrator', 'pending', ?4, ?5, ?5
             FROM households WHERE site_id = ?2 AND reference = 'HOA'",
            invitation,
            site,
            email,
            now + INVITATION_LIFETIME,
            now
        ),
        sql!(
            "INSERT INTO invitation_areas (invitation_id, site_id, area_id)
             SELECT ?1, site_id, area_id FROM areas WHERE site_id = ?2",
            invitation,
            site
        ),
        AuditEntry {
            action: "administrator_appointed",
            target_id: invitation,
            revision: Some(1),
            detail: Some(json!({ "reason": reason })),
            ..Default::default()
        }
        .statement(now, site, None),
    ]
}

/// A new invitation for an administrator, for a site that already exists.
///
/// Without a reason it works only while the site has never had an administrator,
/// to renew an invitation that has run out. With a reason it is a recovery: it
/// also closes the memberships that can no longer be trusted.
pub struct Appointment<'a> {
    pub invitation: &'a str,
    pub site: &'a str,
    pub email: &'a str,
    pub reason: Option<&'a str>,
    pub close: &'a [String],
}

pub fn appoint_administrator(wanted: &Appointment, now: i64) -> Result<Vec<Statement>, String> {
    let email = checked_email(wanted.email)?;
    let site = wanted.site;
    let reason = match wanted.reason {
        Some(reason) => checked_text(reason, "the reason")?,
        None if wanted.close.is_empty() => String::new(),
        None => return Err("closing a membership needs a reason".into()),
    };
    let mut statements = vec![sql!(
        "INSERT INTO guard (ok) SELECT 0 WHERE NOT EXISTS (SELECT 1 FROM sites WHERE id = ?1)",
        site
    )];
    if wanted.reason.is_none() {
        statements.push(sql!(
            "INSERT INTO guard (ok) SELECT 0 WHERE EXISTS (
               SELECT 1 FROM memberships WHERE site_id = ?1 AND role = 'administrator')",
            site
        ));
    }
    for membership in wanted.close {
        statements.push(sql!(
            "INSERT INTO guard (ok) SELECT 0 WHERE NOT EXISTS (
               SELECT 1 FROM memberships WHERE site_id = ?1 AND id = ?2 AND state <> 'closed')",
            site,
            membership
        ));
        statements.extend(end_access(site, membership, now, None));
        statements.push(sql!(
            "UPDATE memberships SET state = 'closed', admin_verified_at = NULL, revision = revision + 1, changed_at = ?2
             WHERE id = ?1",
            membership,
            now
        ));
        let entry = AuditEntry {
            action: "membership_changed",
            target_id: membership,
            detail: Some(json!({ "state": "closed", "reason": reason })),
            ..Default::default()
        };
        statements.push(entry.statement(now, site, None));
    }
    statements.extend(appoint(wanted.invitation, site, &email, &reason, now));
    Ok(statements)
}

/// Ends all sessions of a person, for example after a lost authenticator app.
pub fn end_sessions(email: &str, now: i64) -> Result<Vec<Statement>, String> {
    let email = checked_email(email)?;
    Ok(vec![
        sql!(
            "DELETE FROM sessions WHERE account_id IN (SELECT id FROM accounts WHERE email = ?1)",
            &email
        ),
        sql!(
            "INSERT INTO audit (at, action, target_id, outcome)
             SELECT ?2, 'sessions_ended', id, 'done' FROM accounts WHERE email = ?1",
            &email,
            now
        ),
    ])
}

/// The statements as text for `wrangler d1 execute --file`, with the values
/// written in.
pub fn render(statements: &[Statement]) -> String {
    let mut text = String::new();
    for statement in statements {
        let mut rest = statement.sql.as_str();
        while let Some(at) = rest.find('?') {
            let (before, after) = rest.split_at(at);
            let digits = after[1..].bytes().take_while(u8::is_ascii_digit).count();
            let index: usize = after[1..=digits].parse().expect("parameters are numbered");
            text.push_str(before);
            match &statement.params[index - 1] {
                Value::Null => text.push_str("NULL"),
                Value::Int(number) => text.push_str(&number.to_string()),
                Value::Text(value) => {
                    text.push('\'');
                    text.push_str(&value.replace('\'', "''"));
                    text.push('\'');
                }
            }
            rest = &after[1 + digits..];
        }
        text.push_str(rest);
        text.push_str(";\n");
    }
    text
}
