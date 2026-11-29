// The Claude Code plugin (lib/src/mod/claude-code/, the mod's 2a), checked
// hermetically: its manifest, its one registration and its skill, the dev
// variant beside them, and the repository's marketplace that serves it. The
// registration is held to what the binary itself says: a recorded `tools/list`
// of `apogee mcp serve --profile knowledge` and `mcp presets`' coding-host
// entry, both under recorded/ (capture.json says how they were taken). Every
// tool the skill names must be in that listing, so a renamed tool fails here.
// Reads only lib/src/mod/, the root's .claude-plugin/marketplace.json and
// lib/release/VERSION, each declared by `changed.sh mod`. Run by node (npm run
// test:node), never under `claude plugin test`.
import assert from 'node:assert/strict'
import { readFileSync, readdirSync } from 'node:fs'
import { basename, join, relative, resolve, sep } from 'node:path'
import { test } from 'node:test'

import { MOD_ROOT } from '../architecture/layering/tree.mjs'

const PLUGIN = join(MOD_ROOT, 'claude-code')
const DEV = join(PLUGIN, 'dev')
const REPO = resolve(MOD_ROOT, '..', '..', '..')
const RECORDED = join(MOD_ROOT, 'tests', 'claude-code', 'recorded')

const readText = path => readFileSync(path, 'utf8')
const readJson = path => JSON.parse(readText(path))

/** The release this branch ships: lib/release/VERSION's one line. */
const VERSION = readText(join(REPO, 'lib', 'release', 'VERSION')).trim()

/** How the recordings were taken: the binary, the argv and the requests on its stdin. */
const CAPTURE = readJson(join(RECORDED, 'capture.json'))

/** A recorded stdout of `apogee mcp serve`: the initialize result and the tools/list result. */
function served(name) {
  const frames = readText(join(RECORDED, name))
    .split('\n')
    .filter(line => line !== '')
    .map(line => JSON.parse(line))
  assert.equal(frames.length, 2, `${name}: two replies, initialize and tools/list`)
  assert.deepEqual(
    frames.map(frame => frame.id),
    [1, 2],
  )

  return { initialize: frames[0].result, tools: frames[1].result.tools }
}

/** No config: what every person's server lists, whatever they set up. */
const BARE = served('serve-knowledge.jsonl')
/** complete, graph_update and collection_refresh offered: everything the profile can list. */
const OFFERED = served('serve-knowledge-offered.jsonl')
const SERVED_NAMES = new Set(OFFERED.tools.map(tool => tool.name))

/** The 8 tools a coding host has of its own, which the knowledge profile leaves out (CLI 58c). */
const HOST_TOOLS = ['read_file', 'list_directory', 'search_files', 'grep_files', 'git_status', 'git_log', 'git_diff', 'git_show']

/** Every file under `folder`, by its '/'-separated path from it; Finder's .DS_Store is no file of the plugin's. */
function filesOf(folder) {
  const found = []
  const walk = at => {
    for (const entry of readdirSync(at, { withFileTypes: true })) {
      const path = join(at, entry.name)
      if (entry.isDirectory()) walk(path)
      else if (entry.name !== '.DS_Store') found.push(relative(folder, path).split(sep).join('/'))
    }
  }
  walk(folder)

  return found.sort()
}

/** A SKILL.md: its frontmatter's fields and its body. */
function skillOf(path) {
  const text = readText(path)
  const match = /^---\n([\s\S]*?)\n---\n([\s\S]*)$/.exec(text)
  assert.ok(match, `${path} opens with a frontmatter block`)
  const fields = Object.fromEntries(
    match[1]
      .split('\n')
      .map(line => /^([a-z-]+):\s*(.*)$/.exec(line))
      .filter(Boolean)
      .map(([, key, value]) => [key, value]),
  )

  return { text, fields, body: match[2] }
}

const SKILL_PATH = join(PLUGIN, 'skills', 'apogee', 'SKILL.md')

/** Every `code span` of a text. */
const spansOf = text => [...text.matchAll(/`([^`\n]+)`/g)].map(match => match[1])

/** Every snake_case word of a text outside its code spans: a tool named without backticks. */
const snakeWordsOf = text => [...text.replace(/`[^`\n]+`/g, ' ').matchAll(/\b[a-z][a-z0-9]*(?:_[a-z0-9]+)+\b/g)].map(match => match[0])

/** The lines under the `## <heading>` of a markdown body, up to the next `## `. */
function sectionOf(body, heading) {
  const lines = body.split('\n')
  const start = lines.indexOf(`## ${heading}`)
  assert.notEqual(start, -1, `the skill has a section headed "## ${heading}"`)
  const rest = lines.slice(start + 1)
  const end = rest.findIndex(line => line.startsWith('## '))

  return (end === -1 ? rest : rest.slice(0, end)).join('\n')
}

test('the plugin is static files: a manifest, one registration and one skill, and the dev variant beside them', () => {
  assert.deepEqual(filesOf(PLUGIN), [
    '.claude-plugin/plugin.json',
    '.mcp.json',
    'dev/.claude-plugin/marketplace.json',
    'dev/.claude-plugin/plugin.json',
    'dev/.mcp.json',
    'dev/skills/apogee/SKILL.md',
    'skills/apogee/SKILL.md',
  ])
})

test("the manifest names apogee at the release's version, and declares no hooks, commands or servers of its own", () => {
  const manifest = readJson(join(PLUGIN, '.claude-plugin', 'plugin.json'))
  assert.equal(manifest.name, 'apogee')
  assert.equal(manifest.version, VERSION)
  assert.equal(typeof manifest.description, 'string')
  assert.ok(manifest.description.length > 0)
  assert.deepEqual(manifest.author, { name: 'QuantumCompiler' })
  assert.equal(manifest.license, 'MIT')
  // The registration is .mcp.json alone, the skill skills/ alone: no hooks, no
  // slash commands, no status line, no options, no engine floor.
  for (const key of ['hooks', 'commands', 'agents', 'mcpServers', 'lspServers', 'outputStyles', 'skills', 'userConfig', 'engines', 'types', 'statusLine']) {
    assert.ok(!(key in manifest), `plugin.json declares ${key}`)
  }
})

test("the registration is the coding host's entry: apogee mcp serve --profile knowledge, the binary on PATH", () => {
  const registration = readJson(join(PLUGIN, '.mcp.json'))
  assert.deepEqual(Object.keys(registration), ['mcpServers'])
  assert.deepEqual(Object.keys(registration.mcpServers), ['apogee'])
  const server = registration.mcpServers.apogee
  assert.deepEqual(Object.keys(server).sort(), ['args', 'command'])
  assert.equal(server.command, 'apogee')
  // The argv the listing below was recorded with: a real invocation of the binary.
  assert.deepEqual(server.args, CAPTURE.argv)
  assert.deepEqual(server.args, ['mcp', 'serve', '--profile', 'knowledge'])
  // And the entry `apogee mcp presets` prints for a coding host (`self`'s
  // coding_host_entry, CLI 58c): its name and argv exactly, its command the
  // binary's own path, which the plugin leaves to PATH.
  const self = readJson(join(RECORDED, 'presets-self.json'))
  assert.equal(self.name, 'self')
  assert.deepEqual(Object.keys(registration.mcpServers), [self.coding_host_entry.name])
  assert.deepEqual(server.args, self.coding_host_entry.server.args)
  assert.equal(server.command, basename(self.coding_host_entry.server.command))
  assert.deepEqual(self.coding_host_entry.server.args, [...self.host_entry.server.args, '--profile', 'knowledge'])
})

test("the recorded listing is the knowledge profile's: Apogee's own reads, none of the host's file and git tools", () => {
  assert.equal(BARE.initialize.serverInfo.name, 'apogee-tools')
  assert.equal(typeof BARE.initialize.instructions, 'string')
  assert.ok(BARE.initialize.instructions.length > 0, 'the server introduces itself (CLI 58a): the skill leaves the inventory to it')
  const bare = BARE.tools.map(tool => tool.name)
  assert.equal(bare.length, 20)
  for (const tool of BARE.tools) assert.equal(tool.annotations?.readOnlyHint, true, `${tool.name} is read-only`)
  const offered = OFFERED.tools.map(tool => tool.name)
  assert.deepEqual(offered, [...bare, 'complete', 'graph_update', 'collection_refresh'])
  for (const name of HOST_TOOLS) assert.ok(!SERVED_NAMES.has(name), `${name} is the host's own and the profile leaves it out`)
})

test('the skill is apogee, and names only tools the server serves', () => {
  const skill = skillOf(SKILL_PATH)
  assert.equal(skill.fields.name, 'apogee')
  assert.ok(skill.fields.description?.length > 0, 'the skill says when it applies')
  assert.ok(skill.fields.description.length <= 1024, 'a description Claude Code reads whole')
  // Every code span is a served tool, or the server's own name.
  for (const span of spansOf(skill.text)) {
    assert.ok(SERVED_NAMES.has(span) || span === 'apogee', `the skill names \`${span}\`, which the server does not serve`)
  }
  // And so is every tool-like word written without backticks.
  for (const word of snakeWordsOf(skill.text)) {
    assert.ok(SERVED_NAMES.has(word), `the skill names ${word}, which the server does not serve`)
  }
  // The situations the item lists, each with its tools.
  const named = new Set(spansOf(skill.body))
  for (const tool of ['search_documents', 'knowledge_query', 'graph_query', 'graph_path', 'graph_explain', 'models_status', 'complete', 'graph_update', 'collection_refresh']) {
    assert.ok(named.has(tool), `the skill names \`${tool}\``)
  }
})

test('a tool the server lists only where the config offers it is named only under the skill\'s "only where offered"', () => {
  const skill = skillOf(SKILL_PATH)
  const bare = new Set(BARE.tools.map(tool => tool.name))
  const offeredOnly = [...SERVED_NAMES].filter(name => !bare.has(name))
  assert.deepEqual(offeredOnly, ['complete', 'graph_update', 'collection_refresh'])
  const conditional = sectionOf(skill.body, 'Only where the server offers them')
  const elsewhere = skill.body.replace(conditional, '')
  for (const name of offeredOnly) {
    assert.ok(spansOf(conditional).includes(name), `\`${name}\` is under "Only where the server offers them"`)
    assert.ok(!spansOf(elsewhere).includes(name), `\`${name}\` is named outside "Only where the server offers them"`)
    assert.ok(!skill.fields.description.includes(name), `the description names ${name}, which not every server offers`)
  }
})

test('the dev variant is the same plugin, driving apogee-dev, served from a marketplace of its own', () => {
  const release = readJson(join(PLUGIN, '.claude-plugin', 'plugin.json'))
  const dev = readJson(join(DEV, '.claude-plugin', 'plugin.json'))
  assert.deepEqual({ ...dev, description: undefined }, { ...release, description: undefined })
  assert.match(dev.description, /apogee-dev/)
  const registration = readJson(join(PLUGIN, '.mcp.json'))
  const devRegistration = readJson(join(DEV, '.mcp.json'))
  assert.deepEqual(devRegistration, { mcpServers: { apogee: { ...registration.mcpServers.apogee, command: 'apogee-dev' } } })
  assert.equal(readText(join(DEV, 'skills', 'apogee', 'SKILL.md')), readText(SKILL_PATH), 'the dev skill is the release skill, byte for byte')
  const market = readJson(join(DEV, '.claude-plugin', 'marketplace.json'))
  assert.equal(market.name, 'apogee-dev')
  assert.deepEqual(
    market.plugins.map(plugin => [plugin.name, plugin.source, plugin.description]),
    [['apogee', './', dev.description]],
  )
})

test("the repository's marketplace serves the release plugin alone, installed as apogee@apogee", () => {
  const market = readJson(join(REPO, '.claude-plugin', 'marketplace.json'))
  assert.equal(market.name, 'apogee')
  assert.deepEqual(market.owner, { name: 'QuantumCompiler' })
  assert.equal(typeof market.description, 'string')
  assert.equal(market.plugins.length, 1)
  const [entry] = market.plugins
  assert.equal(entry.name, 'apogee')
  assert.equal(entry.source, './lib/src/mod/claude-code')
  assert.equal(resolve(REPO, entry.source), PLUGIN)
  const manifest = readJson(join(PLUGIN, '.claude-plugin', 'plugin.json'))
  assert.equal(manifest.name, entry.name)
  assert.equal(entry.description, manifest.description, "the listing says what the plugin's manifest says")
  assert.equal(`${entry.name}@${market.name}`, 'apogee@apogee')
  // The manifest's version is the one: an entry states none, and overrides nothing.
  for (const key of ['version', 'strict', 'mcpServers', 'commands', 'agents', 'hooks', 'skills']) {
    assert.ok(!(key in entry), `the marketplace entry declares ${key}`)
  }
})
