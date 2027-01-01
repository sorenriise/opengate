// A sign-in service for development and tests on this computer. Anybody can
// claim any address here, so it listens on 127.0.0.1 only. It follows the parts
// of OpenID Connect that Descope uses, with RS256 and its own claim names.

import { createHash, createSign, generateKeyPairSync, randomUUID } from "node:crypto";
import { createServer } from "node:http";

const encode = (value) => Buffer.from(typeof value === "string" ? value : JSON.stringify(value)).toString("base64url");
const escape = (text) => text.replace(/[&<>"]/g, (sign) => `&#${sign.charCodeAt(0)};`);

const page = (query) => `<!doctype html>
<html lang="en"><meta charset="utf-8"><meta name="viewport" content="width=device-width">
<title>Test sign-in</title>
<style>body { font: 1rem/1.6 system-ui; max-width: 26rem; margin: 3rem auto; padding: 0 1rem }</style>
<h1>Test sign-in</h1>
<p>This stands for Descope on your own computer. Any address is accepted.</p>
<form method="post" action="/authorize?${escape(query)}">
  <p><label>Email <input name="email" type="email" required autofocus value="admin@example.test"></label></p>
  <p><label><input type="radio" name="proof" value="email_otp"> Email code only</label><br>
     <label><input type="radio" name="proof" value="email_otp_totp" checked> Email code and authenticator app</label></p>
  <p><button name="result" value="done">Sign in</button> <button name="result" value="cancelled" formnovalidate>Cancel</button></p>
</form></html>`;

export async function startIssuer({ port = 0, clientId, clientSecret, redirectUri }) {
  const { privateKey, publicKey } = generateKeyPairSync("rsa", { modulusLength: 2048 });
  const codes = new Map();
  let issuer;

  function token(form, authorization) {
    const [id, secret] = Buffer.from((authorization ?? "").replace("Basic ", ""), "base64").toString().split(":")
      .map((part) => decodeURIComponent(part.replaceAll("+", " ")));
    if (id !== clientId || secret !== clientSecret) return [401, { error: "invalid_client" }];
    const grant = codes.get(form.get("code"));
    codes.delete(form.get("code"));
    const challenge = createHash("sha256").update(form.get("code_verifier") ?? "").digest("base64url");
    if (!grant || grant.code_challenge !== challenge || form.get("redirect_uri") !== grant.redirect_uri) {
      return [400, { error: "invalid_grant" }];
    }
    const now = Math.floor(Date.now() / 1000);
    const claims = {
      iss: issuer,
      sub: `test:${grant.email.toLowerCase()}`,
      aud: clientId,
      iat: now,
      exp: now + 600,
      nonce: grant.nonce,
      email: grant.email,
      email_verified: true,
      opengate_auth: grant.proof,
    };
    const signed = `${encode({ alg: "RS256", kid: "test", typ: "JWT" })}.${encode(claims)}`;
    const signature = createSign("RSA-SHA256").update(signed).sign(privateKey, "base64url");
    return [200, { access_token: randomUUID(), token_type: "Bearer", expires_in: 600, id_token: `${signed}.${signature}` }];
  }

  const server = createServer(async (request, response) => {
    const url = new URL(request.url, issuer);
    let body = "";
    for await (const part of request) body += part;
    const form = new URLSearchParams(body);
    const json = (status, value) => response.writeHead(status, { "content-type": "application/json" }).end(JSON.stringify(value));
    switch (`${request.method} ${url.pathname}`) {
      case "GET /.well-known/openid-configuration":
        return json(200, {
          issuer,
          authorization_endpoint: `${issuer}/authorize`,
          token_endpoint: `${issuer}/token`,
          jwks_uri: `${issuer}/keys`,
          response_types_supported: ["code"],
          subject_types_supported: ["public"],
          id_token_signing_alg_values_supported: ["RS256"],
          token_endpoint_auth_methods_supported: ["client_secret_basic", "client_secret_post"],
        });
      case "GET /keys":
        return json(200, { keys: [{ ...publicKey.export({ format: "jwk" }), kid: "test", use: "sig", alg: "RS256" }] });
      case "GET /authorize":
        return response.writeHead(200, { "content-type": "text/html" }).end(page(url.searchParams.toString()));
      case "POST /authorize": {
        const asked = Object.fromEntries(url.searchParams);
        if (asked.client_id !== clientId || asked.redirect_uri !== redirectUri || asked.code_challenge_method !== "S256" || asked.prompt !== "login") {
          return json(400, { error: "invalid_request" });
        }
        const back = new URL(redirectUri);
        back.searchParams.set("state", asked.state);
        if (form.get("result") === "cancelled") {
          back.searchParams.set("error", "access_denied");
        } else {
          const code = randomUUID();
          codes.set(code, { ...asked, email: form.get("email"), proof: form.get("proof") });
          back.searchParams.set("code", code);
        }
        return response.writeHead(303, { location: back.href }).end();
      }
      case "POST /token":
        return json(...token(form, request.headers.authorization));
      default:
        return json(404, {});
    }
  });
  await new Promise((resolve) => server.listen(port, "127.0.0.1", resolve));
  issuer = `http://localhost:${server.address().port}`;
  return { issuer, stop: () => server.close() };
}
