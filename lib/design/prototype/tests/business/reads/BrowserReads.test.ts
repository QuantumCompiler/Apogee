import graphList from '../../../fixtures/business/reads/graph-list-handmade.json?raw'
import graphNone from '../../../fixtures/business/reads/graph-list-none.json?raw'
import rolesFresh from '../../../fixtures/business/reads/models-status-fresh.json?raw'
import rolesOlder from '../../../fixtures/business/reads/models-status-older-handmade.json?raw'
import roles from '../../../fixtures/business/reads/models-status-roles.json?raw'
import versionDev from '../../../fixtures/business/reads/version-dev-handmade.txt?raw'
import versionOlder from '../../../fixtures/business/reads/version-older-handmade.txt?raw'
import { describe, expect, test } from 'vitest'
import { GraphListEntry } from '../../../source/business/reads/Graph'
import { RoleEntry } from '../../../source/business/reads/Models'
import { refusedWordsExits, VersionLine } from '../../../source/business/reads/Version'
import { ReadDocument } from '../../../source/data/protocol/ReadDocument'

const doc = (text: string): ReadDocument => {
  const read = ReadDocument.from(text)
  if (!read) throw new Error('not a document')
  return read
}

describe("the browser page's reads (design 2a)", () => {
  test('graph list: each graph with its kind, size and last build; none on a fresh home', () => {
    expect(GraphListEntry.list(doc(graphList))).toEqual([{ name: 'ingest', kind: 'named', built: true, nodes: 60, edges: 82, lastBuild: '2026-12-08T05:59:36Z', sources: ['/Users/someone/code/ingest'], collections: [] }])
    expect(GraphListEntry.list(doc(graphNone))).toEqual([])
  })

  test("models status' roles as data (65b): the backend, its rung and whether it is configured; none resolved on a fresh home; undefined before 0.2.4", () => {
    const listed = RoleEntry.list(doc(roles))
    expect(listed?.map((role) => [role.role, role.backend, role.from, role.configured, role.helper])).toEqual([
      ['chat', 'clerk', 'default', true, false],
      ['embedding', 'clerk', 'default', true, false],
      ['extraction', 'clerk', 'default', true, false],
      ['vision', 'clerk', 'default', true, true],
      ['transcription', 'clerk', 'default', true, true],
      ['utility', 'clerk', 'default', true, true],
    ])
    expect(RoleEntry.list(doc(rolesFresh))?.every((role) => role.backend === undefined && role.from === 'nothing')).toBe(true)
    expect(RoleEntry.list(doc(rolesOlder))).toBeUndefined()
  })

  test('version: the release, its build and the channel line; an older binary compared by its release', () => {
    expect(VersionLine.of(versionDev)).toEqual({ version: '0.2.4', build: '1ddeb899, 2026-12-08, macos-arm64', channel: 'dev' })
    expect(VersionLine.of(versionOlder)?.version).toBe('0.2.1')
    expect(VersionLine.of('apogee 0.1.0')).toEqual({ version: '0.1.0', build: '', channel: undefined })
    expect(VersionLine.of('not apogee')).toBeUndefined()
    expect(VersionLine.olderThan('0.2.1', '0.2.2')).toBe(true)
    expect(VersionLine.olderThan('0.2.4', '0.2.4')).toBe(false)
    expect(VersionLine.olderThan('0.10.0', '0.2.4')).toBe(false)
    expect(refusedWordsExits).toEqual([106, 109])
  })
})
