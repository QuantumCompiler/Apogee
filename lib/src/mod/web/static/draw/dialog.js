// The confirmation dialog and the action's outcome (the mod's 3c), as design
// 2a draws them (lib/design/prototype/source/presentation/mod/Views/
// ConfirmDialog.tsx and WebPage.tsx's toast): a real modal over the page --
// what the command does, Promote's backend pick, then the exact command the
// server answered, in the code face -- with Run it and Cancel, focus on
// Cancel, Escape cancelling and Tab kept inside; and a toast saying how the
// action ended, until dismissed. Drawn only when its face changes, so focus
// and a pick survive the page's other redraws. Classes only.
import { button, h } from './dom.js'

let shownDialog = ''
let shownOutcome = ''

/**
 * The dialog for `face` (words/sections.js's confirmFace) in `root`, or none.
 * `acts`: `cancel()`, `run()`, `choose(backend)`.
 */
export function drawDialog(root, face, acts) {
  const key = face === undefined ? '' : JSON.stringify(face)
  if (key === shownDialog) return
  const wasOpen = shownDialog !== ''
  const focused = root.contains(document.activeElement) ? document.activeElement?.getAttribute('data-role') : undefined
  shownDialog = key
  if (face === undefined) {
    root.replaceChildren()
    return
  }
  const cancel = button(face.cancelLabel, () => acts.cancel(), { class: 'btn', 'data-role': 'cancel' })
  const run = button(face.runLabel, () => acts.run(), { class: 'btn btn-primary', 'data-role': 'run', disabled: !face.planned })
  const pick =
    face.pick === undefined
      ? undefined
      : (() => {
          const select = h('select', { class: 'select', 'data-role': 'pick', 'aria-label': face.pick.label }, face.pick.options.map((option) => h('option', { value: option, selected: option === face.pick.chosen }, option)))
          select.addEventListener('change', () => acts.choose(select.value))
          return h('label', { class: 'pick small secondary' }, face.pick.label, select)
        })()
  const dialog = h(
    'div',
    { class: 'dialog', role: 'dialog', 'aria-modal': 'true', 'aria-labelledby': 'confirm-title', 'aria-describedby': 'confirm-does' },
    h('h2', { id: 'confirm-title' }, face.title),
    h('p', { id: 'confirm-does', class: 'secondary' }, face.does),
    pick,
    h('div', {}, h('div', { class: 'meta' }, face.runsExactly), h('code', { class: ['command mono', face.failed && 'error'] }, face.command)),
    h('div', { class: 'dialog-buttons' }, cancel, run),
  )
  dialog.addEventListener('keydown', (event) => {
    if (event.key === 'Escape') {
      event.preventDefault()
      event.stopPropagation()
      acts.cancel()
    } else if (event.key === 'Tab') {
      // Focus stays in the dialog while it is open.
      const stops = [...dialog.querySelectorAll('select, button:not([disabled])')]
      const at = stops.indexOf(document.activeElement)
      const next = event.shiftKey ? (at <= 0 ? stops.length - 1 : at - 1) : at === stops.length - 1 ? 0 : at + 1
      event.preventDefault()
      stops[next]?.focus()
    }
  })
  root.replaceChildren(h('div', { class: 'scrim' }, dialog))
  const again = wasOpen && focused ? dialog.querySelector(`[data-role="${focused}"]:not([disabled])`) : null
  ;(again ?? cancel).focus({ preventScroll: true })
}

/** The outcome toast for `outcome` (`{tone, title, lines}`) in `root`, or none; `dismiss()` its button. */
export function drawOutcome(root, outcome, dismiss, dismissLabel) {
  const key = outcome === undefined ? '' : JSON.stringify(outcome)
  if (key === shownOutcome) return
  shownOutcome = key
  if (outcome === undefined) {
    root.replaceChildren()
    return
  }
  root.replaceChildren(
    h(
      'div',
      { class: ['toast', `toast-${outcome.tone}`], role: 'status' },
      h('div', { class: 'toast-words' }, h('div', { class: 'strong small' }, outcome.title), outcome.lines.length === 0 ? undefined : h('pre', { class: 'mono toast-lines' }, outcome.lines.join('\n'))),
      button(dismissLabel, dismiss, { class: 'btn' }),
    ),
  )
}

/** Whether a dialog is open: the page's own keys wait while it is. */
export function isDialogOpen() {
  return shownDialog !== ''
}
