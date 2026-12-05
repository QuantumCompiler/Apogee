# CLI-65b · `models status` states its roles as data

| Field | Value |
|---|---|
| **Type** | ✨ Feature |
| **Project** | CLI |
| **Status** | 🟢 Ready |
| **Fix version** | v0.2.4 |
| **Component** | `models status`, with `mcp serve`'s `models_status` read and the admin plane's `roles` |
| **Labels** | `browser-ui` `json-reads` `model-roles` |
| **Epic** | Track 65 · the browser UI's CLI siblings |
| **Blocked by** | — |
| **Blocks** | — |
| **Reporter** | The mod's browser-UI spike (2026-12-05, the user's request) |
| **Created** | 2026-12-05 |

---

## Summary

`apogee models status --output-format json` is the text view cut at its colons: each role's value is a display string such as `clerk   (via models.default)` or `(unset -- no models.default configured)`. A screen has to parse prose to know which backend a role runs on and why. This item adds a `roles` array beside today's `fields`, each role's backend, where it came from and whether it is configured, from the one resolver, closing the spike's wall **W10**.

## Description

### User story

**As** a front end that shows which model each of Apogee's roles uses (the mod's browser UI first),
**I want** `models status` to name each role's backend, the rung it resolved from and whether that backend is configured as fields,
**so that** the screen draws the roles without parsing the text view's spacing and parentheses.

### Background

The browser UI the mod's track 3 builds shows the roles section the pane shows today ([the mod's track 3](../../mod/README.md#v024)). The pane reads `fields` and prints each `value` as it is (`lib/src/mod/src/data/documents/models.ts:13-40`). A browser page that wants a link to the backend, a badge for "inherited from the default" or an empty state for "unset" has nothing to key on. The admin plane already has the structured view (`GET /v1/admin/backends`' `roles`, each `{backend, from}`), built by `role_view`; the CLI read lacks it.

`fields` stays exactly as it is: the Mac app and the mod read it today (Evidence 4).

### Evidence

Measured, not guessed (2026-12-05, sandboxed probe): branch build `apogee 0.2.3 (417943c7, 2026-11-30)`, a scratch `APOGEE_HOME`, mock backends only. Sources read at `d73032cc`.

1. **W10 — the roles are display text.** On the fresh home, `apogee models status --output-format json` printed `{"fields":[{"field":"chat","value":"(unset -- no models.default configured)"},{"field":"embedding","value":"(unset -- no models.default configured)"},{"field":"extraction","value":"(unset -- no models.default configured)"},{"field":"vision","value":"(unset -- the chat's own backend)"},{"field":"transcription","value":"(unset -- the chat's own backend)"},{"field":"utility","value":"(unset -- the chat's own backend)"}]}`. With a `clerk` backend set as `models.default`, the values became `"clerk"` (chat) and `"clerk   (via models.default)"` (embedding, extraction), three spaces before the parenthesis. Each read took about 30 ms.
2. **Root cause.** `role_status` (`presentation/cli/models.cpp:2338-2478`) writes text: a label, the key, then annotations in order: `(via models.default)` (`:2382-2384`), `(via suite <name>)` (`:2385-2387`), `[not configured]` (`:2393-2394`), the MLX vision and audio probes (`:2395-2422`), a llamacpp model's memory (`:2423-2447`) and the suite's pins (`:2449-2462`). `role_status_document` (`:2487-2498`) turns that text into `fields` with `render_record_document` (`:1153`), the generic `label: value` splitter (28h), and adds only the suite's typed `footprint` (M31).
3. **The structured view already exists on the admin plane.** `role_view` (`presentation/httpserver/admin_config.cpp:54-81`) asks the same resolver (`harness::resolve_backend`) and answers `{"backend": key, "from": "nothing"|"override"|"entry"|"suite"|"role_pointer"|"conversation"|"default"}`; `admin_list_backends` serves the six roles under `roles` (`:226-234`) keyed `default`, `default_embedding`, … .
4. **Who reads `fields` today.** The mod decodes `fields` as `{field, value}` (`lib/src/mod/src/data/documents/models.ts:13-40`); the Mac app reads `models status`'s record and its typed `footprint` (`lib/src/darwin/source/business/reads/Models.swift:386-410`); the documented shape is `{"fields":[{"field":"chat","value":…},…]}` ([machine-mode.md](../../../reference/cli/machine-mode.md), the `models status` line under "Everything else is a CLI command"). So `fields` cannot change.
5. **Doors.** `models status` is read by the CLI (`models.cpp:2639-2672`), by `mcp serve`'s `models_status` read, which calls `role_status_document` and documents "byte for byte" (`presentation/cli/mcp_serve.cpp:309-333`), by the network door as a `Command` row (`presentation/cli/remote_parity.cpp:215`), and by the shell's Models view through the exec line. The admin plane has no `models status` route; its roles live in `GET /v1/admin/backends`.

## Acceptance criteria

- [ ] **Given** a sandbox home with no `models.default`, **when** `apogee models status --output-format json` runs, **then** `fields` is byte for byte today's, and a new `roles` array lists the six roles in today's order, each `{"role":"chat","backend":null,"from":"nothing","configured":false}`, the helpers `{"role":"vision","backend":null,"from":"conversation",…}` (the chat's own backend, said as data).
- [ ] **Given** `models.default` set to `clerk`, **when** the read runs, **then** chat is `{"role":"chat","backend":"clerk","from":"default","configured":true}` and embedding is `{"role":"embedding","backend":"clerk","from":"default","configured":true}`; a role pointer naming a backend the config lacks says `"configured":false`.
- [ ] **Given** an active suite, **when** the read runs, **then** a member's role says `"from":"suite"` and the document names `"suite":"<name>"`; `footprint` is unchanged.
- [ ] **Given** the same homes, **when** `mcp serve`'s `models_status` is called, **then** it answers the same document, byte for byte.
- [ ] **Given** the same homes and a loopback `serve`, **when** `GET /v1/admin/backends` is called, **then** each of its `roles` entries carries the same `backend` and `from` as the CLI's `roles` for that role (one function builds both), and its existing keys are unchanged.
- [ ] The text view of `models status` is byte for byte unchanged; the full suite is green on all five targets.

## Constraints

- **Older versions keep working** ([ADR 0006](../../../adrs/cli/backwards-compatibility.md)). `fields`, `footprint` and the text are unchanged; `roles` and `suite` are new keys. The admin route's `roles` object keeps its keys and values; any field it gains is additive.
- **One role resolver** (`cli.one_role_resolver`, cited at `models.cpp:2379-2381`). Each role's `backend` and `from` come from `harness::resolve_backend`'s `Resolution`, never a second reading of the chain. The text's annotations and the new fields read the same `Resolution`.
- **Parity** ([ADR 0002](../../../adrs/cli/mode-parity.md)). One builder for a role's view, shared by `models status` and `admin_list_backends`, so the CLI and the admin plane cannot disagree on a rung's word. `mcp serve`'s read stays the CLI's document byte for byte. The network door runs the command and needs nothing. The shell's place is unchanged: `models` is a View ([ADR 0010](../../../adrs/cli/the-shell-is-a-mode.md), `tui_parity.cpp`).
- **Machine-readable words are stable.** `from`'s values are `role_view`'s seven words as served today; a new rung adds a word, never renames one.
- **Probes stay out of the data unless asked.** The MLX vision and audio probes and the GGUF header reads are what make `models status` slow on a full store; `roles` names facts the resolver and the config already hold, and adds no probe.
- **The layers** ([ADR 0001](../../../adrs/cli/layer-enforcement.md), [ADR 0008](../../../adrs/cli/module-map.md)). The shared builder sits in Presentation's `operations/` (which `cli` and `httpserver` both link); no new module and no new link.

## Technical approach

Paths under `lib/src/cli/source/`.

| File | Change |
|---|---|
| `presentation/operations/read_views.h/.cpp` (or a new `operations/role_views.h/.cpp` beside it) | `role_view(config, role)` moves here from `httpserver/admin_config.cpp:54-81` unchanged, plus `role_entry(config, role, label)`: `{role, backend (null when the key is empty), from, configured}` (and `helper: true` for vision, transcription and utility, which run on the chat's backend when unnamed). |
| `presentation/httpserver/admin_config.cpp` (`:54-81`, `:226-234`) | Calls the moved `role_view`; its body is unchanged. |
| `presentation/cli/models.cpp` `role_status_document` (`:2487-2498`) | Adds `roles`: the six `role_entry`s in the text's order, from the same `Resolution`s `role_status` computes (passed out of it in `RoleStatus`, so the resolver runs once per role), and `suite` when one is active. `fields` and `footprint` unchanged. |
| `presentation/cli/models.cpp` `role_status` (`:2338-2478`) | Records each role's `Resolution` and whether its key is configured in `RoleStatus` beside `body`; the text it writes is unchanged. |
| `presentation/cli/models.h` (`:290`) | The document's comment names `roles` and `suite`. |

**The document**, a worked example (`models.default` is `clerk`, no suite):

```json
{"fields":[{"field":"chat","value":"clerk"},…],
 "roles":[{"role":"chat","backend":"clerk","from":"default","configured":true},
          {"role":"embedding","backend":"clerk","from":"default","configured":true},
          {"role":"extraction","backend":"clerk","from":"default","configured":true},
          {"role":"vision","backend":null,"from":"conversation","configured":false,"helper":true},
          {"role":"transcription","backend":null,"from":"conversation","configured":false,"helper":true},
          {"role":"utility","backend":null,"from":"conversation","configured":false,"helper":true}]}
```

The exact `from` for an unnamed helper is whatever `resolve_backend` answers for it today (the text tests `is_named(resolved.from)` at `models.cpp:2369`); the builder reports it, never a word of its own.

**Reference.**
- In-house precedents: `role_view` and `GET /v1/admin/backends`' `roles` (the shape this item gives the CLI); M31, which typed `footprint` beside the same record's text; 28h's shared read views (`operations/read_views.h:10-16`).
- Siblings: see Links.

**Docs when it ships:**
- [machine-mode.md](../../../reference/cli/machine-mode.md): `models status`'s document gains `roles` and `suite`, with the `from` words.
- [http-api.md](../../../reference/cli/http-api.md): `GET /v1/admin/backends`' `roles` names its CLI twin.

## Testing

Hermetic: a temporary `APOGEE_HOME`, mock backends, no model files read.

- **`tests/presentation/cli/models_test.cpp`** — `role_status_document` over four configs (nothing set; `models.default` only; a role pointer to a missing backend; an active suite): `fields` equal to today's (a golden of the spike's two documents), `roles` as above, the text unchanged.
- **`tests/presentation/operations/read_views_test.cpp`** — `role_entry` and `role_view` for every `ResolvedFrom`.
- **`tests/presentation/httpserver/admin_config_test.cpp`** — `GET /v1/admin/backends`' `roles` unchanged, and each entry's `backend` and `from` equal to the CLI's `roles` for that role over the same config.
- **`tests/presentation/cli/mcp_serve_test.cpp`** — `models_status` equals the CLI's document.
- **The one-resolver check** (`cli.one_role_resolver`) stays green.
- **Gate:** `lib/scripts/cicd.sh --test`, then `make -C lib/src/cli pr-ci`.

## Open questions

No **[user]** call blocks this item.

| Question | Status | Answer |
|---|---|---|
| What does a role entry hold? | `[default]` | `role`, `backend` (null when unset), `from` (`role_view`'s word), `configured` (the key names a config entry), and `helper: true` on the three helper roles. Not the memory figures or the MLX probe verdicts: they stay in `fields`' text and, where typed, in their own reads (`models info`, `footprint`). |
| Does `roles` replace `fields` some day? | `[default]` | Not in this item, and not without a dated revision: `fields` is read by the Mac app and the mod (Evidence 4). |
| Does the admin plane get a `models status` route? | `[default]` | No. Its twin is `GET /v1/admin/backends`' `roles`, which gains nothing but the shared builder; a route for the whole record is a later item if a remote screen needs it. |
| How does the browser UI draw a role? | `(consumed decision)` | Mod [3b](../../mod/v0.2.4/web-ui-at-parity.md) and design [2a](../../design/v0.2.4/browser-ui-screens.md); until this ships the page prints `fields`' values as the pane does. |

## Decision log

| Date | Decision | Whose call |
|---|---|---|
| 2026-12-05 | The spike's question and the user's calls (the mod's browser UI, its own `127.0.0.1` server driving `apogee` over pipes; [CLI SPEC](../../../assistant/cli/SPEC.md) → Principles, "Revised 2026-12-05"), as in [65a](../../../assistant/cli/MILESTONES.md#2026-12-05--empty-stores-are-documents-backlog-item-65a-an-empty-store-is-a-document)'s Decision log. | the user |
| 2026-12-05 | Placement: CLI 65b, v0.2.4, track 65, a sibling of mod 3b that gates nothing. | the user |
| 2026-12-05 | `roles` beside `fields`, from the admin plane's existing `role_view`, rather than a new shape: one word list for a rung across both doors. | the spike |

## Out of scope

- Changing `fields` or the text view.
- Typing the memory figures, the MLX probes or the suite's pins.
- A `models status` admin route.
- The browser UI's roles section (mod 3b).

## Links

- **Blocked by:** — · **Blocks:** —
- **Sibling:** mod [3b](../../mod/v0.2.4/web-ui-at-parity.md), the browser UI at parity, which draws the roles.
- **Relates to:**
  - [65a](../../../assistant/cli/MILESTONES.md#2026-12-05--empty-stores-are-documents-backlog-item-65a-an-empty-store-is-a-document), [65c](pipeline-events-file.md), [65d](promote-and-rollback-answer-in-json.md): the track's other CLI siblings.
  - design [2a](../../design/v0.2.4/browser-ui-screens.md): the models page drawn over this document.
