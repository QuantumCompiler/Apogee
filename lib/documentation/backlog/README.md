# Backlog

**The work queue lives in Jira, not in this repository** (the user's call, 2026-12-10). Every pending item of every product (the CLI, the Apple apps, the mod, the design) is an issue in the Jira space **APG** at [quantumcompiler.atlassian.net](https://quantumcompiler.atlassian.net/jira/software/projects/APG/boards). The markdown tickets, the per-product indexes and the release overview that used to live in this directory were migrated there on 2026-12-09 and deleted on 2026-12-10. This page is all that remains here: how an agent reads and changes the queue.

Jira is the **only authority** on what is pending, what is ready, what blocks what, what is being built and in what order. Nothing in the repository restates it: [ROADMAP.md](../assistant/cli/ROADMAP.md) tells each release's story and [MILESTONES.md](../assistant/cli/MILESTONES.md) records what shipped, and both name a pending item by its Jira key. Never answer "what is next?" from a document; ask Jira.

## Reaching the queue

Use the **Atlassian MCP server** (tools named `mcp__atlassian__*`), with `cloudId` `quantumcompiler.atlassian.net` and the project key `APG`.

| To do this | Call |
|---|---|
| Find issues | `searchJiraIssuesUsingJql` |
| Read one issue (description, links, attachments) | `getJiraIssue` |
| Create an issue | `createJiraIssue` |
| Change fields (description, labels, parent, summary) | `editJiraIssue` |
| Change status | `transitionJiraIssue` |
| Comment | `addOrEditJiraIssueComment` |
| Anything else (issue links, rank, attachments, deletes) | `discover`, then the `execute*` tool it names |

If the server is missing or its calls fail for authorization, **stop and tell the user** (it is re-authorized with `/mcp`). Never fall back on a document, a memory or git history to decide what to build.

## How the queue is shaped

| In Jira | Means |
|---|---|
| **Epic** | One of two kinds (the user's call, 2026-12-10). **A release**, titled by its version and nothing else (`v0.2.6`): all the feature work planned for that version, across every product; its description tells the release's story (its themes, where each came from, what was measured, how it split). **A product's maintenance**, titled `Maintenance: CLI`, `Maintenance: App`, `Maintenance: Mod` or `Maintenance: Design`: bugs and upkeep that belong to no release. A maintenance epic is standing: it never moves to Done. The four are APG-22 (CLI), APG-36 (App), APG-37 (Mod) and APG-38 (Design). |
| **Story**, **Task**, **Bug** under an epic | One item, sized for one focused session. Story for a new capability, Task for upkeep with no user-visible change, Bug for behaviour that is wrong today. Feature work sits under its release's epic; a bug or upkeep sits under its product's maintenance epic (one that touches two products sits under the one that owns the fix and carries both `queue-` labels). |
| **Subtask** | One piece of an item that was split (see `split-first`). |
| **Status** | `To Do` (pending), `In Progress` (a session is building it), `Done` (shipped, or cancelled when it also carries `cancelled`). |
| **"Blocks" link** | The gate. `A blocks B` means B cannot start until A is Done. Gates name only pending work, never a cycle. |
| **Rank** | The build order. Higher on the backlog builds first. |
| **Key** | `APG-<n>` is an item's identity, everywhere: in commits, ROADMAP, MILESTONES and other tickets. |
| **Summary** | The plain title, nothing in front of it: no id, no track number, no product prefix (the user's call, 2026-12-10). The product is the `queue-` label. |
| **Assignee** | The user, on every issue and epic (the user's call, 2026-12-10). A new issue is assigned to them when it is created; the assignee says who owns the work, not which session is building it (that is `In Progress`). |

Labels carry what the space's fields do not:

| Label | Means |
|---|---|
| `queue-cli`, `queue-darwin`, `queue-mod`, `queue-design` | The product, and so which contributor docs bind the work (`lib/documentation/assistant/<app>/CLAUDE.md`). An item spanning two carries both. |
| `fix-v<x.y.z>` | The release the item is planned for, the same version as its epic's title, kept as a label so a release can be searched. An item under a maintenance epic carries none: it belongs to no release and can be taken any time. |
| `needs-decision` | The description's Open questions table holds a `[user]` question. The item cannot be built until the user answers it. |
| `split-first` | Too big for one session. It is groomed into Subtasks before anyone builds it; the label comes off when the Subtasks exist, and the item is Done when they all are. |
| `cancelled` | Closed without being built. A comment says why and whose call it was. |
| `backlog-<old-id>`, `epic-<queue>-track-<n>` | The id an item or track had in the markdown backlog (`backlog-cli-66h`, `epic-cli-track-66`). SPEC, ROADMAP and MILESTONES entries written before 2026-12-10 cite those ids; find one with `labels = backlog-cli-66h`. New issues do not get them. |
| `backlog-sync` | Left by the 2026-12-09 migration. Harmless. |

## What is ready for work

An item is **ready** when all of these hold: it is `To Do`; it is not an Epic; it carries neither `needs-decision` nor `split-first`; and every issue that blocks it is Done.

1. List the candidates in build order:

   ```
   project = APG AND issuetype != Epic AND statusCategory = "To Do" AND (labels is EMPTY OR labels not in (needs-decision, split-first)) ORDER BY Rank ASC
   ```

   Narrow it with `AND labels = queue-cli` (a product), `AND labels = "fix-v0.2.6"` (a release) or `AND parent = APG-2` (one epic).
2. For each candidate from the top, read its links (`getJiraIssue`, or ask the search for the `issuelinks` field). It is ready when no "is blocked by" link points at an issue that is not Done.
3. **The next item** is the first ready one. When the user names a release, a product or maintenance, it is the first ready one inside that.

Other questions:

| Question | JQL |
|---|---|
| What is being built now? | `project = APG AND status = "In Progress"` |
| What waits on the user? | `project = APG AND labels = needs-decision AND statusCategory != Done` |
| What must be groomed first? | `project = APG AND labels = split-first AND statusCategory != Done` |
| What is left in a release? | `project = APG AND labels = "fix-v0.2.6" AND statusCategory != Done ORDER BY Rank ASC` |
| What shipped in a release? | `project = APG AND labels = "fix-v0.2.5" AND statusCategory = Done` |
| The releases and maintenance queues | `project = APG AND issuetype = Epic AND statusCategory != Done` |
| A product's maintenance | `project = APG AND parent = <its maintenance epic> AND statusCategory != Done ORDER BY Rank ASC` |

## Lifecycle

1. **Discussed.** A feature is discussed in chat and gets a line in its product's ROADMAP.md (and a dated SPEC.md revision if it changes product shape).
2. **Specced.** It becomes a Jira issue under its release's epic, or its product's maintenance epic (a release with no epic yet gets one first, titled by its version), written in the [ticket format](#ticket-format), with its labels, its "Blocks" links and its rank. The ROADMAP line names the new key.
3. **Taken.** Before anything else, the session that takes it transitions it to `In Progress`, so no other session takes it. Then it confirms the Open questions with the user and builds, one item at a time. A session that stops without shipping moves it back to `To Do` and comments on what was left.
4. **Shipped.** The work is recorded in the product's MILESTONES.md. The issue gets a comment naming the milestone entry and the commit, then moves to `Done`. It is never deleted: Done issues are the record, and boards hide them. A release's epic moves to Done when the release ships; a maintenance epic never does.
5. **Cancelled.** Label `cancelled`, a comment with the reason and whose call it was, then `Done`.

Changes made while building go on the ticket, in the same pass: an answered question leaves the Open questions table and becomes a Decision-log row (and `needs-decision` comes off with the last `[user]` question); a new gate is a new "Blocks" link; a moved release is a changed parent epic and `fix-` label.

## Ticket format

Every description is laid out in Jira's **coloured panels** (the user's preference, 2026-12-10), so a reader finds the same thing in the same colour on every ticket:

| Panel | Jira's name | Holds |
|---|---|---|
| **Blue** | info | **Description**: what is wrong or missing and what this item delivers, then the user story (a Bug: steps to reproduce, actual result, expected result), then the background. |
| **Green** | success | **Acceptance criteria**: observable outcomes, **Given** … **when** … **then** …. |
| **Yellow** | warning | **Warnings and very important context**: the constraints (the repo invariants it touches, and its own), and anything that blocks the build. A ticket with a `[user]` question opens this panel by saying so. |
| **Purple** | note | **Notes**: out of scope, links (milestones, ADRs, related tickets), and where the ticket came from. |

Between the yellow and the purple panel sit the plain sections, with no panel, because they hold tables and a Jira panel cannot contain one: **Evidence** (measurements with their numbers, `file:line`, probe output; dated), **Technical approach** (a table of files and changes; a **Reference.** paragraph for precedents), **Testing**, **Open questions** (a table: Question | Status | Answer) and **Decision log** (a table: Date | Decision | Whose call; "the user", never a name). Jira's own fields carry the type, status, parent, release and gates, so the description does not restate them.

A description is written as **HTML** (`editJiraIssue` / `createJiraIssue` with `contentFormat: "html"`), because markdown cannot express a panel:

```html
<div data-type="panel-info"><h2>Description</h2><p>…</p><h3>User story</h3><p><strong>As</strong> …</p><h3>Background</h3><p>…</p></div>
<div data-type="panel-success"><h2>Acceptance criteria</h2><ul><li><strong>Given</strong> … <strong>when</strong> … <strong>then</strong> …</li></ul></div>
<div data-type="panel-warning"><h2>Constraints</h2><ul><li>…</li></ul></div>
<h2>Evidence</h2> … <h2>Technical approach</h2><table>…</table> <h2>Testing</h2> … <h2>Open questions</h2><table>…</table> <h2>Decision log</h2><table>…</table>
<div data-type="panel-note"><h2>Notes</h2><h3>Out of scope</h3><ul><li>…</li></ul><h3>Links</h3><ul><li>…</li></ul></div>
```

- **What a panel may hold**: paragraphs, headings, lists, code blocks (`<pre><code class="language-…">`). Never a table, a quote or another panel: close the panel, place the table, open the panel again.
- **Reading a ticket back** through the connector returns markdown with the panels flattened: each panel shows only as its heading (`## Description`, `## Acceptance criteria`, …), even though Jira still holds the colours. So a description is never patched in place. To change one, read it, make the change in that text, rebuild the **whole** description as HTML in the panel layout above, and send it with `contentFormat: "html"`; sending the markdown back would erase the panels. To check the panels took, read the issue with `expand: "renderedFields"`: the rendered description has one `<div class="panel"` per panel (blue `#deebff`, green `#e3fcef`, yellow `#fffae6`, purple `#eae6ff`).
- **Plain HTML only.** Jira refuses attributes it does not know (`<ol type="1">`, `id`, `style`, a `class` other than a code block's `language-…`): write bare tags.
- **An open question's Status** is `[user]` (a decision only the user can make: it blocks the build, and the issue carries `needs-decision`), `[default]` (the Answer is the recorded default: the builder takes it and logs it; the user may veto) or `(consumed decision)` (owned by another ticket, named by key).
- **Links to the repository** are full GitHub URLs on `stable` (`https://github.com/QuantumCompiler/Apogee/blob/stable/…`). A link to another ticket is a smart link, which shows its key, title and status live: `<a href="https://quantumcompiler.atlassian.net/browse/APG-8" data-card-appearance="inline"></a>`.
- **On real weights**, a criterion names the capability and the measure, not the models: it runs on [the model families](../assistant/cli/DEVELOPER.md#on-real-weights-the-model-families).
- **Long tickets.** A description that would pass about 30,000 characters keeps every panel and section but moves its Evidence into an attached markdown file, named in the Evidence section.
- **An Epic's description** uses the same colours. Blue: what the release is, its themes, and for each one when it was opened and from what (a spike, a report, the user's call), the headline measurements and how it split; a maintenance epic's says which product it serves. Green, a release only: done when every item under it is Done and the release is published. Yellow: what a reader must not miss (a cancelled or reversed decision, a decision waiting on the user; for a maintenance epic, that it never moves to Done). Purple: history and the list of items.
- **A comment** is plain text; panels are for descriptions.

## What stays in the repository

| Document | Holds |
|---|---|
| `assistant/<app>/SPEC.md` | What the product is, with dated revisions. |
| `assistant/<app>/ROADMAP.md` | Each release's story and its items by key; ideas not yet specced. |
| `assistant/<app>/MILESTONES.md` | What shipped, entry by entry. |
| `adrs/<app>/` | Decisions that bind the code. |

None of them carries a status, a gate or a build order.
