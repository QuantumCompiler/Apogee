// The page's one door to its server (3a): `/api/read/<name>`, a row of the
// server's command table by name; `/api/jobs`, the server's own jobs; since
// 3c `/api/plan/<action>` and `/api/run/<plan>`, an action planned (the
// server answers its exact command) and then run once; and `/events`, the
// server's stream (its jobs and the training watch's events); since 3e a
// read's parameters (a graph's name, a question) and `/graph/<name>`, the
// address of the CLI's exported page the graph view frames. Every /api/
// request carries `X-Apogee-Web: 1`, which the server asks of each; the
// session cookie goes by itself (same origin). The page builds no argv and
// names no command: the server holds them. Nothing else talks to the server.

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

/** A read's parameters as its query: `?graph=ingest`, nothing for none. */
function queryOf(params) {
  const pairs = Object.entries(params ?? {})
  return pairs.length === 0 ? '' : `?${new URLSearchParams(pairs).toString()}`
}

/** One read, by the server's row name (`models`, `training` …), with its parameters (`{graph}`, `{question}`) where its row takes them. */
export async function read(name, params) {
  return answerOf(await fetch(`/api/read/${encodeURIComponent(name)}${queryOf(params)}`, { headers: HEADERS, credentials: 'same-origin', cache: 'no-store' }))
}

/** Where the server serves a graph's exported page (3e): framed by the graph view, sandboxed, never fetched by the page. */
export function graphPage(name) {
  return `/graph/${encodeURIComponent(name)}`
}

/** The server's own jobs: `{jobs: [...]}`. */
export async function jobs() {
  return answerOf(await fetch('/api/jobs', { headers: HEADERS, credentials: 'same-origin', cache: 'no-store' }))
}

/** An action planned (`promote` or `rollback`, its parameters): `{plan, command}`, the command the server will run. Runs nothing. */
export async function plan(action, params) {
  return answerOf(
    await fetch(`/api/plan/${encodeURIComponent(action)}`, {
      method: 'POST',
      headers: { ...HEADERS, 'Content-Type': 'application/json' },
      body: JSON.stringify(params),
      credentials: 'same-origin',
      cache: 'no-store',
    }),
  )
}

/** A plan run, once: `{job}`, or 409 and why not. */
export async function run(planId) {
  return answerOf(await fetch(`/api/run/${encodeURIComponent(planId)}`, { method: 'POST', headers: HEADERS, credentials: 'same-origin', cache: 'no-store' }))
}

/** The server's events, each handed to `handler(name, data)`: `hello`, `job` and `training`. The browser reconnects by itself. */
export function events(handler) {
  const source = new EventSource('/events')
  for (const name of ['hello', 'job', 'training']) {
    source.addEventListener(name, (event) => {
      let data
      try {
        data = JSON.parse(event.data)
      } catch {
        return
      }
      handler(name, data)
    })
  }
  return () => source.close()
}
