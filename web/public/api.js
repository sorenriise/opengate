// Talks to the website's own API.

/** An answer that is not a success, or none at all (status 0). */
export class ApiError extends Error {
  constructor(status, code, message) {
    super(message);
    this.status = status;
    this.code = code;
  }
}

let csrfToken = "";
let whenSignedOut = () => {};

export function setCsrfToken(token) {
  csrfToken = token;
}

export function onSignedOut(callback) {
  whenSignedOut = callback;
}

async function send(path, options) {
  let response;
  try {
    response = await fetch(path, { ...options, cache: "no-store", credentials: "same-origin", redirect: "error" });
  } catch {
    throw new ApiError(0, "no_connection", "No connection to the website. Check your network, then try again.");
  }
  const body = await response.json().catch(() => ({}));
  if (response.ok) return body;
  const error = new ApiError(
    response.status,
    body.error?.code ?? "unknown",
    body.error?.message ?? "The website does not work at the moment. Try again later.",
  );
  if (response.status === 401) whenSignedOut();
  throw error;
}

export function get(path, query = {}) {
  const given = Object.entries(query).filter(([, value]) => value);
  const text = new URLSearchParams(given).toString();
  return send(`/api/v1${path}${text && `?${text}`}`, { method: "GET" });
}

/**
 * Prepares a change. Sending it again after a lost connection uses the same key,
 * so the server never carries it out twice. Nothing is kept to be sent later.
 */
export function change(method, path) {
  let last = {};
  return (body = {}) => {
    const text = JSON.stringify(body);
    if (last.text !== text) last = { text, key: crypto.randomUUID() };
    return send(path.startsWith("/auth/") ? path : `/api/v1${path}`, {
      method,
      headers: { "content-type": "application/json", "x-csrf-token": csrfToken, "idempotency-key": last.key },
      body: text,
    });
  };
}

export const post = (path, body) => change("POST", path)(body);
