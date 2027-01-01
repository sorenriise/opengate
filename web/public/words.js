// Words for what the server reports with a name.

export const notices = {
  cancelled: "The sign-in was cancelled.",
  expired: "That took too long, or the sign-in was started in another browser. Try again.",
  unavailable: "The sign-in service does not answer at the moment. Try again later. The gate is not affected.",
  refused: "The sign-in could not be verified. Try again, and tell your administrator if it keeps happening.",
  mfa_missing: "You did not confirm with your authenticator app, so nothing was changed.",
  other_account: "A different account was used to confirm, so nothing was changed.",
  too_many: "Too many sign-ins from this network. Wait a minute, then try again.",
};

/** What a person should know about a code at the gate. `time` formats a time. */
export function gateStatus(atGate, time) {
  const confirmed = time(atGate.confirmed_at);
  switch (atGate.status) {
    case "awaiting_connection":
      return "Saved here. This gate is not connected to the website yet.";
    case "pending":
      return "Saved here. Waiting for the gate to confirm.";
    case "failed":
      return "The gate reports a problem with this change.";
    case "confirmed":
      return `Confirmed by the gate ${confirmed}.`;
    case "stale":
      return `Confirmed by the gate ${confirmed}. It has not reported since ${time(atGate.last_report_at)}.`;
    default:
      return "Unknown";
  }
}

export const howToEnter = (digits) =>
  digits === 6 ? "Press the six digits. You do not need #." : `Press the ${digits} digits, then #.`;

export const roles = { member: "Member", administrator: "Administrator" };
export const membershipStates = { active: "Active", suspended: "Suspended", closed: "Closed" };
export const invitationStates = {
  pending: "Open",
  expired: "Expired",
  accepted: "Accepted",
  cancelled: "Cancelled",
  replaced: "Sent again",
};

/** One line of the history. */
export function historyLine(entry) {
  const who = entry.person ?? "";
  const gate = entry.gate ? ` for ${entry.gate}` : "";
  const detail = entry.detail ?? {};
  switch (entry.action) {
    case "site_created":
      return "Site created";
    case "gate_added":
      return `Gate added: ${entry.gate}`;
    case "household_created":
      return `Household added: ${entry.household}`;
    case "administrator_appointed":
      return `Administrator invited by the operator: ${who} (${detail.reason})`;
    case "administrator_activated":
      return `Administrator active: ${who}`;
    case "invitation_created":
      return `${roles[detail.role]} invited: ${who}`;
    case "invitation_resent":
      return `Invitation sent again: ${who}`;
    case "invitation_cancelled":
      return `Invitation cancelled: ${who}`;
    case "invitation_accepted":
      return `Invitation accepted: ${who}`;
    case "membership_changed":
      return `Membership changed: ${who}, now ${[roles[detail.role], membershipStates[detail.state]].filter(Boolean).join(", ").toLowerCase()}`;
    case "code_issued":
      return `Code ${detail.origin === "imported" ? "taken over" : "issued"}${gate}: ${who}`;
    case "code_shown":
      return `Code shown${gate}: ${who}`;
    case "code_replaced":
      return `Code replaced${gate}: ${who}`;
    case "code_revoked":
      return `Code revoked${gate}: ${who}`;
    default:
      return entry.action;
  }
}
