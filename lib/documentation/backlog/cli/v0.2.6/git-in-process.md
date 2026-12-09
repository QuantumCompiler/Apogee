# CLI-66e · git read in-process by Apogee's own reader

| Field | Value |
|---|---|
| **Type** | ✨ Feature |
| **Project** | CLI |
| **Status** | 🔒 Blocked on 66h |
| **Fix version** | v0.2.6 |
| **Component** | The git toolset (`git_status`, `git_log`, `git_diff`, `git_show` and the review fetch), the folder listing's ignore rules, the shell's ref and remote completions, `check`'s git rows, and a new Data-layer repository reader |
| **Labels** | `one-executable` `own-code` `git-tools` `split-first` |
| **Epic** | Track 66 · one executable |
| **Blocked by** | [66h](the-no-external-dependencies-rule.md) |
| **Blocks** | — |
| **Reporter** | the no-external-dependencies spike, 2026-12-09 (the user's request); first written from the one-executable spike, 2026-12-05 |
| **Created** | 2026-12-05 |

---

## Summary

Every git read Apogee makes today starts the `git` found on `PATH`: 27 call sites in three files, 26 distinct command shapes, all but one of them read-only. This item replaces every one with Apogee's own repository reader, written from the format documents git publishes and checked against the real `git`'s output in tests; git's source and libgit2's source are never read. The one operation that uses the network and writes, the review fetch, becomes Apogee's own fetch for the remotes it can reach without starting a program, and says `Not fetched` for the rest. It is large, so it is **split first** into five sub-documents.

## Description

### User story

**As** someone who installs Apogee on a machine that has no git, or a different git than the one the tests ran against,
**I want** the git tools, an attached folder's ignore rules and the completions to work from Apogee alone, in code Apogee owns,
**so that** reading a repository depends on nothing I installed separately, and Apogee stays MIT with nothing GPL inside it.

### Background

On 2026-12-05 the one-executable spike planned to link libgit2 into the binary. libgit2 is GPL-2 with a linking exception. On 2026-12-09 the user set a hard rule ([66h](the-no-external-dependencies-rule.md)): Apogee stays MIT, depends on nothing outside itself, and everything in the executable is to be code the user owns. A GPL library, even with an exception that permits linking, is outside "keep it MIT, own the code", so libgit2 was reversed the same day. git itself is named among the outside programs to replace first.

**The method** (the user's call, 2026-12-09). The reader is written from public documents only:

- git's own format documentation, published with every release: the repository layout (`gitrepository-layout`), the index format (`index-format`), the pack and pack-index formats (`pack-format`), the commit-graph and multi-pack-index formats, the ignore rules (`gitignore`), the attribute rules (`gitattributes`), the config syntax (`git-config`, "Configuration file"), the revision syntax (`gitrevisions`), and the wire protocol (`protocol-v2`, `http-protocol`, `pack-protocol`, `protocol-capabilities`).
- The Pro Git book's "Git Internals" chapter.
- Public standards the formats rest on: SHA-1 (FIPS 180-4), DEFLATE and the zlib stream (RFC 1951, RFC 1950), CRC-32, and the Myers difference algorithm (the 1986 paper).

The real `git` is a **test oracle** only: on a developer machine and in tests that already have it, a fixture repository is built with `git`, and what the reader says is compared with what `git` says. git's source, libgit2's source and any other implementation under a GPL or LGPL licence are never read. Nothing is reverse engineered from a binary: the formats are public.

**The design's shape.** One new Data-layer module (working name `gitrepo`) opens a repository and answers questions about it: where it is, what its config says, what its refs point at, what an object holds, what the index lists, which paths are ignored, what the work tree changed, what a commit range contains, how two trees differ. It starts no program, opens no socket and writes nothing. The callers that build a `git` command line today ask it instead. The fetch is a second, separate piece (sub-document 66e4), because it is the one place that needs the network and writes into the person's repository.

**What does not go away.** A large share of `git.cpp` is not about running git: it is Apogee's own judgement of a repository before anything is read (the root confinement, the link-out walk, the submodule confinement, the review fetch's host gate and its refusals of the repository's own fetch settings). That judgement stays, and its tests stay. What changes is that the questions it asks git today ("what do you open here?", "list this config") are answered by the reader.

**Apogee already reads `.git` bytes itself** in three places, which is the precedent: the link-out walk lists a git directory and its `reftable/tables.list` (`git.cpp:215-232`, `:242`), the alternates chain is followed to 32 stores (`:96`), and the index is scanned byte by byte for a gitlink's mode field (`:470-497`).

### Evidence

Measured, not guessed (2026-12-09, read-only): every source line below was read at HEAD of branch `v0.2.5` (`a480e0f7`) and the whole of `lib/src/cli/source` was searched for a `git` program start (`command.program = "git"`, `find_on_path("git")`, and `"git"` as a literal). Nothing was built or run. Paths are under `lib/src/cli/`. Statements about git's formats and behaviour are **from git's published documentation and general knowledge, not measured here**; each is marked, and checking it against the oracle is part of the sub-document that uses it.

1. **Three files start git; nothing else does.** `source/business/tools/git.cpp:1007` (`invoke`), `source/data/embedstore/folder_listing.cpp:42` (`run_git`) and `source/presentation/cli/complete_sources.cpp:295` (`git_lines`). Two more places only ask whether git is on `PATH`: `presentation/cli/check.cpp:2089-2102` (the Tools row) and `:2587-2590` (the Attachments row), and `business/training/python_env.cpp:894` (pip's git for one opt-in package set, [66g](bundled-python-packages.md)'s). `presentation/cli/project_context.cpp:66` only tests that a `.git` exists. The forge clients (`business/forge/gh_transport.cpp:55`, `glab_transport.cpp:114`) start `gh` and `glab`, never git.

2. **The inventory: 27 call sites, 26 distinct shapes, 25 read-only.** The spike counted 24 shapes and 23 read-only; the difference is three shapes it merged or missed (the two `rev-parse` discovery forms at `:869` and `:875` are different commands, `config --file … --get core.worktree` at `:961`, and `ls-remote --get-url` at `:1302`, which touches no network). Its conclusion holds: **one** shape, the fetch, uses the network and writes; there is no clone, commit, checkout, push or any other write.

   Every `git.cpp` row runs as `git -C <repo>` + the hardening of item 3 + the per-driver filter options + the row's arguments. "Reads" is in format terms.

   | # | Site | Arguments | Used by | Reads | Writes / network |
   |---|---|---|---|---|---|
   | 1 | `git.cpp:641-642` | `config -z --show-scope --show-origin --get-regexp ^(filter\..*\|include\.path\|includeif\..*\.path\|core\.excludesfile\|core\.attributesfile\|mailmap\.file)$` (the pattern at `:453-455`) | every tool, on opening a repository: which filter drivers to switch off, which files the config names | config, every scope (system, global, local, worktree) with its origin file, includes followed | no |
   | 2 | `git.cpp:705` | `-C <work tree> ls-files -s -z` (output bounded at 64 MiB, `:460`) | `git_status`, and `git_diff` against the work tree: the submodule paths to confine | index entries (mode, id, stage, path); only mode `160000` is used | no |
   | 3 | `git.cpp:800` | `rev-parse --verify --quiet <ref>^{commit}` | the review forms: is this ref here | refs (loose, packed), HEAD, `FETCH_HEAD`; objects, to peel a tag to its commit | no |
   | 4 | `git.cpp:812` | `remote` | the review fetch, ref resolution | config: `remote.<name>.*` section names | no |
   | 5 | `git.cpp:825` | `rev-parse --abbrev-ref HEAD` | all four tools' headers | HEAD (symbolic or detached) | no |
   | 6 | `git.cpp:831` | `symbolic-ref -q refs/remotes/origin/HEAD` | the default branch | one symbolic ref | no |
   | 7 | `git.cpp:839` | `rev-parse --verify --quiet <main\|master\|trunk\|develop>` | the default branch, when the remote names none | refs | no |
   | 8 | `git.cpp:855` | `rev-parse --show-toplevel` | a folder remote: the folder git works in | discovery | no |
   | 9 | `git.cpp:855` | `rev-parse --absolute-git-dir` | the same, for a bare repository | discovery | no |
   | 10 | `git.cpp:869` | `rev-parse --absolute-git-dir --git-common-dir --show-toplevel` | the root confinement: what git opens here | discovery: `.git` folder, `gitdir:` file, `commondir`, `core.worktree` | no |
   | 11 | `git.cpp:875` | `rev-parse --absolute-git-dir --git-common-dir` | the same, where there is no work tree | discovery | no |
   | 12 | `git.cpp:961` | `config --file <git dir>/config --get core.worktree` | whether a `.git` file's target vouches for it (a submodule) | one config file, one key | no |
   | 13 | `git.cpp:1159-1178` | `-c protocol.allow=never` + one `-c protocol.<t>.allow=always\|never` per transport (`file git ssh http https ftp ftps ext fd`, `:2068-2072`) + `-c http.followRedirects=false -c transfer.bundleURI=false -c fetch.uriProtocols= fetch --no-recurse-submodules --no-tags --no-prune --no-auto-maintenance --end-of-options <url> +refs/heads/<branch>:refs/remotes/<remote>/<branch>` | the review forms of `git_diff` and `git_log` | config, refs, objects (to say what it has) | **writes** objects, one remote-tracking ref and `FETCH_HEAD`; **network** for an `http`, `https`, `ssh` or `git` remote, none for a folder remote |
   | 14 | `git.cpp:1211-1212` | `config --show-scope --name-only --get-regexp ^(core\|credential\|url\|https?\|fetch)\.` | the fetch: the repository's own settings a fetch would run or follow | config with scopes | no |
   | 15 | `git.cpp:1217-1218` | `config -z --show-scope --get-regexp ^http\.(.*\.)?(extraheader\|useragent)$` | the fetch: header settings | config with scopes and values | no |
   | 16 | `git.cpp:1276` | `remote get-url <remote>` | the fetch: the URL, the person's `url.<base>.insteadOf` rewrites applied | config | no |
   | 17 | `git.cpp:1302` | `ls-remote --get-url --end-of-options <url>` | the fetch: would git rewrite the URL a second time | config only (`--get-url` prints the URL and contacts nothing; general knowledge) | no |
   | 18 | `git.cpp:2143` | `status --ignore-submodules=dirty` | `git_status` | HEAD, refs and config (branch and upstream), index, work-tree stat and content, the ignore rules, HEAD's tree, the operation-state files (a merge or rebase in progress), objects | no (the hardening stops the index refresh being written back) |
   | 19 | `git.cpp:2172-2173` (+ `:2194`, `:2201`, `:2205`) | `log -<n> --date=short --pretty=format:%h %ad %s (%an) [<base>..<head> \| <range> \| <branch>]`, `n` 1-200 | `git_log` | refs, commit objects, parent walk | no |
   | 20 | `git.cpp:2320-2325` | `diff --no-ext-diff --no-textconv --ignore-submodules=dirty --submodule=short <spec> [-- <file>]`; `<spec>` is `HEAD` (the work tree against HEAD), `A..B`, `A...B` (from the merge base) or `HEAD~N..HEAD` | `git_diff` | refs, commits, trees, blobs, the merge base; for `HEAD`: the index, work-tree stat and content, attributes | no |
   | 21 | `git.cpp:2348` | `show --no-ext-diff --no-textconv --ignore-submodules=dirty --submodule=short --stat <ref>` | `git_show` | refs, one commit (or tag), its tree and its first parent's, blobs for the line counts | no |
   | 22 | `folder_listing.cpp:75` | `-C <folder> rev-parse --is-inside-work-tree` | an attached folder: is it in a repository | discovery | no |
   | 23 | `folder_listing.cpp:81` | `-C <folder> check-ignore -q .` | is the folder itself ignored | the ignore rules, the index (a tracked path is never ignored) | no |
   | 24 | `folder_listing.cpp:111` | `-C <folder> ls-files -z --cached --others --exclude-standard` | the files an attached folder holds | index, work-tree listing, the ignore rules (`.gitignore` at every level, `.git/info/exclude`, `core.excludesFile`) | no |
   | 25 | `folder_listing.cpp:196-197` | `-C <folder> ls-files -z --others --ignored --exclude-standard --directory` | naming what was left out | work-tree listing, the ignore rules, index | no |
   | 26 | `complete_sources.cpp:1239-1240` | `for-each-ref --format=%(refname:short) refs/heads refs/remotes refs/tags` (run in the shell's working directory, no `-C`) | completing a git ref | refs (loose, packed) | no |
   | 27 | `complete_sources.cpp:1243` | `remote` (the shape of row 4, no `-C`) | completing a remote | config | no |

   The listing's callers are `data/embedstore/ingest.cpp:258`, `business/agentloop/attachments.cpp:309` and `:330`.

3. **The hardening the child gets today**, which the reader must keep by construction (item 4 maps each):
   - `kGitHardening`, `git.cpp:43-53`, ahead of every command, its reasons in the comment at `:29-42`: `-c core.fsmonitor=false` (the setting names a command git runs to learn what changed), `-c log.showSignature=false` (`log` and `show` would run `gpg.program` on a signed commit), `-c status.submoduleSummary=false` (`status` would start `git log` inside each moved submodule), `-c core.hooksPath=/dev/null` (no hook runs, from `.git/hooks` or a folder the config names; the fetch would run `reference-transaction`), `-c diff.autoRefreshIndex=false` and `--no-optional-locks` (no read writes the index back, which would also run `post-index-change`).
   - `kDiffHardening`, `git.cpp:62-63`, after `diff` and `show` (`hardened_diff`, `:1052`): `--no-ext-diff`, `--no-textconv`, `--ignore-submodules=dirty`, `--submodule=short` (no external diff program, no text-conversion program, a submodule shown as the two commit ids it moved between and never diffed inside).
   - The environment, `git.cpp:1016-1025`: `GIT_NO_LAZY_FETCH=1`, the person's own value dropped first (a partial clone would otherwise run `git fetch <remote>` from any read that misses an object); `GIT_CONFIG` dropped for `config` reads (so the listing is of what the guarded commands will read). Every other variable is inherited, the person's `GIT_DIR`, `GIT_INDEX_FILE` (noted at `:505`) and the rest among them.
   - The repository's own filter drivers, each switched off by name: `-c filter.<name>.clean= -c filter.<name>.smudge= -c filter.<name>.process= -c filter.<name>.required=false` (`:1512-1558`), for `local` and `worktree` scope only (`:1530-1535`): **the person's own global filters, git-lfs among them, are left on and do run today.**
   - A deadline on every child (`run_to_completion(command, timeout_, limit)`, `:1033`) and a bound on what is kept of its output (256 KiB by default, the bound named at `:443-447`; 64 MiB for the index listing).
   - **No `safe.directory` handling exists in Apogee** (searched in all three files: none). The child gets git's own ownership check, which refuses a repository owned by another user unless the person's `safe.directory` lists it (git's documented behaviour; not measured here).
   - **The folder listing and the completions pass none of this** (`folder_listing.cpp:41-45`, `complete_sources.cpp:294-296`): no `-c` option, no environment change. Their commands are plain reads, but they run under whatever the repository's config asks of `ls-files` and `check-ignore`. The in-process reader gives them the same guarantees as the tools for free.

4. **How each guarantee maps onto the reader.** The rule is one sentence: *the reader module has no way to start a program, open a socket or write a file*, proved by what it links and by tests, so each flag becomes a fact about the code instead of an option that must be remembered.

   | Today | In the reader |
   |---|---|
   | Hooks never run (`core.hooksPath=/dev/null`) | The reader has no hook concept. The module includes no child-process header and a source check proves it. The fixture's marker-file hooks stay in the tests. |
   | `core.fsmonitor`, `core.pager`, `core.editor`, `core.sshCommand`, `gpg.program`, `diff.external`, `diff.<driver>.command`, `textconv`, `filter.*`, `credential.helper`, aliases: nothing the config names is executed | Config is parsed as data. No key's value is ever passed to anything that runs it. The index's fsmonitor extension is skipped; the work tree is compared by the reader's own `lstat`. |
   | No signature check (`log.showSignature=false`) | A commit's `gpgsig` header is skipped as bytes. |
   | No submodule summary; a submodule never diffed inside (`--submodule=short`, `--ignore-submodules=dirty`) | A gitlink is two ids. The reader never opens a submodule's repository to diff or log it. `confine_submodules` (`git.cpp:699`) still judges each one, through the reader. |
   | No read writes the index (`--no-optional-locks`, `diff.autoRefreshIndex=false`) | The reader opens every file read-only and holds no lock. The test "no git tool writes the index or runs a hook" keeps comparing the index's bytes and time. |
   | No lazy fetch (`GIT_NO_LAZY_FETCH=1`) | A missing object is an error naming the id. The reader links no transport module. |
   | The repository's own filter drivers off; the person's own left on | No filter program is ever run, the person's included: an open question below settles what a path with a filter shows. |
   | git's `safe.directory` ownership check | The reader makes the check itself before reading: the git directory (and work tree) must be owned by the current user, or be listed in `safe.directory` in the person's **global or system** config (never the repository's own). The owner lookup lives in `infrastructure/platform/`. |
   | A deadline and an output bound on the child | Every reader call carries a budget: a deadline, a cap on bytes inflated, on delta-chain depth, on objects walked and on directory entries listed. Past it the call fails with a sentence, as an over-long config listing does today. |
   | `GIT_CONFIG` dropped; other `GIT_*` inherited | The reader reads no `GIT_*` variable (an open question below). |

5. **zlib is linked on every target today**, so loose objects and pack entries can be inflated without adding a library: `cmake/ApogeeDependencies.cmake:142-153` (`find_package(ZLIB REQUIRED)`: the macOS SDK's, the system's on Linux, MSYS2's static archive on Windows, `:133-138`). Only one module links it now, the release unpacker (`source/business/CMakeLists.txt:235`, `source/business/releases/unpack.cpp:4`). [66b](linux-ships-alone.md) makes Linux's static. zlib is third-party code under a permissive licence, so it may stay under the rule's stopgap; whether Apogee's own inflate replaces it is [66k](small-libraries-first-party.md)'s.

6. **There is no SHA-1 in the tree** (searched `source/` for `sha1`, `sha-1`, any case: no hit outside shipped text assets). Object ids are SHA-1, so the reader brings its own, from the public standard.

7. **The tools' output is git's text, passed through.** `Git::run` returns the child's stdout (`git.cpp:768-788`); the tools add a header line. So today's result is git's long `status`, git's unified `diff` (with its defaults: rename detection on, three lines of context; general knowledge), `show --stat`'s commit header and file-change summary, and one line per commit for `log`. The tests pin very little of that text: the base case checks the headers, a commit subject and a file name (`tests/business/tools/git_test.cpp:150-175`), and no case matches `rename`, `similarity`, `On branch`, `Untracked files` or a hunk header (searched). The contract the tests hold is the facts and the refusals, not git's wording.

8. **What the tools accept as a revision** is narrow, which bounds the work. A ref is letters, digits and `. _ / -` only, starting with a letter or digit (`valid_ref`, `git.cpp:1499-1506`), so no `^`, `~`, `@{…}` or `:` arrives from a model. Apogee itself adds `^{commit}` (`:800`), `HEAD~<N>` (`:2304`), `A..B` (`:2193`, `:2200`, `:2300`) and `A...B` (`:2282`, `:2294`, `:2309`). A 7-40 digit hex string is treated as a commit id (`looks_like_sha`, `:1468`). `FETCH_HEAD` is read after a fetch (`:1431`). A `range` may itself hold `..` or `...` (`:2199-2200`).

9. **The review fetch, read in full** (`ReviewFetch`, `git.cpp:1118-1374`; `resolve_review_ref`, `:1414-1453`). `apogee review` and the `--head/--base` flags set the review defaults (`presentation/cli/analyze.cpp:614-619`, `chat_session.cpp:1460-1468`); the model then calls `git_diff` or `git_log`, and a ref that is not here (or `fetch: always`) is fetched from the remote. It fetches **one branch** into **one remote-tracking ref**, with no tags and no pruning. The remote is judged first: it must be a configured remote (`:1126-1131`); the repository's own settings that run or redirect a fetch are refused by name (`:1205-1223`, the table at `:1903-1950`: `core.sshCommand`, `core.gitProxy`, `core.askPass`, `credential.*`, `url.*`, proxies, `fetch.bundleURI` and more); a network host is asked about once (`:1136-1146`); a folder remote must be a repository's own top inside the root (`judge_folder`, `:1314-1365`). **A fetch that is refused or fails is not an error**: the review reads what is already here and says `Not fetched: <why>` (`note_not_fetched`, `:1378-1387`; `:1441-1444`). That path is how the reader can decline a remote it cannot reach without breaking a review.

10. **Where the fetch's credentials come from today: outside programs.** Apogee passes none. The git child finds them itself: for `https`, through the credential helper the person's global config names (the macOS keychain helper, Git Credential Manager, `gh auth git-credential`: each a separate program git starts) or a terminal prompt; for `ssh`, through the person's `ssh` program, its agent and its `known_hosts`. The repository's own `credential.*` keys are already refused (item 9). So an authenticated fetch cannot be made in-process without either starting one of those programs or holding the person's secret another way. (How git finds credentials is from its documentation and general knowledge, not measured here.)

11. **The proof already exists in shape: tests that build fixture repositories with the real git.** `tests/business/tools/git_test.cpp` (4,006 lines, 56 cases) builds each repository with a `git(...)` helper (`:46-62`) and skips when git is absent (`have_git`, `:40-43`, used by 51 cases). The folder listing has `tests/data/embedstore/ingest_test.cpp:262` ("inside a git work tree git decides what is ignored…") and `tests/business/agentloop/attachments_test.cpp:189`. The smart-HTTP fetch is tested against `git http-backend` behind a small Python server (`tests/support/git_http_server.cpp:23`, `:45`; used at `git_test.cpp:1653`, `:1695`). The completions' git values have no test today (searched `tests/presentation/cli/`).

12. **The git tools are not offered on Windows today**, because the build cannot start a child there: the toolset needs `child_processes` (`source/business/tools/toolsets.cpp:114-122`), `platform::supports_child_processes()` is `false` on Windows (`source/infrastructure/platform/child_process.cpp:334-340`), and `check` says so (`check.cpp:2090-2094`, under `source/presentation/cli/`). A reader that starts nothing lifts that.

13. **The cases that name the behaviours to keep** (`git_test.cpp`): "a repository the model names must be inside the root, and one outside is never read" (`:328`), "no git tool runs a command a repository's own config names" (`:370`), "only the repository's own filter drivers are switched off, each by name" (`:505`), "a launch in a subfolder, a linked worktree or a submodule still reads its repository" (`:691`), "git_diff never diffs inside a submodule…" (`:824`), "no git tool writes the index or runs a hook, where plain git diff does both" (`:973`), "a network remote is asked about by its host, once, before anything is sent" (`:1687`), "no git tool fetches a missing object from a promisor remote by its name" (`:2216`), "the repository's own fetch settings are named, the person's left alone" (`:2506`), "the review fetch's protocol fence names every transport the installed git ships" (`:2859`), "a loose object linked out of the root is refused…" (`:3022`), "hooks, lfs and annex linked out, links landing inside and a loop of them still read" (`:3285`).

### Split first

The grooming produces five documents before anything is built. Each moves its own callers off the child, so the tree works after every one; the child is deleted only by the last. Every box is a thing to implement and a variant the differential tests must cover.

**66e1 — the repository reader's plumbing** (🔒 66h). The new module and everything the others stand on. Callers moved: inventory rows 1, 3-12, 14-17, 26, 27.

- [ ] Discovery: a `.git` folder found by walking up; a `.git` **file** holding `gitdir: <path>` (a linked worktree, a submodule); `commondir`; a bare repository; `core.worktree`; the answers rows 8-11 give today (git directory, common directory, work-tree top, inside a work tree or not).
- [ ] The ownership check of Evidence 4, before anything else is read.
- [ ] Config: the file syntax (sections, subsections, quoting, continuation lines, booleans, comments), the scopes in git's order with each value's scope and origin file (rows 1, 14 and 15 need both), `include.path` and `includeIf` (`gitdir:`, `gitdir/i:`, `onbranch:`; any other condition is not followed, and said), a depth bound on includes, and `--get-regexp`-style listing by key pattern.
- [ ] Remotes from config, and `url.<base>.insteadOf` rewriting applied once, with the "would it apply again" answer row 17 gives.
- [ ] Refs: loose files, `packed-refs` (with its peeled lines), symbolic refs, `HEAD` attached and detached, `FETCH_HEAD`, a linked worktree's own `HEAD` beside the shared refs; listing under a prefix (row 26); git's short-name lookup order (`<name>`, `refs/<name>`, `refs/tags/`, `refs/heads/`, `refs/remotes/`, `refs/remotes/<name>/HEAD`; from `gitrevisions`).
- [ ] The revision subset of Evidence 8 and no more: a ref name, a full or abbreviated hex id (ambiguity reported), `^{commit}`, `~<N>`, `A..B`, `A...B`.
- [ ] Objects: loose (inflate, header, id check); packs with index version 2 (fan-out, large offsets, checksums); delta chains of both kinds (by offset, by id) with a depth and size cap; alternates, to the 32 stores the confinement already allows.
- [ ] SHA-1, from the standard, with the standard's test vectors.
- [ ] Refused by name, never guessed at: a SHA-256 repository (`extensions.objectFormat`), a `reftable` ref store (`extensions.refStorage`), any other `extensions.*` key the reader does not know, a repository format version above 1, a pack index of version 1.
- [ ] The budget of Evidence 4 on every call.

**66e2 — the index, the ignore rules and status** (🔒 66e1). Callers moved: rows 2, 18, 22-25.

- [ ] The index, versions 2, 3 and 4 (version 4's path-prefix compression), its checksum, conflict stages, the extended flags (`skip-worktree`, `intent-to-add`); extensions skipped safely by their signature and size (cache tree, resolve-undo, untracked cache, fsmonitor, end-of-index, offset table), an unknown **required** extension refused.
- [ ] A split index (`sharedindex.*`, which the confinement already knows, `git.cpp:504-520`) and a sparse index: each read, or refused by name (an open question).
- [ ] The work tree against the index: `lstat` compared with the entry's stat fields, a content hash only where the stat differs, the "racily clean" rule from the index-format document, file mode and symlink changes.
- [ ] The ignore rules: pattern syntax (`*`, `?`, `[…]`, `**`, a leading or trailing `/`, `!` negation, escapes), precedence across `.gitignore` at every level, `.git/info/exclude`, and `core.excludesFile` with its default location; a directory excluded whole; a tracked path never ignored.
- [ ] The two listings the folder walk uses (rows 24 and 25, the second with ignored directories collapsed) and the single-path ignore check (row 23).
- [ ] Status: the branch, its upstream and ahead/behind counts, staged, unstaged, untracked and conflicted paths, an operation in progress (merge, rebase, cherry-pick, revert, bisect), a gitlink as moved or not. Its text is an open question below.

**66e3 — history and diff** (🔒 66e1; the work-tree diff also 🔒 66e2). Callers moved: rows 19-21.

- [ ] Commit and annotated-tag parsing (tree, parents, author, committer, the `encoding` header, `gpgsig` skipped, the message); tree parsing (modes, names, ids).
- [ ] The walk for `log`: newest first by commit date as git orders it, `A..B` and `A...B` as sets, at most 200 commits, the line `%h %ad %s (%an)` with `--date=short` and an abbreviated id long enough to be unique. The commit-graph file is an optional speed-up: read when present and valid, ignored otherwise, never required.
- [ ] The merge base of two commits (for `A...B` in `git_diff`), including more than one base.
- [ ] Tree against tree, tree against index and index against work tree: added, deleted, modified, mode change, type change, a gitlink as two ids; the one-path restriction (`file`).
- [ ] The line diff: Myers, three lines of context, hunk headers, `\ No newline at end of file`, binary detection ("Binary files differ"), the `diff --git` / `index` / `---` / `+++` header lines in git's unified format.
- [ ] Rename detection. `git diff` and `git show --stat` detect renames by default (general knowledge), so today's output carries `rename from/to` lines; no test relies on it (Evidence 7). Settled by an open question below.
- [ ] `show --stat`: the commit header (id, `Merge:` for a merge, author, date, the message indented) and the per-file summary with its totals line.
- [ ] `.gitattributes` only as far as the diff needs it: `binary` / `-diff`, `text` and `eol` for comparing a work-tree file with its stored form, and the name of a `filter` so the path can be reported rather than converted.

**66e4 — the review fetch** (🔒 66e1). Caller moved: row 13. The one operation that uses the network and writes; its scope is the open question on the fetch.

- [ ] A folder remote, wholly in-process: the other repository read with the reader, the wanted commits' objects copied in, no program on either side (today git starts `git-upload-pack` there).
- [ ] An `http` or `https` remote over the HTTP client Apogee already has (`source/data/transport/http_client.h`), wire protocol version 2: `ls-refs` for the one branch, `fetch` with the haves the repository holds, the side-band stream, the received pack. No redirect followed, no bundle or packfile URI accepted, exactly as today's `-c` options state; the host asked about is the host reached.
- [ ] Receiving a pack: every object inflated and its id computed, thin-pack deltas resolved against objects already here, a version-2 index written beside it, all under the budget (a hostile server is untrusted input).
- [ ] Writing: the pack and its index under temporary names then renamed into `objects/pack/`; the one ref through a `<ref>.lock` file created exclusively then renamed; `FETCH_HEAD`. A lock already held fails the fetch with a sentence and waits for nothing. No hook runs, because there is no hook code.
- [ ] Credentials and the transports that need a program (`ssh`, a credential helper): per the open question; the default starts none and says `Not fetched`.
- [ ] The judgement of Evidence 9 unchanged; the refusals that name git's own settings (`fetch.uriProtocols`, the per-transport fence) rewritten as statements about what Apogee's fetch does.

**66e5 — the child retired** (🔒 66e2, 66e3, 66e4).

- [ ] `invoke`, `kGitHardening`, `kDiffHardening`, `filter_neutralising_options`, `run_git` and `git_lines` deleted; one comment in their place stating why each guard holds by construction.
- [ ] The git toolset no longer needs `child_processes` (`toolsets.cpp:114`), so it is offered on Windows; `why_not_offered` (`:225-230`) and `check`'s rows say built in and stop telling anyone to install git.
- [ ] A check that no shipped source starts a program named `git` ([66j](the-exceptions-list.md)'s list is the authority on what may be started).
- [ ] The docs listed under Technical approach.

## Acceptance criteria

- [ ] **Given** a sandbox with no `git` on `PATH`, **when** a chat uses `git_status`, `git_log`, `git_diff` and `git_show` on a fixture repository, **then** each answers with the same facts as with git present (branch, default branch, the changed paths and their kind, the commits in range, the changed lines), and the child-process seam records no program started.
- [ ] **Given** fixture repositories covering each format variant (loose and packed objects, both delta kinds, alternates, `packed-refs`, a detached HEAD, a linked worktree, a submodule, index versions 2, 3 and 4, a merge in progress), **when** the differential suite runs on a machine that has git, **then** the reader's answer equals git's for every question in the inventory.
- [ ] **Given** a repository with a hook, `core.fsmonitor`, an external diff, a textconv driver and a filter driver configured, a submodule with the same, and a partial clone missing an object, **when** every tool runs, **then** no program is started, no file under the git directory changes (bytes and times), and the missing object is reported missing, never fetched.
- [ ] **Given** a repository owned by another user and not listed in the person's `safe.directory`, **when** a tool opens it, **then** it is refused with a sentence naming the folder and the setting.
- [ ] **Given** a SHA-256 repository, a reftable repository, or one with an unknown `extensions.*` key, **when** a tool opens it, **then** it is refused naming what is not read, and nothing is guessed.
- [ ] **Given** a damaged or hostile repository (a truncated pack, a delta chain that loops, an index whose counts lie, a config that includes itself, an object that inflates past the cap), **when** any reader call runs, **then** it ends with an error sentence inside its deadline and memory cap, and the process never crashes.
- [ ] **Given** a repository outside the file tools' root, or a file, ref, object or store linked out of it, **when** a tool names it, **then** it is refused in today's words and nothing outside is shown.
- [ ] **Given** an attached folder inside a repository and no `git` on `PATH`, **when** it is listed, **then** the file set and the left-out names equal what today's two `ls-files` calls give on the fixture.
- [ ] **Given** a shell in a repository with no `git` on `PATH`, **when** a ref or a remote is completed, **then** the candidates are today's.
- [ ] **Given** a review whose remote is a folder inside the root or a public `https` remote, **when** the fetch runs, **then** the branch arrives in `refs/remotes/<remote>/<branch>`, a network host was asked about once before anything was sent, and the real `git fsck` (the oracle) finds the repository sound afterwards.
- [ ] **Given** a review whose remote Apogee's fetch does not reach (per the open question: `ssh`, or one needing a credential it cannot get), **when** the fetch is asked for, **then** nothing is sent, the note is `Not fetched: …` with how to fetch it oneself, and the review reads what is already here.
- [ ] **Given** a fresh home, **when** `apogee check` runs, **then** the git rows say built in and no row tells the person to install git; **given** a Windows build, the four tools are offered.
- [ ] No source file of the reader module includes a child-process or transport header (a check proves it), `cli.no_listen_symbols` stays green, and the full suite is green on all five targets.

## Constraints

- **No external dependencies, MIT kept** ([66h](the-no-external-dependencies-rule.md); [SPEC.md](../../../assistant/cli/SPEC.md) → Background, Revised 2026-12-09). No GPL or LGPL code is linked, copied or read while writing this. The reader is written from the public documents named in Background; the real `git` is an oracle for its **output** only.
- **The only outside programs are the named exceptions** ([66j](the-exceptions-list.md)). `git` is not on that list. When this item is done, no shipped code starts it.
- **Every guard stays, each pinned by today's tests.** A test may change how it proves a behaviour; it may not drop the behaviour: no read writes or runs anything, the root confinement and every link-out refusal, the submodule confinement, the review fetch's judgement before anything is sent and its host asked about once per call, the person's own settings outside the root still read.
- **What leaves the machine is asked about by host, and the host asked about is the host reached** ([CLAUDE.md](../../../assistant/cli/CLAUDE.md) → Invariants). The fetch follows no redirect and takes no pack from another address.
- **No listener** ([CLAUDE.md](../../../assistant/cli/CLAUDE.md) → Invariants, "Interactive turns never open a listening socket"; `cli.no_listen_symbols`). The fetch is a client only.
- **Secrets are unleakable by construction** ([CLAUDE.md](../../../assistant/cli/CLAUDE.md) → Invariants). A remote's URL may carry a token: it is never echoed in a refusal, as the header settings' values are not today (`git.cpp:2041-2042`).
- **The layers** ([ADR 0001](../../../adrs/cli/layer-enforcement.md), [ADR 0008](../../../adrs/cli/module-map.md)). The reader is one Data-layer module. It links only `platform` (and the inflate it needs); the fetch, which links `transport`, is a separate Data module so the reader provably has no network. Business (`tools`), Data (`embedstore`) and Presentation (`cli`) link the reader. Policy stays where it is: the root confinement, the host gate and the tools' wording in `business/tools/`.
- **Parity** ([ADR 0002](../../../adrs/cli/mode-parity.md)). The tools answer the same over every door that offers them.
- **Older versions keep working** ([ADR 0006](../../../adrs/cli/backwards-compatibility.md)). The tools' names, parameters and result shape are unchanged; `tools.disabled: [git]` still switches the toolset off; refusals keep today's words.
- **Platform `#ifdef`s only in `infrastructure/platform/`** ([CLAUDE.md](../../../assistant/cli/CLAUDE.md) → Stack & environment, Platforms): file ownership, `lstat` fields, case-insensitive disks.
- **Tests mirror the architecture** ([ADR tests-mirror-architecture](../../../adrs/cli/tests-mirror-architecture.md)): the reader's cases live under `tests/data/` beside its module.

## Technical approach

Paths under `lib/src/cli/`. Sub-document in brackets.

| File | Change |
|---|---|
| `cmake/modules.cmake` (`:28`, `:47`, `:72`) | [66e1] A new Data module (working name `gitrepo`) in `APOGEE_LAYER_data`, `set(APOGEE_LINKS_gitrepo platform)`; `tools`, `embedstore` and `cli` gain it. [66e4] A second Data module (working name `gitfetch`) linking `gitrepo`, `transport` and `platform`; only `tools` links it. |
| `source/data/gitrepo/` (new) | [66e1] discovery, ownership, config, refs, revisions, objects, SHA-1, the budget. [66e2] index, ignore rules, work-tree comparison, status facts, the listings. [66e3] commits, trees, the walk, merge base, tree diff, line diff, the unified text and the stat summary. |
| `source/data/gitfetch/` (new) | [66e4] the folder fetch, protocol v2 over HTTP, pack receiving and indexing, the locked ref write. |
| `source/infrastructure/platform/` | [66e1] who owns a path (Unix uid; the Windows owner), behind one function. |
| `source/business/tools/git.cpp` | [66e1] `discover`, `vouched`, the config listings and `remotes`/`default_branch`/`is_local_ref` ask the reader. [66e2, 66e3] the four tools format the reader's answers. [66e4] `ReviewFetch::fetch` calls the fetch module after the same judgement. [66e5] `invoke` (`:1004-1034`) and the hardening arrays go. |
| `source/business/tools/toolsets.cpp` (`:114`, `:225-230`) | [66e5] the git toolset no longer needs `child_processes`. |
| `source/data/embedstore/folder_listing.cpp` (`:36-120`, `:196`) | [66e2] the listing asks the reader; the plain walk stays for a folder outside any repository. |
| `source/presentation/cli/complete_sources.cpp` (`:293-312`, `:1239-1243`) | [66e1] refs and remotes from the reader, discovered from the working directory. |
| `source/presentation/cli/check.cpp` (`:2089-2102`, `:2587-2590`) | [66e5] the rows say built in. |
| `tests/data/gitrepo/` (new), `tests/data/gitfetch/` (new) | The modules' own cases and the differential suite (Testing). |
| `tests/business/tools/git_test.cpp` | Every case kept. Fixtures are still built with the real `git` where the case needs an oracle or a real repository; the tool calls inside them start nothing. |

The reader's surface, in outline (the sub-documents fix the names): `open(folder, budget)` returns a repository or a refusal sentence; then `config()`, `refs()`, `resolve(revision)`, `object(id)`, `index()`, `ignored(path)`, `list(mode)`, `status()`, `log(range, limit)`, `merge_base(a, b)`, `diff(a, b, path)`, `stat(commit)`. Each takes the budget and returns either a value or an error sentence; none throws on bad bytes.

**Reference.**
- In-house precedents: Apogee's own byte-level reads of a git directory (Evidence, Background's last paragraph); the release unpacker's bounded inflate over the linked zlib (`source/business/releases/unpack.cpp`); the confinement's caps (`kMaxObjectStores`, `kMaxIndexListing`) as the model for the budget.
- Prior art, by its **documentation and behaviour only**: git. Deliberate divergences: none of git's program-starting extension points exists; the person's `GIT_*` variables are not read; formats the reader does not implement are refused by name rather than half-read.

**Docs when it ships:**
- [CLAUDE.md](../../../assistant/cli/CLAUDE.md) → Codebase Map and Invariants: the reader module, and "no shipped code starts git".
- [DEVELOPER.md](../../../assistant/cli/DEVELOPER.md): the two modules, their rows in the module map, how the differential suite uses the real git.
- [tools.md](../../../reference/cli/tools.md): the git tools need no git installed and are offered on Windows; what is refused by name; what the fetch reaches.
- [SPEC.md](../../../assistant/cli/SPEC.md) → Code review, if the fetch's reach changes.
- [MILESTONES.md](../../../assistant/cli/MILESTONES.md) records each sub-document, with every difference from git's text listed.

## Testing

Hermetic: fixture repositories under a temporary directory, built inside the test; no network beyond the loopback test server the suite already uses; no real weights. The real `git` is used only where it is already present, as the oracle and to build fixtures; a host without it skips those cases and says so, as today (`have_git`).

- **The differential suite** (`tests/data/gitrepo/`). For each fixture and each question in the inventory, the reader's answer equals git's. Fixtures cover every variant in the Split first checklists: loose only; packed (`git gc`); packed with both delta kinds; alternates; `packed-refs` with peeled tags; a detached HEAD; a linked worktree; a submodule; a bare repository; index versions 2, 3 and 4; an untracked cache and a split index present; nested `.gitignore` files with negation and `**`; a global excludes file; a merge, a rebase and a cherry-pick in progress; renames, mode changes, binary files, a file without a final newline, CRLF files; a root commit, a merge commit, an annotated tag.
- **Pre-built bytes for hosts without git.** A small set of fixture repositories is stored as files in the test tree (built once with git, their expected answers beside them), so the reader is tested on Windows and on any host with no git.
- **Malformed input never crashes** (`tests/data/gitrepo/`). A table of damaged repositories (Acceptance criteria) plus a mutation loop that flips and truncates bytes of a valid pack, index, `packed-refs` and config: every call returns inside its budget, under the sanitizer build.
- **Nothing is started, nothing is written.** The child-process seam's recorder is empty across every tool call; a snapshot of the git directory (names, sizes, times, bytes of `index`) is equal before and after every read. A source check: the reader includes no child-process or transport header.
- **`tests/business/tools/git_test.cpp`**: all 56 cases green; the thirteen named in Evidence 13 in particular.
- **Folder listing**: `tests/data/embedstore/ingest_test.cpp` and `tests/business/agentloop/attachments_test.cpp` green with `PATH` holding no git.
- **Completions**: new cases in `tests/presentation/cli/` for refs and remotes from a fixture (there are none today).
- **The fetch** (`tests/data/gitfetch/`): against `git http-backend` behind the existing test server (`tests/support/git_http_server.cpp`) and against a folder remote; `git fsck` and `git rev-parse` on the result as the oracle; a server that sends a damaged, oversized or never-ending pack is refused inside the budget; a held lock fails cleanly; a redirect is not followed.
- **`check`**: `tests/presentation/cli/check_test.cpp`: the rows say built in.
- **Gate:** `lib/scripts/cicd.sh --test`, then `make -C lib/src/cli pr-ci`.

## Open questions

No **[user]** call blocks this item. The first row is the one the user is most likely to want to veto, because it gives up a fetch that works today.

| Question | Status | Answer |
|---|---|---|
| The review fetch needs credentials that come from outside programs today (Evidence 10). What does Apogee's own fetch reach? | `[default]` | **It starts no program, and reaches what it can without one.** In-process: a folder remote, and an `http`/`https` remote that needs no credential. For a remote on the forge the review already uses, the token comes from the person's own `gh` or `glab` login (already named exceptions; the exact command each offers for this is checked in 66e4, not assumed). Everything else, an `ssh` remote, a `git://` remote, a credential only a helper holds, is `Not fetched: …` with the one command to run oneself (`git fetch <remote> <branch>`), and the review reads what is already here, the path that exists today (Evidence 9). Why not keep the person's `git` for the fetch: the user's decisions of 2026-12-09 name git among the programs to replace and give a closed exceptions list without it, so adding it back is the user's to do, not a default. If the user prefers the fetch to keep working for `ssh` remotes, the alternative is one line on [66j](the-exceptions-list.md)'s list ("the person's own git, for the review fetch only"), and 66e4 shrinks to the judgement it already has. |
| Until 66e4 ships, the fetch is still a `git` child. Does 66j's list carry it meanwhile? | `(consumed decision)` | [66j](the-exceptions-list.md) owns the list and its check. This item's ask: a dated, temporary entry for the review fetch's `git`, removed by 66e4. |
| Must the tools' text match git's byte for byte? | `[default]` | No. The contract is the tools' parameters, headers and facts (Evidence 7). `git_diff` is git's unified format, so a model reads it as before; `git_log` is today's exact line; `git_status` and `git_show` keep git's English long layout for the parts a model relies on (the branch line, the section headings, one path per line, the stat totals) without git's advice hints. Every difference is listed in MILESTONES. The differential suite compares facts parsed from both sides, and compares text only for `diff` and `log`. |
| Is rename detection built? | `[default]` | Yes, the simple form, in 66e3: an added and a deleted path with the **same blob id** are shown as a rename. Similarity scoring of edited files is not built at first: such a pair shows as a delete and an add, which is correct and readable, and is listed as a difference. A later item adds scoring if reviews miss it. |
| A path whose attributes name a filter driver (git-lfs, in the person's global config), compared with the work tree: the person's filter runs today, and the reader runs nothing. What is shown? | `[default]` | The stored form is compared with the stored form where the stat data says the file is unchanged (no filter needed). Where it changed, the path is listed as changed with one line, `not compared: uses the filter '<name>', which Apogee does not run`, never a diff of pointer text against file content. Diffs between two commits are unaffected (both sides are stored forms). |
| A reftable repository (the confinement already walks one, `git.cpp:215-232`), a SHA-256 repository, a pack index of version 1, an unknown `extensions.*` key? | `[default]` | Refused by name with what to do (`this repository stores its refs as reftable, which Apogee does not read yet`). Each is rare and each is a clean later item. This is a regression for a reftable repository, which the child reads today; it is listed in MILESTONES. |
| A split index and a sparse index? | `[default]` | A split index is read (the shared file is beside it and the format is documented). A sparse index (directory entries standing for whole trees) is read for listing and status by treating such an entry as unchanged, and refused only where a diff would need to expand it; decided finally in 66e2 against the oracle. |
| A multi-pack-index, a commit-graph, bitmaps, a pack's reverse index? | `[default]` | All optional accelerators: ignored at first (each pack's own index is always there), except the commit-graph, read when valid for the ahead/behind counts if the walk proves slow on a large repository. Measured in 66e3 before building it. |
| Which `GIT_*` environment variables does the reader honour? | `[default]` | None. `GIT_DIR`, `GIT_WORK_TREE`, `GIT_INDEX_FILE`, `GIT_OBJECT_DIRECTORY`, `GIT_CONFIG_*` and the rest are ignored, so what the confinement judged is what is read. A session with `GIT_DIR` or `GIT_INDEX_FILE` set gets one line saying it is not used. Stated in tools.md. |
| Where is the "system" config, with no git installed to say? | `[default]` | git's system file sits under the prefix git was built with, so there is no one path. The reader reads `/etc/gitconfig` on Unix and none on Windows, then the person's global files (`$XDG_CONFIG_HOME/git/config`, `~/.config/git/config`, `~/.gitconfig`). A setting only a package manager's git reads (Homebrew's, Xcode's, Git for Windows') is not seen; the one that matters here is `core.excludesFile`, whose default location is read regardless. Checked against the oracle on each CI host in 66e1. |
| Does `includeIf` follow every condition? | `[default]` | `gitdir:`, `gitdir/i:` and `onbranch:` are followed; `hasconfig:remote.*.url:` and any later condition are not, and the tools' own judgement treats an unfollowed include inside the root as it treats one outside (refused), so nothing is silently skipped. |
| Plain SHA-1, or the collision-detecting variant git uses? | `[default]` | Plain SHA-1 for reading: an id names bytes already in the person's repository. For the fetch, every received object's id is recomputed and an object whose id already exists with different bytes is refused, which is the property that matters. The collision-detecting variant is a published algorithm and can follow as its own item. |
| zlib, or Apogee's own inflate? | `(consumed decision)` | [66k](small-libraries-first-party.md) owns the small libraries. The reader calls inflate (and CRC-32) through one small seam, on the zlib already linked (Evidence 5), so 66k swaps it in one place. The fetch stores the received pack as it arrived, so no deflate is needed. |
| Does the reader honour `core.ignoreCase`, `core.precomposeUnicode`, `core.autocrlf`, `core.fileMode`, `core.symlinks`, `core.quotePath`? | `[default]` | Yes for the ones that change an answer in the inventory (`ignoreCase`, `fileMode`, `symlinks`, `autocrlf` with the `text`/`eol` attributes, `quotePath` for path display); `precomposeUnicode` is decided in 66e2 on a macOS fixture. Each is a row in the differential suite. |

## Decision log

| Date | Decision | Whose call |
|---|---|---|
| 2026-12-05 | Scope: every feature ships inside Apogee, not only the everyday ones. Still holds. | the user |
| 2026-12-05 | Placement: a new later release, CLI track 66. Still holds. | the user |
| 2026-12-05 | ~~Apogee is relicensed from MIT to GPLv3.~~ **Reversed 2026-12-09.** | the user |
| 2026-12-05 | ~~libgit2 (GPL-2 with a linking exception) linked into the binary, since git has no supported library form.~~ **Reversed 2026-12-09.** | the spike |
| 2026-12-05 | ~~Split first: the toolset on libgit2 (66e1), then the listing and completions (66e2).~~ Replaced 2026-12-09 by the five-way split below. | the spike |
| 2026-12-09 | **Re-targeted from v0.2.7 to v0.2.6**, when track 61 moved to v0.2.5 and the Apple platforms to v0.3.0. | the user |
| 2026-12-09 | **libgit2 is reversed.** Apogee stays MIT with no external dependencies, a hard rule; everything in the executable is to be code the user owns. GPL-2 with a linking exception permits linking but is outside "keep it MIT, own the code". | the user |
| 2026-12-09 | **The method**: git is replaced by Apogee's own code written from git's published format documentation and public standards, checked against the real git's output as a test oracle. git's and libgit2's source are never read; no binary is reverse engineered. | the user |
| 2026-12-09 | Placement confirmed: v0.2.6, track 66, marked split first. Now gated on [66h](the-no-external-dependencies-rule.md), which records the rule. | the user |
| 2026-12-09 | This document rewritten for the above. Kept from 2026-12-05: the call sites, the tests that pin the guards, the Windows finding, the layering (one Data module, policy in `tools`). Corrected: line numbers re-read at `a480e0f7`; the inventory is 27 sites, 26 shapes, 25 read-only (the spike's 24 and 23 undercounted; its one-write, one-network finding stands); the completions list `refs/heads refs/remotes refs/tags`, not branches only. | the spike |
| 2026-12-09 | Split five ways: plumbing (66e1), index/ignore/status (66e2), history/diff (66e3), the review fetch (66e4), the child retired (66e5); the reader and the fetch are separate modules so the reader provably has no network. | the spike |

## Out of scope

- Any git write other than the review fetch's one ref and its objects: no commit, checkout, merge, push, clone, `gc` or repack. The toolset reads, and stays a reader.
- git's program-starting extension points (hooks, filter and diff drivers, credential helpers, `ssh`): not implemented, by design.
- reftable, SHA-256 object ids, pack index version 1, bitmaps, the multi-pack-index: refused or ignored as the open questions say; each a later item if wanted.
- Similarity-scored rename and copy detection, `git blame`, `git grep`, pathspec magic, word diffs: nothing uses them.
- pip's use of git to build one opt-in package set (`business/training/python_env.cpp:894`): [66g](bundled-python-packages.md)'s.
- The person's `gh`/`glab` logins: theirs, on [66j](the-exceptions-list.md)'s list.
- The shell toolset on Windows: it still needs a child.
- Replacing zlib with Apogee's own inflate: [66k](small-libraries-first-party.md)'s.

## Links

- **Blocked by:** [66h](the-no-external-dependencies-rule.md) · **Blocks:** —
- **Reverses:** this document's own 2026-12-05 plan (libgit2), and [66a](relicense-to-gplv3.md) (cancelled).
- **Relates to:**
  - [66j](the-exceptions-list.md): the list `git` leaves, and the temporary entry for the fetch until 66e4.
  - [66k](small-libraries-first-party.md): the inflate the reader calls.
  - [66b](linux-ships-alone.md): zlib static on Linux; the TLS the HTTP fetch rides.
  - [66i](dependency-sources-in-the-repo.md): nothing new is fetched by the build for this item.
  - [66c](media-in-process.md), [66d](pdfs-in-process.md): the other outside programs replaced by the same method.
  - [66g](bundled-python-packages.md): pip's git.
