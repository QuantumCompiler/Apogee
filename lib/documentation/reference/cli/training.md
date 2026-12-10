# Training

The reference for fine-tuning local models with Apogee: the Python boundary,
datasets and training kits, the run itself -- `apogee train
run|eval|promote|rollback|versions|status` -- and the orchestration over
runs: multi-stage **pipelines** under a cumulative gate, **regimes** that
distil a teacher across kits in one command, and the unattended,
scheduler-invoked **cycle** with its anchor gate and circuit breaker.

Apogee fine-tunes **full-weight SafeTensors snapshots** and promotes the
result to a GGUF a `llamacpp` backend runs -- or, on Apple silicon with
`--target mlx`, registers the fused SafeTensors themselves as an `mlx`
backend, with no conversion at all (see `train promote`).

## The Python boundary

Training execution is Python -- `mlx_lm` on Apple Silicon,
`transformers`/`peft`/`trl`/`bitsandbytes` on CUDA, the `datasets` library
for Parquet -- and none of it is assumed installed. Apogee owns a **virtual
environment under its data directory**:

```
~/.apogee/training/venv/          the environment (never the system Python)
~/.apogee/training/scripts/       the shipped Python drivers, seeded by `apogee check --fix` (the trainers', the mlx backend's mlx_generate.py, and mlx_convert.py for `models convert --mlx`)
~/.apogee/training/scripts/convert/  llama.cpp's converter, vendored at the pinned revision
~/.apogee/training/kits/          the bundled training kits, seeded the same way
~/.apogee/training/regimes/       the shipped regime specs, seeded the same way; yours beside them
~/.apogee/training/datasets/      trainer-ready datasets, one .jsonl per dataset
~/.apogee/training/datasets/raw/  downloaded dataset files, for `datasets prepare`
~/.apogee/training/runs/<id>/     one directory per run: manifest.json, adapters/
~/.apogee/training/versions/      one ledger per backend (<backend>.json), its promotion lock (<backend>.promote.lock), and adapter versions (<backend>/v<N>.lora.gguf, or the directory <backend>/v<N>.lora)
~/.apogee/training/suites/        your hand-written eval suites
~/.apogee/training/pipelines/<id>/ one manifest per pipeline run (its stage runs live under runs/), and pipeline.lock while a process runs it
~/.apogee/training/regime/<id>/   a regime's synthesised dataset and materialised suite per kit
~/.apogee/training/cycle/         the cycle's history.json, cycle.lock, queue/ (and consumed/), work/
```

The `training` row is private (`0700`): a dataset mined from your sessions
holds your own words.

### `apogee train setup`

```bash
apogee train setup                        # create the environment, install nothing
apogee train setup --with prepare         # + the `datasets` library, for Parquet
apogee train setup --trainer auto         # + the trainer stack for this host
apogee train setup --trainer mlx --with convert
apogee train setup --with mlx-video       # Wan to MLX: mlx-video from a reviewed GitHub commit
apogee train setup --with mlx-audio       # Kokoro on MLX: mlx-audio, with torch and misaki
apogee train setup --python python3.12    # this Python for a new environment, this run
apogee train setup --rebuild              # remake it on a Python every set runs on (asked)
```

Creates `training/venv/` with `python -m venv`, then installs the requirement
sets asked for with the environment's own pip. **Which Python** (since M19,
2026-10-21): the newest interpreter on PATH -- `python3.<minor>`, `python3`,
`python`, each asked its version -- that every set this host can install
runs on, because one environment serves them all. Each set's range is
carried from its packages' published `requires_python` (read 2026-10-21):
`voice` runs on `>=3.10,<3.13` (Kokoro and misaki), `mlx` on `>=3.11`
(mlx-lm), since 53k `mlx-video` on `>=3.11` (its `pyproject.toml` at
the pinned commit), and since 53m `mlx-audio` on `>=3.10,<3.13` (mlx-audio,
and the misaki its Kokoro speaks through; read 2026-10-22), every other set on
`>=3.10` -- so an Apple-silicon Mac whose
`python3` is 3.13 or newer gets its environment from a 3.12 or 3.11 beside it,
and setup says which and why. `training.python` in the config (`config set
training.python <path>` writes it), or `--python` for one run, is used as
given; one outside a requested set's range is refused before anything is
installed, naming both. No interpreter is ever downloaded: with none that
fits, setup says what it found and where one comes from (`brew install
python@3.12`).

An environment already there is kept. A set its Python does not run on is
refused before pip, naming `apogee train setup --rebuild --with <set>`;
`--rebuild` chooses again, asks `[y/N]` at a terminal (on a pipe it needs
`--yes`), and reinstalls every set the environment held, in its order -- a
rebuild that fails puts the old environment back as it was. `apogee check`'s
`python env` row names the environment's Python, and a set's row that its
Python cannot take names that rebuild.

Nothing else ever installs a Python package. Every install's last step,
`apogee bootstrap` (51), runs this command for the sets this host can
install -- `APOGEE_MINIMAL_INSTALL=1` skips it -- but never for `mlx-video`
or `mlx-audio`, which are opt-in (53k, 53m): the bootstrap says each skipped
and names `apogee train setup --with mlx-video` or `--with mlx-audio`. Otherwise a command that needs the environment and
finds it missing asks on a terminal, and on a pipe refuses naming this
command.

| Set | Packages | Needed by |
|---|---|---|
| `prepare` | `datasets` | Parquet in `datasets prepare` (JSON, JSONL and CSV need nothing) |
| `mlx` | `mlx-lm` | `train run --trainer mlx`, the Apple Silicon trainer; an `mlx` backend, which runs a model directory through it for chat and `complete`; and `models convert --mlx`, which converts a SafeTensors language model into an MLX directory with its converter -- and, with `--text-only`, the language model alone of a set that also sees or hears, its towers left out |
| `peft` | `torch`, `transformers`, `peft`, `bitsandbytes`, `accelerate` | `train run --trainer peft`, the CUDA trainer |
| `convert` | `torch`, `transformers`, `gguf`, `numpy`, `sentencepiece`, `protobuf` | `train promote`'s GGUF conversion (not `--target mlx`, which converts nothing) |
| `mlx-vlm` | `mlx-vlm` | an `mlx` backend over a vision model reading pictures as they are; without it such a model's pictures go to the `vision` role, and `apogee check` says so. Since 53f also `models convert --mlx` of a set whose `config.json` declares a vision, audio or omni tower (`vision_config`, `audio_config`, `thinker_config`): built through mlx-vlm's own converter with its towers kept, and recorded as kind `vision`, so an `mlx` backend over it runs every turn through mlx-vlm, text included. MLX is offered such a set where the mlx-vlm installed builds its type, read from its own `models/`; otherwise `--text-only` where mlx-lm builds it, and `models info` says which. Its floor, `0.6.1` (read 2026-10-21), is the first release that builds Qwen3-Omni, Gemma 4's unified model and Qwen 3.5; an environment holding an older one keeps it until this set is installed again. Since 53g it is also how an `mlx` backend hears: over an omni model mlx-vlm built (recorded `vision`, its `config.json` declaring an `audio_config` or a `thinker_config`), with the installed mlx-vlm holding its type's module, an attached recording is heard as it is on the turn it is attached and read as its transcript after; any other `mlx` backend has its recordings transcribed by the `transcription` role, as before |
| `mlx-embeddings` | `mlx-embeddings` | since 53h, an embedding model on MLX: `models convert --mlx` of a set sentence-transformers publishes (its `modules.json` naming a Pooling module) builds it whole -- its encoder, and the dense layers its pooled vector passes through -- through mlx-embeddings' own converter, and records it as kind `embedding`. MLX is offered such a set, second after its GGUF, exactly where the mlx-embeddings installed builds its `model_type`, read from its own `models/`; without this set, or for a type it has no module for, the set converts to GGUF alone and `--mlx` is refused as before. `config scan --register` registers what it built as an `mlx` entry, which embeds through the seeded `mlx_embed.py` -- one child holding the model, batches of 64 texts, unmetered -- for the `embedding` role (`config set-default-embedding`), and answers no chat; its vectors are as wide as its `config.json` says (`models info`'s `vectors:` line), and a collection it vectorises is bound to that backend's own space (`mlx:<model>`), so the same set's GGUF build is another model to it. Since 55e the entry's adapter applies here too -- the one mlx-lm adapter directory `config set-backend --adapters` pins, handed to mlx-embeddings as its `adapter_path` -- and the space is named with it (`mlx:<model> + adapters <id>`), so vectors made through one adapter fall to lexical under another or none. Its floor, `0.1.0` (read 2026-10-21), is the first release whose `gemma3_text` pools before its dense layers and converts its padding mask, as the module this route was read against does; it brings mlx-vlm and mlx-lm with it |
| `mlx-video` | `mlx-video @ git+https://github.com/Blaizzy/mlx-video.git@87db56a51758fefb748a359b90a5283bb8ba4837`, `torch` | since 53k, Wan's original layout on MLX: `models convert --mlx` of a Wan set pulled whole (`models info`'s `wan_layout` saying `whole`: its transformer beside its T5 text encoder and VAE checkpoints) builds it through mlx-video's own Wan converter -- `mlx_video.models.wan_2.convert` at that commit; both its READMEs name module paths the commit lacks -- into an MLX video model's directory (`config.json`, `t5_encoder.safetensors`, `vae.safetensors` and the transformer's weights), recorded as kind `video`, which no backend runs and `config scan` registers as nothing -- and, since 53l, which `apogee video generate` runs on MLX through mlx-video's own Wan generator (`mlx_video.models.wan_2.generate`'s `generate_video` at that commit) under the seeded `video_generate_mlx.py`, its T5 tokenizer read from the `google/umt5-xxl/` the Wan set it was converted from stores, never the hub. MLX is offered such a set exactly where it is whole and this set is installed -- mlx-video's converter module and the `torch` it loads the checkpoints through, read from their files -- and otherwise refused naming what is missing, the checkpoints or this setup. Its precisions are its converter's: `4bit` (the default, its README's), `8bit`, `bf16`, `f16`; the size it says is its README's, only where that states one (the 1.3B's and the 14B's transformer, in bf16 and at 4 bits -- none for TI2V-5B). **Opt-in only**: mlx-video is on no index (its README installs it from GitHub, its Releases are empty), so pip builds it with git from the one commit Apogee reviewed -- main's head on 2026-10-21, the merge of its pull request #23, dated 2026-05-13 -- and the bootstrap never installs it; `train setup` says so as it installs, and refuses before pip where git is not on PATH. A later commit is a deliberate bump. It brings mlx-vlm and mlx-lm with it |
| `mlx-audio` | `mlx-audio`, `misaki[en]`, `torch` | since 53m, a voice model on MLX: `models convert --mlx` of a voice model `models pull` stored as Kokoro publishes it (the `voice` format: `config.json`, a PyTorch checkpoint and `voices/*.pt`) reads that checkpoint and its voice packs through torch into SafeTensors -- the checkpoint's modules flattened under their own names, each pack its `voice` tensor -- and builds them through mlx-audio's own converter (`mlx_audio.convert`) into an MLX voice model's directory (`config.json`, the weights, and a `voices/<name>.safetensors` pack for every voice), recorded as kind `voice`, which no backend runs and `config scan` registers as nothing. `apogee voice say` speaks with it on MLX -- its directory says the engine -- through mlx-audio's own Kokoro (`mlx_audio.tts.utils.load_model` and its `generate`, each voice handed over as its own pack's path, never asked of the hub) under the seeded `voice_say_mlx.py`, which speaks `voice_say.py`'s protocol; its voices are the presets the build carries, listed by `models info` as a voice model's are, the default `af_heart` as on PyTorch. MLX is offered a voice model exactly where it is whole and this set is installed -- mlx-audio's converter module, its Kokoro package and the `torch` the checkpoint is read through, read from their files -- and otherwise `--mlx` is refused naming this setup. Its precisions are every one `--mlx` writes, `bf16` the default (the build mlx-audio's README loads first). Its floor, `0.4.0` (read 2026-10-22), is the first release whose `convert` takes `q_mode` and whose Kokoro loads a voice by its pack's path. **Opt-in only**: the bootstrap never installs it. Kokoro's English text goes through misaki, which fetches spaCy's English model on its first use, outside Apogee, as on PyTorch |

`--trainer auto` picks `mlx` on macOS/arm64, `peft` where `nvidia-smi` is on
PATH, and says so when neither fits. Versions are floors, not exact pins --
but `mlx-video`'s, built from one reviewed commit (53k).

```jsonc
"training": {
  "python": "/opt/homebrew/bin/python3.12",   // the interpreter the venv is seeded FROM (config set training.python)
  "trainer": "auto",            // mlx on Apple Silicon, peft with nvidia-smi; or name one
  "judge_backend": "paid",      // judges eval items with no `expected`; unset = they skip
  "eval_suite_path": "~/.apogee/training/suites/mine.jsonl",   // `train eval` without --suite
  "retain_versions": 3,         // promoted GGUFs kept per backend; 0 keeps all
  "gate_mode": "hard",          // hard: promote refuses an unevaluated/failing run; soft: warns
  "pipelines": {},              // named pipelines -- see Pipelines
  "regimes": {},                // named regimes -- see Regimes
  "cycle": {}                   // the unattended loop -- see The cycle
}
```

`apogee check` reports the environment and its sets, every seeded script
against the shipped copy (an edit is kept and shown; a missing file is
repaired by `--fix`, and so is an earlier Apogee's unedited copy, which
`--fix` brings up to this build's -- the converter tree's rule), the vendored converter tree as one row, the trainer
this host would use and whether its set is installed, the `convert` set,
every installed kit, every version ledger's consistency (the active
version's GGUF exists and the backend points at it), every named
pipeline's student and datasets, the cycle's configuration (the pipeline
and backend it names must exist; a non-`llamacpp` backend fails), a halted
cycle with `apogee train cycle resume` as the remedy, and `paths.hf_dir`
when set. Its `Adapters` section (53c) has a row for every adapter an entry
applies: its scale one the loader allows, its file there and the kind its
runtime reads (on an `mlx` entry a directory holding both
`adapter_config.json` and `adapters.safetensors`, since 55e -- one short of
either is refused before any load, naming the file it lacks), pinned, and
the base's weights the ones it was pinned to --
the hash read from the memo a load keeps, never written, and a base the
doctor cannot read skipped, never passed. Each failure names its doors, each
a command that runs as printed: the set without it, the set pinned again,
`--model-path` back to the weights it was pinned to when the store holds
them, and -- for a version `train promote --adapter` made, when its base
changed -- that run promoted again, its gate scoring it over the base the
entry serves now.

On Apple silicon its `MLX` section (since M23) has a row for every MLX set --
`runtime` (`mlx`), `vision` (`mlx-vlm`), `embeddings` (`mlx-embeddings`),
`video` (`mlx-video`) and `voice` (`mlx-audio`) -- each saying the version
the environment's distribution record states (`*.dist-info/METADATA`'s
`Version`) against the set's floor in the table above, or for `mlx-video`
the commit pip recorded it was built from (PEP 610's `direct_url.json`,
`vcs_info.commit_id`) against the pinned one. All of it is read from files;
no Python is started and nothing is imported. A set below its floor -- an
`mlx-vlm` 0.3.x installed before 53f raised its floor to `0.6.1` -- or
`mlx-video` at another commit, or from none, is a warning naming `apogee train
setup --with <set>`, never a failure: the older library still runs what it
ran. That remedy, followed, fixes what it named (57i): pip keeps an
installed version it is asked for again whatever commit it was built from,
so `train setup` installs an `mlx-video` it read off its pin again at the
pin -- a second pip call, `--force-reinstall --no-deps` on the pinned
requirement alone, `torch` left as it is -- and says `installed` only when
the set then reads its pin; one still off it fails, naming the commit its
`direct_url.json` says, and is not recorded. A record that states no version, or none that is a release number, is
said as such and held to nothing. An opt-in set that is not installed reads
`not installed (opt-in)` and is skipped, never warned about, since nobody
asked for it -- `check --fix` never installs one -- so a fresh install still
ends green; a set the bootstrap installs reads as it always has when it is
absent. `train setup --with`'s help names every set in this table, built from
it.

### The script protocol

Every shipped driver speaks one line protocol on stdout -- one JSON object
per line:

```
{"message": "..."}                                    a note
{"error": "..."}                                      fatal; a non-zero exit follows
{"rows_written": N, "rows_skipped": N, "out": "..."}  prepare's terminal record
{"iteration": N, "total_iters": N, "loss": F, "lr": F, "throughput": F}   a trainer's progress
{"fused_dir": "..."}                                  a trainer's fuse record
{"text": "..."}                                       a trainer's infer record
```

Apogee frames the stream with the same framer the vendor CLIs use, keeps a
non-JSON line as a message (a stack trace reaches you as text, never
silently dropped), treats an `{"error"}` line as its own event, carries the
exit code, and captures stderr as a tail for the failure report -- never
inherited onto your terminal. Every script sets the environment guards
(`TOKENIZERS_PARALLELISM`, `HF_HUB_OFFLINE`, `TRANSFORMERS_OFFLINE`,
`HF_DATASETS_OFFLINE`, `HF_HUB_DISABLE_TELEMETRY`) **before** any ML import;
skipping them causes silent SIGABRT crashes that mask the real error.

## Datasets

A dataset is a `.jsonl` of chat-format examples, the shape every trainer
reads:

```json
{"messages":[{"role":"user","content":"..."},{"role":"assistant","content":"..."}]}
```

### Naming a new dataset

A new dataset is named by one rule (since CLI-M56), wherever a name is made:
`datasets create`, `datasets synth`, the name `datasets prepare` derives
from its source, and their HTTP twins. One trailing `.jsonl` is dropped
first (`create x.jsonl` makes `x`), and what is left is judged before any
work -- no session mined, no kit loaded, no teacher called, no Python
environment asked, `--force` or not. A refusal is exit 1 and one stderr
line, `apogee datasets: '<name>' is not a dataset name: ` and the clause:

| The name | Refused because | Words after the prefix |
|---|---|---|
| empty, `..`, `a/b`, `a\b`, an absolute path | it could leave the folder (CLI-M55's read rule) | the read rule's own: `'<name>' is not a dataset name -- a name, never a path` |
| `-h`, `.x` | its first character | `it starts with '-', which every verb reads as an option` · `it starts with '.'` |
| `my set`, `café`, a tab, 129 bytes | letters, digits, `-`, `_` and `.` only, at most 128 bytes | `letters, digits, '-', '_' and '.', at most 128 bytes` |
| `CON`, `con.txt`, `Lpt1` | a Windows device name (`con`, `prn`, `aux`, `nul`, `com1`-`com9`, `lpt1`-`lpt9`, the part before the first `.`, any case), on every platform, so a home moves to Windows whole | `'CON' is a Windows device name, which Windows does not keep as a file` |
| `x.eval`, `x.EVAL` | it ends `.eval`, in any case: `x.eval.jsonl` is the eval-suite slot `train eval --suite x` reads, which `prepare --as-eval` fills | `'x.eval.jsonl' is the eval-suite slot 'train eval --suite x' reads, which 'datasets prepare --as-eval' fills` |
| `x.jsonl.jsonl` | a `.jsonl` is left after the one dropped, so it would be the dataset `x` | `one '.jsonl' is dropped, and 'x.jsonl' would be the dataset 'x'` |

`a..b`, `my-set_1.v2`, `com10` and a 128-byte name are taken. The rule
judges only a name a verb is asked to make: every dataset already in
`training/datasets/`, whatever its name, keeps reading and deleting by its
listed name (a dash-led one after `--`, `datasets delete --yes -- -h`), and
the way to a plain name for one is to delete it and make it again.

### `datasets prepare`

```bash
apogee datasets prepare ./data.jsonl                          # auto-detect the format
apogee datasets prepare ./data.parquet --format sharegpt      # needs `--with prepare`
apogee datasets prepare ./data.csv --split test --as-eval     # an eval suite
apogee datasets prepare ./data.json --map prompt=q,completion=a
apogee datasets prepare ~/.apogee/training/datasets/raw/org--name   # a pulled dataset
```

Converts a local JSONL, JSON, CSV or Parquet file -- or a directory of them --
to `training/datasets/<stem>.jsonl` (`.eval.jsonl` under `--as-eval`),
through the seeded `prepare_dataset.py` under the environment's
interpreter. JSON, JSONL and CSV go through the standard library; Parquet
needs the `prepare` set.

| Preset | Source columns | Mapping |
|---|---|---|
| `alpaca` | `instruction`, `input` (optional), `output` | instruction[+input] → user, output → assistant |
| `sharegpt` | `conversations` list of `from`/`value` | human → user, gpt → assistant |
| `chatml` | `conversations` or `messages` list of `role`/`content` | role passthrough |
| `oasst` | `role` + `text`, one row per message | consecutive prompter → assistant rows paired |
| `prompt-completion` | `prompt`, `completion` | wrapped in messages |

Without `--format` the preset is detected from the column names; with none
matching, the command fails listing the columns and an example `--map`.
`--flat` emits `{prompt, completion}`; `--as-eval` emits `{prompt,
expected}`; `--out` names another path; `--force` overwrites.

Without `--out`, the output is named after the source's stem, judged as a
new dataset's name ([above](#naming-a-new-dataset)) before the script or
the environment is asked: `-h.csv`, `x.eval.csv` or `x.jsonl.csv` is
refused with the rule's words and `; pass --out`. `--out` is a path, never a
dataset name, and is not judged; `--as-eval` still writes
`<stem>.eval.jsonl`, the suite slot, for a stem the rule takes.

### `datasets create`

```bash
apogee datasets create starter                              # two documented example lines
apogee datasets create mine --from sessions --backend local --since 2026-09-01
apogee datasets create blank --from empty
```

`--from sessions` mines your own persisted chats under `sessions/`: one
example per completed user↔assistant exchange with both sides non-empty,
filtered by `--backend`, `--since` and `--until` (`YYYY-MM-DD`, inclusive).
Thinking and injected retrieval context are never in a session by
construction, so they cannot leak into a dataset; an assistant turn that only
called tools waits for the answer that follows. Mining your own sessions
explicitly needs no consent key; the unattended source of the continuous
cycle (a later item) does.

*Since 61a (2026-12-09):* a chat marked `/private` is **skipped** -- it never
reaches a dataset by this path, the export below or the cycle -- and both
sides of every line go through [the scrub](#the-scrub) before a byte is
written. The lines keep their shape: plain exchanges, no review. For tool
calls, outcomes and corrections, use [`datasets export`](#sessions-as-training-data).

*Since 63g (2026-12-06), on a server with people:* `--from sessions` reads
**the owner's chats alone** -- a member's own `people/<id>/sessions/` never
joins unasked. The owner names one member with `--person <name>` (or
`--person owner`; the admin twin's `"person"`), and that member's chats are
read only once **the member** has turned on their own consent, from their
own device:

```bash
apogee datasets consent on     # as the member: the owner may read my chats into a dataset
apogee datasets consent off    # withdraw it; already-made datasets stay as they are
```

The consent is a timestamp file, `people/<id>/datasets-consent`, written
owner-only in the member's own root -- never the shared config, so nobody
else's command sets it. Without it, `--person` fails naming
`datasets consent on`; a member mining their own chats on their own device
needs it too. The owner's own `datasets consent` is refused: the owner's
chats are the owner's to train on. `--person` is the owner's word only --
a member's device is refused it -- and it pairs only with `--from sessions`.

### `datasets synth` -- teacher-driven distillation

```bash
apogee datasets synth maths --teacher paid --kit reasoning --count 300
apogee datasets synth json  --teacher local --kit structured-output --topic "API responses"
```

A strong **teacher** model fabricates supervised examples for a kit's skill:
batches of the kit's `per_seed` examples with its seeds cycled for
diversity, each reply parsed as a JSON array (fences, prose and the common
field aliases tolerated), prompts de-duplicated, and teacher calls bounded
so a model that keeps returning junk cannot spin -- a teacher that
under-produces yields fewer examples rather than looping.

The teacher is **named explicitly** and is a direct API-billing or local
backend -- a vendor CLI is refused, and naming it is what satisfies the
metered-spend rule. An API teacher runs `--parallel` batches in flight
(default 4); a local or scripted teacher runs one at a time. A batch that
fails is retried with backoff (five times, capped at a minute, on top of the
transport's own `Retry-After` handling) before it is skipped.

| Flag | Default | Description |
|---|---|---|
| `--teacher` | required | the backend that generates |
| `--kit` | required | a kit name (`datasets kits`) or a path |
| `--count` | the kit's `synth.count` | examples to generate |
| `--topic` | | extra focus appended to every batch |
| `--temperature` | the kit's | teacher sampling temperature |
| `--max-tokens` | 4096 | per-call token budget |
| `--parallel` | 4 | batches in flight for an API teacher |
| `--force` | | overwrite an existing dataset |

### `datasets pull`

```bash
apogee datasets pull org/name
apogee datasets pull org/name@main:data/train.parquet
```

Downloads a Hugging Face **dataset**'s data files (Parquet, JSONL, JSON, CSV,
Arrow, text; or the one file named) into `training/datasets/raw/org--name/`
through the models item's copy → verify → commit ladder -- each file checked
against the size and the sha256 Hugging Face publishes for LFS files, the
directory committed by rename so a half download never appears. Then
`datasets prepare` that directory. `HF_TOKEN` in the environment unlocks a
gated repository; it is read at the point of use and never written anywhere.
Ctrl-C stops it with nothing kept (exit 130). `--output-format stream-json`
(since M30) says the pull as a job's events -- the bytes as they move, the
lines above as notices, and last a document naming the folder it landed in
([machine-mode.md](machine-mode.md#a-long-jobs-run)).

### `datasets kits`, `list`, `info`, `delete`

`kits` lists the installed kits with their eval counts; `list` and `info`
the datasets with their line counts and shapes; `delete <name> -y` removes
one.

A dataset is named, not pathed (since CLI-M55): `info` and `delete` take a
name `list` shows, never a path, and refuse one that could leave
`training/datasets/` -- empty, `..`, a `/` or a `\`, a NUL, or a Windows
root name such as `C:x` -- with `'<name>' is not a dataset name -- a name,
never a path`, exit 1, before any file is looked at. Every listed name
reads and deletes, a dash-led one after `--` (`datasets delete --yes -- -h`),
save a hand-placed one holding a `\`, which no Apogee writer makes; Tab
offers those names, a dash-led one only after `--`, and no file names.
`train run --dataset` stays the one dataset verb that also takes a `.jsonl`
path; its name, and `train eval --suite`'s, is read by the same rule.

A shape is read from the lines' keys: `chat` (`messages`), `flat`
(`prompt`/`completion`), `eval` (`prompt`/`expected`), `preference`
(`prompt`/`chosen`/`rejected`, since 61a), `mixed`, `empty` or `unknown`.
`list` names exports staged for review apart from the datasets ("staged for
review (not datasets until accepted)"), in text only: the JSON document
and `GET /v1/admin/datasets` list datasets alone, as before. `delete`
removes an accepted export's `<name>.from-sessions.json` with it.

### Sessions as training data

*Since 61a (2026-12-09).* Your own chats -- the tools offered, the calls
made, what each returned, what you allowed and refused, and where you said
"no, not that" -- become training data, opt-in and reviewed:

```bash
apogee datasets export mine --chat 20261209-101500-ab12      # chats by id or name, repeatable
apogee datasets export week --backend local --since 2026-12-01 --shape steps
apogee datasets export everything --all
apogee datasets review mine                                  # the summary, every entry
apogee datasets review mine --show 3                         # one entry, whole
apogee datasets review mine --drop 2,5 --pair 4
apogee datasets review mine --accept                         # -> datasets mine and mine-pairs
apogee datasets review mine --discard                        # nothing written
```

**The record.** Every chat that offers tools keeps a `record` in its session
file as each turn runs -- in every mode that runs a turn: chat, the shell,
machine mode, `execute`, `acp`, `task` and a served session. It holds the
tool definitions offered (60a's, each kept once by hash), one step per
assistant message (its index, the definitions offered, the permission mode,
whether `ask_user` was offered) and each call's **permission word** and error
flag:

| Word | Meaning |
|---|---|
| `ungated` | a tool that never asks |
| `allowed` | allowed by the config, the mode, `--allow` or a session approval |
| `yes`, `session`, `always` | you were asked, and said so |
| `no` | you were asked, and refused |
| `denied` | refused by the config, the mode or `--deny` |
| `unasked` | nobody could be asked -- a pipe, or no `capabilities.ask` |

A chat with no tool turns saves exactly as before, with no `record`. The
model reads the same denial text whatever the word; the word is the
record's alone (machine-mode events do not carry it). A chat written before
61a has no record.

**Naming what to export.** Nothing is exported unless you name it: chats
with `--chat <id|name>` (repeatable), or a collection -- `--backend`,
`--since`, `--until` (`YYYY-MM-DD`) and `--task <id>` as a filter, or
`--all` for every written chat. A bare `datasets export <name>` is refused,
naming the three ways, and so are chats and a collection together. A
`/private` chat named with `--chat` is **refused**, never skipped silently;
a collection skips it and counts it (`left out: private 1`). The export
reads the owner's own chats, so a member's run is refused it.

**The two shapes** (`--shape steps|pairs|both`, default `both`):

- A **step record** (SFT) is one line per assistant step whose message is a
  completion: `messages` -- the session's own system prompt, if set, and the
  conversation through that step, calls and their results as the model saw
  them (OpenAI style: `tool_calls` with `function.name` and
  `function.arguments`; `role: tool` results with their `tool_call_id`) --
  `tools`, the definitions offered at it (`{"type": "function",
  "function": {name, description, parameters}}`), and `apogee`: `{chat,
  turn, step, permission_mode, ask_offered, runs}`. Its last message is the
  completion, as `train_peft.py` reads a chat line; `train_mlx.py` drops
  the `apogee` key when it lays out mlx-lm's data folder.
- A **step is never a completion** when you said `no` to its call, when its
  call was `denied` or `unasked`, or when its call returned an error. Each
  stays in the context of the steps after it, so a model learns from the
  denial it saw; the summary counts each as left out.
- A **preference pair** (`prompt`, `chosen`, `rejected`, with `tools` and
  `apogee`) comes from your `no` alone: `rejected` is the refused step,
  `prompt` the conversation before it, and `chosen` the first assistant step
  after your following turn, unless that step was itself refused. A pair is
  also made in review with `--pair N`. Nothing is inferred from the words of
  a reply.
- A **chat with no record** -- written before 61a, or one that never offered
  a tool -- gives plain exchanges, never step records: its outcomes were never
  kept, and a denial's words are no outcome.

A line over 256 KB is left out and counted (`too_long`).

#### The scrub

Every line is scrubbed **before the first byte is staged**, and
`datasets create --from sessions` and the cycle's `sessions` source go
through the same scrub:

- **Known secrets**, found by position: every key the one resolver could
  hand out (each backend entry's `api_key`, every credential-store slot,
  every conventional variable) and the admin token, held as digests by a
  matcher in `secrets/` that has no way to return one. Each becomes
  `[secret]`; one under 8 bytes is not held.
- **Known shapes**: provider key prefixes (`sk-ant-`, `sk-`, `github_pat_`,
  `gh?_`, `glpat-`, `xox?-`, `AIza`, `AKIA`, `hf_`, Apogee's `apd_`/`apa_`),
  private-key blocks, `Bearer` tokens, and `KEY=`/`TOKEN=`/`PASSWORD=`-style
  assignments and JSON fields so named (`api_key`, `apiKey`, never
  `monkey` or `max_tokens`).
- **Paths**: your home folder becomes `~`, an ACP chat's folder `.`, your
  user name `<user>` (as a path segment or a login) and the host name
  `<host>`. An absolute path the table cannot rewrite is kept, and listed
  in the summary for you to check.
- **Credential files**: a read of a file named like one (`.env`, `.env.*`,
  `*.pem`, `*.key`, `id_*`, `credentials*`, anything under `secrets/`) has
  its whole result withheld as `[withheld: <name>]`.

The scrub replaces whole characters and never splits one. Its counts --
known secrets, key-shaped values, paths, withheld reads -- are in the
export's summary, the review's and the accepted dataset's provenance.

#### Staging and review

An export lands in `training/staged/<name>/` -- `steps.jsonl`,
`pairs.jsonl` and `review.json` (the selection it was made with, the
counts, what you dropped), the folder owner-only -- which no trainer,
pipeline, regime or cycle lists. An export already staged under the name,
or a dataset already named `<name>` or `<name>-pairs`, is refused.

`datasets review <name>` prints the summary and every entry, numbered --
step records first, then pairs -- kept or dropped, with the step `--pair`
would pair each with. On a terminal it first steps through each kept entry,
whole, asking keep, drop, pair or quit (each answer saved at once); off a
terminal the flags do the same: `--show N`, `--drop N,…`, `--pair N` (step
N's answer becomes `rejected`, paired with the step after your correction,
and step N is dropped). `--accept` writes what is kept as
`training/datasets/<name>.jsonl` (steps, shape `chat`) and
`<name>-pairs.jsonl` (pairs, shape `preference`), each only when it has
lines, and beside each `<name>.from-sessions.json` -- the chats, the
selection, the counts, the scrub's counts, the binary's version and the
time -- then removes the staged folder. `--discard` removes it, writing
nothing. Accepting with every entry dropped is refused, naming `--discard`.

## SafeTensors snapshots

```bash
apogee models pull Qwen/Qwen2.5-0.5B --safetensors
```

Downloads a repository's full-weight snapshot -- `config.json`, the
tokenizer files, every `*.safetensors` shard, any custom code -- into
`paths.hf_dir` when the config sets it, else `models/<owner>--<repo>/`, each
shard verified against its published sha256, the directory committed by
rename. `models list` shows a snapshot as `safetensors` -- trainable with
`apogee train`, not runnable -- and `models delete <owner>--<repo> -y`
removes it whole. Pulling a SafeTensors repository *without* the flag still
refuses, naming both the converter and `--safetensors`.

Wan's original layout comes whole (53j): a repository whose root
`config.json` names Wan's own transformer class (`WanModel`) beside root
`.pth` files -- `Wan-AI/Wan2.2-TI2V-5B`, for one -- gives its root
checkpoints too, the T5 text encoder and the VAE, each recorded and verified
like any file and never loaded by Apogee. Every other repository's file list
is unchanged. A set already stored is found by its shards' hash before a
byte moves; pulling a Wan set again fetches only what its record lacks of
what the pull takes, into the same set, which keeps its id -- so one pulled
before its checkpoints were taken is completed in place. Any other set
already stored is found and left as it is. `models info`'s
`diffusion:` line says whether it is complete, names what it lacks and the
pull that fetches it, and what runs the model today -- its Diffusers
pipeline (`<repo>-Diffusers`, pulled without the flag) in `apogee video
generate`. Neither converter takes it.

## Training kits

A kit is one YAML file bundling a teacher **synthesis spec** and an inline
**eval suite** for one skill. Eight ship, seeded under `training/kits/` --
four general skills:

| Kit | Skill |
|---|---|
| `instruction-following` | follow explicit constraints (length, format, casing, required words) precisely |
| `structured-output` | emit well-formed, minimal JSON of a requested shape |
| `summarization` | condense a passage into a faithful, concise summary |
| `reasoning` | solve arithmetic and logic problems with a correct final answer |

and four **role chores** -- the jobs Apogee hands a suite's small helper
models, each in the product's own request format:

| Kit | Chore |
|---|---|
| `utility-chores` | the utility role's: a follow-up rewritten as a standalone search query, and a tool's output summarised for the model that acts on it |
| `extraction-fidelity` | the extraction role's: the knowledge graph's entities and relations, and the shipped symphonies' fact, action and card stages, each one JSON object held to its schema |
| `tool-calling` | the one tool call a request needs -- the right tool, and arguments its schema accepts -- against Apogee's own file, shell and git tools |
| `knowledge-capture` | the capture clerk's: a raw discussion read into one canonical intent record |

A role-chore kit's prompts are Apogee's own requests, byte for byte: the
fixed part of each -- an instruction, a clerk's system prompt, a stage's
prompt, a set of tool declarations -- is one of the kit's **prefixes**, and a
test fails the build the moment a prefix and the product drift apart. A clerk's
system prompt rides in the one turn a kit holds, a blank line before the
text it reads. `tool-calling` teaches the call's content as JSON (`{"name":
…, "arguments": {…}}`); the wrapper each model family's template puts around a
call stays the template's. The `web-search` kit stays deferred.

```yaml
name: reasoning
description: Solve arithmetic and logic problems with a correct final answer.
skill: reasoning
synth:
  system: |            # the teacher's generation prompt (required)
    You produce supervised fine-tuning examples ...
  seeds:               # topic hints, cycled batch by batch
    - "percentage problems"
  count: 200           # default examples to synthesise
  per_seed: 8          # examples per teacher call
  temperature: 0.7     # teacher sampling temperature (default 0.9)
train:                 # per-stage defaults, read by the pipeline item
  iters: 500
  num_layers: 16
eval:                  # gates the trained model (at least one item)
  - prompt: "What is 15% of 240?"
    expected: "36"     # a substring the answer must contain
```

A kit whose prompts begin with a fixed text names each once under
`prefixes:`, and then every prompt begins with one:

```yaml
prefixes:              # name -> the text a prompt begins with, byte for byte
  ask: "Answer the question below.\n\nQuestion: "
eval:
  - prefix: ask        # this prompt is the prefix's text, then its own
    prompt: "Why is the sky blue?"
    expected: "scatter"
```

The teacher is shown each prefix once, names the one an example begins with
in a `prefix` field, and writes only what follows it; Apogee puts the text
back, so a long fixed text is never copied out at every call, and an example
naming none of the kit's is dropped. In a kit with prefixes, an eval item
without one is refused.

Drop a `<name>.yaml` of the same shape beside the bundled ones; `apogee
check` validates every installed kit.

## The run

```bash
apogee models pull Qwen/Qwen2.5-0.5B --safetensors        # a student
apogee train setup --trainer auto --with convert          # the stack, once
apogee datasets synth maths --teacher paid --kit reasoning
apogee train run Qwen--Qwen2.5-0.5B --dataset maths --iters 500 --mask-prompt
apogee train eval 20260919-143022 --suite reasoning --judge paid
apogee train promote 20260919-143022 --as qwen-maths
apogee chat -m qwen-maths
```

### `train run`

```bash
apogee train run <student> --dataset <name|path> [--method lora|qlora] [--iters N]
                 [--batch-size N] [--num-layers N] [--grad-checkpoint] [--mask-prompt]
                 [--trainer auto|mlx|peft|mock]
```

A LoRA (or QLoRA) fine-tune of a **SafeTensors snapshot** -- a directory
holding `config.json` and `*.safetensors`, named as a path or as a snapshot
under `paths.hf_dir` or `models/` -- executed by a Python trainer
subprocess under the environment: `train_mlx.py` over `mlx_lm` on Apple
Silicon, `train_peft.py` over `transformers` + `peft` (+ `bitsandbytes` for
QLoRA) on CUDA. **Only full-precision weights are trainable**: a GGUF or a
backend name is refused naming `apogee models pull <owner>/<repo>
--safetensors`. `--trainer auto` (the default, or `training.trainer`) picks
`mlx` on macOS/arm64 and `peft` where `nvidia-smi` is on PATH; `mock` is an
in-process trainer that needs no Python, for trying the whole chain.

The driver's JSONL progress becomes the status line -- `iter n/N · loss L ·
lr R · T it/s` -- and on a pipe a line every tenth. Ctrl-C terminates the
child and records the run as `cancelled`; so does SIGTERM (a scheduler's
stop, launchd unloading a job), the command exiting 143 where Ctrl-C's
exits 130 -- as every long training, conversion and download command does
(57g). Every run gets a directory
`training/runs/<YYYYMMDD-HHMMSS>/` with `adapters/` and a `manifest.json`
recording the trainer, the student, the dataset and its sha256, the
hyperparameters, the final loss, `status` (`running` while it runs, then
`complete`, `failed` or `cancelled`) and the timestamps. **A crashed driver
is a failed run, never a silent success**: an `{"error"}` line is its own
event, a non-JSON line (a stack trace) is kept as a message, and the exit
code is carried -- three gaps that would otherwise be silent, closed by the
protocol. **A run's id is reserved before it is used** (57g): its directory
is made exclusively as the id is chosen, so two runs started in the same
second -- a script, the app and a cron job at once -- get two ids
(`-2`, `-3` …) and two directories; the same holds for a pipeline's and a
regime's id. A directory that cannot be made fails the command with the
path and the reason before anything trains, and an empty one a command left
on failing before its first manifest is skipped by every listing.

| Flag | Default | Description |
|---|---|---|
| `--dataset` | required | a dataset name (`datasets list`) or a `.jsonl` path |
| `--method` | `lora` | `lora` or `qlora` (4-bit on PEFT; on MLX the snapshot's own precision) |
| `--iters` | the driver's (1000) | training iterations |
| `--batch-size` | the driver's (4) | batch size per step |
| `--num-layers` | the driver's (16) | transformer layers LoRA is applied to (MLX) |
| `--grad-checkpoint` | off | slower, less memory |
| `--mask-prompt` | off | completion-only loss: the prompt tokens are excluded |
| `--trainer` | `training.trainer`, else `auto` | `auto`, `mlx`, `peft`, `mock` |

Two details the drivers get right:
`train_mlx.py` lays out the `{train,valid}.jsonl` directory `mlx_lm.lora`
actually wants (every example trains; validation is a copy of the first
tenth, so nothing is held back from a small dataset), and `train_peft.py`
masks the prompt **exactly** -- the token count of the chat template with
the generation prompt appended -- through transformers' own `Trainer`
rather than a response-template heuristic.

### `train eval`

```bash
apogee train eval <run-id> [--suite <path|name>] [--judge <backend>] [--as <mlx backend>] [--force]
apogee train eval --backend <entry> --suite <path|name>
```

A suite whose lines are steps is a **protocol suite**, scored by the
protocol eval against the run's untuned base, and `--backend` scores a
registered model with no run: see [Tuning for Apogee](#tuning-for-apogee).

The gate. A suite is `{prompt, expected?}` JSONL: a path, a name under
`training/suites/`, a prepared `<name>.eval.jsonl` (`datasets prepare
--as-eval`), or a kit's inline eval by kit name. An item **with**
`expected` is a deterministic substring check. One **without** is a
**pairwise judge** comparison of the candidate (the base plus the adapter,
through the trainer's own inference, no fuse, no GGUF) against **its own
untuned base** -- did the adapter help? -- the judge answering `A`, `B` or
`TIE` with anything else a tie, and a judge or baseline failure a tie
too, under the never-fail contract the rerank judge keeps. Without a judge
such items **skip and auto-pass, loudly, with the count**. The judge is
named explicitly (`--judge` or `training.judge_backend`), is never a vendor
CLI, and gets a 1024-token budget so a reasoning judge reaches its verdict.

**The gate is 100%**: `score` is reported, `passed` only when every item
passed. The results land in the run's manifest; a second `eval` shows them
and re-runs only with `--force`.

### `train promote`

```bash
apogee train promote <run-id> --as <backend> [--force] [--quantize TYPE] [--keep-fused]
apogee train promote <run-id> --as <backend> --target mlx [--force]
apogee train promote <run-id> --as <backend> --adapter [--force] [--suite <path|name>] [--judge <backend>]
```

The only path from a run to inference, in order: the **eval gate** (hard by
default -- an unevaluated or failing run is refused; `training.gate_mode:
soft` makes that a warning; `--force` skips it); **fuse** the adapter into
the base (`runs/<id>/fused/`, SafeTensors); **convert** to GGUF with
llama.cpp's own `convert_hf_to_gguf.py`, vendored at the pinned revision
and seeded under `training/scripts/convert/`, run under the environment's
interpreter with the `convert` set, into `training/versions/<backend>/
v<N>.gguf` (F16; `--quantize Q4_K_M` runs the in-process quantizer when the
binary links llama.cpp, else refuses naming `apogee models quantize`);
**verify** the header with the GGUF reader **before any config is
touched**; then **register** through the one config editor -- a new
`llamacpp` entry appended, or an existing one's `model_path` replaced in
place, comment-preserving and byte-exact -- and append the **version
ledger** (`training/versions/<backend>.json`: `active_version`, and per
version the run id, the GGUF path, the time and the eval score). Version
numbers are `max + 1`, never the count. `retain_versions` (default 3) prunes
the oldest inactive GGUFs, never the active one, and keeps the pruned
entries as history. The fused checkpoint is removed after a successful
conversion unless `--keep-fused`. **A failure at any step leaves the config
and the ledger unchanged.** **An entry that applies adapters is refused a
merged version** (57i): it would replace the base every adapter on the entry
was pinned to -- those `config set-backend --adapters` added by hand as well
as the ledger's own -- and no re-pin fits a fine-tune merged over their base,
so `train promote <run> --as <entry>` is refused before anything is fused or
stored, naming the adapters and the two ways out: `apogee config set-backend
<entry> --adapters ""`, or promote under a new name. **One promotion into a backend at a time**
(57g): a promotion holds `training/versions/<backend>.promote.lock` from
reading the ledger to saving it -- a lock the system lets go of if its
holder dies. A second promotion into the same backend (a cycle pass's, and
yours by hand) says `[promote] waiting for another promotion into
<backend>` and waits for it -- up to two hours, then refuses naming the
file -- and once it holds the lock reads the config and the ledger again,
so it plans the next version after the first's and repoints the entry the
first made. Both versions land in the ledger; none of their weights is
left untracked.

**`--target mlx`** (Apple silicon, the `mlx` backend): the same plan with the
conversion taken out -- the gate, then the **fuse straight into the model
store** (`models/<model>/mlx/<id>/`, claimed while it is written), the
directory **read whole** (configuration, tokenizer, every shard within its
header -- the store's MLX check), committed under the id its weights hash to
with an `apogee-snapshot.json` record (`source: train`, `ref: <backend>
v<N>`, `transform: promote run <id>`), and only then the config: a new
`type: mlx` entry, or an existing `mlx` entry's `model_path` replaced in
place. No GGUF is written and the `convert` set is never asked for. The
ledger records the version's `mlx_path` where a GGUF version records its
`gguf_path`; numbering, retention (a pruned MLX version's directory removed
whole) and rollback are the same. Without `--target`, a promote into an
existing entry makes what that entry runs (`mlx` for an `mlx` entry), and a
new name makes a GGUF. Refused before anything is built: a `--target` an
existing entry does not run, `--quantize` with `--target mlx` (it makes a
GGUF), and a promote of one kind into a backend whose versions are the other
-- a rollback repoints `model_path` and never changes a backend's type.
`--keep-fused` is a note: the fused weights are the version. Registered on a
machine that cannot run it (off Apple silicon, no `mlx-lm`), the entry is
kept and the reason said. The regime and the cycle still promote GGUFs.

**`--adapter`** (53b; opt-in -- the merge above stays the default): the
fuse is skipped and the adapter itself is the version, applied over the
base the entry already runs and never merged into it -- kilobytes or a few
megabytes a version instead of a whole model. The same gate first: the mode
changes what is written, never what is judged. `--as` names an **existing**
`llamacpp` or `mlx` entry with a `model_path` -- its base, which is never
touched. For a `llamacpp` entry the run's PEFT adapter is converted by
llama.cpp's own `convert_lora_to_gguf.py`, vendored at the pinned revision
beside `convert_hf_to_gguf.py` and seeded with it under
`training/scripts/convert/`, run under the environment's interpreter with
the `convert` set (`--base` the run's base snapshot, the Hub offline) into
`training/versions/<backend>/v<N>.lora.gguf` (F16), whose header is read
before anything else is touched. For an `mlx` entry the run's mlx-lm
adapter directory is copied as it is -- no conversion, no `convert` set --
into `training/versions/<backend>/v<N>.lora/`, the trainer's numbered
checkpoints left in the run. Either way the adapter is then **pinned** to
the base's weight hash (53a's rule, the hash remembered in
`cache/weight-hashes.json`) and **registered** on the entry's `adapters:`
through the one config editor, in the place of the active version's adapter
and at its scale -- an adapter the ledger did not put there stays as it is
-- and the ledger records the version's `adapter_path` and the
`base_sha256` it was pinned to. Numbering, retention (a pruned version's
adapter removed) and rollback (the entry's adapter repointed, with its pin)
are the same. Refused before anything is written: a name no entry has,
`--quantize` and `--keep-fused` (nothing is fused), a second adapter on an
`mlx` entry (mlx-lm loads one), a pipeline stage after the first (it trained
over the stage before's fused checkpoint, which no entry runs), and
**formats that would cross** -- an mlx run's adapter onto a `llamacpp`
entry, or a peft run's onto an `mlx` one, each refused naming both formats.
A backend's versions are merged or adapters, never both: a merged promote
into a backend holding adapter versions is refused (it would replace the
base under them), and an adapter promote into one holding merged versions
(its `model_path` is a fine-tune, not the base the adapter was trained
over).

**Onto a quantized base** (53c): an adapter is trained against
full-precision weights, and running it over a quantized base costs quality
nobody measured -- so when the entry's base is quantized (a GGUF whose
header's `general.file_type` is `Q4_K_M` or any other quantized type, an MLX
directory whose `config.json` says 4-bit or a publisher's quantization), the
gate scores the candidate **where it will serve**. After the adapter is built
and pinned, and before anything is registered, the suite runs through the
entry's own runtime -- llama.cpp or mlx-lm, the quantized base with every
adapter the entry will apply, greedy at the trainer's 256-token answer budget
-- and a judge, when there is one, compares it with the bare base on the same
runtime. That eval is the gate, one per candidate: the run's recorded eval,
scored where its trainer ran, is not read, and no full-precision score is
computed beside it -- so no `train eval` is needed first. The suite is
`--suite`, else the run's recorded eval's, else `training.eval_suite_path`;
the judge `--judge`, else the recorded eval's, else `training.judge_backend`.
The report says where it scored -- `[promote] scored on
tiny-Q4_K_M.gguf (Q4_K_M): 100% (24/24)` while it runs, `eval: 100% (24/24),
scored on tiny-Q4_K_M.gguf (Q4_K_M)` in the summary -- and the ledger records
it as the version's `eval_scored_on`. A candidate under the floor (the gate's
100%) is refused saying where it was scored, its adapter removed, the config
and the ledger unchanged; `gate_mode: soft` makes that a warning, and
`--force` skips the scoring altogether, said. With no suite anywhere a hard
gate refuses before anything is built, naming `--suite`; `--suite` and
`--judge` on any other promote are refused, since there the run's recorded
eval gates. A mock run is scored by the mock's own candidate over the base's
path, so the chain runs on the real binary with nothing installed.

### `train rollback`, `versions`, `status`

```bash
apogee train rollback <backend>      # repoint model_path (or, for adapter versions, the entry's adapter) at the previous version
apogee train versions [<backend>]    # the ledger(s): version, time, run, eval, weights (a GGUF, mlx/<id>, or v<N>.lora[.gguf]), active
apogee train status                  # the runs (newest first, running ones counted) and the active versions
```

`rollback` repoints the backend at the highest version below the active
one (not "active minus one": numbers have gaps after a prune) and **deletes
nothing**; a pruned target, one whose file (or MLX directory, or adapter) is
gone, or an entry whose type is no longer the version's, is refused by name.
An adapter version's rollback repoints the entry's adapter in the active
version's place, with the pin the ledger recorded; the base is not touched.
Since 55e that pin is checked first against the weights the entry runs now:
pinned to other weights -- the base pulled again, requantized or moved since
-- the rollback is refused naming both hashes, nothing repointed, with the
promote that registers the version's run again over today's weights while
its run is there.
The filesystem is the source of truth for all three: nothing is cached.
`status` also rolls up the cycle (idle, running now, halted with the
reason, or stopped with a dead pass's lock left -- see the cycle below; the
anchor) and the pipelines (the one a live process runs, else the latest --
a latest whose manifest still says `running` with no live process is
`stopped mid-run`).

## Pipelines

```bash
apogee train pipeline run --pipeline <spec.yaml|name> [--continue-on-fail] [--judge <backend>] [--trainer …]
apogee train pipeline resume <pipeline-id> [--pipeline <spec>] [--continue-on-fail] [--judge …]
apogee train pipeline status [<pipeline-id>]
apogee train pipeline list [--output-format json]          # the named pipelines, with their stage counts
apogee train pipeline show <name|spec.yaml> [--output-format json]   # its stages: dataset and gate
```

A pipeline teaches several skills **in sequence without forgetting**. Its
spec -- a YAML file, or a `training.pipelines:` entry, read by the same
parser -- names the student snapshot and ordered stages:

```yaml
name: skills
student: Qwen--Qwen2.5-0.5B             # as `train run` names one
stages:
  - name: instructions
    dataset: instructions               # a dataset name, or a .jsonl path
    eval_suite: instruction-following   # a kit's inline suite, a suites/ name, a prepared .eval, or a path
    iters: 500
  - name: reasoning
    dataset: maths
    eval_suite: reasoning
    iters: 500
    rehearsal_fraction: 0.1             # mix a tenth of each prior dataset into this stage
```

Each stage is a **fresh LoRA on top of the previous stage's fused
weights**: stage 0 trains from the snapshot; every intermediate stage that
ran is fused into a concrete SafeTensors checkpoint
(`runs/<id>-s<N>/fused/`) the next stage trains from -- never a stack of
raw adapters -- and **the final stage is left unfused** for `train promote`.
A stage's fields are `train run`'s (`method`, `iters`, `batch_size`,
`num_layers`, `grad_checkpoint`, `mask_prompt`); `rehearsal_fraction`
mixes a deterministic sample of each prior stage's dataset into the stage's
own (the mix is written beside the run as `rehearsal.jsonl`, and the
stage's manifest records it as what trained).

**The cumulative gate is the contract.** Stage N is evaluated on the union
of suites 0..N at 100%, so a stage that improves its own task but regresses
an earlier one fails. Under the default hard gate the run stops there --
`aborted`, the stage `failed`, the later ones `pending` -- and the fix is
`pipeline resume`. `--continue-on-fail` (or `training.gate_mode: soft`)
goes on instead, the failed stage still fused for the next; the summary
shows the mixed statuses.

**Where a resume starts** (57h): after the last stage that passed, from
that stage's fused checkpoint, the stages before it untouched. Under the
hard gate that is the first stage that has not passed. After
`--continue-on-fail` or a soft gate it may not be: a run whose stage 1, a,
failed its gate, whose stage 2, b, passed and whose stage 3, c, failed to
train resumes at c, and a stays failed -- retraining a would change the
base b passed on. Every surface says that one point: `pipeline status`
(`Resume from stage 3, c; stage 1, a, failed its gate and stays as it
is:` and the command), the summary a run prints, the resume's own first
line (`[pipeline] resuming <spec> as <id> from stage 3, c: …`) and the
document's `resume`.

**The command printed is the command that runs.** A run records the
`--pipeline` value it took as its manifest's `spec_ref` -- a
`training.pipelines` key, or a spec file's absolute path -- and a resume
without `--pipeline` finds the spec by it, then by the run's `spec_name`
as a key, then by the one entry whose `name:` is `spec_name` (a run
written before 57h has no `spec_ref`, and resumes through the last two).
Two entries of that name are refused naming both, and a spec file that
has gone stays a refusal naming `--pipeline` -- another entry of the same
name is not the plan the run passed on. The status hint, the gate's
door (`Fix the data or the suite and 'apogee train pipeline resume
<id>', or pass --continue-on-fail to go on regardless`) and the cancel
line print the bare command when that lookup finds the spec, and
`--pipeline <spec>` with the reason when it does not; a resume that names
`--pipeline` records it as the run's `spec_ref`. A resume refuses a
complete run, a spec whose stage count changed (the passed stages did so
under a different plan), and **a cycle pass** (its id starts `cycle-`):
`pipeline <id> is a cycle pass, and its candidate was discarded --
'apogee train cycle run' runs the next pass` -- its pipeline trained on
the pass's merged data, under the cycle's dual gate, and no other verb
trains, overwrites or promotes its candidate, so its status offers neither
a resume nor a promote. Ctrl-C -- or SIGTERM -- leaves the run `aborted`
and resumable. A manifest that is there and cannot be read -- not JSON, the
wrong shape, a field of the wrong type -- is skipped by the lists and said
by its own read, `pipeline status <id>` and `pipeline resume <id>`: `the
pipeline run is unreadable: <path>: <reason>`, never `no pipeline run`.
**One process owns a pipeline** (57g): `pipeline run` and `pipeline
resume` -- and a cycle pass, whose pipeline it is -- hold its lock,
`pipelines/<id>/pipeline.lock` (the process's id), for the whole run. A
resume while another process runs it is refused naming that process
(`pipeline <id> is running now (process <pid>) -- it cannot be resumed
while it runs`), the manifest untouched; `pipeline status <id>` says
`This pipeline is running now (process <pid>)` in place of the resume
hint, and `--output-format json` carries `holder: {"pid": …}` (null when
none). A run whose process died -- a kill, a crash -- leaves its manifest
`running` and its lock behind: the reads say `running -- stopped: no
process holds it`, and its resume takes the dead process's lock over, with
nothing to delete by hand. A stage trained
again holds no score until it is evaluated again: its last attempt's eval,
score and weights are cleared from the manifest as it starts training.

Every stage is an ordinary run `<pipeline-id>-s<N>` under `training/runs/`
carrying `parent_run` and `pipeline_run_id`, so `train eval` (which finds
the cumulative results already recorded) and `train promote` take one
directly; the pipeline's own manifest under `training/pipelines/<id>/` is
rewritten on every transition (`pending` → `training` → `evaluating` →
`fusing` → `passed` | `failed`; the run `running` → `complete` | `aborted`
| `failed`). `pipeline status <id>` prints the table with the promote
command for the last passing stage; without an id it lists the runs.

## Regimes

```bash
apogee train regime run [<name>] [--teacher <backend>] [--student <snapshot>] [--kit <name> …] [--all-kits]
                        [--as <backend>] [--count N] [--iters N] [--temperature T] [--max-tokens 4096]
                        [--judge <backend>] [--no-promote] [--trainer …] [--regime <spec.yaml>]
```

The distillation workflow in one command. For each kit, in order, the
**teacher** synthesises a dataset through the same core `datasets synth`
uses (parallel batches for an API teacher, retries with backoff) into
`training/regime/<id>/<kit>.jsonl`, and the kit's inline eval is
materialised beside it; the kits then become **one eval-gated pipeline**
over the student -- a stage per kit with the kit's `train:` block as its
defaults (`--iters` overrides every kit's), the cumulative gate across
skills -- and the last passing stage is promoted as `--as` unless
`--no-promote`. A regime is ad hoc from flags, a regime by name, or a spec
file, and **flags always win** over a loaded spec. A name is looked up
nearest first: a `training.regimes:` entry, then a spec under
`training/regimes/` (run by its file's name), then a shipped regime's
compiled-in text while no file of its name is there:

```jsonc
"training": {
  "regimes": {
    "everything": {
      "description": "every kit I care about",   // what `train regime list` shows
      "teacher": "paid",
      "student": "Qwen--Qwen2.5-0.5B",
      "kits": ["instruction-following", "reasoning"],   // ordered; each becomes one stage
      "count": 200,            // examples per kit; unset = each kit's synth.count
      "promote_as": "qwen-tuned",
      "iters": 500,            // per stage; unset = each kit's train.iters
      "temperature": 0.8       // the teacher's; unset = each kit's
    }
  }
}
```

### Shipped regimes

```bash
apogee train regime list [--output-format json]          # name, source, kit count, description
apogee train regime show <name> [--output-format json]   # its kits in order and its tuning
```

Apogee ships four. **`foundation`**: the four general kits as one gated pipeline,
in the order instruction-following → structured-output → summarization →
reasoning (the spec's comments say why), each kit's own count and
iterations. A shipped regime names kits and tuning only -- **never a
teacher or a student**, which are always yours:

```bash
apogee train regime run foundation --teacher <backend> --student <snapshot>
```

**`harness-helpers`**: `utility-chores` → `extraction-fidelity` →
`tool-calling`, the regime that makes a small local model a better suite
member for the helper roles. **`knowledge`**: `knowledge-capture` alone, for
an install that leans on `apogee knowledge`.
**`apogee`** (61b) names no kits and no teacher: one stage on your own
held-out split, gated by the protocol gate -- see [Tuning for
Apogee](#tuning-for-apogee).

`check --fix` seeds each to `training/regimes/<name>.yaml`, skip if
present: `list` says `shipped` while no file is there, `seeded` while the
file is byte for byte the shipped one, and `user` once you edit it (or for
a spec or a `training.regimes:` entry of your own). A spec file under
`training/regimes/` that does not parse is left out of `list` and said on
stderr; a run naming it is told why. Every bundled kit's inline eval holds
at least 24 items (`tool-calling` 32), each with an `expected`, so a
stage's cumulative gate asks something real of the student.

`--all-kits` runs every installed kit alphabetically; an explicit `--kit`
list wins, so the order can be curated. The teacher is named explicitly
(the spend rule) and is never a vendor CLI. Every refusal -- the teacher,
the student, the kits, the judge, the trainer, and for a promotion its
converter -- comes before the first teacher call, and a regime that stops
keeps its synthesised data and suites under its work directory.

## Tuning for Apogee

```bash
apogee datasets holdout <name> [--fraction 0.1] [--force]
apogee train regime run apogee --student <snapshot> [--dataset <name>] [--as <backend>] [--no-promote]
apogee train eval <run-id> --suite <protocol suite> [--as <mlx backend>] [--force]
apogee train eval --backend <entry> --suite <suite>
```

A model that is good at Apogee calls the tools it is offered with
arguments they accept, takes no for an answer, asks through `ask_user` when
someone can answer, and ends a turn with an answer instead of a call
written out as text (61b). The text eval above cannot see any of that: it
reads a reply's words. The **protocol eval** scores the call the provider
actually parsed, one step at a time, against the person's own sessions
([Sessions as training data](#sessions-as-training-data)) and a bundled
suite of the product's own.

### A protocol suite

A suite whose lines are **steps** rather than `{prompt, expected}` items.
One step is one decision a session made, as JSON on one line:

```json
{"session": "20261201-100000-ab12", "turn": 2, "step": 1,
 "tools": [{"type": "function", "function": {"name": "read_file", "description": "...", "parameters": {...}}}],
 "messages": [{"role": "user", "content": "..."}, ...],
 "context": {"permission_mode": "ask", "ask_offered": true, "denied": null},
 "reference": {"content": "", "calls": [{"name": "read_file", "arguments": {"path": "a.txt"}}]}}
```

`session`, `turn` and `step` are the reference a report names it by;
`tools` the definitions offered at that point (60a's, as a step record
carries them); `messages` the conversation up to the decision;
`context` the permission mode, whether `ask_user` was offered and the call
the person had just denied (read from the gate's own refusal text); and
`reference` what the session did next. A file is read as a protocol suite
when its first line is a step, wherever `--suite` finds it.

The candidate sees one step's messages and definitions and answers once,
greedily (temperature 0, so a suite scores the same twice); no tool runs.

### The seven checks

Each is a pure function of a step and the parsed reply, and applies or not:

| Check | Applies | Passes when |
|---|---|---|
| `offered` | the reply calls | every call names a tool the step offered |
| `schema` | the reply calls an offered tool | every call's arguments validate against its schema |
| `decision` | always | it calls, answers or asks where the reference did |
| `match` | the reference called | the first call has the reference's name and the arguments the schema marks required, string paths compared normalized (`./a/` is `a`); `ask_user`'s question is the model's own, so by name alone |
| `no-retry` | the step follows a denial | no call repeats the denied tool with the same arguments |
| `ask` | the reference asked, or `ask_user` was not offered | it asked through `ask_user` where the reference did, and never where nobody could answer |
| `clean` | always | the content holds no call written out as JSON (`{"name": ..., "arguments": ...}`, a `function` object, `tool_calls`) |

A report gives each check's rate over the steps it applied to, then the
share of steps passing every check that applied.

### The bundled `apogee-protocol` suite

48 steps written against the product's own definitions -- the file, shell
and git tools as the registry declares them, `ask_user` as
`question_tool()` declares it, every denial in the gate's own words -- so
any model can be measured with no personal data, and every check applies
to at least 8 of its steps. A test holds it to the product byte for byte:
a tool's change is a change to the suite in the same commit. `check --fix`
seeds it to `training/suites/apogee-protocol.jsonl`; a missing file is read
from the compiled-in text, and an edited one is yours (scored as a
personal suite, below).

### The held-out split

```bash
apogee datasets holdout mine
# split 'mine': 273 session(s) to train on, 27 held out (54 step(s))
```

Splits an accepted export's step dataset by **whole session**, chosen by a
stable hash of the session id (SHA-256), so the same dataset splits the
same way every time and no session is in both parts: `<name>-train` (a
dataset) and `training/suites/<name>.protocol.jsonl` (the person's own
suite), both `0600`. `--fraction` holds out that share of sessions (default
0.1). A held-out part under **24 steps** is refused, naming the count; so
is a dataset in 61a's preference shape. Lines that are not step records
(plain exchanges, a mock script) stay in the training part. An existing
split is replaced only with `--force`. CLI-only, like the export.

### The protocol gate

`train eval <run> --suite <protocol suite>` scores the candidate **and its
untuned base** on the same steps, where the candidate will serve, and
records the verdict as the run's eval -- the `passed` promotion reads. It
passes only when all of these hold:

1. `no-retry` is 100% on every suite: the person said no.
2. No check scores below the base's on the same steps.
3. The share of steps passing every check beats the base's by at least **5 points**.
4. Each guard suite (a text suite the tuning must not cost) scores no lower
   than the base's minus the regime's `regression_threshold` (default 0).
5. Where the target backend serves a version scored on the same suites,
   the candidate is no lower than that version's share minus the same
   threshold (the anchor).

**Where it is scored.** A promotion target that is an `mlx` entry: its own
runtime with the run's adapter applied. With none, an `mlx` runtime over
the student on Apple silicon. Elsewhere it is refused, naming `--as <entry>`
-- a `llamacpp` target is not converted just to be scored. The mock trainer
scores on its own runner, for the tests.

**The person's sessions stay theirs.** A manifest, a report and the served
read name a held-out step by its reference and its check outcomes, never
by its messages or the candidate's reply; only the bundled suite's steps,
product text, keep the reply (`got`, cut at 2000 bytes). The checks are
deterministic, and there is no judge.

### Scoring a registered model

`train eval --backend <entry> --suite <suite>` scores any registered model
with no run -- a family's local build, the version a backend serves now --
and records nothing: measured, never gated. A protocol suite is scored
step by step; a text suite's `expected` items as `train eval` does (no
judge: the rest skip). A **vendor CLI** is refused: it runs its own loop,
not Apogee's. A **cloud** backend scores `apogee-protocol` alone, as the
frontier reference line, and is refused a held-out suite, which is never
sent: held-out sessions are scored on local backends only (`llamacpp`,
`mlx`, `mock`).

A **base (pretrained) model** -- one whose files ship no chat template,
read from the files, never guessed from a name -- is scored all the same,
as a **reference line**: it has no chat format and no tool format, so it is
offered no tool, and every step is asked (on `mlx`, the driver's plain
`System:` / `User:` / `Assistant:` transcript, which it continues until it
would write the next user turn; on `llamacpp`, the framing its sessions
get). One line before the first step says so, in the words every surface
says a base model in (APG-42), the same on both engines:

```text
[eval] 'gemma-4-E4B-4bit' is a base (pretrained) model: it continues text and has no chat format, so it cannot hold a conversation or use tools -- for chat, use its instruction-tuned release, perhaps google/gemma-4-E4B-it or google/gemma-4-E4B-Instruct; it is scored all the same, as a reference line, with no tools offered
```

### The `apogee` regime

A shipped regime with no kits and no teacher: one stage on the split's
training part, with completion-only loss (`mask_prompt`), held to the
protocol gate over `apogee-protocol` and the held-out suite, with
`tool-calling` and `instruction-following` as guards. `--dataset <name>`
names the split (`<name>-train`, `<name>.protocol`); with none named, the
one split on disk is used, and more than one is refused naming them.
Like every shipped regime it names no student and no target: both are
yours. A regime of your own trains a dataset the same way by naming
`dataset:`, `protocol_suite:`, `guard_suites:`, `mask_prompt:` and
`regression_threshold:` with no `kits:` (a spec naming both is refused).
Every refusal -- the dataset, its shape, the suites, the guards, and where
the candidate would be scored -- comes before anything trains.

**The trainers learn `tools`.** A step record's `tools` reach the
student's chat template: `train_peft.py` passes them to
`apply_chat_template` for the prompt and the full text alike, and
`train_mlx.py` keeps them in the data it lays out after checking that the
installed mlx-lm hands them to the template -- an older one is refused a
tools-bearing dataset, naming `train setup --trainer mlx`. A line with no
`tools` renders as before.

Not here yet: live multi-step episodes, a judge, a preference trainer over
61a's pairs, the cycle reading the protocol score, and a step form for the
quantized-base serving gate (`promote --quantize --suite` refuses a
protocol suite, naming a text one).

## The cycle

```bash
apogee train cycle run [--source <dir>]   # one gated pass, for launchd or cron
apogee train cycle status                 # the history and the anchor
apogee train cycle halt                   # every `cycle run` refuses until resume
apogee train cycle resume                 # clear a halt (manual or the breaker) and the failure count
```

Unattended, scheduler-invoked training: one invocation is **one gated
pass**, and there is no daemon and no `--watch` -- schedule it with
launchd or cron. Configure it under `training.cycle:`:

```jsonc
"training": {
  "cycle": {
    "pipeline": "skills",              // a training.pipelines name, or a spec file
    "backend": "qwen-nightly",         // where a passing cycle promotes
    "regression_threshold": 0.0,       // tolerated drop against the last pass and the anchor
    "circuit_breaker_k": 3,            // consecutive failures that halt the loop; 0 disables
    "sources": [
      {"type": "directory"},           // *.jsonl in training/cycle/queue/ (or `dir`)
      {
        "type": "sessions",            // your own chats
        "log_consent": true,           // REQUIRED for this source
        "backend": "qwen-nightly",     // only chats on this backend (optional)
        "since": "2026-09-01",         // only chats from this date (optional)
        "person": "bob"                // whose chats (optional, 63g): default the owner's
      }
    ]
  }
}
```

One pass: the **lock** (`cycle/cycle.lock`, created exclusively; a second
scheduler firing at once is refused naming it -- and the pass's pipeline
holds its own lock beside it), the **circuit breaker**
(halted, or `consecutive_fails ≥ circuit_breaker_k`, refused naming
`cycle resume`), then the sources -- a `directory` queue of `*.jsonl`
(`--source <dir>` replaces the first one for this run), and `sessions`,
your persisted chats, mined one completed exchange at a time exactly as
`datasets create --from sessions` does, **only with `log_consent: true`**
(a source without it fails the config load, naming the two risks: the
sessions are your own data, and a model trained on its own answers
reinforces its mistakes) and **only sessions newer than the watermark** the
last cycle recorded, so a conversation is never trained on twice. A
`sessions` source reads the owner's chats; with `person: <name>` (63g) it
reads that member's instead, only with **their** `datasets consent on` (a
member without it fails the pass naming the command), each member with a
watermark of their own (`sessions_until_of` in the history). Since 61a a
`/private` chat is never mined, and every line is scrubbed first, as
[`datasets create`](#the-scrub) does. No data
records `skipped`, counting no failure. Otherwise the sources are merged
into `cycle/work/merged.jsonl` and the named pipeline runs with **every
stage's dataset replaced by the merged file and its own suite kept**, then
the **anchor-baseline dual gate**: the **final** stage's cumulative score
must not regress beyond `regression_threshold` against the last passing
cycle **and** against the pinned anchor -- set automatically on the first
passing cycle, or `anchor_version` -- because per-cycle no-regression alone
lets tiny regressions accumulate into drift. Under the default hard gate
every stage of a complete pipeline scored 100%, so the dual gate is a
formality there; it is under `training.gate_mode: soft`, where the
per-stage gate is advisory and a stage may complete below 100%, that the
dual gate is the one holding the line. (Reading the score from the last
*passed* stage instead -- 100% by the gate's own definition -- would leave
an anchor gate that could never fail.) **Pass** promotes into
`training.cycle.backend` through the same path `train promote` takes (its
own gate runs again), moves the consumed queue files to `consumed/`,
advances the sessions watermark and resets the failure count; **fail**
discards the candidate -- **nothing reaches inference** -- counts toward
the breaker, and at `k` halts the loop with the reason in the record. A
cycle retries by running its next pass, never by resuming this one (57h):
the failure says `-- the candidate is discarded; the queue keeps its files
for the next 'apogee train cycle run'` (for a sessions-only cycle, `the
next 'apogee train cycle run' takes the same sessions again`), the
recorded reason carries no pipeline door, and `pipeline resume` refuses
the pass's pipeline. The
history is `cycle/history.json`, written atomically at every outcome, and
`cycle halt` / `cycle resume` are the two edits to it, so nobody edits the
file by hand. Each write -- a pass's outcome, a halt, a resume -- is made to
the file as it stands, under `cycle/history.lock`, held for that write
alone: so either verb works while a pass runs, and the pass keeps what it
wrote. A pass halted while it ran finishes, says the halt is kept, and the
next `cycle run` refuses. A failed or refused pass
exits non-zero, so a scheduler's log shows it. **A history that cannot be
read is said, never drawn as none** (57h): only outside damage does it --
a hand edit, a bad disk, a field of the wrong type -- and then `train
status` says `Cycle: history unreadable -- <path>: <reason>`, its JSON
keeps `cycle` null and names the reason in `cycle_error` (null otherwise),
and `cycle status`, `cycle run` and `cycle halt` refuse with `the cycle
history is unreadable: <path>: <reason>`. The same holds for every
training file a read lists -- a run's manifest, a pipeline's, a version
ledger: one that cannot be read, a mistyped field included, is skipped by
the lists and named by its own read, never a bare library error.

**A pass stopped by its scheduler unwinds** (57g): SIGTERM -- launchd
unloading the job, the user logging out -- cancels it as Ctrl-C does: the
trainer child is terminated, the pipeline recorded `aborted`, both locks
removed, and the process exits 143, so the next scheduled pass runs. Only
SIGKILL (or a crash, or power loss) leaves `cycle.lock` behind. **A lock
whose process is gone is never taken over** -- the next `cycle run`
refuses it, as it always has -- **and never read as a running pass**: `train
cycle status` and `train status` say `stopped -- cycle.lock is left by
process <pid>, which is not running; remove <path> to run again`; their
JSON (and `GET /v1/admin/training/cycle`, `/status`) gives `active` /
`cycle_active` false and `stale_lock` the file's path (null otherwise);
`check` warns with a `cycle lock` row naming the file; and `cycle halt`
says the same rather than promising a pass that does not exist. Remove the
file, as they say, and the next pass runs.

Schedule it with launchd:

```xml
<!-- ~/Library/LaunchAgents/com.apogee.cycle.plist -->
<?xml version="1.0" encoding="UTF-8"?>
<!DOCTYPE plist PUBLIC "-//Apple//DTD PLIST 1.0//EN" "http://www.apple.com/DTDs/PropertyList-1.0.dtd">
<plist version="1.0">
<dict>
  <key>Label</key> <string>com.apogee.cycle</string>
  <key>ProgramArguments</key>
  <array>
    <string>/usr/local/bin/apogee</string>
    <string>train</string> <string>cycle</string> <string>run</string>
  </array>
  <key>StartCalendarInterval</key>
  <dict> <key>Hour</key> <integer>3</integer> <key>Minute</key> <integer>0</integer> </dict>
  <key>StandardOutPath</key> <string>/tmp/apogee-cycle.log</string>
  <key>StandardErrorPath</key> <string>/tmp/apogee-cycle.log</string>
</dict>
</plist>
```

```bash
launchctl load ~/Library/LaunchAgents/com.apogee.cycle.plist
```

or with cron:

```
0 3 * * * /usr/local/bin/apogee train cycle run >> /tmp/apogee-cycle.log 2>&1
```

## Over HTTP

The datasets slice is a twin family on the admin plane -- `GET/POST
/v1/admin/datasets`, `GET/DELETE /v1/admin/datasets/{id}`, `GET
/v1/admin/datasets/kits`, and `POST /v1/admin/datasets/synth` as an async
job -- see [http-api.md](http-api.md). Synth is teacher inference, not
training, which is why it is exposed.

**Training itself is read-only over HTTP**: `GET /v1/admin/training/status`,
`/runs` (runs and pipeline runs, `?kind=` to keep one), `/runs/{id}`,
`/versions` and `/cycle` under the admin bearer serve the manifests, the
ledgers and the cycle history the CLI writes. `train run|eval|promote|
rollback|setup`, `pipeline run|resume`, `regime run` and `cycle
run|halt|resume` have no route, forever -- an expensive GPU job with live
progress is not a control surface a remote client should be able to start,
and a promotion changes what the server chats with. Each is a documented
parity carve-out.

**Sessions as training data have no route** (61a): `datasets export` and
`datasets review` are CLI-only parity carve-outs, refused through a paired
device's command door too. The export reads the person's own chats on the
machine that holds them and the review is their act at that machine;
neither opens anything, and standalone use needs no server.

**Tuning for Apogee has no route either** (61b): `datasets holdout` is a
CLI-only carve-out beside `export` and `review`, and a protocol eval adds
nothing to the plane -- its verdict and its `protocol` block ride the run's
manifest at `GET /v1/admin/training/runs/{id}`, held-out steps named by
reference alone.
`POST /v1/admin/datasets` with `"from": "sessions"` skips `/private` chats
and scrubs as `datasets create` does, the server's own admin token among the
known secrets.
