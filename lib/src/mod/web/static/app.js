// The placeholder page: "Apogee · connected" and the binary's version and
// channel, from /api/state, until the mod's 3b draws the browser UI. Every
// /api/ request carries X-Apogee-Web: 1, which the server asks of each.
'use strict'

async function showState() {
  const connection = document.getElementById('connection')
  const binary = document.getElementById('binary')
  try {
    const answer = await fetch('/api/state', { headers: { 'X-Apogee-Web': '1' }, credentials: 'same-origin' })
    if (!answer.ok) throw new Error(`the server answered ${answer.status}`)
    const state = await answer.json()
    connection.textContent = 'connected'
    binary.textContent = `${state.binary.version} · channel ${state.binary.channel} · ${state.binary.path}`
  } catch (error) {
    connection.textContent = 'not connected'
    binary.textContent = `Could not read the server's state: ${error.message}. Open it again from Claude: /apogee web`
  }
}

showState()
