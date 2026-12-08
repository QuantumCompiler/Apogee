// The plugin's two options for the browser UI (since 3d), read once by the
// composition root: `python`, the person's own python3, and `pane`, whether
// the pane is the glance (the default) or the detailed pane kept for v0.2.4.
import type { PluginOptions } from 'claude-code'

/** What the pane draws: the browser UI's glance, or the detailed pane as it was (1c, 2b). */
export type PaneMode = 'glance' | 'detailed'

/** The options as the browser UI takes them: an empty `python` is none, anything but `detailed` is the glance. */
export type WebOptions = { python?: string; pane: PaneMode }

/** The plugin's options, read: `python` trimmed, `pane` defaulting to the glance. */
export function webOptions(options: PluginOptions): WebOptions {
  const python = typeof options.python === 'string' ? options.python.trim() : ''
  const pane: PaneMode = options.pane === 'detailed' ? 'detailed' : 'glance'

  return python === '' ? { pane } : { python, pane }
}
