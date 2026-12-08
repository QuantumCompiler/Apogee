// `apogee train status --output-format json` (the mod's training.ts;
// design 2a's TrainingStatus): the runs, what is training, the pipelines
// and the cycle. `running` lists ids (or objects with one); `cycle` is null
// until a pass has written its history, read here in place of `train cycle
// status`, which exits 1 before then (the ticket's W9).
import { decodeObject, defined } from './reader.js'

/** The training status, read tolerantly. */
export function decodeTraining(document) {
  return decodeObject(document, (top) => {
    const listed = top.raw('running')
    const running = Array.isArray(listed)
      ? listed.flatMap((one) => (typeof one === 'string' ? [one] : typeof one?.id === 'string' ? [one.id] : []))
      : (top.lack('running'), [])
    const recent = top.list('recent_runs', (run) =>
      defined({
        id: run.text('id'),
        status: run.text('status'),
        method: run.optionalText('method'),
        iterations: run.optionalNumber('iterations'),
        finalLoss: run.optionalNumber('final_loss'),
        finishedAt: run.optionalText('finished_at'),
        evalPassed: run.optionalFlag('eval_passed'),
      }),
    )
    return {
      running,
      recent,
      runs: top.optionalNumber('runs') ?? recent.length,
      pipelines: top.optionalNumber('pipelines') ?? 0,
      activePipeline: top.nullableText('active_pipeline'),
      latestPipeline: top.optionalObject('latest_pipeline', (pipeline) =>
        defined({
          id: pipeline.text('id'),
          specName: pipeline.optionalText('spec_name') ?? '',
          status: pipeline.optionalText('status') ?? '',
          stages: pipeline.optionalNumber('stages') ?? 0,
          passed: pipeline.optionalNumber('passed') ?? 0,
          completedAt: pipeline.optionalText('completed_at'),
        }),
      ),
      cycle: top.optionalObject('cycle', (cycle) => ({
        backend: cycle.optionalText('backend') ?? '',
        anchorVersion: cycle.optionalNumber('anchor_version') ?? 0,
        totalRuns: cycle.optionalNumber('total_runs') ?? 0,
        halted: cycle.optionalFlag('halted') ?? false,
        haltReason: cycle.optionalText('halt_reason') ?? '',
      })),
    }
  })
}
