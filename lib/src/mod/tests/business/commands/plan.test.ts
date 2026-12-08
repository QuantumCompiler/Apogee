// What `/apogee <words>` means: each word of the set planned as the real
// command it runs (the argv pins), the two that change things planned as
// confirmable, never run by the plan; anything else refused with the usage.
import { expect, test } from 'claude-code/testing'

import { USAGE, planApogee, promotePlan, rollbackPlan, shownCommand } from '../../../src/business/commands/plan'

test('the reads run the real commands, each with --output-format json', () => {
  expect(planApogee('check')).toEqual({ kind: 'read', read: 'check', args: ['check', '--output-format', 'json'] })
  expect(planApogee('models')).toEqual({ kind: 'read', read: 'models', args: ['models', 'list', '--output-format', 'json'] })
  expect(planApogee('models list')).toEqual(planApogee('models'))
  expect(planApogee('train status')).toEqual({ kind: 'read', read: 'train status', args: ['train', 'status', '--output-format', 'json'] })
  expect(planApogee('  train   status ')).toEqual(planApogee('train status'))
})

test('promote and rollback are planned as confirmable actions with the CLI argv, and no --yes', () => {
  expect(planApogee('promote 20261026-065637 --as tuned')).toEqual({
    kind: 'action',
    action: 'promote',
    args: ['train', 'promote', '20261026-065637', '--as', 'tuned'],
  })
  expect(planApogee('rollback tuned')).toEqual({ kind: 'action', action: 'rollback', args: ['train', 'rollback', 'tuned'] })
  for (const words of ['promote 20261026-065637 --as tuned', 'rollback tuned']) {
    const plan = planApogee(words)
    expect(plan.kind === 'action' && plan.args.some(arg => arg === '--yes' || arg === '-y')).toBe(false)
  }
})

test('nothing, or help, is the overview', () => {
  expect(planApogee('')).toEqual({ kind: 'overview' })
  expect(planApogee('help')).toEqual({ kind: 'overview' })
})

test('words outside the set, or an action missing its words, are refused with the usage and run nothing', () => {
  for (const words of [
    'chat',
    'models pull x',
    'train start',
    'promote',
    'promote 20261026-065637',
    'promote 20261026-065637 tuned',
    'promote 20261026-065637 --as tuned --force',
    'promote 20261026-065637 --as --yes',
    'rollback',
    'rollback tuned extra',
    'rollback --yes',
    'check --fix',
  ]) {
    const plan = planApogee(words)
    expect([words, plan.kind]).toEqual([words, 'refused'])
  }
  expect(planApogee('promote 20261026-065637')).toEqual({
    kind: 'refused',
    reason: 'promote takes a run and the backend: /apogee promote <run> --as <backend>',
  })
  expect(planApogee('chat')).toEqual({ kind: 'refused', reason: "'chat' is not one of /apogee's commands" })
})

test('a run or a backend that reads as a flag is refused, never handed to the CLI', () => {
  expect(planApogee('rollback -x').kind).toBe('refused')
  expect(planApogee('promote --as --as tuned').kind).toBe('refused')
})

test('the command shown before a confirmation is the one that runs, quoted for a shell where it must be', () => {
  expect(shownCommand('/Users/someone/.local/bin/apogee', ['train', 'rollback', 'tuned'])).toBe(
    '/Users/someone/.local/bin/apogee train rollback tuned',
  )
  expect(shownCommand('/Users/some one/bin/apogee', ['train', 'rollback', "it's"])).toBe(
    "'/Users/some one/bin/apogee' train rollback 'it'\\''s'",
  )
})

test('pane is the pane, and nothing after it', () => {
  expect(planApogee('pane')).toEqual({ kind: 'pane' })
  expect(planApogee('  pane ')).toEqual({ kind: 'pane' })
  expect(planApogee('pane open').kind).toBe('refused')
  expect(USAGE.map(one => one.words)).toEqual([
    'check',
    'models',
    'train status',
    'graphs',
    'knowledge <question>',
    'promote <run> --as <backend>',
    'rollback <backend>',
    'pane',
    'web',
    'web stop',
  ])
})

test("the pane's buttons plan the slash command's argv: a run and a backend each one word, never a flag", () => {
  expect(promotePlan('20261026-065637', 'q4')).toEqual(planApogee('promote 20261026-065637 --as q4'))
  expect(rollbackPlan('tuned')).toEqual(planApogee('rollback tuned'))
  for (const [run, backend] of [
    ['-x', 'q4'],
    ['r1', '--yes'],
    ['r1', ''],
    ['', 'q4'],
    ['a b', 'q4'],
    ['r1', 'q 4'],
    [undefined, 'q4'],
  ] as const) {
    expect([run, backend, promotePlan(run, backend).kind]).toEqual([run, backend, 'refused'])
  }
  for (const backend of ['--yes', '-y', '', 'two words', undefined]) {
    expect([backend, rollbackPlan(backend).kind]).toEqual([backend, 'refused'])
  }
})

test('graphs reads graph list as its document: every graph, nothing after it', () => {
  expect(planApogee('graphs')).toEqual({ kind: 'read', read: 'graphs', args: ['graph', 'list', '--output-format', 'json'] })
  expect(planApogee('graph list')).toEqual(planApogee('graphs'))
  expect(planApogee('  graphs ')).toEqual(planApogee('graphs'))
  expect(planApogee('graphs shop')).toEqual({ kind: 'refused', reason: "'graphs shop' is not one of /apogee's commands" })
})

test("knowledge <question> runs the CLI's query as its document: the top 5, never reranked, the question after --", () => {
  expect(planApogee('knowledge why did we drop the cancel button?')).toEqual({
    kind: 'read',
    read: 'knowledge',
    question: 'why did we drop the cancel button?',
    args: ['knowledge', 'query', '--top-k', '5', '--rerank', 'off', '--output-format', 'json', '--', 'why did we drop the cancel button?'],
  })
  // The question's words as typed, one space between them; a dash-led one stays the question, never a flag.
  expect(planApogee('  knowledge   cancel    button ')).toEqual(planApogee('knowledge cancel button'))
  expect(planApogee('knowledge --rerank on')).toEqual({
    kind: 'read',
    read: 'knowledge',
    question: '--rerank on',
    args: ['knowledge', 'query', '--top-k', '5', '--rerank', 'off', '--output-format', 'json', '--', '--rerank on'],
  })
})

test('knowledge with no question is refused with its usage, and runs nothing', () => {
  for (const words of ['knowledge', '  knowledge  ']) {
    expect(planApogee(words)).toEqual({ kind: 'refused', reason: 'knowledge takes a question: /apogee knowledge <question>' })
  }
})
