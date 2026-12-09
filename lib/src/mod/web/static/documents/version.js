// `apogee version`'s lines (text, no document; 3a's `version` row): the
// release, what its parentheses hold, and the channel the binary reports,
// as design 2a's VersionLine reads them. A line it did not print is
// undefined, never guessed.

/** `{version, build, channel}`, or undefined when the first line is not apogee's. */
export function decodeVersion(text) {
  const lines = typeof text === 'string' ? text.split(/\r?\n/) : []
  const first = /^apogee (\S+)(?: \(([^)]*)\))?\s*$/.exec(lines[0] ?? '')
  if (!first) return undefined
  const channel = lines.map((line) => /^channel: (\S+)\s*$/.exec(line)?.[1]).find((word) => word !== undefined)
  return { version: first[1], build: first[2] ?? '', channel }
}
