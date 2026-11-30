# CLI-M66 · `graph build` finds a listed tree however it is spelled

| Field | Value |
|---|---|
| **Type** | 🐞 Bug |
| **Project** | CLI |
| **Status** | 🟢 Ready |
| **Fix version** | Maintenance (any time) |
| **Component** | Code graph › `graph build <graph> --source` (`presentation/cli/graph.cpp`, `register_sources`) |
| **Labels** | `graph` `source-trees` `windows` |
| **Epic** | — (maintenance has no track) |
| **Blocked by** | — |
| **Blocks** | — |
| **Reporter** | v0.2.2's pull-request run ([#13](https://github.com/QuantumCompiler/Apogee/pull/13), 2026-11-29), its two Windows rows; then a probe on macOS the same day |
| **Created** | 2026-11-29 |

---

## Summary

`graph build <graph> --source <dir>` adds a tree unless the graph's entry already lists it. It decides that by comparing the given folder's normal form with the config's text, byte for byte. The normal form is absolute, lexically normal, `/`-separated, with no trailing separator. A tree the person wrote by hand in any other spelling is added a second time: a trailing `/`, a `.` or a `..`, and on Windows the natural backslashes. The rule that a graph's trees need distinct names then refuses the command, though it names one folder. This item matches a listed tree by its normal form and by the folder itself, so the line runs and the config keeps the person's spelling.

## Description

### User story

**As** someone whose graph's source trees are written in the config by hand, or on Windows with backslashes, **I want** `graph build <graph> --source <the same folder>` to find the tree already listed, **so that** adding a language, a listing or a rebuild to a graph never fails because a folder I named is spelled differently from how the CLI would spell it.

### Steps to reproduce

On macOS (2026-11-29, the build-tree binary at 2aa9f1b6, a scratch `HOME` and `APOGEE_HOME`, `env -i`, stdin `/dev/null`):
1. `apogee config init`, then `apogee graph build shop --source <scratch>/project -q`. The config records `"sources": ["<scratch>/project"]`.
2. Edit that string to `<scratch>/project/`.
3. Run `apogee graph build shop --source <scratch>/project -q` again.
4. Repeat steps 2 and 3 with `<scratch>/./project`, then `<scratch>/home/../project`.

On Windows (the PR's run, 46298654786): the test home's config listed `shop`'s tree as `project.string()`, that is `D:\a\…\project`. Then `graph build --source D:\a\…\project --mcp-serve update -q shop` ran (`complete_sources_test.cpp`, "graph build --mcp-serve offers update only where the verb lists it").

### Actual result

For each spelling, and on both Windows rows:

```
apogee graph: two source trees are both named 'project' -- a graph's trees need distinct directory names
```

The exit code is 1, and nothing is built or written. `apogee graph stats shop` and `apogee graph update shop` read the same entry and run, exit 0.

### Expected result

The tree is found as listed: nothing is added, the build runs, and the exit code is 0. With nothing else asked, the config's bytes are unchanged. A `--lang` or a `--mcp-serve` on the line is written as today, and the tree's spelling is kept as the person wrote it.

### Background

[27k](../../../assistant/cli/MILESTONES.md#2026-10-05--code-graph-extraction-backlog-item-27k-tree-sitter-into-the-one-graph-layer-model-free-end-to-end) (2026-10-05) gave a named graph its `sources:`, absolute paths each labelled by its folder's name. Every row a tree yields is recorded under that label, so two trees in one graph must have distinct names. `graph build <graph> --source` adds trees to an existing graph's entry. `config add-graph` and the HTTP twin `PUT /v1/admin/graphs/{name}` each write a whole entry, normalizing each tree as they write it. The merge is the one place a written spelling meets a typed one.

The fix for the PR's run (commit 371635ca) made the test's fixture write the tree as the CLI does (`project.generic_string()`), so the case passes on Windows today. Its **Not done** names this item.

### Evidence

1. **The probe** (2026-11-29, macOS, Steps to reproduce):

   | The config's spelling of the tree | `graph build shop --source <scratch>/project -q` | `graph update shop -q` |
   |---|---|---|
   | `<scratch>/project` (the CLI's own) | exit 0 | exit 0 |
   | `<scratch>/project/` | `two source trees are both named 'project'`, exit 1 | exit 0 |
   | `<scratch>/./project` | the same, exit 1 | exit 0 |
   | `<scratch>/home/../project` | the same, exit 1 | exit 0 |

2. **The run** (2026-11-29, PR #13, run 46298654786, `unit tests windows-x64` and `windows-arm64`): `complete_sources_test.cpp:1940` reported `code == 0` failing, with the words above. The config's tree was the native spelling, with `\`; the given folder was the same path.
3. **Root cause** (2026-11-29, read in `lib/src/cli/source/presentation/`):
   - `cli/graph.cpp:965-975`: each `--source` becomes `absolute_source_path(source)` and is added unless `std::ranges::find(entry.sources, absolute)` finds that exact string.
   - `operations/graph_sources.cpp:17-29`: `absolute_source_path` is `std::filesystem::absolute`, then `lexically_normal().generic_string()`, its trailing `/` stripped. That gives `/` on Windows, so a backslashed tree never matches there.
   - `operations/graph_members.cpp:126-137`: the label rule then sees two trees labelled `project` (`source_member_label` normalizes both spellings to the same folder name) and refuses.
4. **Blast radius:**
   - The merge in `register_sources` is the only site. `config add-graph` (`cli/config_cmd.cpp:1396-1400`) and the HTTP body (`httpserver/admin_graphs.cpp:119-126`) normalize what they write and merge nothing. The readers (`graph update`, `graph stats`, the build) never compare spellings.
   - It reaches every hand-written tree in a spelling other than the CLI's, on every platform. On Windows it reaches the commonest one: a JSONC config's `"D:\\work\\project"`, as a person writes a Windows path.
5. **What already works:**
   - Trees the CLI or the HTTP server wrote.
   - `graph update`, which re-parses the listed trees as spelled.
   - The label rule itself, which still refuses two different folders of one name. The bug is only that one folder counts as two.

## Acceptance criteria

- [ ] **Given** a graph whose entry spells its tree `<dir>/`, `<parent>/./<name>` or `<parent>/x/../<name>`, **when** `graph build <graph> --source <dir>` runs, **then** it exits 0, adds no tree, and leaves the config's bytes unchanged.
- [ ] **Given** Windows and an entry spelling the tree with `\`, **when** the same line runs, **then** the same holds. `complete_sources_test`'s fixture writes the tree as `project.string()` again, the native spelling, and the case passes on the Windows rows.
- [ ] **Given** such an entry, **when** the line adds `--lang python` or `--mcp-serve update`, **then** that one edit is written and the tree's spelling is kept.
- [ ] **Given** an entry listing `<a>/project`, **when** `--source <b>/project` names a different folder of the same name, **then** it is still refused in today's words.
- [ ] **Given** a case-insensitive filesystem (macOS's default APFS, NTFS) and an entry spelling the folder in another case, **when** the line names the folder, **then** it is found, by the folder itself.

## Constraints

- **The person's spelling is kept:** a tree found as listed is never rewritten, and an edit that changes nothing writes nothing.
- **One normal form:** the match reads `absolute_source_path`, the form every writer records, so the CLI and HTTP agree on what "the same tree" is.
- **The label rule is unchanged:** a graph's trees still need distinct names (27k), and only one folder in two spellings stops counting as two.
- **Any spelling the loader takes keeps loading** ([ADR 0006](../../../adrs/cli/backwards-compatibility.md)): nothing is migrated.

## Technical approach

Paths under `lib/src/cli/`.

| File | Change |
|---|---|
| `source/presentation/operations/graph_sources.h/.cpp` | `listed_source_tree(const std::vector<std::string>& listed, std::string_view absolute)`: the index of the listed tree that is that folder (its `absolute_source_path` equal to `absolute`, or, where both exist, `std::filesystem::equivalent`), or none |
| `source/presentation/cli/graph.cpp` | `register_sources`' merge asks `listed_source_tree` instead of comparing strings, so a found tree adds nothing |
| `tests/presentation/operations/graph_sources_test.cpp` | The match over the spellings |
| `tests/presentation/cli/graph_test.cpp` | The verb over a hand-spelled entry |
| `tests/presentation/cli/complete_sources_test.cpp` | The fixture's tree written natively again (`project.string()`) |

The normal form is tried first, so a tree that is not there yet, or is gone, still matches by spelling. `equivalent` follows a link, so a tree listed through a link to the given folder is that folder. It is asked only when both paths exist, and an error from it counts as no match.

**Reference.** `admin_graphs.cpp`'s normalization ("so the two surfaces write the same bytes") is the form this reads. CLI-M54 (rename and get find an entry by its folded name) is the precedent of matching an entry as the loader means it, not as it is spelled.

**Docs when it ships:** MILESTONES, the item's entry. http-api.md's source-tree paragraph needs no change: the HTTP twin writes whole entries.

## Testing

Hermetic: a scratch home, a two-file project, no model.

- **`graph_sources_test`** (`[M66]`):
  - `listed_source_tree` finds `<dir>` listed as `<dir>/`, `<dir>/.`, `<parent>/./<name>`, `<parent>/x/../<name>`, and on Windows with `\`;
  - it finds a link to the folder;
  - it does not find another folder of the same name, nor a path that does not exist spelled differently.
- **`graph_test`** (`[M66]`, the regression fixture): the probe's three spellings, each `graph build shop --source <dir> -q`, exit 0, with the config's bytes compared before and after; one with `--mcp-serve update`, only the listing line changing; another folder named `project`, still refused in today's words.
- **`complete_sources_test`:** the fixture back to the native spelling, so its Windows run is this bug's own reproduction.
- **Gate:** `lib/scripts/cicd.sh --app cli --test`, then the pull request's Windows rows.

## Open questions

| Question | Status | Answer |
|---|---|---|
| Is a listed tree matched by the folder itself (`std::filesystem::equivalent`) as well as by spelling? | `[default]` | Yes, after the normal form, and only where both paths exist. It covers another case on a case-insensitive filesystem and a link to the same folder. A tree that is missing falls back to the spelling alone, so the match never needs the disk. |
| Is a found tree rewritten to the CLI's spelling? | `[default]` | No: the config is the person's file, and an edit that changes nothing writes nothing. |
| Does a hand-written entry that lists one folder twice, in two spellings, become one tree? | `[default]` | No, it stays refused at validation as two trees of one name. That is the entry's own contradiction, said honestly, and out of scope here. |

## Decision log

| Date | Decision | Whose call |
|---|---|---|
| 2026-11-29 | Diagnosed: `register_sources` compares the normal form with the config's text byte for byte; reproduced on macOS with three spellings, and on Windows by the run | the investigation |
| 2026-11-29 | Its own item, apart from CLI-M65: a different seam (the graph's tree merge, not the scaffold's paths) and not Windows-only | the investigation |
| 2026-11-29 | Specced as a CLI Maintenance item, M66 | the user ("Do this task here", from the card that named the CLI's Maintenance queue) |

## Out of scope

- A hand-written entry listing one folder twice (Open questions).
- Rewriting existing configs into the normal form.
- `config add-graph` and the HTTP twin, which write whole entries.

## Links

- **Blocked by:** — · **Blocks:** —
- **Sibling:** [CLI-M65](../../../assistant/cli/MILESTONES.md#2026-11-29--a-windows-scaffold-fits-its-paths-before-any-file-maintenance-item-m65-a-windows-scaffold-fits-its-paths-before-any-file), the other path finding from the same run (shipped 2026-11-29).
- **Follows from:** [v0.2.2's pull-request run](../../../assistant/cli/MILESTONES.md#2026-11-29--v022s-pull-request-run-one-rendering-fix-and-the-tests-held-to-every-build) (commit 371635ca), its **Not done**.
- **Relates to:** [27k](../../../assistant/cli/MILESTONES.md#2026-10-05--code-graph-extraction-backlog-item-27k-tree-sitter-into-the-one-graph-layer-model-free-end-to-end), the source trees and their labels.
