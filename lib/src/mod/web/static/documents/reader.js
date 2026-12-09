// How the page reads the CLI's documents: tolerantly (the mod's client
// invariant; the CLI's ADR 0006), ported from the mod's
// src/data/documents/document.ts. The server has parsed the JSON already
// (3a's /api/read/<name>), so this reads values, not text. An unknown field
// is ignored; an expected one that is missing, or of the wrong type, is
// noted under its path (`data[3].state`) and read as unknown; a value that
// is no object is unreadable. Nothing here throws.

/** Whether `value` is a JSON object (not an array, not null). */
export function isObject(value) {
  return typeof value === 'object' && value !== null && !Array.isArray(value)
}

const isNumber = (value) => typeof value === 'number' && Number.isFinite(value)

/**
 * A reader over one object's `fields`, at `at`, noting what it lacks in
 * `missing`. `text`, `number`, `flag`, `list` and `texts` expect their field
 * and say it when absent; `optional…` never say; `nullableText` takes null
 * as none and says only an absent field.
 */
export function readerOf(fields, at, missing) {
  const path = (key) => (at === '' ? key : `${at}.${key}`)
  const lacking = (key, value) => {
    missing.push(path(key))
    return value
  }
  return {
    text: (key) => (typeof fields[key] === 'string' ? fields[key] : lacking(key, '')),
    optionalText: (key) => (typeof fields[key] === 'string' ? fields[key] : undefined),
    nullableText: (key) => (typeof fields[key] === 'string' ? fields[key] : fields[key] === null ? undefined : lacking(key, undefined)),
    number: (key) => (isNumber(fields[key]) ? fields[key] : lacking(key, undefined)),
    optionalNumber: (key) => (isNumber(fields[key]) ? fields[key] : undefined),
    nullableNumber: (key) => (isNumber(fields[key]) ? fields[key] : fields[key] === null ? undefined : lacking(key, undefined)),
    flag: (key) => (typeof fields[key] === 'boolean' ? fields[key] : lacking(key, undefined)),
    optionalFlag: (key) => (typeof fields[key] === 'boolean' ? fields[key] : undefined),
    has: (key) => fields[key] !== undefined,
    raw: (key) => fields[key],
    list: (key, read) => {
      const value = fields[key]
      if (!Array.isArray(value)) return lacking(key, [])
      return value.flatMap((one, index) => (isObject(one) ? [read(readerOf(one, `${path(key)}[${index}]`, missing))] : []))
    },
    texts: (key) => {
      const value = fields[key]
      return Array.isArray(value) ? value.filter((one) => typeof one === 'string') : lacking(key, [])
    },
    optionalTexts: (key) => {
      const value = fields[key]
      return Array.isArray(value) ? value.filter((one) => typeof one === 'string') : []
    },
    optionalObject: (key, read) => (isObject(fields[key]) ? read(readerOf(fields[key], path(key), missing)) : undefined),
    lack: (key) => {
      lacking(key, undefined)
    },
  }
}

/** One document whose top-level object `read` reads: `{kind: 'read', value, missing}`, or `{kind: 'unreadable'}`. */
export function decodeObject(document, read) {
  if (!isObject(document)) return { kind: 'unreadable' }
  const missing = []
  const value = read(readerOf(document, '', missing))
  return { kind: 'read', value, missing }
}

/** `value` without its undefined fields, so a field a document lacked is absent, never `undefined`. */
export function defined(value) {
  return Object.fromEntries(Object.entries(value).filter(([, one]) => one !== undefined))
}
