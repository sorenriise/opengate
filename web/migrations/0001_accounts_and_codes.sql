-- The website's records: sites and their gate areas, households, accounts,
-- memberships, access codes, what is still to reach each gate, and the history.
--
-- All times are UTC in milliseconds since 1970. IDs are random and say nothing
-- about what they name. Access codes are only here encrypted (credentials.sealed).

-- A change is written as one D1 batch, which is one transaction. Each rule that
-- must still hold at that moment is a statement
--   INSERT INTO guard (ok) SELECT 0 WHERE NOT (<rule>)
-- which fails, and so undoes the whole batch, exactly when the rule is broken.
-- No row is ever stored here.
CREATE TABLE guard (
  ok INTEGER NOT NULL,
  CONSTRAINT guard CHECK (ok = 1)
) STRICT;

CREATE TABLE sites (
  id          TEXT PRIMARY KEY NOT NULL,
  name        TEXT NOT NULL,
  time_zone   TEXT NOT NULL,          -- IANA name, for display only
  created_at  INTEGER NOT NULL
) STRICT;

-- One gate area, with the area name that the gate's own configuration uses.
CREATE TABLE areas (
  site_id        TEXT NOT NULL REFERENCES sites (id),
  area_id        TEXT NOT NULL,
  label          TEXT NOT NULL,
  validator_id   TEXT NOT NULL,       -- node_id of the gate's Keycode Validator
  revision       INTEGER NOT NULL DEFAULT 1 CHECK (revision BETWEEN 1 AND 9007199254740991),
  -- Time of the gate's last report. NULL until a Code Manager is connected (1B).
  last_report_at INTEGER,
  created_at     INTEGER NOT NULL,
  PRIMARY KEY (site_id, area_id)
) STRICT;

CREATE TABLE households (
  id          TEXT PRIMARY KEY NOT NULL,
  site_id     TEXT NOT NULL REFERENCES sites (id),
  reference   TEXT NOT NULL COLLATE NOCASE,
  label       TEXT NOT NULL,
  created_at  INTEGER NOT NULL,
  UNIQUE (site_id, reference),
  UNIQUE (site_id, id)
) STRICT;

-- A person, as the sign-in service knows them. The pair (issuer, subject) is the
-- identity. The address is only the one verified at the last sign-in.
CREATE TABLE accounts (
  id              TEXT PRIMARY KEY NOT NULL,
  issuer          TEXT NOT NULL,
  subject         TEXT NOT NULL,
  email           TEXT NOT NULL,
  created_at      INTEGER NOT NULL,
  last_sign_in_at INTEGER NOT NULL,
  UNIQUE (issuer, subject)
) STRICT;

CREATE TABLE memberships (
  id                TEXT PRIMARY KEY NOT NULL,
  site_id           TEXT NOT NULL,
  household_id      TEXT NOT NULL,
  account_id        TEXT NOT NULL REFERENCES accounts (id),
  role              TEXT NOT NULL CHECK (role IN ('member', 'administrator')),
  state             TEXT NOT NULL CHECK (state IN ('active', 'suspended', 'closed')),
  -- When this person proved both factors as an administrator of this site.
  -- Until then an administrator membership gives no administrator rights.
  admin_verified_at INTEGER,
  revision          INTEGER NOT NULL DEFAULT 1,
  created_at        INTEGER NOT NULL,
  changed_at        INTEGER NOT NULL,
  UNIQUE (site_id, id),
  FOREIGN KEY (site_id, household_id) REFERENCES households (site_id, id),
  CHECK (admin_verified_at IS NULL OR (role = 'administrator' AND state = 'active'))
) STRICT;
CREATE UNIQUE INDEX one_open_membership
  ON memberships (site_id, household_id, account_id) WHERE state <> 'closed';
CREATE INDEX memberships_by_account ON memberships (account_id);

CREATE TABLE membership_areas (
  membership_id TEXT NOT NULL,
  site_id       TEXT NOT NULL,
  area_id       TEXT NOT NULL,
  PRIMARY KEY (membership_id, area_id),
  FOREIGN KEY (site_id, membership_id) REFERENCES memberships (site_id, id),
  FOREIGN KEY (site_id, area_id) REFERENCES areas (site_id, area_id)
) STRICT;

CREATE TABLE invitations (
  id            TEXT PRIMARY KEY NOT NULL,
  site_id       TEXT NOT NULL,
  household_id  TEXT NOT NULL,
  email         TEXT NOT NULL,
  role          TEXT NOT NULL CHECK (role IN ('member', 'administrator')),
  state         TEXT NOT NULL CHECK (state IN ('pending', 'accepted', 'cancelled', 'replaced')),
  -- The administrator who answers for it. NULL: the operator, who creates the
  -- first administrator of a site with the command-line tool.
  invited_by    TEXT REFERENCES memberships (id),
  accepted_as   TEXT REFERENCES memberships (id),
  expires_at    INTEGER NOT NULL,
  revision      INTEGER NOT NULL DEFAULT 1,
  created_at    INTEGER NOT NULL,
  changed_at    INTEGER NOT NULL,
  UNIQUE (site_id, id),
  FOREIGN KEY (site_id, household_id) REFERENCES households (site_id, id),
  CHECK (invited_by IS NOT NULL OR role = 'administrator')
) STRICT;
CREATE UNIQUE INDEX one_pending_invitation
  ON invitations (site_id, household_id, email) WHERE state = 'pending';
CREATE UNIQUE INDEX one_operator_invitation
  ON invitations (site_id) WHERE state = 'pending' AND invited_by IS NULL;
CREATE INDEX invitations_by_email ON invitations (email) WHERE state = 'pending';
CREATE INDEX invitations_by_inviter ON invitations (invited_by) WHERE state = 'pending';

CREATE TABLE invitation_areas (
  invitation_id TEXT NOT NULL,
  site_id       TEXT NOT NULL,
  area_id       TEXT NOT NULL,
  PRIMARY KEY (invitation_id, area_id),
  FOREIGN KEY (site_id, invitation_id) REFERENCES invitations (site_id, id),
  FOREIGN KEY (site_id, area_id) REFERENCES areas (site_id, area_id)
) STRICT;

-- Access codes. Rows are never deleted: a code that was given out once is never
-- given out again in the same area (UNIQUE lookup).
CREATE TABLE credentials (
  id              TEXT PRIMARY KEY NOT NULL,
  site_id         TEXT NOT NULL,
  area_id         TEXT NOT NULL,
  membership_id   TEXT NOT NULL,
  -- Position in the gate's table of 50 blocks with 50 entries. NULL would mean
  -- that the table is full, and fails.
  slot            INTEGER NOT NULL CHECK (slot BETWEEN 0 AND 2499),
  digits          INTEGER NOT NULL CHECK (digits BETWEEN 4 AND 6),
  sealed          TEXT NOT NULL,      -- the code, AES-256-GCM
  seal_key        TEXT NOT NULL,      -- name of the key in CREDENTIAL_KEYS
  lookup          TEXT NOT NULL,      -- HMAC of the code, to find duplicates
  lookup_key      TEXT NOT NULL,      -- name of the key in LOOKUP_KEYS
  origin          TEXT NOT NULL CHECK (origin IN ('generated', 'imported')),
  -- active    the code opens the gate once it is installed there
  -- removing  revoked; the slot stays taken until the gate confirms
  -- replaced  another code has taken over the slot
  -- removed   revoked and confirmed; the slot is free (set from 1B on)
  state           TEXT NOT NULL CHECK (state IN ('active', 'removing', 'replaced', 'removed')),
  change_revision INTEGER NOT NULL,   -- area revision that contains this state
  replaces        TEXT REFERENCES credentials (id),
  revision        INTEGER NOT NULL DEFAULT 1,
  created_at      INTEGER NOT NULL,
  ended_at        INTEGER,
  CHECK ((state = 'active') = (ended_at IS NULL)),
  FOREIGN KEY (site_id, area_id) REFERENCES areas (site_id, area_id),
  FOREIGN KEY (site_id, membership_id) REFERENCES memberships (site_id, id)
) STRICT;
CREATE UNIQUE INDEX code_never_reused ON credentials (site_id, area_id, lookup);
CREATE UNIQUE INDEX one_code_per_slot
  ON credentials (site_id, area_id, slot) WHERE state IN ('active', 'removing');
CREATE INDEX credentials_by_membership ON credentials (membership_id);

-- The work that is waiting for each gate: one row per block that was ever
-- changed. A block still has to be sent while changed_revision is higher than
-- confirmed_revision. Only reports from a gate fill the last four columns (1B).
CREATE TABLE gate_blocks (
  site_id            TEXT NOT NULL,
  area_id            TEXT NOT NULL,
  block_index        INTEGER NOT NULL CHECK (block_index BETWEEN 0 AND 49),
  changed_revision   INTEGER NOT NULL,
  changed_at         INTEGER NOT NULL,
  confirmed_revision INTEGER,
  confirmed_at       INTEGER,
  failed_revision    INTEGER,         -- the gate reported other contents
  failed_at          INTEGER,
  PRIMARY KEY (site_id, area_id, block_index),
  FOREIGN KEY (site_id, area_id) REFERENCES areas (site_id, area_id)
) STRICT;

-- History of administrative changes and of every time a code was shown.
CREATE TABLE audit (
  id          INTEGER PRIMARY KEY AUTOINCREMENT,
  at          INTEGER NOT NULL,
  site_id     TEXT REFERENCES sites (id),
  actor_id    TEXT REFERENCES accounts (id),   -- NULL: the operator
  action      TEXT NOT NULL,
  target_id   TEXT,
  area_id     TEXT,
  revision    INTEGER,
  outcome     TEXT NOT NULL CHECK (outcome IN ('done', 'refused')),
  detail      TEXT NOT NULL DEFAULT '{}' CHECK (json_valid(detail))
) STRICT;
CREATE INDEX audit_by_site ON audit (site_id, id);
CREATE TRIGGER audit_is_final BEFORE UPDATE ON audit
BEGIN
  SELECT RAISE(ABORT, 'the history cannot be changed');
END;

-- Sessions, by a keyed hash of the cookie.
CREATE TABLE sessions (
  token_hash   TEXT PRIMARY KEY NOT NULL,
  account_id   TEXT NOT NULL REFERENCES accounts (id),
  email        TEXT NOT NULL,         -- verified at this sign-in
  -- Start of the sign-in that proved both factors. NULL: email code only.
  mfa_at       INTEGER,
  created_at   INTEGER NOT NULL,
  last_seen_at INTEGER NOT NULL
) STRICT;
CREATE INDEX sessions_by_account ON sessions (account_id);

-- Sign-ins that were sent to the sign-in service and have not come back.
CREATE TABLE sign_ins (
  state_hash   TEXT PRIMARY KEY NOT NULL,
  browser_hash TEXT NOT NULL,
  -- For a repeated check of a signed-in administrator: the session it is for.
  session_hash TEXT,
  next         TEXT NOT NULL,
  started_at   INTEGER NOT NULL
) STRICT;

-- Changes already made, so that a repeated request is not carried out twice.
CREATE TABLE requests (
  account_id   TEXT NOT NULL REFERENCES accounts (id),
  key          TEXT NOT NULL,
  request_hash TEXT NOT NULL,
  result_id    TEXT NOT NULL,
  created_at   INTEGER NOT NULL,
  PRIMARY KEY (account_id, key)
) STRICT;
