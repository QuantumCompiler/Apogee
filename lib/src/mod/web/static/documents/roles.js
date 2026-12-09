// `apogee models status --output-format json` (the mod's models.ts, and
// design 2a's RoleEntry): which backend each role resolves to. Since the
// CLI's 65b the document states them as data (`roles`: role, backend or
// null, from, helper); before it, only `fields`, each role's display text.
// The data is taken when present, the text otherwise.
import { decodeObject } from './reader.js'

/** `{roles: [{role, backend, from, helper}] | undefined, fields: [{field, value}]}`, read tolerantly. */
export function decodeRoles(document) {
  return decodeObject(document, (top) => {
    if (Array.isArray(top.raw('roles'))) {
      const roles = top
        .list('roles', (one) => {
          const backend = one.nullableText('backend')
          return { role: one.text('role'), backend: backend === '' ? undefined : backend, from: one.optionalText('from') ?? '', helper: one.optionalFlag('helper') ?? false }
        })
        .filter((one) => one.role !== '')
      return { roles, fields: fieldsOf(top, false) }
    }
    return { roles: undefined, fields: fieldsOf(top, true) }
  })
}

function fieldsOf(top, expected) {
  if (!expected && !Array.isArray(top.raw('fields'))) return []
  return top.list('fields', (one) => ({ field: one.text('field'), value: one.text('value') }))
}
