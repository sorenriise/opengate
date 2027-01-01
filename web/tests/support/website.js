// Runs the real Worker on this computer: Wrangler with a local D1 database, and
// the test sign-in service.

import { spawn, spawnSync } from "node:child_process";
import { mkdtempSync, rmSync } from "node:fs";
import { createServer } from "node:net";
import { tmpdir } from "node:os";
import { join } from "node:path";
import { fileURLToPath } from "node:url";

import { startIssuer } from "./issuer.js";

const directory = fileURLToPath(new URL("../..", import.meta.url));
const environment = { ...process.env, WRANGLER_SEND_METRICS: "false", CI: "1" };

export function run(command, args) {
  const result = spawnSync(command, args, { cwd: directory, env: environment, encoding: "utf8" });
  if (result.status !== 0) throw new Error(`${command} ${args.join(" ")}\n${result.stdout}\n${result.stderr}`);
  return result.stdout;
}

export const operator = (...args) => run("npm", ["run", "--silent", "operator", "--", ...args]);

export const settingsFrom = (text) =>
  Object.fromEntries(text.trim().split("\n").map((line) => [line.slice(0, line.indexOf("=")), line.slice(line.indexOf("=") + 1)]));

export const migrate = (...args) => run("npx", ["wrangler", "d1", "migrations", "apply", "DB", "--local", ...args]);

/** Starts Wrangler and waits until the website answers. */
export async function startWorker({ port, settings, persistTo, quiet }) {
  const args = ["wrangler", "dev", "--port", String(port), "--ip", "127.0.0.1", "--show-interactive-dev-session=false", "--test-scheduled"];
  if (persistTo) args.push("--persist-to", persistTo);
  for (const [name, value] of Object.entries(settings)) args.push("--var", `${name}:${value}`);
  const worker = spawn("npx", args, { cwd: directory, env: environment, detached: true, stdio: ["ignore", "pipe", "pipe"] });
  let log = "";
  for (const stream of [worker.stdout, worker.stderr]) {
    stream.on("data", (data) => {
      log += data;
      if (!quiet) process.stdout.write(data);
    });
  }
  const stop = () => {
    try {
      process.kill(-worker.pid);
    } catch {
      // It has already ended.
    }
  };
  const deadline = Date.now() + 15 * 60_000;
  for (;;) {
    if (worker.exitCode !== null || Date.now() > deadline) {
      stop();
      throw new Error(`The Worker does not start:\n${log}`);
    }
    const answer = await fetch(`http://localhost:${port}/api/v1/me`).catch(() => null);
    if (answer?.status === 401) return { stop, log: () => log };
    await new Promise((resolve) => setTimeout(resolve, 250));
  }
}

async function freePort() {
  const server = createServer();
  await new Promise((resolve) => server.listen(0, "127.0.0.1", resolve));
  const { port } = server.address();
  await new Promise((resolve) => server.close(resolve));
  return port;
}

/** A website of its own for a test, with an invented site and its invitation. */
export async function startWebsite() {
  const persistTo = mkdtempSync(join(tmpdir(), "opengate-web-"));
  const port = await freePort();
  const origin = `http://localhost:${port}`;
  const client = { clientId: "opengate-test", clientSecret: "test: secret %", redirectUri: `${origin}/auth/callback` };
  const issuer = await startIssuer(client);
  let worker;
  const stop = () => {
    worker?.stop();
    issuer.stop();
    rmSync(persistTo, { recursive: true, force: true });
  };
  try {
    migrate("--persist-to", persistTo);
    operator("seed", "--env", "local", "--", "--persist-to", persistTo);
    const settings = {
      ...settingsFrom(operator("keys")),
      OIDC_ISSUER: issuer.issuer,
      OIDC_CLIENT_ID: client.clientId,
      OIDC_CLIENT_SECRET: client.clientSecret,
      OIDC_REDIRECT_URI: client.redirectUri,
    };
    worker = await startWorker({ port, settings, persistTo, quiet: true });
    /** Runs SQL in the website's database, as a second user of it. */
    const sql = (text) => {
      const answer = run("npx", ["wrangler", "d1", "execute", "DB", "--local", "--persist-to", persistTo, "--json", "--command", text]);
      return JSON.parse(answer)[0].results;
    };
    return { origin, issuer: issuer.issuer, settings, sql, log: worker.log, stop };
  } catch (error) {
    stop();
    throw error;
  }
}
