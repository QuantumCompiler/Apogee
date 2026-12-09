// `apogee models list --output-format json` (the mod's models.ts; design
// 2a's ModelRow): every backend, and every stored model with what runs it.
// A row with no name to show is passed over.
import { decodeObject, defined } from './reader.js'

/** The backend `models list` writes for stored weights no backend points at. */
export const UNCONFIGURED = '(not configured)'

/** `{rows: [{backend, backendType, model, section, group, state, note?, format?}]}`, read tolerantly. */
export function decodeModels(document) {
  return decodeObject(document, (top) => ({
    rows: top
      .list('data', (row) =>
        defined({
          backend: row.text('backend'),
          backendType: row.text('backend_type'),
          model: row.text('model'),
          section: row.text('section'),
          group: row.optionalText('group') || 'other',
          state: row.text('state'),
          note: row.optionalText('note') || undefined,
          format: row.optionalText('format') || undefined,
        }),
      )
      .filter((row) => (row.backend === UNCONFIGURED ? row.model : row.backend) !== ''),
  }))
}
