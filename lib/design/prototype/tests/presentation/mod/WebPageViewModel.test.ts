import { readFileSync } from 'node:fs'
import { join } from 'node:path'
import { describe, expect, test } from 'vitest'
import { modPreview, setUpMod } from '../../../source/presentation/mod/Previews/ModPreview'
import { modStarts } from '../../../source/presentation/mod/Previews/ModWorlds'
import { ConfirmPlan, shellWord } from '../../../source/presentation/mod/ViewModels/ConfirmPlan'
import { pollTicks } from '../../../source/presentation/mod/ViewModels/WebPageViewModel'
import { webReadArgs, webReads, webSections, webWords } from '../../../source/presentation/mod/Models/WebWords'

const settled = async (rounds = 6) => {
  for (let round = 0; round < rounds; round += 1) await new Promise((resolve) => setTimeout(resolve, 0))
}

/** The page opened at `route`'s start, its ticks played one by one, what they played landed. */
async function opened(route: string, ticks?: number) {
  const start = modStarts[route]!
  const preview = modPreview(start)
  const { afterTicks } = await setUpMod(preview.page, start)
  for (let tick = 0; tick < (ticks ?? start.ticks); tick += 1) {
    preview.clock.advance(1)
    await settled(2)
  }
  await afterTicks?.()
  await settled()
  return preview
}

const calls = (preview: { child: { calls: ReadonlyArray<{ kind: string; arguments: readonly string[] }> } }) => preview.child.calls.map((call) => `${call.kind} ${call.arguments.join(' ')}`)

describe('the browser page’s reads (design 2a)', () => {
  test('opening reads every document in the pane’s order, version first, as 3a’s command table runs them', async () => {
    const preview = await opened('web')
    expect(webReads).toEqual(['version', 'roles', 'models', 'training', 'ledger', 'graphs', 'knowledge'])
    expect(calls(preview)).toEqual(webReads.map((read) => `${read === 'version' ? 'commands' : 'reads'} ${webReadArgs[read].join(' ')}`))
    expect(webSections.map((section) => section.key)).toEqual(['1', '2', '3', '4', '5', '6', '7'])
  })

  test('the populated page: version and channel, roles as data, the models grouped, five records and the rest counted', async () => {
    const face = (await opened('web')).page.face()
    expect(face.tab).toEqual({ title: 'Apogee', address: '127.0.0.1:52817/' })
    expect(face.header.version).toBe('Apogee 0.2.4 · dev channel')
    expect(face.sections.every((section) => section.state.case === 'shown')).toBe(true)
    expect(face.roles.lead).toBeUndefined()
    expect(face.roles.rows[0]).toEqual({ role: 'chat', backend: 'clerk', from: 'via models.default' })
    expect(face.models.groups.map((group) => group.title)).toEqual(['Local', 'Cloud', 'Other'])
    expect(face.knowledge.rows).toHaveLength(5)
    expect(face.knowledge.more).toBe(webWords.moreRecords(2, 'knowledge'))
    expect(face.training.summary).toBe('4 runs · 1 pipeline · nothing training')
    expect(face.training.recent.every((run) => run.promote !== undefined)).toBe(true)
    expect(face.ledger.ledgers[0]?.rollBack?.label).toBe('Roll back…')
    expect(face.graphs.rows[0]?.name).toBe('ingest')
    expect(face.jobs.rows).toEqual([])
  })

  test('a fresh install: each section’s empty state, the empty store a document (65a)', async () => {
    const face = (await opened('web:fresh')).page.face()
    expect(face.models.empty).toBe(webWords.noModels)
    expect(face.training.empty).toBe(webWords.noTraining)
    expect(face.training.cycle).toBe(webWords.noCycle)
    expect(face.ledger.empty).toBe(webWords.noLedger)
    expect(face.graphs.empty).toBe(webWords.noGraphs)
    expect(face.knowledge.empty).toBe(webWords.noRecords)
    expect(face.roles.rows.every((row) => row.backend === 'not set')).toBe(true)
  })

  test('a read that fails after a good one keeps the good one beside the CLI’s sentence and its age', async () => {
    const face = (await opened('web:stale')).page.face()
    const models = face.sections.find((section) => section.section === 'models')!.state
    expect(models.case).toBe('shown')
    expect(models.case === 'shown' ? models.stale : '').toMatch(/^Shown as read 1 min ago; the latest read failed: apogee models: .*not valid JSON.*\(exited with status 1\)$/)
    expect(face.models.groups.length).toBeGreaterThan(0)
  })

  test('an older binary: graph list refused names 0.2.2 and the update line; roles as text (65b); the empty store’s sentence (65a)', async () => {
    const face = (await opened('web:older')).page.face()
    expect(face.header.version).toBe('Apogee 0.2.1 · release channel')
    const graphs = face.sections.find((section) => section.section === 'graphs')!.state
    expect(graphs).toEqual({ case: 'older', words: 'This apogee (0.2.1) is too old to list graphs: graph list came with apogee 0.2.2.', update: webWords.update('release') })
    expect(face.roles.lead).toBe(webWords.rolesTextual)
    expect(face.roles.rows[1]).toEqual({ role: 'embedding', backend: 'clerk   (via models.default)', from: '' })
    expect(face.knowledge.empty).toMatch(/^apogee knowledge: no knowledge collection named 'knowledge'/)
  })
})

describe('live training (design 2a)', () => {
  test('a pipeline running is followed from attach’s stream: the chart has a point per iteration it sent', async () => {
    const preview = await opened('web:training-live', 0)
    expect(calls(preview)).toContain('jobs train pipeline attach pipe-20261208-055936 --output-format stream-json')
    const stream = readFileSync(join(__dirname, '../../../fixtures/business/jobs/train-pipeline-attach-live-handmade.jsonl'), 'utf8').trim().split('\n')
    let sent = 0
    for (let line = 0; line < 30; line += 1) {
      preview.clock.advance(1)
      await settled(2)
      if ((stream[line] ?? '').includes('"type":"iteration"')) sent += 1
      expect(preview.page.chartPoints).toHaveLength(sent)
    }
    const live = preview.page.face().training.live!
    expect(live.source).toBe('following')
    expect(live.stages.map((stage) => stage.label)).toEqual(['greetings', 'follow-ups'])
    expect(live.latest).toMatch(/^stage 1 · iteration \d+ of 20 · loss [\d.]+ · lr 0.0001 · 10 it\/s$/)
    expect(preview.page.face().jobs.rows[0]?.what).toBe('Following pipe-20261208-055936')
    expect(preview.page.polling).toBe(false)
  })

  test('to its end: every iteration charted, then training and the ledger read again', async () => {
    const preview = await opened('web:training-live', 80)
    expect(preview.page.chartPoints).toHaveLength(40)
    expect(preview.page.face().training.summary).toBe('4 runs · 1 pipeline · nothing training')
    expect(calls(preview).filter((call) => call === 'reads train status')).toHaveLength(2)
  })

  test('an older binary refuses attach: train status read again every 5 s while the pipeline runs, no chart (65c’s fallback)', async () => {
    const preview = await opened('web:training-elsewhere', 1)
    expect(preview.page.polling).toBe(true)
    const before = calls(preview).filter((call) => call === 'reads train status').length
    for (let tick = 0; tick < pollTicks * 2; tick += 1) {
      preview.clock.advance(1)
      await settled(2)
    }
    expect(calls(preview).filter((call) => call === 'reads train status').length).toBe(before + 2)
    const live = preview.page.face().training.live!
    expect(live.source).toBe('polled')
    expect(live.points).toEqual([])
    expect(live.note).toBe(webWords.liveOlder)
  })

  test('no pipeline running: no poll and no stream', async () => {
    const preview = await opened('web', 0)
    const before = calls(preview).length
    for (let tick = 0; tick < pollTicks * 3; tick += 1) preview.clock.advance(1)
    await settled()
    expect(calls(preview).length).toBe(before)
    expect(preview.page.polling).toBe(false)
  })
})

describe('the confirmation dialog (design 2a)', () => {
  test('Promote: the words, then the exact command the plan holds, the backend picked from llamacpp and mlx entries', async () => {
    const face = (await opened('web:confirm-promote')).page.face()
    const confirm = face.confirm!
    expect(confirm.pick?.options).toEqual(['tuned'])
    expect(confirm.plan).toEqual(ConfirmPlan.promote('pipe-20261208-055936-s1', 'tuned'))
    expect(confirm.plan.command).toBe('apogee train promote pipe-20261208-055936-s1 --as tuned')
    expect([confirm.plan.runLabel, confirm.plan.cancelLabel]).toEqual(['Run it', 'Cancel'])
  })

  test('Roll back: the command, then Run it runs it, its first line the toast, and the ledger read again', async () => {
    const preview = await opened('web:confirm-rollback')
    expect(preview.page.face().confirm?.plan.command).toBe('apogee train rollback tuned')
    await preview.page.runConfirmed()
    const face = preview.page.face()
    expect(face.confirm).toBeUndefined()
    expect(face.toast).toBe('rolled back tuned: v2 -> v1')
    expect(calls(preview)).toContain('commands train rollback tuned')
    expect(face.ledger.ledgers[0]?.versions.find((version) => version.active)?.version).toBe(3)
  })

  test('the rolled-back world reads v1 active after the act', async () => {
    const face = (await opened('web:rolled-back')).page.face()
    expect(face.toast).toBe('rolled back tuned: v2 -> v1')
    expect(face.ledger.ledgers[0]?.versions.find((version) => version.active)?.version).toBe(1)
    expect(face.ledger.ledgers[0]?.rollBack).toBeUndefined()
  })

  test('Cancel runs nothing', async () => {
    const preview = await opened('web:confirm-promote')
    const before = calls(preview).length
    preview.page.cancel()
    await settled()
    expect(preview.page.face().confirm).toBeUndefined()
    expect(calls(preview).length).toBe(before)
  })

  test('a word a shell would split is quoted', () => {
    expect(shellWord('tuned')).toBe('tuned')
    expect(shellWord("it's mine")).toBe(`'it'\\''s mine'`)
  })
})

describe('the richer views (design 2a)', () => {
  test('the ledger: pruned versions kept dimmed, the active one marked, Roll back to the newest kept below it', async () => {
    const preview = await opened('web:ledger')
    const ledger = preview.page.face().ledger.ledgers[0]!
    expect(ledger.versions.map((version) => [version.version, version.pruned, version.active])).toEqual([[1, true, false], [2, true, false], [3, false, false], [4, false, true]])
    ledger.rollBack?.run()
    expect(preview.page.face().confirm?.plan.title).toBe('Roll back tuned to v3?')
  })

  test('a graph opened: its report, its stats, and the CLI’s own page for the sandboxed frame', async () => {
    const preview = await opened('web:graph')
    const opened_ = preview.page.face().graphs.opened!
    expect(opened_.name).toBe('ingest')
    expect(opened_.summary).toMatch(/^Graph "ingest" holds 60 entities and 82 relations/)
    expect(opened_.page).toMatch(/^<!DOCTYPE html>/i)
    expect(calls(preview)).toContain('commands graph export html --graph ingest -o -')
  })

  test('search: the question as 3a’s row asks it, the records best first and the retriever', async () => {
    const preview = await opened('web:knowledge-search')
    const search = preview.page.face().knowledge.search
    expect(calls(preview)).toContain('reads knowledge query --top-k 5 --rerank off -- why did we cap training iterations')
    expect(search.results.length).toBeGreaterThan(0)
    expect(search.retriever).toBe('lexical retriever')
  })
})
