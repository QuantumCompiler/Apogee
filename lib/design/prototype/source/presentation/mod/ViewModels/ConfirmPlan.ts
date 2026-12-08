/**
 * What the browser page's confirmation dialog says before a command runs
 * (design 2a; mod 3c builds it): what the command does, in plain words,
 * then the exact command the mod's server will run -- 3a's command table's
 * argv, the page never building one of its own -- with Run it and Cancel,
 * focus on Cancel. Plain data: the dialog draws it.
 */
export interface ConfirmPlan {
  readonly kind: 'promote' | 'rollback'
  readonly title: string
  /** What it does, before the command. */
  readonly does: string
  /** The argv after the binary, as the server's action row runs it. */
  readonly args: readonly string[]
  /** `apogee <args>`, each word quoted only where a shell would need it. */
  readonly command: string
  readonly runLabel: 'Run it'
  readonly cancelLabel: 'Cancel'
}

/** A word as a person would type it: bare when it is safe, else in single quotes. */
export function shellWord(word: string): string {
  return /^[A-Za-z0-9_./:=@%+-]+$/.test(word) ? word : `'${word.replaceAll("'", `'\\''`)}'`
}

const plan = (kind: ConfirmPlan['kind'], title: string, does: string, args: readonly string[]): ConfirmPlan => ({
  kind,
  title,
  does,
  args,
  command: ['apogee', ...args].map(shellWord).join(' '),
  runLabel: 'Run it',
  cancelLabel: 'Cancel',
})

export const ConfirmPlan = {
  /** Promote: `apogee train promote <run> --as <backend>` (the mod's `plan.ts`, 3a's `promote` row). */
  promote(run: string, backend: string): ConfirmPlan {
    return plan('promote', `Promote ${run} to ${backend}?`, `Makes run ${run}'s weights ${backend}'s next version, and ${backend} serves it from its next turn. The version active now stays on disk; Roll back returns to it.`, ['train', 'promote', run, '--as', backend])
  },

  /** Roll back: `apogee train rollback <backend>`, from `active` to the version below it. */
  rollback(backend: string, active: number, below: number): ConfirmPlan {
    return plan('rollback', `Roll back ${backend} to v${below}?`, `Makes v${below} ${backend}'s active version again, in place of v${active}. Nothing is deleted: v${active} stays on disk and can be promoted again.`, ['train', 'rollback', backend])
  },
}
