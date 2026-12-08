// The page's one door to its server (3a): `/api/read/<name>`, a row of the
// server's command table by name, and `/api/jobs`, the server's own jobs.
// Every request carries `X-Apogee-Web: 1`, which the server asks of each
// /api/ request; the session cookie goes by itself (same origin). The page
// builds no argv and names no command: the server holds them. Nothing else
// talks to the server.

const HEADERS = { 'X-Apogee-Web': '1' }

/** `{status, body}`: the server's answer and its JSON body, whatever the status. A request that never reached it throws. */
async function answerOf(response) {
  let body
  try {
    body = await response.json()
  } catch {
    body = { error: `the server answered ${response.status} with no JSON` }
  }
  return { status: response.status, body }
}

/** One read, by the server's row name (`models`, `training` …). */
export async function read(name) {
  return answerOf(await fetch(`/api/read/${encodeURIComponent(name)}`, { headers: HEADERS, credentials: 'same-origin', cache: 'no-store' }))
}

/** The server's own jobs: `{jobs: [...]}`. */
export async function jobs() {
  return answerOf(await fetch('/api/jobs', { headers: HEADERS, credentials: 'same-origin', cache: 'no-store' }))
}
