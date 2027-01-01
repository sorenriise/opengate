// `npm run dev`: the website on this computer, with a test sign-in service and an
// invented site. Nothing here is connected to Cloudflare or Descope.

import { existsSync, readFileSync, writeFileSync } from "node:fs";

import { startIssuer } from "./support/issuer.js";
import { migrate, operator, run, settingsFrom, startWorker } from "./support/website.js";

const secrets = new URL("../.dev.vars", import.meta.url);
if (!existsSync(secrets)) {
  writeFileSync(secrets, `OIDC_CLIENT_SECRET=local-development\n${operator("keys")}`, { mode: 0o600 });
}
migrate();
const known = run("npx", ["wrangler", "d1", "execute", "DB", "--local", "--json", "--command", "SELECT count(*) AS sites FROM sites"]);
if (JSON.parse(known)[0].results[0].sites === 0) operator("seed", "--env", "local");

const issuer = await startIssuer({
  port: 8788,
  clientId: "opengate-local",
  clientSecret: settingsFrom(readFileSync(secrets, "utf8")).OIDC_CLIENT_SECRET,
  redirectUri: "http://localhost:8787/auth/callback",
});
const worker = await startWorker({ port: 8787, settings: {} });
console.log("\nOpen http://localhost:8787 and sign in as admin@example.test with both factors. Ctrl+C stops it.\n");
for (const signal of ["SIGINT", "SIGTERM"]) {
  process.on(signal, () => {
    worker.stop();
    issuer.stop();
    process.exit();
  });
}
