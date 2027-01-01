// The finished Worker with D1, used through a browser and directly. The rules
// themselves are tested in crates/site/tests; this is about everything between.

import assert from "node:assert/strict";
import { readFileSync, readdirSync } from "node:fs";
import { after, before, test } from "node:test";

import { chromium } from "playwright";

import { startWebsite } from "./support/website.js";

let site;
let browser;

before(async () => {
  site = await startWebsite();
  browser = await chromium.launch();
});
after(async () => {
  await browser?.close();
  site?.stop();
});

const phone = { width: 360, height: 740 };
const desktop = { width: 1280, height: 800 };

/** A browser of its own, which fails the test on any error in the page. */
async function open(viewport = desktop) {
  const context = await browser.newContext({ viewport, baseURL: site.origin });
  const page = await context.newPage();
  page.setDefaultTimeout(10_000);
  page.errors = [];
  page.on("pageerror", (error) => page.errors.push(String(error)));
  page.on("console", (message) => message.text().includes("Content Security Policy") && page.errors.push(message.text()));
  return page;
}

/** Fills in the page of the test sign-in service. */
async function prove(page, email, bothFactors) {
  await page.waitForURL(`${site.issuer}/authorize?**`);
  await page.getByLabel("Email", { exact: true }).fill(email);
  await page.getByLabel(bothFactors ? "Email code and authenticator app" : "Email code only").check();
  await page.getByRole("button", { name: "Sign in" }).click();
  await page.waitForURL(`${site.origin}/**`);
}

async function signIn(page, email, bothFactors = false) {
  await page.goto("/sign-in");
  await prove(page, email, bothFactors);
}

const heading = (page, name) => page.getByRole("heading", { name, exact: true }).waitFor();
const press = (page, name) => page.getByRole("button", { name, exact: true }).click();
const noSidewaysScrolling = async (page) =>
  assert.equal(await page.evaluate(() => document.documentElement.scrollWidth - innerWidth), 0, page.url());

/** Sends a change as the page does. Returns the status and the data. */
const change = (page, method, path, body, key = crypto.randomUUID()) =>
  page.evaluate(
    async ([method, path, body, key]) => {
      const me = await (await fetch("/api/v1/me")).json();
      const headers = { "content-type": "application/json", "x-csrf-token": me.csrf_token, "idempotency-key": key };
      const response = await fetch(`/api/v1${path}`, { method, headers, body: JSON.stringify(body) });
      return { status: response.status, body: await response.json() };
    },
    [method, path, body, key],
  );

test("from the first administrator to a revoked code", async () => {
  const admin = await open();
  await admin.goto("/");
  await admin.getByRole("link", { name: "Sign in with your email" }).click();
  await prove(admin, "admin@example.test", false);

  // The email alone does not make an administrator.
  await admin.getByRole("heading", { name: "Invitation from Oak Hills (invented)" }).waitFor();
  await admin.getByRole("link", { name: "Confirm now" }).click();
  await prove(admin, "admin@example.test", true);
  await press(admin, "Accept");
  await heading(admin, "My codes");
  await admin.getByRole("link", { name: "People" }).click();
  await press(admin, "Invite a person");
  await admin.getByLabel("Email address").fill("ann@example.test");
  await admin.getByRole("dialog").getByLabel("Household").selectOption({ label: "12 · Oak Lane 12" });
  await admin.getByLabel("Pool gate").uncheck();
  await press(admin, "Create invitation");
  await admin.getByText(`${site.origin}/sign-in`).waitFor();
  await press(admin, "Done");

  const ann = await open(phone);
  await signIn(ann, "ann@example.test");
  await press(ann, "Accept");
  await ann.getByText("You have no gate code at the moment").waitFor();
  await noSidewaysScrolling(ann);

  await admin.reload();
  await admin.getByRole("link", { name: "Manage ann@example.test" }).click();
  await press(admin, "Issue a code");
  await admin.getByLabel("Existing code to take over").fill("0471");
  await press(admin, "Issue code");
  await admin.getByText("Code saved.").waitFor();

  await ann.reload();
  await ann.getByText("Press the 4 digits, then #.").waitFor();
  await ann.getByText("This gate is not connected to the website yet.").waitFor();
  await press(ann, "Show code");
  await ann.getByText("0471").waitFor();
  // Switching to another app hides it.
  await ann.evaluate(() => {
    Object.defineProperty(document, "hidden", { value: true, configurable: true });
    document.dispatchEvent(new Event("visibilitychange"));
  });
  assert.equal(await ann.getByText("0471").count(), 0);

  await press(admin, "Replace");
  await admin.getByText("The old code may still open the gate until").waitFor();
  await press(admin, "Replace code");
  await admin.getByText("It may still open the gate.").waitFor();
  await ann.reload();
  await ann.getByText("Press the six digits. You do not need #.").waitFor();
  await noSidewaysScrolling(ann);
  await press(admin, "Revoke");
  await press(admin, "Revoke code");
  await admin.getByText("Revoked. The removal at the gate is still to be confirmed.").waitFor();
  await ann.reload();
  await ann.getByText("You have no gate code at the moment").waitFor();

  for (const name of ["All codes", "History", "People"]) {
    await admin.getByRole("link", { name, exact: true }).click();
    await heading(admin, name);
    for (const size of [phone, desktop]) {
      await admin.setViewportSize(size);
      await noSidewaysScrolling(admin);
    }
  }
  assert.deepEqual([...admin.errors, ...ann.errors], []);

  // The code is in no log, and not readable in the database.
  const everything = JSON.stringify(site.sql("SELECT * FROM credentials")) + JSON.stringify(site.sql("SELECT * FROM audit")) + site.log();
  assert.ok(!everything.includes("0471") && !everything.includes("code="));
  assert.ok(site.log().includes("GET /auth/callback 303"));
});

test("nothing private remains after signing out", async () => {
  const page = await open(phone);
  await signIn(page, "ann@example.test");
  await heading(page, "My codes");
  await page.goto("/");
  await heading(page, "My codes");
  const other = await page.context().newPage();
  await other.goto("/");
  await heading(other, "My codes");
  await press(page, "Sign out");
  await heading(page, "Your gate codes");
  await page.goBack();
  await heading(page, "Your gate codes");
  assert.equal(await page.getByText("ann@example.test").count(), 0);
  // The other tab notices it as soon as somebody looks at it.
  await other.evaluate(() => document.dispatchEvent(new Event("visibilitychange")));
  await heading(other, "Your gate codes");
  assert.deepEqual(await page.evaluate(() => [localStorage.length, sessionStorage.length, document.cookie]), [0, 0, ""]);

  // Somebody else on the same device.
  await signIn(page, "bob@example.test");
  await heading(page, "No access yet");
  assert.equal(await page.getByText("Oak Hills").count(), 0);
});

test("a cancelled sign-in and a lost connection are explained", async () => {
  const page = await open();
  await page.goto("/sign-in");
  await press(page, "Cancel");
  await page.getByText("The sign-in was cancelled.").waitFor();
  assert.equal(new URL(page.url()).search, "");

  await signIn(page, "admin@example.test", true);
  await page.goto("/#/site/unknown/people");
  await heading(page, "My codes");
  await page.getByRole("link", { name: "People" }).click();
  await press(page, "Add a household");
  await page.getByLabel("Reference").fill("16");
  await page.getByLabel("Name or address").fill("Oak Lane 16");

  // The change arrives, but its answer is lost. Sending it again is harmless.
  let lost = 0;
  await page.route("**/households", async (route) => {
    if (route.request().method() === "POST" && lost++ === 0) {
      await route.fetch();
      return route.abort();
    }
    return route.continue();
  });
  await press(page, "Add household");
  await page.getByText("No connection to the website.").waitFor();
  await press(page, "Add household");
  await page.getByText("Household added.").waitFor();
  assert.equal(site.sql("SELECT count(*) AS n FROM households WHERE reference = '16'")[0].n, 1);

  await page.context().setOffline(true);
  await page.getByText("You are offline.").waitFor();
  await page.context().setOffline(false);
});

test("the keyboard is enough", async () => {
  const page = await open();
  await signIn(page, "admin@example.test", true);
  await page.goto("/");
  await page.getByRole("link", { name: "People" }).focus();
  await page.keyboard.press("Enter");
  await heading(page, "People");
  await page.getByRole("button", { name: "Add a household" }).focus();
  await page.keyboard.press("Enter");
  // The dialog has the focus and gives it back.
  assert.equal(await page.evaluate(() => document.activeElement.name), "reference");
  await page.keyboard.press("Escape");
  assert.equal(await page.getByRole("dialog").count(), 0);
  assert.equal(await page.evaluate(() => document.activeElement.textContent), "Add a household");
});

test("D1 keeps every rule when requests meet", async () => {
  const admin = await open();
  await signIn(admin, "admin@example.test", true);
  await heading(admin, "My codes");
  const me = await admin.evaluate(async () => (await fetch("/api/v1/me")).json());
  const path = `/admin/sites/${me.memberships[0].site.id}`;
  const own = me.memberships[0].id;
  const body = { membership_id: own, area_id: "main" };

  // The same request ten times, and ten different ones.
  const key = crypto.randomUUID();
  const same = await Promise.all(Array.from({ length: 10 }, () => change(admin, "POST", `${path}/codes`, body, key)));
  assert.deepEqual([...new Set(same.map((one) => `${one.status} ${one.body.id}`))].length, 1);
  const many = await Promise.all(Array.from({ length: 10 }, () => change(admin, "POST", `${path}/codes`, body)));
  assert.ok(many.every((one) => one.status === 201));
  const [counts] = site.sql(`SELECT count(*) AS codes, count(DISTINCT slot) AS slots, count(DISTINCT change_revision) AS revisions
    FROM credentials WHERE membership_id = '${own}'`);
  assert.deepEqual(counts, { codes: 11, slots: 11, revisions: 11 });

  // Of two changes to the same code only one is made.
  const [{ body: code }] = many;
  const both = await Promise.all(
    ["replace", "revoke"].map((action) => change(admin, "POST", `${path}/codes/${code.id}/${action}`, { revision: 1 })),
  );
  assert.equal(both.filter((one) => one.status === 409).length, 1, JSON.stringify(both));

  const refused = await change(admin, "PATCH", `${path}/memberships/${own}`, { revision: 1, role: "member" });
  assert.deepEqual([refused.status, refused.body.error.code], [409, "last_administrator"]);
  const used = await change(admin, "POST", `${path}/codes`, { ...body, code: "1882" });
  assert.deepEqual([used.status, used.body.error.code], [422, "public_test_code"]);
  await change(admin, "POST", `${path}/codes`, { ...body, code: "55555" });
  const again = await change(admin, "POST", `${path}/codes`, { ...body, code: "55555" });
  assert.deepEqual([again.status, again.body.error.code], [409, "code_used"]);
});

test("answers outside the pages are safe", async () => {
  const ask = (path, options) => fetch(site.origin + path, { redirect: "manual", ...options });
  for (const path of ["/", "/app.js", "/nothing", "/api/v1/me", "/api/v1/nothing", "/sign-in"]) {
    const response = await ask(path);
    assert.match(response.headers.get("content-security-policy"), /default-src 'none'.*frame-ancestors 'none'/, path);
    assert.equal(response.headers.get("x-content-type-options"), "nosniff", path);
  }
  const missing = await ask("/api/v1/nothing");
  assert.equal(missing.status, 404);
  assert.equal(missing.headers.get("cache-control"), "no-store");
  assert.match(missing.headers.get("content-type"), /^application\/json/);
  assert.equal((await ask("/nothing")).status, 404);
  const large = await ask("/api/v1/me", { method: "POST", body: "x".repeat(17_000) });
  assert.equal(large.status, 413);
  // Another name for the same server.
  assert.equal((await ask("/").then(() => fetch(site.origin.replace("localhost", "127.0.0.1")))).status, 421);
});

test("maintenance runs on schedule", async () => {
  site.sql("UPDATE sessions SET last_seen_at = 0; SELECT 1");
  const response = await fetch(`${site.origin}/cdn-cgi/handler/scheduled`);
  assert.equal(response.status, 200);
  assert.equal(site.sql("SELECT count(*) AS n FROM sessions")[0].n, 0);
  assert.ok(site.log().includes("all codes use the current keys"));
});

test("the built files contain no secret", () => {
  const files = ["build", "public"].flatMap((directory) =>
    readdirSync(new URL(`../${directory}`, import.meta.url), { recursive: true, withFileTypes: true })
      .filter((entry) => entry.isFile())
      .map((entry) => readFileSync(`${entry.parentPath}/${entry.name}`, "latin1")),
  );
  assert.ok(files.length > 5);
  for (const name of ["SESSION_KEY", "CREDENTIAL_KEYS", "LOOKUP_KEYS", "OIDC_CLIENT_SECRET"]) {
    const value = site.settings[name].replace(/^k1:/, "");
    assert.ok(files.every((text) => !text.includes(value)), name);
  }
});
