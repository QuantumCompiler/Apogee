// The server's own jobs (3a's /api/jobs): the actions it ran, running or
// ended. A session's jobs live in that session's $.state, which the server
// cannot see (the ticket's default, 2026-12-08).
import { decodeObject } from './reader.js'

/** `{jobs: [{id, name, command, state}]}`, read tolerantly. */
export function decodeJobs(document) {
  return decodeObject(document, (top) => ({
    jobs: top.list('jobs', (job) => ({ id: job.text('id'), name: job.text('name'), command: job.text('command'), state: job.text('state') })),
  }))
}
