#include <filesystem>
#include <fstream>
#include <string_view>

#include "contracts/config.h"
#include "contracts/config_edit.h"

// The starter config, embedded.
//
// C++20 has no #embed (that is C++23, and the standard is pinned at 20 for
// five-target reasons -- see CLAUDE.md -> Stack & environment), so the bytes
// live in a raw string literal. They are GENERATED from
// lib/src/cli/assets/config.json, and a test asserts the two are byte-identical
// so the shipped sample and `apogee config init` can never drift apart. If you
// edit one, regenerate the other -- CI fails otherwise.
//
// JSONC since 28i: the comments are the teaching, and the editor keeps them.
// The template is also the one source of truth `config upgrade` and `check`
// compare a user's file against -- every key written here (not in a comment)
// is an option an older file can be missing, and since 55g so is each block
// of comments `commented_options()` (config_migrate.h) declares: a release
// that teaches a new option only in a comment declares its block there.
//
// The drift test guards exactly this class of bug: a documented option that
// `config init` has quietly stopped writing.

namespace apogee::harness {
namespace {

constexpr std::string_view kConfigTemplate = R"APOGEE(// Apogee configuration.
//
// This file ships with everything commented out on purpose: a fresh install has
// no API keys and no models, and it must still load and pass `apogee check`.
// Local by default, cloud by choice -- uncomment only what you actually use.
//
// It is JSON with comments (JSONC). Edits made by `apogee config ...` preserve
// every comment in this file, including these. Hand-edit it freely; the
// tooling works around you. When you uncomment an example, mind the commas:
// one between members, none after the last in its braces. A strict JSON
// parser reads this file once its comments are stripped.
//
// ${ENV_VAR} references are expanded when the file is read, and the literal
// text is what stays on disk -- so an api_key never has to appear here.
//
// A newer release may document options this copy does not have: `apogee
// check` says when, and `apogee config upgrade` adds them with their comments,
// changing nothing you wrote.

{
  // Role pointers. Each names an entry under `backends` below.
  "models": {
    // Role pointers. Each names an entry under `backends` below, and every one
    // resolves through one shared chain:
    //     -m on the command line  >  a per-feature pin  >  the active suite's
    //       member (see suites below)  >  the role pointer here
    //       >  (a helper role) the backend the chat is on  >  models.default
    // `apogee models status` prints which rung answered for each role.

    // The backend used when nothing else is specified.
    // "default": "claude"

    // Used for embeddings (RAG). With this unset, embedding falls back to
    // models.default. Which entries can embed is a property of the entry, not of
    // a list: an openai or google entry embeds with its vendor's embedding model
    // (see embedding_model on those entries), a llamacpp entry embeds with
    // whatever GGUF it holds, and anthropic cannot -- that vendor has no
    // embeddings endpoint. `apogee models status` says which rung answered.
    // "default_embedding": "embedder"

    // Used for structured-extraction work. Unset means models.default.
    // "default_extraction": "extractor"

    // Helper models: smaller ones doing what the chat model cannot, or should
    // not spend its time on. Each unset role falls back to the backend the chat
    // is on, so nothing changes until you name one.
    //   default_vision        describes an image for a chat model that cannot
    //                         see (a llamacpp entry needs an mmproj_path)
    //   default_transcription turns audio into text (a llamacpp entry whose
    //                         projector has an audio encoder)
    //   default_utility       the chores: chat titles, compaction summaries,
    //                         rewriting a follow-up into a search query, and
    //                         summarising a tool result over 8 KiB -- which only
    //                         happens when this is set
    // "default_vision": "vision",
    // "default_transcription": "listener",
    // "default_utility": "helper"

    // The suite every command resolves its roles under: a name under `suites`
    // below. Unset means none, and the chain above is exactly as written.
    // `apogee chat --suite <name>` (or `/suite <name>` mid-chat) picks one for a
    // single chat instead, and `--suite off` none.
    // "default_suite": "research"

    // The pipeline `apogee video generate` runs when --model names none: a
    // diffusion pipeline in the store, by its handle, id or model. Not a role --
    // no backend runs a pipeline. `apogee config set-default-video <pipeline>`.
    // "default_video": "Wan-AI--Wan2.2-TI2V-5B-Diffusers"
  },

  // Suites: named bundles of models, one backend per role a suite speaks for --
  // a research suite on a large model with a small helper for the chores, a fast
  // one all on the small model -- so switching between them is one word rather
  // than a rewrite of the pointers above. A role a suite leaves out falls through
  // to those pointers. A member is a backend's name, or an object that also pins,
  // while the suite is active, what makes a helper small: its window
  // (context_size) and the tools it is offered (toolset: any of fs, shell, git,
  // notes, rag, graph, web, mcp; [] for none). `apogee config add-suite` writes one and
  // `apogee models status --suite <name>` shows which roles it answers.
  // `consultable` lets the chat model consult members through the consult tool
  // (with --tools): it asks one a self-contained question -- the member sees
  // that and nothing else -- and reads its answer. Local, unmetered members
  // only; `consult_caps` bounds it (per_turn 4, brief_tokens 1024,
  // answer_tokens 512 unless set).
  // `validate` has a member check the others' work, each seam opted into:
  // tool_args (a tool that writes or reaches out, its arguments checked before
  // it runs), extraction (a knowledge capture's record, against its source) and
  // answers (`/check` on request, or `always`). Structure is checked first and
  // the verifier -- the utility member unless `verifier` names another -- only
  // when that passes; an objection goes back once for one revision, and one
  // still standing is shown to you with both sides. It spends from the same
  // per-turn budget as consult.
  // `"orchestrate": true` lets an execute session's chat model play the suite's
  // symphonies on its own initiative: each one it can play is offered to it as
  // a tool (play_<name>), and it chooses -- `apogee execute --orchestrate` does
  // the same for one session. Only a suite whose symphonies reach local,
  // unmetered members can orchestrate, and a play spends from the same per-turn
  // budget as consult.
  //
  // "suites": {
  //   "research": {
  //     "description": "Deep work on the large model, chores on the small one",
  //     "members": {
  //       "chat": "root",
  //       "utility": {
  //         "backend": "helper",
  //         "context_size": 4096
  //       },
  //       "embedding": "embedder"
  //     },
  //     "consultable": ["utility"],
  //     "validate": {
  //       "tool_args": "on"
  //     },
  //     "orchestrate": true
  //   }
  // },

  // Symphonies: named, staged prompt processes over a suite's members. An input
  // goes in; each stage -- a ROLE, never a backend, so one symphony plays on any
  // suite -- is sent its prompt with {{input}} and the earlier stages' answers
  // ({{<stage>}}) filled in, and the last stage's answer comes out:
  // `apogee symphonies play <name> --input "..."`. A stage's `schema` (a JSON
  // Schema, as JSON text) holds its answer to it; `"image": true` sends it the
  // play's --image. Three ship (`apogee symphonies list`), and a spec file under
  // symphonies/ plays by its name too. `apogee symphonies create` and `edit`
  // write entries here. Each stage is one model call, one after another.
  // A stage may play another symphony instead of a role -- `"play": "<name>"`,
  // given `input` (a template, as a prompt is; the previous stage's answer
  // when left out) as that symphony's {{input}} -- so a chain is a symphony.
  // One that reaches itself is refused, and plays nest at most four deep.
  //
  // "symphonies": {
  //   "brief": {
  //     "description": "Summarize, then tighten",
  //     "stages": [
  //       {
  //         "name": "summarize",
  //         "role": "utility",
  //         "prompt": "Summarize in three sentences: {{input}}"
  //       },
  //       {
  //         "name": "tighten",
  //         "role": "chat",
  //         "prompt": "Shorten this to one sentence: {{summarize}}"
  //       }
  //     ]
  //   },
  //   "digest": {
  //     "description": "Summarize, then pull out the facts",
  //     "stages": [
  //       {"name": "summary", "play": "summarize-verify"},
  //       {"name": "facts", "play": "extract-facts"}
  //     ]
  //   }
  // },
  //
  // How deep plays nest, and one whole play's budget -- every symphony it
  // reaches counted together, a play that reaches a cap stopped there with no
  // answer. Unset, the depth is 4, the member calls each stage once, and the
  // answer tokens unbounded.
  // "symphony_caps": {
  //   "depth": 4,
  //   "stage_calls": 12,
  //   "answer_tokens": 8000
  // },

  // Optional search roots that pre-fill path prompts. Each is optional; null
  // simply means "no default". ${ENV_VAR} references are expanded.
  "paths": {
    "gguf_dir": null,        // .gguf model files
    "hf_dir": null,          // HuggingFace SafeTensors directories
    "mcp_dir": null,         // local MCP server scripts
    "embeddings_dir": null   // embedding database files
  },

  // What the model may do with the native tools (`--tools`). Every destructive
  // tool is listed here with one of:
  //   ask     prompt each time -- the default for anything not listed. Where
  //           nobody can answer (a pipe, `serve`) ask means deny.
  //   allow   never prompt
  //   deny    never run
  // The prompt's [a]lways answer rewrites the tool's value here to "allow".
  // Read-only tools (read_file, git_diff, search_documents, ...) never prompt.
  // fetch_url is asked about per website instead: see allowed_hosts below.
  "permissions": {
    "write_file": "ask",
    "edit_file": "ask",
    "delete_file": "ask",
    "run_command": "ask",
    "write_note": "ask",
    "delete_note": "ask"
  },

  // Where the native toolsets operate, and which websites they may reach.
  "tools": {
    // "fs_root": "${HOME}",   // the filesystem tools cannot leave this directory;
    //                         // unset, it is the folder Apogee was started in
    // "disabled": ["shell"],  // switch a whole toolset off: fs, shell, git, notes,
    //                         // rag, graph
    // The websites fetch_url reaches without asking, by exact host name:
    // docs.python.org admits neither python.org nor any other subdomain. Any
    // other website asks first, and where nobody can answer (a pipe, `serve`)
    // it is refused. The prompt's [a]lways answer adds the website here.
    "allowed_hosts": []
    // Web search for the model (web_search), answered by a SearXNG instance you
    // run. Its JSON output is off by default: add json under search.formats in
    // its settings.yml. The instance's host is reached without asking; the
    // pages a search finds are asked about like any other website.
    // "search": {
    //   "provider": "searxng",
    //   "url": "http://127.0.0.1:8888",
    //   "results": 5            // 1 to 20
    // }
  },

  // MCP servers: external tool servers spoken to over stdio (the Model Context
  // Protocol). Each one's tools appear to the model as mcp__<name>__<tool> and
  // go through the permission gate above unless the server marks them read-only.
  // `apogee mcp create <name>` scaffolds one and registers it here; `apogee mcp
  // list` shows what connected. A server's stderr never reaches your terminal.
  //
  // "mcp_servers": {
  //   "weather": {
  //     "command": "~/.apogee/mcp/weather/server.py",
  //     "args": [],
  //     "enabled": true,
  //     "env": ["WEATHER_API_URL=https://example.invalid"]
  //   }
  // },

  // Review sweep targets: what `apogee review sweep` watches -- a repository, or
  // an owner whose repositories are listed at sweep time -- on GitHub (through
  // your own `gh` login) or GitLab (`glab`). A sweep reviews what is new since
  // each target's watermark, once, and exits: your cron or CI is the cadence. It
  // posts only where `post` is true or the run says --allow-post; otherwise it
  // reviews into its document and posts nothing. `apogee review targets add`
  // writes an entry here.
  //
  // "review": {
  //   "widget": {
  //     "repo": "acme/widget",
  //     "skills": ["security", "back-end"],
  //     "post": true
  //   },
  //   "platform": {"forge": "gitlab", "owner": "platform", "drafts": false}
  // },

  // Agents: named workflows run with `apogee analyze --agent <name>` -- a persona
  // from prompt files, an optional output schema the answer must satisfy, and a
  // TOOL POLICY that is the agent's permission model: read-only registers only
  // tools that never write (so a run never blocks on a prompt), all puts it under
  // the gate above like chat, none registers nothing. Seven agents are built in
  // -- security-review, release-notes, merge-request, code-review, test-gaps,
  // doc-drift and meeting-minutes -- with their files under prompts/ and schemas/
  // (seeded by `apogee check --fix`, never overwritten once present, so edit
  // them freely). An entry here overrides a bundled agent of the same name;
  // `apogee agents create` scaffolds a new one. Relative paths are read against
  // this data directory.
  //
  // "agents": {
  //   "security-review": {
  //     "model": "local",              // pin a backend; blank = models.default
  //     "tools": "read-only",          // read-only | all | none
  //     "prompts": ["prompts/security-review.txt"],
  //     "schemas": ["schemas/security-review-output.json"],
  //     "save_subdir": "security-review"
  //   },
  //   "release-notes": {
  //     "tools": "read-only",
  //     "prompts": ["prompts/release-notes.txt"],
  //     "schemas": ["schemas/release-notes-output.json"],
  //     "save_subdir": "release-notes"
  //   },
  //   "merge-request": {
  //     "collection": "adrs",          // retrieved from on every run (this agent's auto_rag)
  //     "tools": "read-only",
  //     "prompts": ["prompts/merge-request.txt"],
  //     "schemas": ["schemas/merge-request-output.json"],
  //     "save_subdir": "merge-request"
  //   }
  // },

  "backends": {

    // Any entry below may also carry a system_prompt: the system prompt
    // `apogee complete` sends on it when -s/--system names none.
    //   "system_prompt": "Answer in one short paragraph."

    // ── Anthropic (API billing plan) ────────────────────────────────────────────
    // Uses the Messages API directly with your own key. For the subscription
    // plan -- driving the `claude` CLI you are already logged into -- see the
    // claude-cli backend, which arrives after v0.1.0.
    // "claude": {
    //   "type": "anthropic",
    //   "api_key": "${ANTHROPIC_API_KEY}",
    //   "model": "claude-sonnet-5",
    //   "context_size": 200000,
    //   "max_tokens": 8192
    // },
    //
    // A vendor's own server-side tools -- its web search, its code execution --
    // run on the vendor's servers under your key, where Apogee's permission
    // prompts cannot see what they reach. They stay off until an entry lists
    // them, and listing one is your consent for that vendor to run it
    // (openai and google entries take the same names):
    //   "server_tools": ["web_search", "code_execution"]
    // Every use is said as a tool line while the answer streams;
    // `apogee config set-backend <name> --server-tools web_search` writes it.

    // ── OpenAI ──────────────────────────────────────────────────────────────────
    // embedding_model is what this entry uses when it EMBEDS rather than chats;
    // unset means text-embedding-3-small. One key serves both.
    // "gpt": {
    //   "type": "openai",
    //   "api_key": "${OPENAI_API_KEY}",
    //   "model": "gpt-5",
    //   "context_size": 128000
    //   // "embedding_model": "text-embedding-3-large"
    // },

    // ── Google ──────────────────────────────────────────────────────────────────
    // embedding_model: unset means gemini-embedding-001.
    // "gemini": {
    //   "type": "google",
    //   "api_key": "${GEMINI_API_KEY}",
    //   "model": "gemini-2.5-pro",
    //   "context_size": 1048576
    //   // "embedding_model": "gemini-embedding-001"
    // },

    // Any API entry above may also carry a price: what you pay its vendor per
    // million tokens, in usage.currency. A member's cost limit is estimated
    // from it, never a bill, and Apogee carries no price list.
    // `apogee config set-backend <name> --price 3/15` writes it:
    //   "price": {"input_per_million": 3, "output_per_million": 15}

    // ── Claude through the official CLI (subscription plan) ────────────────────
    // The subscription-auth path: Apogee spawns the `claude` binary you already
    // installed and logged into, as a long-lived child process. It never reads
    // your credentials -- not ~/.claude, not a keychain, not a session file.
    //
    // binary: resolved from PATH when unset.
    // mode:   subscription (default) uses whatever your CLI is logged into.
    //         bare passes --bare, which skips hook/MCP/CLAUDE.md discovery AND
    //         disables subscription auth -- the child then needs an API key.
    //         Right for CI; wrong on your own machine.
    //
    // Watch out for ANTHROPIC_API_KEY: if it is set in your environment, the CLI
    // prefers it over your subscription login, which quietly bills per token.
    // "claude-sub": {
    //   "type": "claude-cli",
    //   "mode": "subscription"
    //   // "binary": "/usr/local/bin/claude",
    //   // "model": "claude-sonnet-5"
    // },

    // ── Gemini through the official CLI (subscription plan) ────────────────────
    // The subscription-auth path for Google, beside the API-billing `google`
    // entry above -- both can live in this file at once, chosen per entry.
    // Apogee spawns the `gemini` binary you installed and signed into with your
    // Google account. It never reads your credentials -- not ~/.gemini, not a
    // keychain, not a session file.
    //
    // binary: resolved from PATH when unset.
    // There is no `mode` here: this CLI has no auth modes, so setting one is an
    // error rather than a no-op. For an API key, use the `google` entry above.
    //
    // Watch out for GEMINI_API_KEY: if it is set in your environment, the CLI
    // prefers it over your Google login, which quietly bills per token -- the
    // same trap ANTHROPIC_API_KEY sets for the claude-cli entry.
    //
    // Two flags are pinned and not configurable, because this CLI runs tools
    // while it answers: --approval-mode plan (read-only) and --skip-trust. The
    // second is not optional -- without it the CLI silently downgrades the
    // read-only pin to its default in an untrusted folder, and refuses to run
    // headless at all.
    // "gem-sub": {
    //   "type": "gemini-cli"
    //   // "binary": "/usr/local/bin/gemini",
    //   // "model": "gemini-3.5-flash"
    // },

    // ── Ollama through its CLI ──────────────────────────────────────────────────
    // Apogee runs the `ollama` binary you installed, once per turn, against the
    // Ollama server you already run. It never starts one: with no server
    // reachable at host the turn is refused, since a server Apogee brought up
    // would be a listening socket of its own. model is required -- there is no
    // default to run -- and `apogee providers scan --register` writes this
    // entry when Ollama has exactly one model.
    //
    // binary: resolved from PATH when unset.
    // host:   where that server listens, as host:port; unset means
    //         127.0.0.1:11434, Ollama's own default.
    // "ollama": {
    //   "type": "ollama-cli",
    //   "model": "gpt-oss:20b-cloud"
    //   // "binary": "/usr/local/bin/ollama",
    //   // "host": "127.0.0.1:11434"
    // },

    // ── Local inference via llama.cpp ───────────────────────────────────────────
    // Runs in-process: no server and no listening socket. The model STAYS LOADED
    // between turns, which is what keeps a multi-turn chat warm -- each turn adds
    // only its new tokens to the KV cache instead of re-reading the conversation.
    // model_path is any GGUF you supply -- Apogee ships none and curates none, so
    // any model you point it at will run.
    //
    // context_size unset means 32768 tokens, or the model's trained window when
    // that is smaller, or less when free memory cannot hold it. Set it to trade
    // memory against conversation length: the cache is allocated up front, and a
    // model's whole trained window can cost gigabytes -- 16 GiB on Qwen3.8-27B.
    // cache_type is how that cache is kept: q8_0 (the default) takes about half
    // of f16's memory, q4_0 about a quarter. A model that cannot take q8_0 falls
    // back to f16; a type you name is used as written. `apogee models info
    // <backend>` shows the window and what its cache costs.
    // idle_unload_seconds releases the weights after a quiet spell -- worth
    // setting if you switch between a local and a cloud backend in one session,
    // since the model is the largest thing the process holds.
    // A local model samples the way its file recommends (the general.sampling.*
    // keys a conversion writes), else as its family's model card advises, else
    // greedily. -t and a temperature here outrank both; top_p, top_k, min_p,
    // repeat_penalty and presence_penalty sit beside it, and a seed makes sampled
    // answers repeat. Temperature 0 is greedy. `apogee models info <backend>`
    // shows what is in force and where each value came from.
    // thinking -- on (the default), off or auto -- is whether a reasoning model
    // thinks before it answers; auto decides per question, through the utility
    // model when one is set. thinking_budget caps the tokens it may think for.
    // Both work on cloud backends too, mapped to each vendor's own control;
    // --think and --think-budget, and /think in a chat, outrank them.
    // mcp_serve lists the model calls `apogee mcp serve` may make on an entry
    // for another MCP host -- complete, the one there is: a prompt in, this
    // model's answer out, at most 1024 tokens a call (fewer when the entry's
    // max_tokens is lower). Nothing is served until an entry lists it, and
    // only an entry whose provider says it is local and unmetered may, since a
    // served call runs on the host's initiative. `apogee config set-backend
    // local --mcp-serve complete` writes it:
    //   "mcp_serve": ["complete"]
    // adapters applies LoRA adapters over the model as it loads -- GGUF LoRA
    // files, each set on every context at its scale (1 unless given), never
    // merged into the weights, so a fine-tune is a small file beside its base.
    // Each is pinned to the exact weights it was registered over: once the
    // weights at model_path change, the entry refuses to load until it is
    // pinned again. `apogee config set-backend local --adapters
    // <file.gguf>[:<scale>],...` writes the list, the pins with it:
    //   "adapters": [{"path": "/adapters/style.gguf", "scale": 0.8, "base_sha256": "..."}]
    // "local": {
    //   "type": "llamacpp",
    //   "model_path": "${HOME}/.cache/llms/my-model.gguf"
    //   // "context_size": 65536,
    //   // "cache_type": "q8_0",
    //   // "temperature": 0.7,
    //   // "top_p": 0.8,
    //   // "seed": 42,
    //   // "thinking": "auto",
    //   // "thinking_budget": 2048,
    //   // "idle_unload_seconds": 900
    // },

    // ── Local vision ────────────────────────────────────────────────────────────
    // A local model can read images when you also point it at that model's
    // multimodal projector -- a separate "mmproj" GGUF, usually published beside
    // the model itself. It is a field of its own rather than something Apogee
    // guesses: projectors have no reliable naming relationship to their model, and
    // the wrong one produces nonsense instead of an error.
    //
    // Needs a build with -DAPOGEE_ENABLE_LLAMA=ON. Without an mmproj_path the
    // entry is text-only and `--image` is refused with a message saying so.
    //
    // `apogee models info <backend>` tells you which of your files is which: a
    // projector reports as one rather than as a model.
    // "vision": {
    //   "type": "llamacpp",
    //   "model_path": "${HOME}/.cache/llms/SmolVLM-500M-Instruct-Q8_0.gguf",
    //   "mmproj_path": "${HOME}/.cache/llms/mmproj-SmolVLM-500M-Instruct-Q8_0.gguf"
    // },

    // ── Local inference via MLX (Apple silicon) ─────────────────────────────────
    // Opt-in, beside llama.cpp -- which stays the default local runtime on every
    // platform. Apple's MLX runs a Hugging Face model directory (config.json, the
    // tokenizer files and SafeTensors weights: an mlx-community build, or a
    // snapshot you already hold) in a Python child over pipes. One child per chat
    // holds the model and its cache across turns; it never opens a port, and its
    // warnings stay off your screen. Tools go through the model's own chat
    // template. It needs mlx-lm in the environment Apogee owns, never the system
    // Python:
    //   apogee train setup --with mlx
    // Off Apple silicon, or without that environment, the entry is refused with
    // the fix named, and `apogee check` has an MLX row saying what it found.
    // Sampling, thinking and max_tokens work as on a llamacpp entry -- the
    // model's generation_config.json is its authors' recommendation -- and
    // context_size is the window Apogee warns and compacts at.
    // adapters applies one adapter directory over the model as it loads --
    // what mlx-lm's training writes (adapter_config.json beside its weights),
    // at the scale it was trained with -- pinned to the model directory's
    // weights as a llamacpp entry's are:
    //   apogee config set-backend mlx --adapters <adapter directory>
    // draft runs a drafter beside the model -- an MLX directory mlx-vlm builds
    // from a draft head, such as one of Gemma 4's assistants -- whose proposed
    // tokens the model checks through mlx-vlm's speculative path, so only how
    // fast an answer comes changes. A drafter pairs only with a base of its
    // family and width, the one its record names. draft_block_size is the
    // tokens one drafting round proposes, plus one: 2 to 16, unset meaning the
    // drafter's own. `apogee models convert <a draft head> --mlx` makes one,
    // and `apogee config set-backend mlx --draft <its directory or handle>`
    // writes it, refused when it does not pair:
    //   "draft": "${HOME}/models/gemma-4-assistant-mlx",
    //   "draft_block_size": 4
    // "mlx": {
    //   "type": "mlx",
    //   "model_path": "${HOME}/models/Llama-3.2-3B-Instruct-4bit"
    //   // "temperature": 0.6,
    //   // "idle_unload_seconds": 900
    // },

    // ── User-supplied embedding backend (vector RAG) ────────────────────────────
    // No embedding model ships with Apogee. To enable vector retrieval, point
    // model_path at a local GGUF -- a dedicated embedding model is best, though a
    // general instruct model works (mean-pooled, with variable quality). Then
    // uncomment default_embedding above. A collection must be ingested and
    // queried by the SAME model, so pick once or re-ingest after changing it.
    // "embedder": {
    //   "type": "llamacpp",
    //   "model_path": "${HOME}/.cache/llms/my-embedder.gguf",
    //   "context_size": 2048
    // },

    // ── Mock ────────────────────────────────────────────────────────────────────
    // Answers from a canned script with no network and no model. Useful for
    // trying the CLI out, and for tests.
    // "mock": {
    //   "type": "mock"
    // }
  }

  // How operational status output is displayed.
  //   line    (default) one self-overwriting status line on a terminal
  //   verbose every status message as a permanent line -- good for logs
  //   quiet   no status output at all
  // "status_mode": "line",

  // "color": false turns off ANSI color everywhere. When unset, color is enabled
  // on a terminal unless NO_COLOR is set or --no-color is passed.
  // "color": true,

  // ── Retrieval (RAG) ──────────────────────────────────────────────────────────
  // Collections are made by `apogee embed ingest <name> <path>`; the first ingest
  // of a new name registers it under `embeddings` below, creating that section
  // on first use. Registration is a convenience, not a requirement -- a
  // collection works the moment its file exists. Every write here goes through
  // the comment-preserving editor, so this commentary survives it.
  //
  // auto_rag names ONE collection to retrieve from on every turn without typing
  // --rag. The flag still wins: `--rag other` for a single run, `--rag ""` to
  // switch it off for a single run. Read each turn, so an edit here takes effect
  // on the next question rather than the next session. The status line always
  // says when context was injected this way.
  // "auto_rag": "notes",

  // Each collection can also say HOW it is searched. Three retrievers exist:
  //   lexical  BM25 full-text; needs no model and no network (the floor)
  //   vector   cosine over embeddings; needs an embedding backend, and the
  //            collection must have been ingested with that same model
  //   hybrid   both, fused by rank (never by score); explicit only -- auto
  //            never picks it
  // With nothing set, `auto` picks vector when the collection's vectors match
  // the embedding backend that would answer, else lexical -- and never spends
  // money on your behalf to build vectors: ingesting a whole collection through
  // a paid embedder (openai, google) takes `--retriever vector` or a
  // `"retriever": "vector"` pin, while answering a question against one already
  // built is one small call and is allowed. A local embedder costs nothing
  // either way.
  //
  // rerank names a backend that reorders retrieved chunks with one generation
  // call and drops the ones that only share words with the question. Every
  // failure of the judge falls back to the raw order and says so.
  //
  // "embeddings": {
  //   "notes": {
  //     "chunk_size": 512,          // codepoints per chunk; the default for re-ingests
  //     "chunk_overlap": 64,        // codepoints shared between neighbouring chunks
  //     "description": "Meeting notes"
  //     // "backend": "embedder",   // which entry embeds this collection (default: models.default_embedding)
  //     // "retriever": "auto",     // lexical | vector | hybrid | auto -- checked by `apogee check`
  //     // "rerank": "off",         // a backend name, on (the utility model), or off
  //     // "graph": {               // the knowledge graph over this collection (apogee graph)
  //     //   "enabled": true,         // set by the first successful `apogee graph build`
  //     //   "extract_backend": "local", // the backend `graph build` extracts with
  //     //   "hops": 1,               // expansion depth at retrieval (1 or 2)
  //     //   "max_entities": 8        // neighbour entities an expansion injects, at most
  //     // }
  //   }
  // },

  // ── Named graphs (one knowledge graph over several collections) ──────────────
  // A per-collection graph cannot see across collection boundaries: the same
  // person, system or project mentioned in `docs`, `meetings` and `tickets`
  // becomes three disconnected twins. A named graph spans its member
  // collections into ONE node per entity, in its own database under
  // embeddings/graphs/, built by `apogee graph build <name>` (the first build
  // creates it -- an installer never does). A built named graph takes retrieval
  // precedence for its members; their own graph blocks are left as they are.
  // Managed by `apogee config add-graph` / `delete-graph`. A graph's name must
  // not collide with a collection's -- `apogee check` fails the collision.
  //
  // A named graph can hold code too: `sources` lists source trees parsed with
  // tree-sitter -- files, modules, classes and functions, and the calls,
  // imports, bases and type references between them, each `file:line` -- with
  // no model, no key and no network. `apogee graph build --source <dir> --graph
  // <name>` adds one (and the entry, when it is new); `apogee graph update
  // <name>` re-parses only the files that changed. `languages` limits which
  // grammars are used (c, cpp, python, javascript, typescript, tsx, go, rust,
  // java, csharp, ruby, bash, swift); empty means all.
  //
  // "graphs": {
  //   "work": {
  //     "collections": ["docs", "meetings"]   // the member collections
  //     // "sources": ["/path/to/repo/src"],  // source trees parsed into the same graph
  //     // "languages": ["cpp", "python"],    // only these grammars (default: all)
  //     // "extract_backend": "local",        // the backend `graph build work` extracts with
  //     // "hops": 1,                         // expansion depth at retrieval (1 or 2)
  //     // "max_entities": 8                  // neighbour entities an expansion injects, at most
  //   }
  // },

  // ── Attachments (/attach, --attach, @ mentions) ──────────────────────────────
  // A file, folder or glob attached to a chat is indexed in the chat's own
  // store, and a folder of code is also parsed into the chat's code graph --
  // its functions, classes, calls and imports, with no model -- which the
  // chat's turns and graph tools then walk. `graph` is what an attach does
  // with a folder of code when nothing on the line says otherwise:
  //   code  build its code graph
  //   off   index its chunks alone
  // Unset, a chat builds the graph and `complete`'s one-shot does not; set, it
  // holds for both. One attach overrides it: `/attach src --graph=off`, or
  // `apogee complete "..." --attach src --graph=code`. An @ mention is a bare
  // path, so it always takes this default.
  // "attachments": {
  //   "graph": "code"
  // },

  // ── Terminal display ─────────────────────────────────────────────────────────
  // Answers are Markdown. On a terminal, `chat` and `complete` render it as it
  // streams -- bold, lists, quotes, code blocks, tables -- and a pipe, machine
  // mode and the saved transcript always keep the model's text as written.
  // "markdown": false shows the text as written on the terminal too; `--raw`
  // does the same for one run.
  //
  // A model's reasoning, while it streams, is shown as one line of what it is
  // doing, written every few seconds by the utility model
  // (models.default_utility) when that model is local and is not the chat
  // model itself; the chat model pauses while each line is written. "raw"
  // shows the reasoning itself instead. `/thinking-display` flips it for one
  // chat. Machine mode and `serve` always carry the reasoning as it streams.
  // "ui": {
  //   "markdown": true,
  //   "thinking_display": "summary"
  // },

  // ── Knowledge (captured decisions) ───────────────────────────────────────────
  // `apogee knowledge capture` distils a conversation into one canonical record
  // -- the why behind a decision, what was chosen, whether it shipped -- and
  // stores it in an ordinary collection (the default is `knowledge`, registered
  // under `embeddings` above on first use), with the raw conversation archived
  // privately under knowledge/raw/. `/capture` in chat does the same for the
  // live conversation using the model already loaded.
  //
  // auto_capture distils one record from every interactive chat that ends
  // cleanly. Off by default: it costs a generation call per session, and most
  // chats carry nothing worth keeping.
  // "knowledge": {
  //   "auto_capture": false,
  //   "db": "knowledge"           // the collection records go into
  // },

  // ── Memory (recall across chats) ─────────────────────────────────────────────
  // A finished chat of two turns or more is summarised once -- what was asked,
  // decided and stated -- by the utility model (or the chat's own model when it
  // is local), and its summary kept privately under memory/. A new chat's turns
  // then recall the few past chats, and recorded decisions, that bear on the
  // question, reported as `[memory] 2 past chats, 1 decision`. Only `chat` and
  // `task` -- whose turns are chat turns -- recall, never `complete`, agents or
  // `serve`. `--no-recall` turns it off for a run, `/recall off` for a session,
  // and `/private` keeps a chat from ever being summarised.
  // "memory": {
  //   "recall": true
  // },

  // ── Audit (who changed, approved or used what) ───────────────────────────────
  // Every config change, admin write, refusal and served request is recorded
  // under audit/, one private file per day, as names and outcomes -- never a
  // prompt, a key or a token. `apogee audit list` reads it. keep_days is how
  // many days are kept (1 to 3650); there is no off switch.
  // "audit": {
  //   "keep_days": 90
  // },

  // ── Tasks (how many run at once on a server with people) ─────────────────────
  // owner_slots are yours alone: no member's task ever takes one, so your own
  // `apogee task run` never waits behind a member's. Members share
  // member_slots (0 refuses their tasks), each running at most per_member.
  // On `apogee serve` a task with no free slot waits its turn -- members' in a
  // fair order between people -- and at most queue_per_member wait per person.
  // At a terminal a busy slot refuses, as one task at a time always did.
  // "tasks": {
  //   "owner_slots": 1,
  //   "member_slots": 1,
  //   "per_member": 1,
  //   "queue_per_member": 10
  // },

  // ── Usage (what each person served used) ─────────────────────────────────────
  // `apogee serve` counts what each person it serves used, one private file a
  // month under usage/, and holds a member to the cloud limit you grant
  // (`apogee people access NAME --cloud BACKEND --limit tokens:N/day`).
  // `apogee usage` reads it. currency labels every price; it is never
  // converted.
  // "usage": {
  //   "currency": "USD"
  // },

  // ── Serving (apogee serve) ───────────────────────────────────────────────────
  // How clients connect to `apogee serve`, the one command that listens on a
  // port. Every key is serve's default until a flag replaces it for one run
  // (each key's flag is named beside it), and nothing else reads the section.
  // `apogee config set serve.<key> <value>` writes one; `apogee config get
  // serve` reads them all. A running serve applies a change the next time it
  // starts. A non-loopback bind needs allow_remote, as --bind needs
  // --allow-remote: the inference plane is unauthenticated by design.
  // "serve": {
  //   "bind": "127.0.0.1",      // --bind: the host serve listens on
  //   "port": 8080,             // --port: 0 picks a free one
  //   "allow_remote": false,    // --allow-remote: permit a non-loopback bind
  //   "tls": "auto",            // --tls: auto (on off loopback), on, or off
  //   "tls_cert": "/path/cert.pem",  // --tls-cert: in place of the self-signed one
  //   "tls_key": "/path/key.pem",    // --tls-key: its private key, owner-only
  //   "devices_only": false,    // --devices-only: inference for paired devices only
  //   "openai_door": true,      // --no-openai-door: off, the OpenAI routes answer 404
  //   "tools": false,           // --tools: let a served model call tools
  //   "session_ttl": 60         // --session-ttl: idle minutes (0 keeps sessions)
  // },

  // ── Training (fine-tuning local models) ──────────────────────────────────────
  // The training track runs its Python drivers -- dataset preparation and the
  // trainers -- inside a virtual environment Apogee owns under training/venv/,
  // never the system Python. `apogee train setup` creates it (or the first
  // command that needs it asks, on a terminal). `python` names the interpreter
  // that environment is seeded FROM; empty means python3 on PATH. Datasets
  // live under training/datasets/ (`apogee datasets`), the bundled kits under
  // training/kits/, runs under training/runs/ and promoted GGUFs under
  // training/versions/ (`apogee train`).
  //   trainer          auto (mlx on Apple Silicon, peft with nvidia-smi), mlx, or peft
  //   judge_backend    the backend that judges eval items with no `expected`
  //                    substring, pairwise against the untuned base; unset
  //                    means those items skip and auto-pass (loudly)
  //   eval_suite_path  the suite `train eval` runs without --suite
  //   retain_versions  promoted GGUFs kept per backend (default 3; 0 keeps all)
  //   gate_mode        hard (default: promote refuses an unevaluated or failing
  //                    run) or soft (a warning instead)
  //   pipelines        named multi-stage pipelines (`apogee train pipeline run
  //                    --pipeline <name>`): a student snapshot and ordered stages,
  //                    each a fresh LoRA on the previous stage's fused weights,
  //                    gated on the union of every prior suite plus its own at
  //                    100%; a stage's dataset and eval_suite are names or paths
  //                    as `train run --dataset` and `train eval --suite` take
  //                    them; rehearsal_fraction mixes a deterministic sample of
  //                    the prior datasets into a stage (default 0)
  //   regimes          named regimes (`apogee train regime run <name>`): a
  //                    teacher distils a dataset per kit, the kits become one
  //                    gated pipeline over the student, the last passing stage
  //                    is promoted as promote_as; flags override every field
  //   cycle            the unattended loop `apogee train cycle run` performs one
  //                    gated pass of, from launchd or cron: the pipeline it runs
  //                    (every stage's dataset replaced by the merged sources),
  //                    the backend a pass promotes into, the sources -- a
  //                    `directory` queue of *.jsonl (default training/cycle/
  //                    queue/) and/or `sessions`, your own chats, ONLY with
  //                    "log_consent": true (they are your data, and a model
  //                    trained on its own answers reinforces its mistakes),
  //                    optionally filtered by backend and since -- the anchor gate
  //                    (regression_threshold, default 0: strict no-regression
  //                    against the last passing cycle AND the pinned anchor;
  //                    anchor_version pins one, else the first passing cycle
  //                    sets it) and the circuit breaker (circuit_breaker_k,
  //                    default 3: consecutive failures that halt the loop until
  //                    `apogee train cycle resume`; 0 disables it)
  // "training": {
  //   "python": "/usr/bin/python3",
  //   "trainer": "auto",
  //   "judge_backend": "paid",
  //   "eval_suite_path": "~/.apogee/training/suites/mine.jsonl",
  //   "retain_versions": 3,
  //   "gate_mode": "hard",
  //   "pipelines": {
  //     "skills": {
  //       "student": "Qwen--Qwen2.5-0.5B",
  //       "stages": [
  //         {
  //           "name": "instructions",
  //           "dataset": "instructions",             // training/datasets/instructions.jsonl
  //           "eval_suite": "instruction-following", // a kit's inline suite, a suites/ name, or a path
  //           "iters": 500
  //         },
  //         {
  //           "name": "reasoning",
  //           "dataset": "maths",
  //           "eval_suite": "reasoning",
  //           "iters": 500,
  //           "rehearsal_fraction": 0.1
  //         }
  //       ]
  //     }
  //   },
  //   "regimes": {
  //     "everything": {
  //       "teacher": "paid",
  //       "student": "Qwen--Qwen2.5-0.5B",
  //       "kits": ["instruction-following", "reasoning"],
  //       "promote_as": "qwen-tuned"
  //     }
  //   },
  //   "cycle": {
  //     "pipeline": "skills",
  //     "backend": "qwen-nightly",
  //     "regression_threshold": 0.0,
  //     "circuit_breaker_k": 3,
  //     "sources": [
  //       {"type": "directory"},              // training/cycle/queue/*.jsonl
  //       {
  //         "type": "sessions",
  //         "log_consent": true,
  //         "backend": "qwen-nightly",
  //         "since": "2026-09-01"
  //       }
  //     ]
  //   }
  // }
}
)APOGEE";

}  // namespace

std::string_view config_template() noexcept {
    return kConfigTemplate;
}

void save_config_template(const std::filesystem::path& path, bool force) {
    if (!force && std::filesystem::exists(path)) {
        throw ConfigEditError(path.string() +
                              ": config already exists; pass --force to overwrite it");
    }
    // Owner-only from its first byte (63g), its folders too: the config is
    // where an inline key is written.
    write_file_atomically(path, config_template(), /*private_mode=*/true);
}

}  // namespace apogee::harness
