//! Command-line tool for the person who runs the website. It writes to the
//! database directly through Wrangler, with that person's own Cloudflare login.
//! There is nothing like it on the website.

use std::collections::BTreeMap;
use std::io::{Write, stdin, stdout};
use std::process::{Command, ExitCode};
use std::time::{SystemTime, UNIX_EPOCH};

use base64::Engine;
use base64::engine::general_purpose::{STANDARD, URL_SAFE_NO_PAD};
use opengate_site::db::Statement;
use opengate_site::operator::{
    Appointment, Area, NewIds, add_area, appoint_administrator, create_site, end_sessions, render,
};
use opengate_site::sql;

const HELP: &str = "\
Usage: npm run operator -- <command> [options]

  keys           Print new secrets for an environment.
  create-site    Create a site with its gates and invite its first administrator.
                   --name <text> --time-zone <Area/City> --admin <email>
                   --gate <area>:<validator node_id>:<name>   (repeat for each gate)
  add-gate       Add a gate to a site.
                   --site <ID> --gate <area>:<validator node_id>:<name>
  appoint        Invite an administrator if the site has none who can do it.
                   --site <ID> --admin <email>
                   --reason <text>         once the site has had an administrator
                   --close <membership ID> also close this membership (may be repeated)
  end-sessions   Sign a person out everywhere.
                   --email <email>
  show           List sites and administrators with their IDs.
  seed           Create an invented site for tests. Not in production.

All but `keys` also take
  --env <local|staging|production>   which database to use (required)
  --print                            only print the SQL
  -- <options>                       further options for `wrangler d1 execute`

<area> and <validator node_id> are the names in the gate's own configuration files.";

/// Options of the command line: every name with its values.
struct Options {
    values: BTreeMap<String, Vec<String>>,
    for_wrangler: Vec<String>,
}

impl Options {
    fn parse(arguments: &[String], known: &[&str]) -> Result<Self, String> {
        let mut values: BTreeMap<String, Vec<String>> = BTreeMap::new();
        let mut rest = arguments.iter();
        while let Some(argument) = rest.next() {
            if argument == "--" {
                return Ok(Self { values, for_wrangler: rest.cloned().collect() });
            }
            let name = argument
                .strip_prefix("--")
                .filter(|name| known.contains(name) || ["env", "print"].contains(name))
                .ok_or_else(|| format!("unknown option {argument}"))?;
            let value = match name {
                "print" => String::new(),
                _ => rest.next().ok_or_else(|| format!("--{name} needs a value"))?.clone(),
            };
            values.entry(name.to_owned()).or_default().push(value);
        }
        Ok(Self { values, for_wrangler: Vec::new() })
    }

    fn all(&self, name: &str) -> &[String] {
        self.values.get(name).map_or(&[], Vec::as_slice)
    }

    fn optional(&self, name: &str) -> Result<Option<&str>, String> {
        match self.all(name) {
            [] => Ok(None),
            [value] => Ok(Some(value)),
            _ => Err(format!("--{name} is given more than once")),
        }
    }

    fn one(&self, name: &str) -> Result<&str, String> {
        self.optional(name)?.ok_or_else(|| format!("--{name} is missing"))
    }
}

fn random<const LENGTH: usize>() -> [u8; LENGTH] {
    let mut bytes = [0; LENGTH];
    getrandom::fill(&mut bytes).expect("the system has a random generator");
    bytes
}

fn new_id(kind: &str) -> String {
    format!("{kind}_{}", URL_SAFE_NO_PAD.encode(random::<16>()))
}

fn now() -> i64 {
    SystemTime::now().duration_since(UNIX_EPOCH).expect("the clock is set").as_millis() as i64
}

fn parse_gate(text: &str) -> Result<Area, String> {
    let parts: Vec<&str> = text.splitn(3, ':').collect();
    let [id, validator_id, label] = parts.as_slice() else {
        return Err(format!("write a gate as <area>:<validator node_id>:<name>, not {text}"));
    };
    Ok(Area { id: (*id).into(), label: (*label).into(), validator_id: (*validator_id).into() })
}

/// What a command will do: the statements, and what to say when it has worked.
struct Plan {
    statements: Vec<Statement>,
    done: String,
}

fn plan(command: &str, options: &Options) -> Result<Plan, String> {
    let now = now();
    match command {
        "create-site" | "seed" => {
            let seed = command == "seed";
            let (name, zone, admin) = if seed {
                ("Oak Hills (invented)", "America/Los_Angeles", "admin@example.test")
            } else {
                (options.one("name")?, options.one("time-zone")?, options.one("admin")?)
            };
            zone.parse::<chrono_tz::Tz>()
                .map_err(|_| format!("unknown time zone {zone}; write it like America/Los_Angeles"))?;
            let gates = if seed {
                vec!["main:validator-main:Main gate".into(), "pool:validator-pool:Pool gate".into()]
            } else {
                options.all("gate").to_vec()
            };
            if gates.is_empty() {
                return Err("--gate is missing".into());
            }
            let gates = gates.iter().map(|gate| parse_gate(gate)).collect::<Result<Vec<_>, _>>()?;
            let ids = NewIds {
                site: new_id("site"),
                household: new_id("hh"),
                invitation: new_id("inv"),
            };
            let mut statements = create_site(&ids, name, zone, &gates, admin, now)?;
            if seed {
                for (reference, label) in [("12", "Oak Lane 12"), ("14", "Oak Lane 14")] {
                    statements.push(sql!(
                        "INSERT INTO households (id, site_id, reference, label, created_at)
                         VALUES (?1, ?2, ?3, ?4, ?5)",
                        new_id("hh"),
                        &ids.site,
                        reference,
                        label,
                        now
                    ));
                }
            }
            Ok(Plan {
                statements,
                done: format!(
                    "Created the site {}. {admin} can now sign in with email and authenticator app, within 7 days.",
                    ids.site
                ),
            })
        }
        "add-gate" => {
            let gate = parse_gate(options.one("gate")?)?;
            Ok(Plan {
                statements: add_area(options.one("site")?, &gate, now)?,
                done: format!("Added the gate {}.", gate.id),
            })
        }
        "appoint" => {
            let admin = options.one("admin")?;
            let wanted = Appointment {
                invitation: &new_id("inv"),
                site: options.one("site")?,
                email: admin,
                reason: options.optional("reason")?,
                close: options.all("close"),
            };
            Ok(Plan {
                statements: appoint_administrator(&wanted, now)?,
                done: format!(
                    "{admin} can now sign in with email and authenticator app, within 7 days."
                ),
            })
        }
        "end-sessions" => {
            let email = options.one("email")?;
            Ok(Plan {
                statements: end_sessions(email, now)?,
                done: format!("{email} is signed out everywhere."),
            })
        }
        "show" => Ok(Plan {
            statements: vec![
                sql!("SELECT s.id AS site, s.name, a.area_id AS gate, a.validator_id, a.label FROM sites s JOIN areas a ON a.site_id = s.id"),
                sql!(
                    "SELECT m.site_id AS site, m.id AS membership, x.email, m.state, m.admin_verified_at IS NOT NULL AS active
                     FROM memberships m JOIN accounts x ON x.id = m.account_id WHERE m.role = 'administrator'"
                ),
            ],
            done: String::new(),
        }),
        _ => Err(format!("unknown command {command}")),
    }
}

/// Runs the statements with Wrangler, which undoes all of them if one fails.
fn execute(text: &str, environment: &str, show: bool, further: &[String]) -> Result<(), String> {
    let mut wrangler = Command::new("npx");
    wrangler.args(["wrangler", "d1", "execute", "DB", "--yes"]);
    match environment {
        "local" => wrangler.arg("--local"),
        _ => wrangler.args(["--remote", "--env", environment]),
    };
    let file = std::env::temp_dir().join(format!("{}.sql", new_id("opengate")));
    if show {
        wrangler.args(["--command", text]);
    } else {
        std::fs::write(&file, text).map_err(|error| error.to_string())?;
        wrangler.arg("--file").arg(&file);
    }
    let status = wrangler.args(further).status();
    let _ = std::fs::remove_file(&file);
    match status {
        Ok(status) if status.success() => Ok(()),
        Ok(_) => {
            Err("Nothing was changed. If Wrangler reports a failed constraint: `guard` means that \
                      the site or membership does not exist, or that the site already has an \
                      administrator (then give --reason); `UNIQUE` means that it exists already."
                .into())
        }
        Err(error) => Err(format!("npx cannot be started: {error}")),
    }
}

fn run() -> Result<(), String> {
    let arguments: Vec<String> = std::env::args().skip(1).collect();
    let Some((command, rest)) = arguments.split_first() else {
        return Err(HELP.into());
    };
    if ["help", "--help", "-h"].contains(&command.as_str()) {
        println!("{HELP}");
        return Ok(());
    }
    if command == "keys" {
        // One line for each `wrangler secret put`, as they also stand in .dev.vars.
        println!("SESSION_KEY={}", STANDARD.encode(random::<32>()));
        println!("CREDENTIAL_KEYS=k1:{}", STANDARD.encode(random::<32>()));
        println!("LOOKUP_KEYS=k1:{}", STANDARD.encode(random::<32>()));
        return Ok(());
    }
    let known: &[&str] = match command.as_str() {
        "create-site" => &["name", "time-zone", "admin", "gate"],
        "add-gate" => &["site", "gate"],
        "appoint" => &["site", "admin", "reason", "close"],
        "end-sessions" => &["email"],
        _ => &[],
    };
    let options = Options::parse(rest, known)?;
    let plan = plan(command, &options)?;
    let text = render(&plan.statements);
    if !options.all("print").is_empty() {
        print!("{text}");
        return Ok(());
    }
    let environment = options.one("env")?;
    match environment {
        "local" | "staging" => {}
        "production" if command == "seed" => {
            return Err("invented records do not belong in production".into());
        }
        "production" if command != "show" => {
            print!("This changes the production database. Type `production` to go on: ");
            stdout().flush().map_err(|error| error.to_string())?;
            let mut answer = String::new();
            stdin().read_line(&mut answer).map_err(|error| error.to_string())?;
            if answer.trim() != "production" {
                return Err("Nothing was changed.".into());
            }
        }
        "production" => {}
        _ => return Err("--env is local, staging or production".into()),
    }
    execute(&text, environment, command == "show", &options.for_wrangler)?;
    println!("{}", plan.done);
    Ok(())
}

fn main() -> ExitCode {
    match run() {
        Ok(()) => ExitCode::SUCCESS,
        Err(message) => {
            eprintln!("{message}");
            ExitCode::FAILURE
        }
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    fn options(text: &[&str]) -> Result<Options, String> {
        let arguments: Vec<String> = text.iter().map(|part| (*part).to_owned()).collect();
        Options::parse(&arguments, &["name", "time-zone", "admin", "gate"])
    }

    #[test]
    fn options_are_read_exactly() {
        let given = options(&["--gate", "a:v:A", "--gate", "b:v:B", "--env", "local", "--", "--x"])
            .unwrap();
        assert_eq!(given.all("gate").len(), 2);
        assert_eq!(given.for_wrangler, ["--x"]);
        assert!(given.one("gate").is_err() && given.one("admin").is_err());
        assert!(options(&["--gaet", "x"]).is_err());
        assert!(options(&["--gate"]).is_err());
    }

    #[test]
    fn a_site_needs_a_real_time_zone_and_a_gate() {
        let base = ["--name", "X", "--admin", "a@b.example"];
        let attempt = |more: &[&str]| {
            plan("create-site", &options(&[&base, more].concat()).unwrap())
                .map(|plan| plan.statements.len())
        };
        assert!(attempt(&["--time-zone", "Mars/Olympus", "--gate", "a:v:A"]).is_err());
        assert!(attempt(&["--time-zone", "Europe/Copenhagen"]).is_err());
        assert!(attempt(&["--time-zone", "Europe/Copenhagen", "--gate", "a:v"]).is_err());
        assert!(
            attempt(&["--time-zone", "Europe/Copenhagen", "--gate", "a:v:North: old gate"]).is_ok()
        );
    }
}
