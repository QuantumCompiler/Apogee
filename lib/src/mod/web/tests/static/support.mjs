// What the page's node tests share: the fixtures (web/tests/fixtures/, each
// an answer of /api/read/<name> with its `source`), read as the page's api.js
// hands them on: `{ status, body }`.
import { readFileSync } from 'node:fs'
import { dirname, join } from 'node:path'
import { fileURLToPath } from 'node:url'

const FIXTURES = join(dirname(fileURLToPath(import.meta.url)), '..', 'fixtures')

/** A fixture's answer body, as the server sends it (its `source` kept, which the page ignores). */
export function fixture(name) {
  return JSON.parse(readFileSync(join(FIXTURES, `${name}.json`), 'utf8'))
}

/** A fixture as api.js answers it: the HTTP status and the body. */
export function answered(name, status = 200) {
  return { status, body: fixture(name) }
}

/** An answer whose document is `document`, exit 0: a hand-made variant of a recorded one. */
export function withDocument(name, document) {
  return { status: 200, body: { ...fixture(name), document } }
}
