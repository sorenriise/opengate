// The pages of the website. What a person may do is decided by the server; the
// pages only leave out what it would refuse.

import { announce, button, formDialog, h } from "./dom.js";
import { ApiError, change, get, onSignedOut, post, setCsrfToken } from "./api.js";
import { gateStatus, historyLine, howToEnter, invitationStates, membershipStates, notices, roles } from "./words.js";

const main = document.getElementById("main");
const header = document.getElementById("header");
/** How long a code stays visible. */
const VISIBLE = 30_000;

/** The signed-in person, or nothing. */
let me = null;
/** Increases with every page, so that a slow answer never lands on the next one. */
let pageNumber = 0;

// Helpers

const route = () => location.hash.replace(/^#/, "");

function timeIn(zone) {
  const options = { dateStyle: "medium", timeStyle: "short" };
  let format;
  try {
    format = new Intl.DateTimeFormat(undefined, { ...options, timeZone: zone });
  } catch {
    format = new Intl.DateTimeFormat(undefined, options);
  }
  return (value) => (value ? format.format(value) : "");
}

/** The sites of the signed-in person, each once. */
function sites() {
  const all = new Map();
  for (const { site, role } of me?.memberships ?? []) {
    const known = all.get(site.id) ?? { ...site, administrator: false };
    known.administrator ||= role === "administrator";
    all.set(site.id, known);
  }
  return [...all.values()];
}

/** An error as something to show, with a way on where there is one. */
function explain(error) {
  if (!(error instanceof ApiError)) {
    console.error(error);
    return "Something went wrong on this page. Load it again.";
  }
  if (error.code === "recent_mfa_required" || error.code === "mfa_required") {
    return [`${error.message} `, confirmLink()];
  }
  return error.message;
}

const confirmLink = (kind = "") =>
  h("a", { href: `/auth/confirm?next=${encodeURIComponent(route())}`, class: kind }, "Confirm now");

const hasRecentMfa = () => (me.recent_mfa_until ?? 0) > Date.now() + 15_000;

/** Asks for both factors before a form is filled in, not after. */
function needsConfirmation() {
  if (hasRecentMfa()) return false;
  const dialog = h(
    "dialog",
    { "aria-labelledby": "dialog-title" },
    h(
      "form",
      { method: "dialog" },
      h("h2", { id: "dialog-title" }, "Confirm that it is you"),
      h("p", {}, "This kind of change needs a new sign-in with your email and authenticator app, at most five minutes ago. You come back to this page afterwards."),
      h("div", { class: "actions" }, confirmLink("button main"), h("button", {}, "Cancel")),
    ),
  );
  dialog.addEventListener("close", () => dialog.remove());
  document.body.append(dialog);
  dialog.showModal();
  return true;
}

/** A list that loads further entries on request. */
function longList(load, line, empty) {
  const list = h("ul", { class: "rows" });
  const place = h("div", { class: "group" }, list);
  let more;
  const next = async (cursor) => {
    const page = await load(cursor);
    more?.remove();
    list.append(...page.items.map((item) => h("li", {}, line(item))));
    if (!list.children.length) place.replaceChildren(h("p", { class: "quiet" }, empty));
    if (page.next_cursor) {
      more = button("Show more", () => next(page.next_cursor).catch((error) => announce(error.message)));
      place.append(more);
    }
  };
  return next(undefined).then(() => place);
}

/** A hidden code with a button that shows it for a short time. */
function codeField(digits, reveal) {
  const hidden = "•".repeat(digits);
  const value = h("span", { class: "code" }, hidden);
  let timer;
  const hide = () => {
    clearTimeout(timer);
    value.textContent = hidden;
    value.setAttribute("aria-label", "hidden");
    toggle.textContent = "Show code";
    delete value.dataset.shown;
  };
  const toggle = button("Show code", async () => {
    if (value.dataset.shown) return hide();
    try {
      const { code } = await reveal();
      if (document.hidden || !value.isConnected) return;
      value.textContent = code;
      value.setAttribute("aria-label", [...code].join(" "));
      value.dataset.shown = "yes";
      toggle.textContent = "Hide code";
      timer = setTimeout(hide, VISIBLE);
    } catch (error) {
      announce(error.message);
    }
  });
  value.addEventListener("hide", hide);
  value.setAttribute("aria-label", "hidden");
  return { value, toggle };
}

const hideCodes = () =>
  document.querySelectorAll("[data-shown]").forEach((code) => code.dispatchEvent(new Event("hide")));

function checkboxes(legend, name, areas, chosen = []) {
  return h(
    "fieldset",
    {},
    h("legend", {}, legend),
    areas.map((area) =>
      h("label", { class: "choice" }, h("input", { type: "checkbox", name, value: area.id, checked: chosen.includes(area.id) }), area.label),
    ),
  );
}

const options = (entries, chosen) =>
  Object.entries(entries).map(([value, label]) => h("option", { value, selected: value === chosen }, label));

// Pages

function startPage(notice) {
  return h(
    "section",
    { class: "start" },
    h("h1", {}, "Your gate codes"),
    notice && h("p", { class: "card notice", role: "alert" }, notice),
    h("p", {}, "Residents see their own codes here. Administrators manage households and codes."),
    h("a", { class: "button main", href: "/sign-in" }, "Sign in with your email"),
    h("p", { class: "quiet small" }, "You get a code by email. Use the address that your HOA has invited."),
  );
}

async function invitationCards() {
  const { items } = await get("/me/invitations");
  return items.map((invitation) => {
    const administrator = invitation.role === "administrator";
    const accept = change("POST", `/me/invitations/${invitation.id}/accept`);
    const problem = h("p", { class: "error", role: "alert" });
    const needsMfa = administrator && !me.both_factors;
    return h(
      "section",
      { class: "card" },
      h("h2", {}, `Invitation from ${invitation.site}`),
      h("p", {}, `You will be ${administrator ? "an administrator" : "a member"}, listed under ${invitation.household}.`),
      h("p", { class: "quiet" }, invitation.gates.length ? `Gates: ${invitation.gates.join(", ")}` : "No gates yet."),
      needsMfa && h("p", {}, "Administrators also need an authenticator app. You can set it up in the next step."),
      problem,
      h(
        "div",
        { class: "actions" },
        needsMfa
          ? confirmLink("button main")
          : button(
              "Accept",
              async () => {
                try {
                  await accept();
                  announce("Invitation accepted.");
                  await start();
                } catch (error) {
                  problem.replaceChildren(...[explain(error)].flat());
                }
              },
              "main",
            ),
      ),
    );
  });
}

async function homePage() {
  const invitations = await invitationCards();
  const all = sites();
  if (!invitations.length && all.length === 1) {
    location.replace(`#/site/${all[0].id}/codes`);
    return null;
  }
  if (!invitations.length && !all.length) {
    return h(
      "section",
      { class: "start" },
      h("h1", {}, "No access yet"),
      h("p", {}, `You are signed in as ${me.email}, and there is no membership or open invitation for this address.`),
      h("p", { class: "quiet" }, "Ask your HOA to invite exactly this address, including capital letters. An invitation is valid for seven days."),
    );
  }
  return [
    h("h1", {}, invitations.length ? "You are invited" : "Choose a site"),
    invitations,
    all.length > 0 &&
      h("ul", { class: "rows" }, all.map((site) => h("li", {}, h("a", { href: `#/site/${site.id}/codes` }, site.name)))),
  ];
}

async function myCodesPage(site) {
  const time = timeIn(site.time_zone);
  const [invitations, { items }] = await Promise.all([invitationCards(), get("/me/codes")]);
  const gates = new Map();
  for (const code of items.filter((code) => code.site_id === site.id)) {
    gates.set(code.gate, [...(gates.get(code.gate) ?? []), code]);
  }
  return [
    invitations,
    h("h1", {}, "My codes"),
    !gates.size && h("p", { class: "card" }, "You have no gate code at the moment. Your administrator can issue one."),
    [...gates].map(([gate, codes]) =>
      h(
        "section",
        { class: "group" },
        h("h2", {}, gate),
        codes.map((code) => {
          const { value, toggle } = codeField(code.digits, () => post(`/me/codes/${code.id}/reveal`));
          return h(
            "div",
            { class: "card" },
            h("div", { class: "heading" }, value, toggle),
            h("p", {}, howToEnter(code.digits)),
            h(
              "p",
              { class: `status small ${code.at_gate.status}` },
              gateStatus(code.at_gate, time),
              code.at_gate.status === "awaiting_connection" && " Ask your administrator whether the code already works there.",
            ),
            h("p", { class: "quiet small" }, code.household),
          );
        }),
      ),
    ),
  ];
}

const adminPath = (site, rest = "") => `/admin/sites/${site.id}${rest}`;

async function allHouseholds(site) {
  const all = [];
  let cursor;
  do {
    const page = await get(adminPath(site, "/households"), { cursor });
    all.push(...page.items);
    cursor = page.next_cursor;
  } while (cursor);
  return all;
}

async function peoplePage(site, { areas }) {
  const time = timeIn(site.time_zone);
  const label = new Map(areas.map((area) => [area.id, area.label]));
  const gates = (ids) => (ids.length ? ids.map((id) => label.get(id)).join(", ") : "no gates");

  const members = (q) =>
    longList(
      (cursor) => get(adminPath(site, "/memberships"), { q, cursor }),
      (person) => [
        h(
          "div",
          { class: "what" },
          h("strong", {}, person.email),
          h("div", { class: "quiet small" }, `${person.household.reference} · ${person.household.label} · ${gates(person.area_ids)}`),
          h(
            "div",
            { class: "quiet small" },
            [
              roles[person.role],
              person.waiting_for_mfa && "has to sign in with an authenticator app first",
              person.state !== "active" && membershipStates[person.state],
              `${person.active_codes} ${person.active_codes === 1 ? "code" : "codes"}`,
            ]
              .filter(Boolean)
              .join(" · "),
          ),
        ),
        h("a", { class: "button", href: `#/site/${site.id}/person/${person.id}`, "aria-label": `Manage ${person.email}` }, "Manage"),
      ],
      q ? "Nobody matches." : "Nobody has accepted an invitation yet.",
    );

  const invitations = () =>
    longList(
      (cursor) => get(adminPath(site, "/invitations"), { cursor }),
      (invitation) => {
        const open = ["pending", "expired"].includes(invitation.state) && !invitation.from_operator;
        const act = (action, done) => async () => {
          if (action === "resend" && invitation.role === "administrator" && needsConfirmation()) return;
          try {
            await post(adminPath(site, `/invitations/${invitation.id}/${action}`), { revision: invitation.revision });
            announce(done);
            await render();
          } catch (error) {
            announce(error.message);
          }
        };
        return [
          h(
            "div",
            { class: "what" },
            h("strong", {}, invitation.email),
            h("div", { class: "quiet small" }, `${invitation.household.label} · ${roles[invitation.role]} · ${gates(invitation.area_ids)}`),
            h("div", { class: "quiet small" }, `${invitationStates[invitation.state]}${invitation.state === "pending" ? ` until ${time(invitation.expires_at)}` : ""}`),
          ),
          open && button("Invite again", act("resend", "The new invitation is valid for seven days.")),
          open && button("Cancel", act("cancel", "Invitation cancelled."), "danger"),
        ];
      },
      "No invitations.",
    );

  const invite = async () => {
    const households = await allHouseholds(site);
    const send = change("POST", adminPath(site, "/invitations"));
    formDialog({
      title: "Invite a person",
      action: "Create invitation",
      explain,
      content: [
        h("label", {}, "Email address", h("input", { type: "email", name: "email", required: true, autocomplete: "off" })),
        h("label", {}, "Household", h("select", { name: "household_id", required: true }, households.map((one) => h("option", { value: one.id }, `${one.reference} · ${one.label}`)))),
        checkboxes("Gates this person may use", "area", areas, areas.map((area) => area.id)),
        h("label", {}, "Role", h("select", { name: "role" }, options(roles, "member"))),
      ],
      submit: async (data) => {
        const invitation = await send({
          email: data.get("email"),
          household_id: data.get("household_id"),
          role: data.get("role"),
          area_ids: data.getAll("area"),
        });
        await render();
        shareLink(invitation);
      },
    });
  };

  const addHousehold = () => {
    const send = change("POST", adminPath(site, "/households"));
    formDialog({
      title: "Add a household",
      action: "Add household",
      explain,
      content: [
        h("label", {}, "Reference, for example the house number", h("input", { name: "reference", required: true, maxlength: 40 })),
        h("label", {}, "Name or address", h("input", { name: "label", required: true, maxlength: 80 })),
      ],
      submit: async (data) => {
        await send({ reference: data.get("reference"), label: data.get("label") });
        announce("Household added.");
        await render();
      },
    });
  };

  const found = h("div", {}, await members());
  let latest = 0;
  const search = async (event) => {
    const mine = ++latest;
    await new Promise((resolve) => setTimeout(resolve, 250));
    if (mine !== latest) return;
    const list = await members(event.target.value.trim()).catch((error) => h("p", { class: "error" }, explain(error)));
    if (mine === latest) found.replaceChildren(list);
  };
  return [
    h(
      "div",
      { class: "heading" },
      h("h1", {}, "People"),
      h("div", { class: "actions" }, button("Invite a person", invite, "main"), button("Add a household", addHousehold)),
    ),
    h("label", {}, "Search by email or household", h("input", { type: "search", oninput: search })),
    found,
    h("h2", {}, "Invitations"),
    await invitations(),
  ];
}

function shareLink(invitation) {
  const copy = button("Copy link", async () => {
    await navigator.clipboard.writeText(invitation.sign_in_url);
    announce("Link copied.");
  });
  const dialog = h(
    "dialog",
    { "aria-labelledby": "dialog-title" },
    h(
      "form",
      { method: "dialog" },
      h("h2", { id: "dialog-title" }, "Invitation created"),
      h("p", {}, `No email is sent. Tell ${invitation.email} to sign in here with exactly this address, within seven days:`),
      h("p", {}, h("strong", {}, invitation.sign_in_url)),
      h("div", { class: "actions" }, h("button", { class: "main" }, "Done"), copy),
    ),
  );
  dialog.addEventListener("close", () => dialog.remove());
  document.body.append(dialog);
  dialog.showModal();
}

/** One code as an administrator sees it. */
function codeLine(site, code, withPerson) {
  const time = timeIn(site.time_zone);
  const active = code.state === "active";
  const { value, toggle } = codeField(code.digits, () => post(adminPath(site, `/codes/${code.id}/reveal`)));
  const facts = () =>
    h(
      "dl",
      {},
      h("dt", {}, "Person"), h("dd", {}, code.email),
      h("dt", {}, "Household"), h("dd", {}, `${code.household.reference} · ${code.household.label}`),
      h("dt", {}, "Gate"), h("dd", {}, code.gate),
    );
  const ask = (action, title, label, text, done) => () => {
    if (action === "replace" && needsConfirmation()) return;
    const send = change("POST", adminPath(site, `/codes/${code.id}/${action}`));
    formDialog({
      title,
      action: label,
      danger: action === "revoke",
      explain,
      content: [facts(), h("p", {}, text)],
      submit: async () => {
        await send({ revision: code.revision });
        announce(done);
        await render();
      },
    });
  };
  const ended = code.state === "replaced" ? "Replaced" : "Revoked";
  const warning = "The old code may still open the gate until the gate confirms the change.";
  return [
    h(
      "div",
      { class: "what" },
      withPerson && h("div", {}, h("strong", {}, code.email), h("span", { class: "quiet small" }, ` ${code.household.reference} · ${code.household.label}`)),
      h("div", {}, `${code.gate} `, active ? value : h("span", { class: "quiet" }, `${code.digits} digits`)),
      !active && h("div", { class: "small" }, `${ended} ${time(code.ended_at)}. `, code.may_still_open ? "It may still open the gate." : "The gate has confirmed the removal."),
      h("div", { class: `status small ${code.at_gate.status}` }, gateStatus(code.at_gate, time)),
    ),
    active && toggle,
    active &&
      button("Replace", ask("replace", "Replace this code?", "Replace code", `The person gets a new random code. ${warning}`, "Replaced. Tell the person to look up the new code.")),
    active &&
      button("Revoke", ask("revoke", "Revoke this code?", "Revoke code", `The code is removed from this website at once. ${warning}`, "Revoked. The removal at the gate is still to be confirmed."), "danger"),
  ];
}

async function personPage(site, { areas }, id) {
  const person = await get(adminPath(site, `/memberships/${id}`));
  const update = change("PATCH", adminPath(site, `/memberships/${id}`));
  const gatesOfPerson = areas.filter((area) => person.area_ids.includes(area.id));
  const save = (title, action, content, read, done, danger) => () => {
    if (needsConfirmation()) return;
    formDialog({
      title,
      action,
      danger,
      explain,
      content,
      submit: async (data) => {
        await update({ revision: person.revision, ...read(data) });
        announce(done);
        // Changing one's own membership ends one's own session.
        if (await loadMe()) await render();
      },
    });
  };
  const rights = () => [
    h("label", {}, "Role", h("select", { name: "role" }, options(roles, person.role))),
    checkboxes("Gates this person may use", "area", areas, person.area_ids),
  ];
  const readRights = (data) => ({ role: data.get("role"), area_ids: data.getAll("area") });

  const issue = () => {
    const send = change("POST", adminPath(site, "/codes"));
    const existing = h("input", { name: "code", inputmode: "numeric", autocomplete: "off", pattern: "[0-9]{4,6}", title: "4 to 6 digits", maxlength: 6 });
    formDialog({
      title: "Issue a code",
      action: "Issue code",
      explain,
      content: [
        h("p", {}, `For ${person.email}, ${person.household.label}.`),
        h("label", {}, "Gate", h("select", { name: "area_id" }, gatesOfPerson.map((area) => h("option", { value: area.id }, area.label)))),
        h("label", {}, "Existing code to take over (optional)", existing, h("span", { class: "quiet small" }, "Leave this empty for a new random code with six digits.")),
      ],
      submit: async (data) => {
        const code = data.get("code");
        await send({ membership_id: person.id, area_id: data.get("area_id"), ...(code && { code }) });
        announce("Code saved.");
        await render();
      },
    });
  };

  const active = person.state === "active";
  const consequences = "All codes of this person are revoked and all sessions end. The codes may still open the gate until the gate confirms.";
  const actions = {
    active: [
      button("Change role or gates", save("Role and gates", "Save", [...rights(), h("p", { class: "quiet small" }, "The person has to sign in again. Codes for gates that are taken away are revoked.")], readRights, "Saved.")),
      button("Suspend", save("Suspend access?", "Suspend", h("p", {}, consequences), () => ({ state: "suspended" }), "Access suspended.", true), "danger"),
    ],
    suspended: [button("Reinstate", save("Reinstate access", "Reinstate", [...rights(), h("p", { class: "quiet small" }, "Earlier codes stay revoked. Issue new ones afterwards.")], (data) => ({ state: "active", ...readRights(data) }), "Access reinstated."))],
    closed: [],
  };
  return [
    h("p", {}, h("a", { href: `#/site/${site.id}/people` }, "All people")),
    h("h1", {}, person.email),
    h(
      "section",
      { class: "card" },
      h(
        "dl",
        {},
        h("dt", {}, "Household"), h("dd", {}, `${person.household.reference} · ${person.household.label}`),
        h("dt", {}, "Role"), h("dd", {}, roles[person.role] + (person.waiting_for_mfa ? " (has to sign in with an authenticator app first)" : "")),
        h("dt", {}, "Access"), h("dd", {}, membershipStates[person.state]),
        h("dt", {}, "Gates"), h("dd", {}, gatesOfPerson.map((area) => area.label).join(", ") || "None"),
      ),
      person.state !== "closed" &&
        h(
          "div",
          { class: "actions" },
          actions[person.state],
          button(
            "Move out",
            save("End this membership for good?", "End membership", h("p", {}, `${consequences} A later return or a new owner needs a new invitation.`), () => ({ state: "closed" }), "Membership ended.", true),
            "danger",
          ),
        ),
    ),
    h("div", { class: "heading" }, h("h2", {}, "Codes"), active && gatesOfPerson.length > 0 && button("Issue a code", issue, "main")),
    await longList(
      (cursor) => get(adminPath(site, "/codes"), { membership_id: id, cursor }),
      (code) => codeLine(site, code, false),
      "No codes yet.",
    ),
  ];
}

async function allCodesPage(site, { areas }) {
  const filter = { area_id: "", state: "open" };
  const list = () =>
    longList(
      (cursor) => get(adminPath(site, "/codes"), { ...filter, cursor }),
      (code) => codeLine(site, code, true),
      "No codes.",
    );
  const place = h("div", {}, await list());
  const choose = (name) => async (event) => {
    filter[name] = event.target.value;
    place.replaceChildren(await list().catch((error) => h("p", { class: "error" }, explain(error))));
  };
  const time = timeIn(site.time_zone);
  return [
    h("h1", {}, "All codes"),
    h(
      "ul",
      { class: "rows" },
      areas.map((area) =>
        h(
          "li",
          {},
          h("div", { class: "what" }, h("strong", {}, area.label), h("div", { class: "quiet small" }, `${area.active_codes} active, ${area.free_slots} places free`)),
          h("span", { class: "small" }, area.last_report_at ? `Last report from the gate ${time(area.last_report_at)}` : "Not connected to the website yet"),
        ),
      ),
    ),
    h(
      "div",
      { class: "filters" },
      h("label", {}, "Gate", h("select", { onchange: choose("area_id") }, h("option", { value: "" }, "All gates"), areas.map((area) => h("option", { value: area.id }, area.label)))),
      h("label", {}, "Show", h("select", { onchange: choose("state") }, options({ open: "Active, and removals to be confirmed", active: "Active only", all: "All, with past codes" }, "open"))),
    ),
    place,
  ];
}

async function historyPage(site) {
  const time = timeIn(site.time_zone);
  return [
    h("h1", {}, "History"),
    await longList(
      (cursor) => get(adminPath(site, "/audit"), { cursor }),
      (entry) => h("div", { class: "what" }, historyLine(entry), h("div", { class: "quiet small" }, `${time(entry.at)} · ${entry.actor ?? "Operator"}`)),
      "Nothing has happened yet.",
    ),
  ];
}

const adminPages = { people: peoplePage, person: personPage, "all-codes": allCodesPage, history: historyPage };

function confirmPage() {
  return h(
    "section",
    { class: "start" },
    h("h1", {}, "Administrators confirm twice"),
    h("p", {}, "To manage this site, sign in once more with your email and your authenticator app."),
    confirmLink("button main"),
  );
}

// Frame

function renderHeader(site, page) {
  if (!me) return header.replaceChildren(h("div", { class: "bar" }, h("span", { class: "brand" }, "OpenGate")));
  const all = sites();
  const signOut = button(
    "Sign out",
    async () => {
      try {
        await post("/auth/sign-out");
      } catch (error) {
        if (error.status !== 401) return announce(error.message);
      }
      leave();
    },
    "link",
  );
  const tabs = site?.administrator && { codes: "My codes", people: "People", "all-codes": "All codes", history: "History" };
  header.replaceChildren(
    h(
      "div",
      { class: "bar" },
      h("a", { class: "brand", href: "#" }, site?.name ?? "OpenGate"),
      all.length > 1 && site && h("a", { class: "small", href: "#" }, "Change site"),
      h("div", { class: "who small" }, h("div", { class: "quiet" }, me.email), signOut),
    ),
    ...(tabs
      ? [
          h(
            "nav",
            { "aria-label": "Pages" },
            Object.entries(tabs).map(([name, label]) =>
              h("a", { href: `#/site/${site.id}/${name}`, "aria-current": (name === page || (name === "people" && page === "person")) && "page" }, label),
            ),
          ),
        ]
      : []),
  );
}

async function content(site, page, id) {
  if (!me) return startPage();
  if (!site) return homePage();
  if (!page || page === "codes") return myCodesPage(site);
  const show = adminPages[page];
  if (!show || !site.administrator) return homePage();
  if (!me.both_factors) return confirmPage();
  return show(site, await get(adminPath(site)), id);
}

async function render() {
  const mine = ++pageNumber;
  const [, where, siteId, page, id] = route().split("/");
  const site = where === "site" && sites().find((one) => one.id === siteId);
  renderHeader(site, page || "codes");
  let parts;
  try {
    parts = await content(site, page, id);
  } catch (error) {
    parts = [h("h1", {}, "This page cannot be shown"), h("p", {}, explain(error)), h("div", { class: "actions" }, button("Try again", render))];
  }
  if (mine !== pageNumber || parts === null) return;
  main.replaceChildren(...[parts].flat(3).filter(Boolean));
}

/** Removes everything private from the page. */
function leave(notice) {
  pageNumber += 1;
  me = null;
  setCsrfToken("");
  document.querySelectorAll("dialog").forEach((dialog) => dialog.remove());
  history.replaceState(null, "", "/");
  renderHeader();
  main.replaceChildren(startPage(notice));
}

/** Loads who is signed in. Returns nothing if nobody is. */
async function loadMe() {
  try {
    me = await get("/me");
    setCsrfToken(me.csrf_token);
    return me;
  } catch (error) {
    if (error.status === 401) return null;
    throw error;
  }
}

async function start() {
  try {
    if (await loadMe()) await render();
  } catch (error) {
    main.replaceChildren(h("h1", {}, "OpenGate"), h("p", {}, explain(error)), h("div", { class: "actions" }, button("Try again", start)));
  }
}

onSignedOut(() => leave(me ? "You have been signed out." : undefined));

window.addEventListener("hashchange", async () => {
  await render();
  main.focus({ preventScroll: true });
  window.scrollTo(0, 0);
});

// A code must not stay visible in the list of open apps or for the next person.
document.addEventListener("visibilitychange", async () => {
  if (document.hidden) return hideCodes();
  if (!me) return;
  const before = me;
  // Somebody may have signed out or changed the account in another tab.
  const now = await loadMe().catch(() => before);
  if (now && now !== before && now.csrf_token !== before.csrf_token) await render();
});
window.addEventListener("pagehide", hideCodes);
// The Back button can bring back the page as it was before signing out.
window.addEventListener("pageshow", (event) => event.persisted && location.reload());

const showConnection = () => (document.getElementById("offline").hidden = navigator.onLine);
window.addEventListener("online", showConnection);
window.addEventListener("offline", showConnection);
showConnection();

const notice = notices[new URLSearchParams(location.search).get("notice")];
if (location.search) history.replaceState(null, "", `/${location.hash}`);
await start();
if (notice && me) announce(notice);
else if (notice) main.replaceChildren(startPage(notice));
