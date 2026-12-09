# Documentation router

The documentation is split **by kind, then by platform**, so each kind of document sits in one place (the change of 2026-11-07, the user's call):

| Kind | Holds |
|---|---|
| [`assistant/`](assistant/README.md) | Contributor docs: how to work on each application. Start at its `CLAUDE.md`, then SPEC, ROADMAP, MILESTONES and DEVELOPER |
| [`backlog/`](backlog/README.md) | The work queue: each application's index (its `README.md`) and one document per pending item, written as a ticket ([Document format](backlog/cli/README.md#document-format)). Its own `README.md` is the **overview**: the release in progress across every product, kept true in the same pass as any index ([Keeping this page true](backlog/README.md#keeping-this-page-true)) |
| [`adrs/`](adrs/README.md) | The architecture decision records, dated and append-only |
| [`reference/`](reference/README.md) | Integrator-facing contracts |

Inside each kind, one folder per platform:

| Working on | Code | Start at | Backlog | ADRs |
|---|---|---|---|---|
| **The CLI**: the harness itself (commands, backends, the TUI, `serve`, machine mode) | `lib/src/cli/` | [`assistant/cli/CLAUDE.md`](assistant/cli/CLAUDE.md) | [`backlog/cli/`](backlog/cli/README.md) | [`adrs/cli/`](adrs/cli/README.md) |
| **The Apple apps**: macOS, iPadOS and iOS, one Swift codebase that drives the CLI | `lib/src/darwin/` | [`assistant/darwin/CLAUDE.md`](assistant/darwin/CLAUDE.md) | [`backlog/darwin/`](backlog/darwin/README.md) (an item for one OS sits in `macos/`, `ipados/` or `ios/`) | [`adrs/darwin/`](adrs/darwin/README.md) |
| **Every GUI app**: what binds all of them, whatever the language: the GUI spec, the four layers, the parity table | - | [`assistant/gui/SPEC.md`](assistant/gui/SPEC.md) | - | [`adrs/gui/`](adrs/gui/README.md) |
| **The mod**: the Claude plugin, driving the same binary | `lib/src/mod/` | [`assistant/mod/CLAUDE.md`](assistant/mod/CLAUDE.md) | [`backlog/mod/`](backlog/mod/README.md) | [`adrs/mod/`](adrs/mod/README.md) |
| **The design**: the prototype every GUI app is built from, its screens drawn before any app builds them | `lib/design/` | [`assistant/design/CLAUDE.md`](assistant/design/CLAUDE.md) | [`backlog/design/`](backlog/design/README.md) | [`adrs/design/`](adrs/design/README.md) |
| **Linux** and **Windows** apps: not built yet | `lib/src/linux/` · `windows/` | - | `backlog/unix/`, `backlog/windows/` | - |

Facts that cross the boundary:

- **Every other application is a client of the CLI.** The GUI drives it over the stdio machine mode and the mod over its JSON documents, machine mode and the MCP server — the contracts are [`reference/cli/machine-mode.md`](reference/cli/machine-mode.md) and the 28h documents, pinned to the binary by the CLI's own conformance suites — and an outside app building on Apogee starts at the integrator-facing guide [`reference/cli/apps.md`](reference/cli/apps.md) (60d), whose every example `cli.apps_guide_conformance` runs; no client links the CLI or reimplements a capability it owns.
- **Development runs on the dev channel** (the user's call, 2026-10-31): the release `apogee` over `~/.apogee` and the installed app are the user's production install, changed only by what a release ships, so its updaters are tested for real. Every application's development build drives `apogee-dev` over `~/.apogee-dev` -- the rule is the CLI docs' [Development runs on the dev channel](assistant/cli/CLAUDE.md#development-runs-on-the-dev-channel).
- **Superpowers works inside the lifecycle** (the user's call, 2026-11-07): the repository enables the Superpowers skills, and the CLI docs' [Superpowers fits the docs-first lifecycle](assistant/cli/CLAUDE.md#superpowers-fits-the-docs-first-lifecycle) maps each one onto Apogee's steps for every application -- the backlog document is the spec, plans stay out of the repo, one commit per item, never a merge into `stable`.
- **Every backlog item is written as a ticket** (the user's call, 2026-11-21), in every queue: a Jira-style ticket in markdown, a field header restating its index row over a user story, the evidence, the acceptance criteria and tables for the files, the open questions and the decisions. The format is defined in two READMEs: the CLI's [Document format](backlog/cli/README.md#document-format) (key `CLI`) and the Apple apps' [Document format](backlog/darwin/README.md#document-format) (key `APP`), which the design (key `DSN`) and the mod (key `MOD`) follow. The rule is the CLI docs' [Where new work is written down](assistant/cli/CLAUDE.md#where-new-work-is-written-down).
- **Repo-wide process lives with the CLI docs for now.** Versioning, the release pipeline, CI and the working process are recorded in [`assistant/cli/CLAUDE.md`](assistant/cli/CLAUDE.md); the other homes state their own deltas rather than repeating them. If a genuinely shared home is ever carved out, it lands beside the application directories here.
- **The backlog overview spans every product** (the user's call, 2026-11-14). [`backlog/README.md`](backlog/README.md) shows what is being built now and the release in progress across all the queues, each item linked to its document, with **The build order**: one table of every item of the release in progress, across every product, sorted into steps by what must be done first, plus maintenance and one line per track for later releases. Each product's index stays the authority on its rows. Any change to an index (an item added, shipped, moved, split or re-gated, or a release shipped) changes the overview in the same pass, as its [Keeping this page true](backlog/README.md#keeping-this-page-true) section lists.
