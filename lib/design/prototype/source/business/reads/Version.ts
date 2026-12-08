/**
 * `apogee version`'s lines (design 2a, the browser page's header): the
 * release, the commit and date it was built from, the platform, and the
 * channel and root the binary reports -- text, not a document, read as the
 * mod's own `version` row reads it. A line the binary did not print is
 * undefined, never guessed.
 */
export interface VersionLine {
  /** `0.2.4`. */
  readonly version: string
  /** `1ddeb899, 2026-12-08, macos-arm64`: what the parentheses held. */
  readonly build: string
  /** `release`, `dev` or `test`; undefined when no `channel:` line was printed. */
  readonly channel: string | undefined
}

export const VersionLine = {
  /** The first line `apogee <version> (<build>)` and the `channel:` line; undefined when the first line is not apogee's. */
  of(text: string): VersionLine | undefined {
    const lines = text.split(/\r?\n/)
    const first = /^apogee (\S+)(?: \(([^)]*)\))?\s*$/.exec(lines[0] ?? '')
    if (!first) return undefined
    const channel = lines.map((line) => /^channel: (\S+)\s*$/.exec(line)?.[1]).find((word) => word !== undefined)
    return { version: first[1] ?? '', build: first[2] ?? '', channel }
  },

  /** Whether `version` is older than `release`, both `major.minor.patch`. */
  olderThan(version: string, release: string): boolean {
    const parts = (words: string) => words.split('.').map((part) => Number.parseInt(part, 10) || 0)
    const [a, b] = [parts(version), parts(release)]
    for (let index = 0; index < 3; index += 1) {
      if ((a[index] ?? 0) !== (b[index] ?? 0)) return (a[index] ?? 0) < (b[index] ?? 0)
    }
    return false
  },
}

/**
 * The exits an apogee gives a word it does not know (the mod's
 * `REFUSED_WORDS_EXIT_CODES`): 106, a subcommand it lacks (`graph` with no
 * `list`), and 109, an argument it lacks (`--output-format` on a verb before
 * its document). Either means this binary is older than the word.
 */
export const refusedWordsExits: readonly number[] = [106, 109]
