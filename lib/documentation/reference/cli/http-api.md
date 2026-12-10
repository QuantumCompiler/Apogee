# The HTTP API: `apogee serve`

Apogee's contract with a **remote client**. `apogee serve` runs on a server and
a client — a mobile or desktop app, a script, a stock OpenAI client library —
makes REST calls to it over the network. It is not for local front-ends: a GUI
on the same machine drives the CLI over its pipes instead
([machine-mode.md](machine-mode.md)), and never over a port.

**Building an app on Apogee?** Start at [apps.md](apps.md), the guide for
app builders: which door to use, what an app may reach, and the promise that
keeps what you build working (60d).

This document is the reference for that contract. The route table it describes
lives in `httpserver/mux.cpp`, and `cli.http_api_conformance` keeps the two in
step in both directions.

## Starting the server

```bash
apogee serve                                   # 127.0.0.1:8080, models.default only
apogee serve --bind 0.0.0.0 --allow-remote     # a server deployment
apogee serve -m local --preload --tools        # one backend, loaded now, with the built-in tools
apogee serve --all-backends --rag notes        # every servable backend, retrieval on
```

| Flag | Meaning |
|---|---|
| `--bind HOST` / `--port N` | Where to listen. Loopback by default; `--port 0` picks a free port and prints it. |
| `--allow-remote` | Permits a non-loopback `--bind`. **Without it the server refuses to start** — the inference plane is unauthenticated (for OpenAI-client compatibility), so exposing it is a decision the operator makes explicitly. Put it behind your own access control. It is also the switch for **a reverse proxy in front**: under it the server answers whatever `Host` the proxy forwards, on any bind, so a proxy on the same host keeps `--bind 127.0.0.1` ([Browsers and DNS rebinding](#browsers-and-dns-rebinding); since 57n, 2026-11-01). |
| `-m BACKEND` / `--all-backends` | Which backends a request may name. The default (or `-m`) alone unless `--all-backends`: adding an entry to the config never silently exposes it. Vendor-CLI backends (`claude-cli`, `codex-cli`, `gemini-cli`, `ollama-cli`) are **never served** — they run on a personal subscription. |
| `--tools` | Run the tool loop server-side with **the built-in tools, as `chat` has them** ([tools.md](tools.md)): files under `tools.fs_root` (the launch folder when unset — `read_file` there reads a `.env` as readily as source), `notes`, `rag`, `graph`, `shell` and `git` where the build can start programs, `fetch_url` (and `web_search` when `tools.search` names a SearXNG), the session todo, and every enabled MCP server. Clients see only the final answer, and **any client of the port can ask for any of them**. The startup line counts them and names each set — `-- tools: 25 (files under /srv/app, shell, git, notes, rag, graph, fetch_url to listed hosts, todo_write)` — and `-- runs unasked:` names every destructive tool the config sets to `allow` (or `none`): nobody can answer a permission prompt on a served request, so `ask` is deny and [`allow` is the only way one runs](#put-v1adminpermissionsid). For the same reason `fetch_url` reaches **only the hosts in `tools.allowed_hosts`** — anything else, including a redirect to an unlisted host, comes back to the model as a refusal (since 2026-09-25; before that a served fetch reached any website). Until 57n (2026-11-01) the flag's help and the startup line said `fetch_url` alone. |
| `--rag NAME`, `--rag-limit N`, `--retriever`, `--rerank` | Retrieval, fixed for the server's lifetime (`--rag ""` switches off the config's `auto_rag`). `?retriever=` and `?rerank=` override per request. A collection is named, never pathed (CLI-M45): a `--rag`, or an `auto_rag`, holding a path (`../x`, `/x`) refuses the start, `'../x' is not a plain collection name`. |
| `--preload` | Load every served local model now rather than on the first request. |
| `--ignore-timeout` | Keep local models resident: ignore `idle_unload_seconds`. |
| `--session-ttl MINUTES` | How long a server-side session may sit idle before it leaves memory (default 60; 0 keeps them). |
| `--tls auto\|on\|off` | TLS on the listener (59a, 2026-11-29). `auto`, the default, speaks TLS on a non-loopback bind and plain HTTP on loopback; `on` forces TLS on loopback too; `off` serves plain HTTP for an operator whose proxy terminates TLS in front, and on a non-loopback bind **the harness plane is then not mounted**, so a device credential never crosses plain HTTP off the machine. See [TLS and the pin](#tls-and-the-pin). |
| `--tls-cert PATH` / `--tls-key PATH` | Present this certificate and key in place of the self-signed identity — both or neither, the flags winning over the config's `serve.tls_cert`/`serve.tls_key`. A key readable beyond its owner is refused, naming `chmod 600`. |
| `--workspace DIR` | A folder a paired device's [machine session](#get-v1harnessmachine) may run in, and anything below it (59b, 2026-11-29). Repeatable; by default the folder `serve` starts in, and the first is a session's own when it names none. A folder that is not one is refused at the start. |
| `--openai-door` / `--no-openai-door` | Serve the OpenAI-compatible routes (on by default); off, they answer `404` and `/health` stays (62c, 2026-12-05; see [Stored settings](#stored-settings)). |
| `--devices-only` | Put the inference plane behind the [device gate](#the-harness-plane) too: a stock OpenAI client then sends a paired device's token as its API key (its usual `Authorization: Bearer`). Off by default; refused with `--tls off` on a non-loopback bind, which mounts no gate. Since 59f (2026-11-30) it admits a [paired app](#apps-and-their-scopes)'s `apa_` token too, held to its scope. |
| `--cloud-parallel N` | How many calls one cloud backend runs at once (59c, 2026-11-29; default 4). A local model runs one call at a time, its sessions taking turns. |
| `--queue-limit N` | How many calls may wait on one backend's lane (default 16); the next is turned away `503 server_busy`. |
| `--max-sessions N` | How many paired devices' [machine sessions](#get-v1harnessmachine) may run at once (default 16); the next `net_connect` is refused by name. |

### Stored settings

Since 62c (2026-12-05) how clients connect is also kept in the config, as
the `serve` section `apogee config set serve.<key>` writes (and the admin
twin [`PUT /v1/admin/config/{id}`](#put-v1adminconfigid)) and `apogee config get serve`
reads (`--output-format json` with each value's source). Each key is its
flag's default: **a flag given on the command line wins for that run, then
the config, then the built-in default**, key by key, and the file is never
changed by a flag. A config without the section serves exactly what it
always did.

| Key | Flag | Default |
|---|---|---|
| `serve.bind` | `--bind` | `127.0.0.1` |
| `serve.port` | `--port` | `8080` (0 picks a free one) |
| `serve.allow_remote` | `--allow-remote` / `--no-allow-remote` | `false` |
| `serve.tls` | `--tls` | `auto` |
| `serve.tls_cert`, `serve.tls_key` | `--tls-cert`, `--tls-key` | unset (the self-signed identity) |
| `serve.devices_only` | `--devices-only` / `--no-devices-only` | `false` |
| `serve.openai_door` | `--openai-door` / `--no-openai-door` | `true` |
| `serve.tools` | `--tools` / `--no-tools` | `false` |
| `serve.session_ttl` | `--session-ttl` | `60` |

The start note names every value the file supplied — `apogee serve: from
config.json: port 0, tools, session_ttl 5` — so a stored transport is never a
surprise. A stored non-loopback `serve.bind` fails closed exactly as `--bind`
does, the refusal naming `serve.bind`, the file and `serve.allow_remote`. A
value the file holds that its key does not take refuses the start naming the
key and the file (unless a flag replaces it for the run), and `check` warns
about it; every other command loads the rest of the config and ignores the
section. A key the section does not have is warned about and ignored. A
running server applies a change to one of them the next time it starts.

**The OpenAI door off** (`serve.openai_door false`, or `--no-openai-door`)
unmounts the inference plane: `POST /v1/chat/completions`,
`POST /v1/completions`, `GET /v1/models`, `GET /v1/model/status` and the three
`/v1/sessions` routes answer `404` (`the OpenAI door is off on this server`),
after the request gate. `GET /health` stays, and the admin and harness planes
are untouched. The start note says the door is off, and that `devices_only`
has nothing to gate when both are set.

**Many sessions at once** (59c, 2026-11-29; until then the server served one
inference at a time). Every model call takes its backend's **lane** for that
one call -- never across a tool call, a permission wait or a member call:

- **A local model is one lane**, one call at a time (its one context), and two
  entries on one loaded base share it. Its callers -- each served session,
  each stateless request, each network session's child -- take turns **round
  robin**, so a five-call turn never holds back another session's one-call
  turn until it ends.
- **A cloud backend's lane runs `--cloud-parallel` calls at once** (default
  4), so cloud backends answer side by side, and beside the local ones.
- **The line is bounded** (`--queue-limit`, default 16 per lane): the next
  call is `503 server_busy` -- `slowa: 16 calls are waiting (the queue limit)
  -- try again` -- with no `Retry-After`. A client that hangs up while it
  waits leaves the line.
- **A waiting turn is told its place**, on a stream that asked for
  `apogee_events`, as a [`queued` meta-frame](#meta-frames-apogee_events); a
  stock client sees no new frame, and a non-streamed request hears nothing.
- **Before another local model loads beside the ones in memory, it is
  priced** with the footprint's arithmetic (the store's own records, one base
  counted once, a drafter counted): what fits loads; what does not frees the
  least recently used idle model nobody holds (`--ignore-timeout` holds every
  model), said in the log and as a `notice` to the waiting turn; while another
  model is busy the load waits (`queued`, reason `memory`) up to 120 seconds,
  then is `503 server_busy` with the arithmetic; a model that can never fit,
  even alone, is refused at once with it. An unknown budget or size loads,
  and says so. A load is never made over a known budget.

`/health`, `/v1/models` and the session routes answer beside the lanes.
**Turns on one session run in arrival order, each on the last one's history**:
a request that waited behind another turn on its session reads the session
when its own turn starts, so it answers with that exchange in context and
neither is lost (57n; before it, the waiting request ran on the history from
before the turn it waited behind, and its save dropped that turn). A session
ended while a request waited is the typed `404`.

**Finding a running server** (62a, 2026-12-05). Once it listens, `serve`
writes a **runtime record** beside the config --
`<config dir>/servers/<pid>.json` (`~/.apogee/config/servers/`), the file
`0600` in a `0700` directory -- and removes it when it stops: its pid, an
instance id fresh each start, version and channel, `started`, the address
(`scheme`, `host`, `port`, `url`, `loopback`, and the TLS `pin` when it
speaks TLS), the admin URL and **the path of the token's file, never the
token**, the config it read, its effective flags, and the backends it serves.
`apogee serve status [--output-format json]` reads those records and asks
each live one [`GET /v1/admin/status`](#get-v1adminstatus) over loopback with
the token: `running`, `stale` (its pid is gone -- `apogee check --fix`, or the
next `serve`, removes the record), or `unresponsive` (no answer within 5
seconds, a refused token, or another server answering on that port). It
creates nothing -- no token, no directory -- and never listens. A server that
cannot write its record says so on stderr and serves on.
`apogee serve activity [NAME] [--output-format json]` (62e) reads the same
records and asks each live server [`GET /v1/admin/activity`](#get-v1adminactivity)
the same way; its JSON is the route's document as it came, `NAME` narrows it
to one row (a device's or app's name, or a row's key), and with no server
running it exits 1: "no server is running for this install".

**One listener per port** (62d, 2026-12-05). `serve` sets `SO_REUSEADDR`
on its listening socket (`SO_EXCLUSIVEADDRUSE` on Windows), so a second
`serve` on a port another server already holds, from any root, fails at once:
`could not bind <host>:<port>: address already in use -- another server
listens there`. *Revised 2026-12-05 (62d, under ADR 0006): before it, httplib
set `SO_REUSEPORT`, and two servers could share one port, the kernel handing
each connection to either.*

**The server as a background service** (62d, 2026-12-05; macOS). `apogee
serve service install|start|stop|restart|status|uninstall` runs a bare
`serve` as a launchd user agent per channel (`com.quantumcompiler.apogee.serve`,
`apogee-dev.serve`), with the root's config and its `serve` section as its
settings -- nothing about how it listens lives in the plist. It starts at
login, not at boot, and logs to `<root>/logs/serve.log`. `install`, `start`
and `restart` run `serve`'s own start checks first and refuse, launchd never
called, a server that would not start. The plist's environment is a fixed
list (`PATH`, `APOGEE_HOME`, `APOGEE_SERVICE`) and never holds a key: a
backend whose key only the installing shell's environment holds is warned of
by name, with `apogee auth add`. The service's runtime record carries
`managed_by` (its label); while it is live, a `serve` started at a prompt on
the same root is refused, naming its pid and `serve service stop`, and the
service will not start over a live hand-started server. Over the network all
six verbs are refused, host-local, like `serve` itself. Off macOS they refuse,
naming the person's own service manager. The document is in
[machine-mode.md](machine-mode.md) (`serve service status`).

**Applying a config change** (62b, 2026-12-05). A running server applies a
config change on the spot, all or nothing:

- **A config verb** -- `config set-default`, `add-backend`, `set-permission`
  and every other command that writes the config, from the command line, the
  shell's exec line or machine mode, and a permission answered `always` --
  asks each live server the record names to reload once, at the command's end
  (`trigger: cli`), and says one line on stderr: `apogee: the running server
  applied this`, with `-- needs a restart: <field> (<why>)` or `--
  held_by_flag: <field> (<flag>)` when part of it waits, or `the running
  server has not applied this: <why> -- apogee serve reload` when it was
  refused or not answered. Stdout and every JSON document are untouched;
  with no server running nothing is asked and nothing more is said.
- **A hand edit** is applied by `apogee serve reload [--output-format json]`
  ([`POST /v1/admin/reload`](#post-v1adminreload) over loopback with the
  token, `trigger: verb`; exit non-zero on a refused file or no server), or,
  on POSIX, by **SIGHUP to a `serve` whose stderr is not a terminal** (a
  background service, `nohup`, a redirected log; `trigger: signal`). On a
  terminal SIGHUP still stops the server, now cleanly as SIGINT does: a
  hangup there means the terminal closed. A `serve` started with SIGHUP
  ignored (`nohup`) keeps ignoring it. *Revised 2026-12-05 (62b): before it,
  SIGHUP always ended `serve` abruptly.*
- **Every admin write** below reloads the server it was sent to (`trigger:
  admin`) and answers `applied` beside `restart_required`.

A reload builds the whole served set from the file through the one builder
`serve` starts with -- the same validations, the served set re-derived the
same way -- and swaps it only when that succeeds: a file `serve` would not
start on is refused and the old set keeps serving. A request keeps the set it
started under to its end. A backend entry equal in every field keeps its
provider (a loaded model stays loaded), an MCP server equal in every field
keeps its connection. What a startup flag holds (`-m` holds
`models.default`, `--rag` holds `auto_rag`, `--ignore-timeout` the backends'
`idle_unload_seconds`) is reported `held_by_flag` and not applied; what only
a restart applies (`serve.tls_cert`, `serve.tls_key`) is reported
`needs_restart`. Reloads are serialized and coalesced. After a reload that
applied anything, `serve` prints its start summary again and one line naming
the fields, the operational log gets one line, and
[`/v1/admin/events`](#get-v1adminevents) a `server.reloaded`. The runtime
record gains `snapshot` (the served file's content id), `last_reload`
(`{at, trigger, applied, needs_restart, held_by_flag, refused}`, field names
only, or null) and `hangup_reloads`.

### Browsers and DNS rebinding

A web page the user opens can send requests to `127.0.0.1`: a cross-site
`fetch` with a `text/plain` body needs no CORS preflight, so it would run a
whole turn, tools included. A page on a name the attacker re-points at
`127.0.0.1` (DNS rebinding) can read the replies too. The socket's peer is
loopback either way, so **before any route runs** — `/health` and the admin
plane included — the server reads the two headers a browser always sends and a
page cannot change:

- **`Host`, when bound to loopback without `--allow-remote`**: only a
  loopback name passes — `localhost`, `127.x.x.x` written as four numbers,
  `[::1]` — at any port. A request with no `Host` passes; no browser sends
  one. Under `--allow-remote`, on any bind and loopback included, the name the
  server is reached by is your proxy's to decide, so any `Host` passes.
- **`Origin`, on every bind**: a request that carries one passes when its host
  is a loopback name or the request's own `Host` (ports aside). Another site,
  or `null` (a sandboxed frame, a file), is refused. curl, the OpenAI SDKs and
  every other non-browser client send no `Origin` and are unaffected.

Names are matched exactly: `127.attacker.example` and
`localhost.attacker.example` are the attacker's names, not loopback. A refusal
is a `403` with `type: forbidden` that names only the value it refused:

```json
{"error": {"message": "request refused: this server answers only requests addressed to it on loopback (Host attacker.example:8080)", "type": "forbidden"}}
```

**Behind a reverse proxy**, start the server with `--allow-remote` (it may
keep the loopback bind) and have the proxy forward the client's `Host`. Caddy,
Traefik and HAProxy do by default. nginx sends the upstream's own name
(`127.0.0.1:8080`) unless told `proxy_set_header Host $host;`: that `Host`
passes, but a browser page on your own site (`Origin: https://api.example.com`)
is then refused, since its `Origin` is neither loopback nor the `Host` the
server sees. Without `--allow-remote`, a loopback server refuses the
forwarded `api.example.com` with the `Host` refusal above.

**Rebinding protection is the `Host` check, so it holds only on a loopback
bind without `--allow-remote`.** Under `--allow-remote` there is none: a
rebinding page's `Origin` and `Host` are the same name, which the `Origin`
check lets through, and a page in a browser on the server's own machine that
re-points a name at `127.0.0.1` reaches the port directly, past the proxy. That
holds on a loopback bind and on `--bind 0.0.0.0`, which listens on loopback
too. Run `--allow-remote` on a machine nobody browses the web from.

There are no CORS headers and no allow-list flag: a browser page served from
another origin could not use the server before either (its preflight
`OPTIONS` gets a `404`), and opening that is a later decision. There is no
`Content-Type` requirement, so `curl -d '{…}'` (form-encoded) keeps working.

## TLS and the pin

*(59a, 2026-11-29 — a dated revision of "It does not terminate TLS", [What this server does not do](#what-this-server-does-not-do).)*
Every non-loopback bind speaks TLS by default, through httplib's mbedTLS
backend — the same TLS stack on all five targets. The identity is either the
person's own (`--tls-cert`/`--tls-key`, or `serve.tls_cert`/`serve.tls_key`)
or Apogee's **self-signed** one: ECDSA P-256, valid ten years, the host name
its subject, in `<config dir>/tls/identity-key.pem` (`0600`) and
`identity-cert.pem`, made by the first TLS `serve` or `apogee devices pair`.
Deleting the pair makes a new one, and every device then pairs again (the
start note says so). There is no rotation verb.

The **pin** is the SHA-256 of the certificate's public key (its
SubjectPublicKeyInfo), base64, written `sha256//<base64>` — exactly what
`curl --pinnedpubkey` checks. A device pins it when it pairs; a renewal on the
same key keeps every pairing. The start notes name the scheme, the pin and the
pairing line:

```
apogee serve: listening on https://0.0.0.0:8080
apogee serve: TLS pin sha256//9ndc7uEkofq0oETc9vPC5bEqGudngHxu6uBEHnfb8oM= -- a device pins it when it pairs
apogee serve: pair a device: apogee devices pair
```

```bash
curl -k --pinnedpubkey 'sha256//9ndc…8oM=' https://server:8080/v1/models   # the pin alone is the trust
```

`--tls off` keeps the old shape — plain HTTP behind the operator's own
proxy — one named flag away (ADR 0006).

## The harness plane

*(59a.)* A plane for **the person's own paired devices**, beside the open
inference plane and the admin plane. Every route on it admits a paired device
only: `Authorization: Bearer apd_…`, header-only — a token in the query
string is refused even when correct — compared in constant time against the
hashes in the device registry. The gate runs **before routing** for the
`/v1/harness/` prefix, as the admin gate does for `/v1/admin/`, so an
unauthenticated probe gets `401` (`authentication_error`, `WWW-Authenticate:
Bearer realm="apogee-harness"`) on every harness path and learns nothing
about which exist; a route a sibling registers on the plane outside the
prefix sits behind the same gate. The plane requires a device on loopback
too. The admin token is no device's and opens nothing here; a device token
opens no admin route. A revoked token is refused from its next request.

The plane is mounted wherever TLS or loopback carries it — always, except
`--tls off` on a non-loopback bind, where the start note says so and every
harness path is `404 the harness plane is not mounted on this server`.

### Pairing

A device trades a one-time code for a token of its own, once:

1. On the server's own terminal, `apogee devices pair [--name NAME]` prints a
   code (`XXXXX-XXXXX`, Crockford base32, about 50 bits; valid ten minutes,
   one use, burned after five wrong tries), this machine's addresses (or
   `--address HOST`), the port and the pin — and, on a terminal, a QR code of
   `{"apogee_pair":1,"addresses":[…],"port":N,"pin":"sha256//…","secret":"…"}`,
   whose 130-bit `secret` stands in for the code. `--json` prints the offer
   for a local front end over pipes. The server need not be running: the code
   waits in the registry. **A pairing code is never minted over HTTP.** A new
   `devices pair` replaces a pairing still waiting.
2. The device proves it holds the code, bound to the certificate it saw:
   `proof = HMAC-SHA256(key = verifier, message = pin)`, lower-case hex,
   where `verifier` is the SHA-256 (lower-case hex) of the code's normal form
   — upper-cased, dashes and spaces dropped, `O` read as `0` and `I`/`L` as
   `1` — or of the QR's `secret`. A relay presenting another certificate pins
   differently, so its proof fails. Typed by hand, the device shows the pin's
   first groups for the person to compare with the server's start line.
3. `POST /v1/pair` returns the token, once.

### `POST /v1/pair`

Unauthenticated; served wherever the harness plane is mounted. Body:
`{"proof": "<64 hex>", "name": "…", "kind": "…"}` — `name` and `kind`
optional, offered by the device. `200`, with `Cache-Control: no-store`:

```json
{"object":"device.pairing","name":"phone","kind":"phone","paired_at":"2026-11-29T20:00:00Z","last_seen":"2026-11-29T20:00:00Z","token":"apd_…","pin":"sha256//…"}
```

`token` is `apd_` and 64 hex characters, said in this response and nowhere
else: the server keeps its SHA-256 alone. The device is named as the operator
said (`--name`), else by its offered name — mended to UTF-8, cut to 64 bytes
and made unique ignoring case with ` (2)` — else `device`. `401`
(`authentication_error`) when the proof does not match (an attempt burned),
the code expired, was used or burned, or nothing is waiting; `400` for a body
that is not `{"proof": "<64 hex>"}`; `409` when the server has no TLS
identity to bind a pairing to.

### `GET /v1/harness/device`

The calling device's own view: `{"object":"device","name","kind","paired_at","last_seen"}`.
`last_seen` is kept in memory and reaches the registry at most once a minute.
Since 63a it carries `person` (`{"id","name","owner"}`: `id` and `name`
`null` and `owner` `true` for the owner's), and for a member's credential
`keeps` and, on a device, `access` -- what [their access](#people-and-access)
lets it use (an app's `scope` is then already the composed one).

### `GET /v1/harness/machine`

*(59b, 2026-11-29.)* **The machine mode over the network**: upgraded to a
WebSocket, a paired device's connection to a session of `apogee chat` or
`execute` that `serve` runs as a child -- the stdio machine mode's own events
and lines, under the same schema, one WebSocket text message per JSONL line
([machine-mode.md → Two transports](machine-mode.md#two-transports-the-machine-mode-over-the-network)).
The upgrade is gated **before the protocol switches**: the request gate's
`403`, then the device gate's `401` for anything but a paired device's
`Authorization: Bearer apd_…`, so nothing is upgraded for an unpaired caller,
on loopback too. Over a non-loopback bind it is `wss://`, under the pin. A
request for this path that asks for no upgrade is `426` with `Upgrade:
websocket`.

A connection's first line is a `net_connect`: `"session":"new"` with
`command` (`chat` or `execute`) and the launch options `model`, `suite`,
`private`, `permission_mode` (never `bypass`) and `cwd` (under a
`--workspace`); a live session's id to attach; a saved chat's id to resume
it; and `after`, the last `seq` the device holds, to replay what it missed.
Every event relayed carries `seq`; `net_connected`, `net_replay_gap`,
`net_answered` and `net_refused` are the network's own. **Permission and
question cards are answered on the device** -- the first device's answer is
taken -- and a question nobody is attached for waits, listed below. A drop
never ends the session; `net_end` does. Until 59c, **one live network session
at a time** per server: a second `"new"` is refused by name, and attaching to
the live one always works. The server pings every 15 s and drops a connection
that misses two pongs; a device revoked while attached is told `net_refused`
(`device revoked`) and closed, the session running on.

**A device's own tools ride this connection** (60b, 2026-12-05): a paired
device's `tools` line offers the session its files, shell and git under a
folder it granted, each call sent back to that device alone as a
`tool_request` and decided by the device's own gate
([machine-mode.md → Device tools](machine-mode.md#device-tools-a-connected-device-offers-its-own-files-and-shell)).
An app's connection offers none. The OpenAI-compatible plane still refuses a
client's `tools` (below): tools a device offers reach only the session that
device drives, over this authenticated connection.

The session's child is the binary's own, under `serve`'s root, holding its
three pipes and no socket; the device's name, never its token, is what
`serve -v` logs, and nothing of a private chat.

### `GET /v1/harness/machine/sessions`

*(59b.)* Every live network session, for a device choosing one to attach to
or answering a question nobody is attached for:

```json
{"object":"list","sessions":[{"id":"20261129-101500-a1b2","command":"chat","state":"waiting","devices":[],"last_seq":42,"question":{"kind":"permission","tool":"write_file","target":"notes/todo.md","header":"Permission","seq":42}}]}
```

`state` is `running`, `waiting` (a question outstanding) or `idle`;
`devices` names the attached devices; `private: true` marks a private chat;
`question` is there while one waits. *Since 63d:* the question is listed to
the session's person alone; the owner's devices also list a member's live
sessions as `id`, `command`, `state`, `person` and `private`, with no
`question` ([Consent is the person's](#consent-is-the-persons)). On the harness plane only: **a waiting
question, which can hold a path, a command or a diff, is never listed on the
open `GET /v1/sessions`**.

## The command door

*(59d, 2026-11-30.)* **A paired device runs the commands a person types
after `apogee`, on the server**, and gets back the same document and the same
refusals -- by construction, since the door runs the command itself as a
captured child of `serve`'s own binary, never a second implementation (ADR
0002: one core, many renderers). Every route is on the harness plane, behind
its gate before routing: an unpaired request gets `401` on every door path
and learns nothing about which commands exist. The door is mounted with the
machine mode -- wherever the harness plane is and the platform can start a
child; elsewhere every door path is `404 the command door is not served here`.

**What a door child gets.** The binary itself, under `serve`'s root -- its
`--config` and data directory, each made absolute -- and `serve`'s
environment, its three pipes and nothing else: never a device's token, on
argv or in its environment. It runs in the folder `serve` started in, or in a
request's `cwd` when that sits, by its canonical path, under a folder `serve
--workspace` names (a relative one read against the first). A request cannot
pass a root flag (`--config`, `--custom`, a channel, `--version`) or an
environment: a first word that is a flag is refused, and a field the door
does not know reaches nothing.

**The classification.** Every leaf command has a door (`cli/remote_parity`,
held to the live command tree by a test): a **command**, run by `run`; a
**job**, run by `jobs`; a **session**, refused here naming
`/v1/harness/machine` (`task attach` among them, followed there with
`net_attach`); a **task**, `task run` and `task resume`, started on the server
as [the served task](#the-served-task) (59e); or **refused**, with its reason --
the ground under the server (`serve`, `reset`, `uninstall`, `update`, `config
init`), another program's stdio protocol (`mcp serve`, `__mcp-tools`,
`__quantize`, `acp` and its `registration`), a terminal (`tui`, `agents
edit`, `symphonies edit`), `chats recall` (26l), `auth add` (a literal secret
from a non-loopback peer, as `PUT /v1/admin/auth/{id}` refuses it) and
`devices pair` and `devices admin` (a code is never minted over the
network, and a device never marks itself or another); or **administer**
*(62g, 2026-12-06)*, the verbs that change the server's settings and access
or read the owner's view of it -- every `config` write (`config get`, `path`
and `scan` are reads and stay commands), `auth clear`, `mcp
create|enable|disable`, `providers register`, `devices list|revoke`, `apps
list|scope|revoke`, `serve status|activity|reload`, `serve service status`
and `audit list`, and the flag forms `check --fix`, `providers scan
--register` and `config scan --register` (a row's flag after its words
raises a command to administer). An administer verb runs, as a command or a
job, only for a paired device its owner marked at the server's Mac with
`apogee devices admin NAME on`, judged by the device's credential, not its
peer, read fresh at each request; an unmarked device and every app are
refused `403 refused_remotely` with `"door":"administer"`, naming the verb
and, for a device, the mark that would allow it. The families
(`apps`, `audit`, `auth`, `config`, `devices`, plus `mcp`, `providers` and
`serve`'s owner rows) are one list (`scope::administer_families`), which an
app's never-its families read too. It is matched by
word prefix, the longest row first, as the shell's exec line matches its
refusals; words no row begins are refused naming no command. A refusal is
`403`:

```json
{"error":{"message":"refused: 'reset' -- deletes the data directory the running server stands on -- run it at the server's prompt, with the server stopped","type":"refused_remotely","words":"reset","door":"refused"}}
```

The host's own facts run as commands, since the device's person owns the
host: `check` and `check --fix`, `providers scan|register`, `config
scan|migrate|upgrade`. So do `task halt|cancel|status|list`, `__complete` (a
device's command line completes from the server's live state) and
`__machine-schema` (the schema of the build the device talks to). **The
training precedent's verbs run as jobs through this door alone** (the user's
call, 2026-11-29): `train` (`setup`, `run`, `eval`, `promote`, `rollback`,
`pipeline run|resume`, `regime run`, `cycle run|halt|resume`), `bootstrap`,
`video generate|compose`, `voice say`, `symphonies play`, `review mr|sweep`,
`review targets add|delete` and `config set-default-video`. The admin
plane's carve-outs are unchanged: no REST route runs any of them.

#### The served task

*(59e, 2026-11-30.)* `task
run …` or `task resume …` sent to `POST /v1/harness/run` (or `/jobs`) runs
**on the server, in `serve`'s own process** -- not as a door child -- through
`task run`'s own open function, the one the shell's Task view runs, so it is
exactly the task the same words would make at the server's prompt: its
grants, `--on-question`, checks, budget, agent and recipe read by the verb's
own flag tables, held to **the server's** `permissions:` and agent policy (no
blanket grant exists), and nothing asked of anyone mid-run. It runs on the
server's config, models and lanes (one more caller, `task`), with the
server's tools acting in its folder: a request's `cwd` under a `--workspace`,
else the first workspace for a new task and the task's own folder for a
resume. A `--suite` other than the one `serve` runs, and a vendor-CLI backend,
are refused by name. ~~One task runs at a time, under the task lock, as at the
terminal -- `serve`'s process holds it while its task runs.~~ *Revised
2026-12-06 (63e):* a task holds a **slot** -- the owner's own
(`tasks.owner_slots`), or one of the members' pool (`tasks.member_slots`,
each member at most `tasks.per_member`) -- and a start with no free slot in
its pool **waits**: its ledger written `queued`, its id answered as any
start's is, `task_queued` (with `ahead`, its place) in its log, and `serve`
starting it once a slot frees -- the owner's first in first out, a free member
slot to the member whose last task started longest ago. A member's task never
takes the owner's slot. With no members and one owner slot, a second start
waits behind the first; the owner's `task run` at the terminal is still
refused while their slot is busy.

The answer waits until the run has begun or been refused. Begun, it is `202`
with the task's id and the line that follows it:

```json
{"object":"harness.task","task_id":"task-20261130-120000","attach":{"type":"net_attach","task_id":"task-20261130-120000","after":0}}
```

Refused before it began -- the lock, a grant past the ceiling, a backend --
it is `200` `harness.run` with the command's `exit` and its words in
`stderr_tail`, as any command's run. **The run outlives the request and the
device**: the server is its driver and its stream is the task's event log
beside its ledger, which any of the person's devices follows from a cursor
over [`/v1/harness/machine`](#get-v1harnessmachine) with `net_attach`
([machine-mode.md](machine-mode.md#following-a-task-net_attach)). `task halt`,
`task cancel`, `task status` and `task list` run as commands and reach the
served task through its ledger and request file. **A stopping `serve`
cancels its running task** through the loop's own cancellation, as SIGTERM
cancels one at a terminal; the ledger says `cancelled`, and any device
resumes it once the server is back.

**An app's own tools in its task** (60c, 2026-12-05, revising 59e's "a task
runs on the server's tools only" for an app's own tools alone; a device's tools
stay outside tasks). A task an app started with `--tools`, whose scope grants
`tools:client`, offers the tools that app declares with a `tools` line over
any of its machine connections -- with or without a session there -- while
that connection lives. Each call goes out over it as a `tool_request` under an
id of the server's own (`task-call-<n>`), and the app's `tool_result` comes
back to the task alone. The connection gone, the call in flight fails with the
unknown-outcome words, the next round is told the app's tools are gone and
runs without them, on the server's; a declaration on a new connection returns
them at the next round.

### `POST /v1/harness/run`

A short command. Body: `{"argv": ["models", "list", "--output-format",
"json"], "stdin": "…", "timeout_s": 60, "cwd": "project"}` -- `argv` the
words after `apogee`, with `--output-format json` when the device wants a
document (there is no separate read route); the rest optional. `200`
whatever the command's exit:

```json
{"object":"harness.run","exit":0,"stdout":"{\"object\":\"list\",…}\n","stdout_truncated":false,"stderr_tail":"","timed_out":false,"restart_required":false}
```

`stdout` is the command's whole stdout up to 16 MiB, `stdout_truncated` past
it; `stderr_tail` its last 64 KiB of stderr; `signal` (`SIGTERM`) is there
only when the door had to end the child after the interrupt's grace. A
command runs 120 s at most, which `timeout_s` may lower and never raise; past
it the child is interrupted as Ctrl-C would, ten seconds later terminated,
and answered `timed_out: true` with what it wrote. `stdin` is up to 1 MiB
(`413` past it), written and then closed; without it stdin is closed at
once, so a command that would ask a question declines, as on the Mac's
pipes. `restart_required` is the admin plane's: since 62b (2026-12-05),
whether the file holds a change only a restart applies -- a config command
run here writes the file but reloads nothing (59d's "the door does not
reload anything"); `serve reload` or an admin write applies it. Four commands run at once; the next waits for a
slot within its own time limit, then is `503 server_busy`. A job's verb is
`409 runs_as_job`, naming the jobs route. `500` when the child could not
start.

### `POST /v1/harness/jobs`

A long command, run on after the device leaves. Body: `{"argv": […], "cwd":
"…"}`. `202 {"job_id": "job_…", "object": "harness.job"}`. A verb that takes
`--output-format stream-json` runs with it (added when the argv names no
format; another format is `400`), and its lines are relayed verbatim; a long
verb that prints text is relayed as a `notice` per stdout line after a first
line `{"type":"job","verb":…,"relay":true}`, and each stderr line it says in
the house voice (`apogee <verb>: …`) is relayed as a `notice` as it is
written. A command's verb may run as a job too, relayed the same way. Two
jobs run at once; a third is `409` `busy`, naming the running ones. A job is
also an admin job of kind `command` (`GET /v1/admin/jobs`, its `admin.job.*`
events), its fields the argv and the device's name. Jobs live for the
process: a stopping `serve` interrupts every one, recorded cancelled.

### `GET /v1/harness/jobs`

Every job, newest first: `{"object":"list","data":[…]}`, each as below.

### `GET /v1/harness/jobs/{id}`

```json
{"id":"job_1a2b3c4d5e6f","object":"harness.job","argv":["video","generate","a heron","--output-format","stream-json"],"words":"video generate","stream":"stream-json","device":"phone","status":"succeeded","started":"…","finished":"…","exit":0,"last_seq":14,"document":{…}}
```

`status` is `running`, `succeeded`, `failed` or `cancelled` (cancel wins: a
cancelled job stays cancelled however its child then ends); `stream` is
`stream-json` or `relay`; `document` is the stream's last `document`, kept
for the job's life; `last_seq` the last line's number.

### `GET /v1/harness/jobs/{id}/events`

Server-Sent Events: each line of the job's stream as one frame, `id:` its
`seq` and `data:` the line with `"seq":N` added to its own bytes (59b's
convention, so the stdio stream is unchanged). `?after=N` (or
`Last-Event-ID`) replays exactly the lines after `N`, then goes live. A job
keeps its last 4,096 lines; a cursor older than that gets 59b's
`{"type":"net_replay_gap","from":…,"to":…,"read":"GET /v1/harness/jobs/<id>"}`
first, with no `id:`, then the kept lines. Every stream ends with the door's
own `{"type":"net_exit","code":…,"signal":…,"stderr_tail":…,"seq":N}` --
`code` null when the child never started, `signal` only when the door ended
it -- and the response then ends. A `: heartbeat` comment every 15 s keeps
an idle stream open.

### `DELETE /v1/harness/jobs/{id}`

The interrupt Ctrl-C sends; `SIGTERM` ten seconds later if the child is
still running. A verb that handles it ends on its own terms -- a stream-json
verb's stream on its `error`, exit `130` -- then `net_exit`. Answers the
record, `200`; `404` for an unknown id.

### `GET /v1/harness/commands`

The classification itself, so a device can say a refusal before it asks:
`{"object":"list","data":[{"words":"models list","door":"command","runs":true},{"words":"models pull","door":"job","stream":"stream-json","runs":true},{"words":"config set","door":"administer","reason":"…","runs":false},{"words":"check --fix","door":"administer","flag":"--fix","reason":"…","runs":false},{"words":"reset","door":"refused","reason":"…"},…]}`.
*(62g, 2026-12-06.)* `runs` says whether the row runs for this caller: an
administer row is `true` only for a device its owner marked, and its
`reason` is then the refusal a run would get; a row with `flag` is a flag
form that raises its command to administer.
To a [paired app](#apps-and-their-scopes) (59f) it answers the app's own
classification: a row outside its command families, or in a family never an
app's, is `refused` with the `scope_refused` words a run would say, and a
`task` row is refused to an app granted no kind of task.

### `GET /v1/harness/capabilities`

*(59g, 2026-11-30.)* What may I use: the caller's **capability document**, in
one read -- the protocol version and schema date, the backends with their kind
and whether each generates, embeds, sees and is served on this door
(`openai`), the collections and named graphs, the tools this server's loop
offers (none without `--tools`), the MCP servers by name, the task recipes and
agents, and the command families the [command door](#the-command-door) would
run for the caller, each with its leaves (none where no door is served).
`{"object":"capabilities","protocol_version":1,"schema":"…","caller":{"kind":"app","name":"portfolio"},"backends":[…],…,"problems":[]}`;
the shape, each field and the growth rule are in
[machine-mode.md → What may I use](machine-mode.md#what-may-i-use-the-capability-document),
and the schema is `$defs/capability_document` in `apogee __machine-schema`.

Behind the device gate before routing, like every harness path: an unpaired
probe is `401` and learns nothing about what exists. A paired device reads the
whole harness. A [paired app](#apps-and-their-scopes) reads its scope's alone:
everything else is **absent**, never listed as denied, so one app never learns
another's collections. It is computed per request from the server's own
config, providers and served set -- a scope narrowed or widened since shows at
the next request, a revoked app gets `401` -- and loads no model, starts no
child and names nothing by value: no key, path, prompt or token. For one app
token, the backends it marks `openai: true` are exactly what
[`GET /v1/models`](#get-v1models) lists. A local app with no server runs
`apogee __capabilities` for the same document, unscoped; the command door
refuses that verb, naming this route.

### `GET /v1/harness/usage`

What I used (63c, 2026-12-06): the caller's own person's row of the usage
document -- a member's device or app reads their own, the owner's devices the
owner's. `period`, `since` and `by` as `GET /v1/admin/usage` takes them;
`?person=` naming anyone but the caller's own person is `403 forbidden`. A
member never reads another person's usage, nor the owner's.

## Apps and their scopes

*(59f, 2026-11-30.)* Other apps -- Taylor'd Portfolio first -- use the
server as their AI back end. **An app is a kind of paired client**: it pairs
the way a device does, into the same registry, as a row of kind `app` with its
own name and the device it runs on, and the person approves its **scope** at
pairing, on the server's own terminal. Every door holds it to that scope, and
a scope never reaches past the config. Until the person widens it, a new app
gets completions on the default backend and nothing else -- save, since 60c,
offering its own tools, which Apogee never runs. The person's own
devices are not scoped: they keep the whole harness.

**Pairing an app.** `apogee apps pair --name NAME [--on DEVICE] [--allow
KIND:NAME]… [--print-token] [--json]` says, before anything else, what the app
may and may not do in plain words -- `portfolio on this machine may use
backend 'mock' for completions. It may not use tools, read collections, run
commands or start tasks. It may offer its own tools; Apogee never runs them.`
-- then mints a code exactly as `devices pair` does,
which the app trades at [`POST /v1/pair`](#post-v1pair) for its token; or,
with `--print-token`, stores the app and prints its token once, for an app on
the server itself. `--on` names a paired device or `this machine` (the
default); revoking that device revokes its apps and names them. The app's
exchange may carry `"requested_scope": {…}`: recorded beside the scope as what
it **asks for**, shown by `apps list` and `apps scope NAME`, and never applied
until the person runs `apps scope NAME --grant-requested` or allows each piece.
The exchange answers `{"object":"app.pairing", …, "token":"apa_…"}`.

**The token.** `apa_` and 64 hex characters, the device token's twin: returned
once, stored as its SHA-256, header-only, compared in constant time, refused
from a query string. An `apa_` token opens only an app's row and an `apd_`
token only a device's.

**A scope.** One flag shape for every part, `--allow KIND:NAME` and `--deny
KIND:NAME`, repeatable: `backend:NAME` (written out by name -- changing
`models.default` later never widens what an app reaches), `collection:NAME`
(which may not exist yet), `tools:CLASS` (`read`, `edit`, `write`, `outbound`,
`listed`, and since 60c `client` -- the app's own tools, which a new scope
grants and `--deny tools:client` withholds; an app paired before 60c has a
stored scope without it, so it offers its own tools once the person runs
`apps scope NAME --allow tools:client`), `command:WORDS` (a word prefix, `command:models list`) and
`task:goal`, `task:recipe:NAME` or `task:agent:NAME`. Approval refuses a
backend, agent or recipe the config lacks, a vendor-CLI backend, an unknown
class or family, and the families never an app's -- `apps`, `audit`,
`auth`, `config`, `devices` and `people` (who may do what, and its record:
`audit` since 62g, `people` since 63a), `reset`, `uninstall`, `serve` and
`train` -- whatever its scope says.
A tool class is a **standing grant**: its tools run without asking unless the
config's `permissions:` say `deny`, which wins; a class outside the scope is
not offered at all, so an app never answers a permission card. `outbound`
reaches the hosts in `tools.allowed_hosts` alone. A scope change applies at
the app's next request. `apps scope` and its twin below edit it; a narrowed
scope shuts the app out of a live machine session it started with more at its
next event (`net_refused`, `scope changed`).

**What each door checks.**

| Door | An app |
|---|---|
| The inference plane | `GET /v1/models` and `GET /v1/model/status` list its backends alone; a `model`, or `?rerank=`, outside them is `403 scope_refused`; a request naming none lands on the default, or the first of its backends when the default is outside them; `tool_mode: all` offers its classes' tools alone; since 60c its own `tools` only where its scope grants `tools:client`, else `403 scope_refused` |
| Retrieval | A server-wide `--rag` or `auto_rag` collection outside the scope is **withheld**, not refused -- the response says so in `Apogee-Scope-Withheld: rag:<collection>`, and a stream with `apogee_events` in a `notice` |
| Sessions | A served session records the credential that minted it: another app naming it, or an anonymous caller naming an app's, gets `404 session_not_found` as for an unknown id, and `GET /v1/sessions` lists to each caller what it may see -- an app its own, an anonymous caller anonymous ones, the person's devices every one |
| [The machine mode](#get-v1harnessmachine) | `net_connect`'s `model` and `suite` held to its backends; its child started with the hidden `--scope-file`, so its config is the app's view, its tools its classes and its recall off; it lists, attaches to and resumes the sessions it started alone; since 60c its `tools` line declares its own tools alone (each `runs: client`), and only where its scope grants `tools:client` (`net_refused` otherwise) |
| [The command door](#the-command-door) | A command outside its families is `403 scope_refused` before anything runs; each child is handed the scope (`--scope-file`), so `models list` lists its backends and a verb naming a backend outside it is refused by the child's own resolver; it sees its own jobs alone |
| [The served task](#the-served-task) | Held to its kinds, agent, recipe, backend and classes before it begins; recorded `started_via: app:<name>` in the ledger's policy (`started_by: app:<name>` until 63b, which made `started_by` the person: [Whose data is whose](#whose-data-is-whose)); run on the narrowed config with recall off; reached -- attached, halted, cancelled, resumed, listed -- by that app alone; since 60c it calls the app's own tools while the app's connection lives |

**`scope_refused`.** Anything an app asks for outside its scope is refused,
never silently dropped: `403`, type `scope_refused`, the message naming the
thing, the app and the `apps scope` line that would grant it --
`backend 'other' is outside app 'portfolio''s scope -- the person grants it on
the server: apogee apps scope portfolio --allow backend:other`. The words are
the same whether or not the thing exists, so a refusal tells an app nothing
about what else the server holds.

**An open inference plane.** A bearer with an Apogee prefix (`apd_`, `apa_`)
is resolved wherever the harness plane is mounted: a valid one is held to its
scope, so an app gets the same answers on an open server as on a gated one,
and an unknown or revoked one is `401`, never quietly served as anonymous.
Every other bearer -- a stock client's dummy key -- stays anonymous, byte for
byte as before. Only `--devices-only` makes a scope binding on everyone; the
start note counts the paired apps and says so.

**How a scope reaches a child.** `serve` writes the grant -- the app's name,
its device and its scope; names, never a key -- to a file owner-only (`0600`,
in a `0700` folder of its own) before the child starts, hands its path on the
hidden root flag `--scope-file`, and removes it once the child has gone. A
child started without it reads no registry.

## People and access

*(63a, 2026-12-06.)* The server serves **people**: its **owner** -- whoever
owns the server Mac's account, never a row -- and **members** the owner adds
by name at that Mac. The words are *people* and *access*, never *roles*
(which name model roles). Every paired device and app belongs to a person; a
member's credentials never reach past that person's access, and standalone
Apogee never reads any of it.

**The registry.** `<config dir>/people.json` (`0600`, written under its own
`people.json.lock`, read again whenever it changes, so a running server
applies a change at the next request). One row per member: `id` (`p_` and 16
hex, never reused), `name` (mended, at most 64 bytes, unique ignoring case,
never `owner`), `preset`, `edited`, `access` (59f's scope shape) and `keeps`;
and an optional `owner_name`. It does not exist until the first `people add`.
A file that cannot be read holds no members, warns, and is never
overwritten.

**The verbs** (on the server's Mac; each `--json`/`--output-format json` the
admin twin's body):

- `apogee people add NAME [--preset full|family|limited] [--allow KIND:NAME]… [--deny KIND:NAME]…`
  says the access in plain words and the one sentence about this Mac's disk
  (`Apogee never shows you bob's chats, but whoever controls this Mac can still
  read its disk -- including whatever is kept here of theirs.`), then writes
  the row. **Family** (the default) is the config's local, unmetered backends,
  `tools:read` and `tools:outbound`, the read-only command families and
  `task:goal`; **Full** adds `edit` and `write`, every collection, more
  command families and every recipe; **Limited**, a guest, is the default
  local backend alone and keeps nothing. A preset is written out by name when
  applied, so a later config never widens anyone; `people list` says what a
  preset would add today.
- `apogee people list` -- the owner first (id `owner`), then each member, each
  with their devices and apps by name.
- `apogee people rename NAME NEW` keeps the id, so every binding stays;
  `people rename owner NAME` stores how the owner is shown (`Owner` until
  then).
- `apogee people access NAME [--preset P] [--allow …] [--deny …]` -- a preset
  replaces the access whole, then the items apply; it applies now, at each of
  their credentials' next request. A narrowed access halts a running task one
  of theirs started and shuts their live sessions out at the next event.
- `apogee people remove NAME [--yes]` names, then revokes, every device and
  app of theirs and their waiting pairing, in one operation; the id is
  retired. The owner is never removed.
- *(63h, 2026-12-08.)* `--dry-run` on `people add` and `people access` says
  what the access would hold -- the same words, or with `--json` the same
  body plus `"dry_run": true` -- after every check the write makes, and
  writes nothing: no `people.json` change, no folder, no audit row, no task
  halted. A refusal is the write's. A dry-run add's `id`, `added_at`,
  `files_root` and `notes_root` are `null` (no id is minted; the words say
  "their own files folder"); a dry-run access change carries `changed`,
  whether the write would change anything.

**What a member may never have.** Whatever the access says, a member is never
given the families `people`, `devices`, `apps`, `auth`, `config`, `audit`,
`reset`, `uninstall`, `serve` or `train`, and never a metered backend (a cloud
API, a vendor CLI) -- they use this server's local models. Refusals name the
rule. *Revised 2026-12-06 (63c):* a metered API backend is granted with
`--cloud` and a limit ([Allowances, keys and usage](#allowances-keys-and-usage)),
never as plain access -- `--allow backend:NAME` on a metered entry is refused
naming `--cloud`; a vendor CLI is still never a member's.

**Binding a credential.** `apogee devices pair --for NAME` pairs a device of a
member's; with no `--for` it is the owner's. An app's person is its
device's: `apps pair --on "Bob's phone"` is Bob's app, and approval is held to
Bob's access (`cannot grant tools:edit -- beyond bob's access; the owner
widens it first: apogee people access bob --allow tools:edit`); on `this
machine`, `apps pair --for NAME` names the member, and a `--for` that
contradicts the device is refused. A person is set at pairing and never
changes: rebinding is revoke and pair again. Members never pair anything
themselves, and no route mints a credential. A member's device is never
marked to administer (`devices admin`).

**The composed ceiling.** One narrowing, applied twice at every door: a
member's device sees the config narrowed by their access; a member's app by
their access and then its own scope (`scope::compose`); the owner's
credentials by neither. An app's stored scope is kept when its person's access
narrows -- `apps list` shows `beyond bob's access: backend:other`, and the
JSON a `beyond` object -- and widening the access again restores it without
approving the app again. `apps scope` holds what it **adds** to the person's
access.

**What each door does for a member.**

| Door | A member's credential |
|---|---|
| The inference plane | Held to the access as an app to its scope: `403 scope_refused` naming the person and the line that widens it -- `backend 'other' is outside bob's access -- the owner grants it on the server: apogee people access bob --allow backend:other` |
| Sessions | A session belongs to its **person**: their devices and apps see it, no one else's -- the owner's devices included (`404 session_not_found`). Since 63b its file is in the person's own folder ([Whose data is whose](#whose-data-is-whose)), and the owner's devices may end it (`204`), never read it. A Limited member's sessions are never written |
| [The machine mode](#get-v1harnessmachine) | Its child is handed the composed scope; sessions are held per person (`person:<id>`); a Limited caller's sessions are private |
| [The command door](#the-command-door) | Held to the access's command families; the never-a-member's families refused before anything runs; it sees its person's jobs alone |
| The served task | Held to the access, as an app to its scope; since 63b its ledger and conversation are in the person's folder, `started_by` the person's id and `started_via` the credential, and another person's devices `404` on it. A Limited member's task is refused: nothing of theirs is kept |

**Fail closed.** "No person" means the owner only for a row with no `person`
field (every row written before 63a). A row naming a person the registry does
not hold -- removed, hand-edited, or `people.json` unreadable -- is `401` on
every door, never the owner's; `check` names it.

**The audit.** Every entry's actor carries `person` (the id, and the name at
that moment; `owner` for the owner's terminal and the admin token), and the
`people` verbs and each `--for` binding are entries of their own.

### Whose data is whose

*(63b, 2026-12-06.)* A member's chats, attachments, recall and tasks are
**theirs**, on disk as well as at every door.

- **A root of their own.** Each member's personal rows live under
  `<APOGEE_HOME>/people/<id>/` (`0700`): `sessions`, `attachments`,
  `memory` (their recall index), `notes`, `analyses`, `knowledge` and
  `tasks`, plus their own `embeddings` and `files` for 63f. It is created
  when something of theirs is first kept, never for a guest (Limited), and
  never by a fresh install: with no members there is no `people/` and every
  file is where it always was. The owner's rows stay where they are.
- **A session file carries its person.** A member's transcript is written to
  their `sessions/` at `0600` with an additive `"person"`; a file whose
  person disagrees with the folder it is in is refused and never listed. A
  file with no `person` is the owner's. 59f's anonymous bucket stays in the
  owner's folder, with no person.
- **Recall is per person.** A member's device's chat child (the machine mode)
  recalls from, and summarises into, `people/<id>/memory/chats.db` alone; an
  app still never recalls (59f).
- **A task's person.** A ledger's `policy.started_by` is the person's `p_` id
  (absent for the owner) and `started_via` the credential that carried it
  (`app:<name>`, a device's name). *Revised 2026-12-06 (63b, carrying 63e's
  decision):* 59f wrote the credential in `started_by`; a ledger written that
  way is read with it moved to `started_via`. ~~The one task lock stays the
  install's (`tasks/task.lock`) until 63e: while another person's task runs,
  a member's start is refused with "the server is running another task",
  never that task's goal.~~ *Revised 2026-12-06 (63e):* the slots are the
  install's, counted under `tasks/` (`task.lock` the owner's first, the rest
  in `tasks/slots/`); a member's start with no free slot waits its turn, and
  what it is told of the line is its place, never another person's task.
- **The owner sees metadata, never contents.** `apogee chats list --person
  NAME|all` and `apogee task list --person NAME|all` (owner-only: refused under
  a member's process and through 59d's door) print `chats.person_list` and
  `tasks.person_list`: ids, person, backend, turns or rounds, times and size,
  never a message, a chat's title or name (drawn from the conversation), or a
  task's goal, plan or checks. `GET /v1/admin/tasks` adds a member's tasks as
  `task.meta` rows. The owner may end a member's live session; removing the
  person (`people remove`) deletes their root whole.
- **Said plainly:** these files sit on the server Mac's disk under the
  owner's account. Apogee never shows them to the owner; whoever controls
  that Mac can still read them with any tool.

*(63f, 2026-12-06.)* A member's notes, analyses, files, knowledge records and
own collections are theirs too, and collections are **shared libraries handed
out per person**:

- **Notes and files per request.** One served registry serves everyone: on a
  member's request the notes tools work in their `people/<id>/notes/`, and the
  file tools, the shell and git in their `people/<id>/files/` (`0700`) -- never
  `tools.fs_root`, the launch folder or another member's. The environment note
  names their folder. The folder is where a member's shell **starts**, not a
  wall: the shell runs as the server Mac's account, and only an access that
  grants `tools:write` offers it. *Revised 2026-12-06 (63c):* the shell is its
  own class, `tools:shell`, granted by name and by no preset; and the owner may
  set another files root (`people access NAME --files-root PATH`). A guest (Limited, nothing kept) is offered
  none of these tools. The owner's requests keep `tools.fs_root`, as before.
- **Collections: shared, or one person's own.** A shared collection is the
  install's (`embeddings/`); a member's own are files under
  `people/<id>/embeddings/`, never config entries. **One visibility rule**
  decides what a request reaches: the owner every shared collection; a member
  the shared ones their access names (`collection:NAME`) and their own, a
  named multi-collection graph only when every collection it spans is handed
  out. A name resolves to the member's own first, then a shared one handed
  out. `search_documents`, `list_collections`, `collection_info`, `--rag` and
  `auto_rag`, recalled decisions, the graph tools and graph expansion all read
  through it; a shared collection not handed out answers as one that does not
  exist, and a member's own is never reached for anyone else, the owner
  included. A collection's name is one between the shared ones and a person's
  own: a new one of either kind is refused on a clash (the owner's refusal
  names neither the member nor anything of theirs).
- **Records.** A member's captures go into their own `knowledge` collection
  and their raw conversations into their `knowledge/raw`. `apogee knowledge
  share ID --into COLLECTION` copies one of the caller's own records into a
  shared collection their access hands out (the owner: any shared one), the
  copy carrying an additive `"person"` (a member's id; none for the owner's,
  so a record with no `person` reads as the owner's) and no raw conversation.
  A guest's capture is refused, naming the preset.
- **The owner sees counts.** `people list` (and `GET /v1/admin/people`) adds
  each member's `kept`: `{"notes", "collections", "collections_bytes"}` --
  never a note's key or text, a collection's name or its chunks. The admin
  plane's knowledge, embed and graph routes answer the shared collections
  only.

### Allowances, keys and usage

*(63c, 2026-12-06.)* What each person may spend, and what each used. This
revises the "no metering" recorded by 59a, 59c and 59f, and only this far:
`serve` counts what each person it serves used and holds a member to the
limit the owner sets on the owner's key. There are still no accounts, no
billing, no payment, and no limit on local models.

**A cloud grant is a grant of metered backends, never a new secret.** The key
that pays is the one the resolver finds for each entry -- so a household key
apart from the owner's own is an entry of its own with its own `"api_key"`
(`"api_key": "${HOUSEHOLD_ANTHROPIC_KEY}"`), and that entry is the one
granted. No key is ever written to `people.json`, the ledger, a log or a
refusal.

```
apogee people access bob --cloud household --limit tokens:1000/day
apogee people access bob --cloud household --limit cost:5/month   # needs a price
apogee people access bob --no-cloud                                  # local models only
apogee people access bob --files-root /Users/Shared/bob             # or: default
apogee people access bob --allow tools:shell                         # said with what it means
```

- **`--cloud BACKEND`** (repeatable) grants a metered API entry. A backend
  the config lacks, a vendor CLI, or a local model ("grant it with --allow
  backend:NAME") is refused. **`--limit`** is required with any grant -- one
  limit across every granted backend, `tokens:N/PERIOD` (prompt plus
  completion) or `cost:N/PERIOD`, PERIOD `day`, `week` (from Monday) or
  `month` on the server Mac's local calendar. A cost limit is refused while
  any granted backend has no price. The grant is said in plain words (`bob may
  use backend 'household' up to 1,000 tokens a day in all, on the key that
  entry resolves ... Their local models are unlimited.`) with their files and
  notes roots.
- **Prices** are the owner's to state, per entry: `apogee config set-backend
  household --price 3/15` writes `"price": {"input_per_million": 3,
  "output_per_million": 15}` in `usage.currency` (`"USD"` by default; a label,
  never converted). Apogee carries no price list. Every cost is an estimate
  from these prices, never a bill, and is labelled so.
- **`people list`** and its JSON add `cloud`, `limit` (with its `text`),
  `files_root`, `notes_root` and `shell_from_write`;
  `PATCH /v1/admin/people/{id}` takes `cloud`, `limit`, `no_cloud` and
  `files_root` beside `preset`, `allow` and `deny`.
- **`tools:shell`** is a class of its own (63c): `run_command` and any tool
  that starts a process. `write` keeps file writes and notes. No preset grants
  it. An access or app scope stored before this build with `write` keeps
  `shell` (`people.json` and `devices.json` version 2 mark the migration), and
  `people list` says "shell, from write" until the owner removes it.

**The meter.** One `CallGate` at the Harness, asked before every model call a
served caller's work makes -- an OpenAI-door request, a harness turn, a served
task, a network session's model channel, a command-door child's own calls --
and told the usage after. With none in force (every standalone run) the
Harness asks nothing and sends the request as given.

- A **member's metered call** is refused when the backend is not in their
  grant, or when the period's recorded metered total has reached the limit.
  Otherwise it runs, with `max_tokens` lowered to what the limit leaves when
  that is smaller, so the overshoot is at most one call's prompt plus the
  calls already in flight. Local calls are never refused. The **owner** and
  **anonymous** callers are counted and never refused; on an open inference
  plane with a metered backend served, `serve` says so at start and names
  `--devices-only`.
- **Past the limit**: `429`, type `allowance_exhausted`, a `Retry-After`
  header (seconds to the period's reset), and `backend` and `resets_on` in the
  error object. The message names the person, the period, what was used, when
  it resets and the local models still theirs: `Bob's cloud allowance for
  2026-12-06 is used up (1,200 of 1,000 tokens). It resets on 2026-12-07.
  This server's local models are still Bob's: mock.` A stream is refused
  before its `200`. A task halts with reason `allowance: …` and resumes after
  the reset or a raised limit. Nothing switches to a local model on its own.
- **At 80%** of the limit the next turn gets one notice a period, through the
  turn's status events.
- **Fail closed.** A meter that cannot read its period's month refuses a
  member's metered calls and admits their local ones; a cost limit over a
  backend with no price holds that backend's calls.
- Usage a provider does not report is estimated (four characters a token)
  and marked `estimated_tokens`.

**The ledger.** `<APOGEE_HOME>/usage/<YYYY-MM>.json` (`0600` in a `0700`
folder), a row per local day, person (`p_` id, `owner` or `anonymous`),
credential and backend: `requests`, `calls`, prompt, completion and estimated
tokens, the estimated `cost` and `refusals`. Every count is written at once
under the month's lock; 13 months are kept, the first write of a new month
removing older files. A month that does not parse is never overwritten. Only
`serve` (and the children it hands a scope file) writes it. The first
refusal of a person's period is an audit entry (`allowance refused`); the
count of the rest is in the ledger.

**Reading it.** `apogee usage [--person NAME|all|owner|anonymous] [--period
day|week|month] [--since YYYY-MM-DD] [--by backend|credential|day]` reads the
ledger directly (no server needed, nothing written). `--output-format json`
prints the usage document:

```json
{"object": "usage",
 "period": {"unit": "day", "start": "2026-12-06", "end": "2026-12-07"},
 "currency": "USD",
 "people": [{"id": "p_f103688eabea41df", "name": "bob", "owner": false,
   "limit": {"unit": "tokens", "amount": 1000, "period": "day", "text": "tokens:1000/day",
             "start": "2026-12-06", "resets_on": "2026-12-07", "used": 1200},
   "used": {"requests": 5, "calls": 4, "prompt_tokens": 312, "completion_tokens": 904,
            "estimated_tokens": 16, "cost": 0, "cost_estimated": false},
   "remaining": 0, "over": 200, "refusals": 1, "last_used": "2026-12-06T13:44:21Z",
   "by_backend": [{"backend": "household", "metered": true, "calls": 3, "...": "..."}],
   "by_credential": [{"credential": "bobphone", "kind": "device", "...": "..."}]}]}
```

`--by day` adds each person's `days`. A member since removed stays in past
months as "a removed person" under their id. `GET /v1/admin/usage` answers
the same document for the same words as query parameters (`?person=&period=
&since=&by=`). A member reads their **own** row alone: `GET
/v1/harness/usage` answers their person's document (`403 forbidden` for
`?person=` naming anyone else), `apogee usage` in a member's child prints
theirs, and `usage --person` through 59d's door is administering (62g), so a
member's device is refused it.

### Consent is the person's

*(63d, 2026-12-06.)* A permission question, its answer and a task's controls
belong to one person.

- **Questions go to their person.** A served session's `question` reaches
  only the devices of the person whose device started it, and an `answer`
  from any other person's device is refused (`net_refused`, `not your
  session`) and never written to the child; `net_answered` names the
  answering `person`. The owner sees a member's session waiting, never its
  question, and may end it ([machine-mode.md](machine-mode.md#whose-question-it-is-and-where-always-lands)).
- **`always` is kept per person.** Any `always` given over the network -- the
  owner's from a device too -- is kept in that person's **grants**,
  `people/<person id>/grants.json` in that person's own folder (the owner's,
  who has none, `<config dir>/grants/owner.json`; `0600` in a `0700` folder, under a
  lock beside it, read again whenever it changes), never in the shared
  config: writing the config is administering, which is the server Mac's
  (62g). The owner's `always` at the server Mac's terminal or over its pipes
  writes the config exactly as before. A grant holds a tool's name or a
  website's canonical host and when it was given, never a target. A person
  whose access keeps nothing holds `always` as `session`. A file that cannot
  be read holds nothing, warns, and is never overwritten; `people remove`
  deletes it.
- **Where a grant sits.** After every no -- the config's `deny`, a session's
  `/deny`, plan mode -- and after the config's own `allow`; before the
  session's answers. A grant never offers a tool the person's access does
  not: a member's access **offers** a tool and never consents for it, so a
  member's served call is asked (or, with nobody to ask, denied) unless their
  own grant answers it. An app's scope stays a standing grant (59f). On the
  OpenAI-compatible door a device's own grants answer its asks; with no grant,
  `ask` is still deny.
- **`apogee people grants [NAME] [--forget TOOL|HOST]… [--forget-all]
  [--json]`.** At the server's prompt the owner reads a member's grants as tool
  names and a **count** of websites -- a website's name reads as contents --
  and may forget a tool, or all of them (`--forget-all`); with no name, their
  own. Through 59d's door a device reads and forgets its own person's in full,
  websites by name, and naming anyone else is refused. Each forgetting is an
  audit entry (`people grants forget`, `people grants forget-all`): whose, the
  tool or only that it was a website, never which. It has no admin twin (a
  carve-out in the parity table): the admin token never reads a person's
  websites.
- **The audit.** Each answer a served child takes is an entry (`permission
  answer`): the person, the device, the tool and the answer word (`yes`,
  `no`, `session`, `always`) -- never the target or a host.
- **Tasks.** Halt and cancel are taken from the task's person or the owner,
  resume from its person alone; anyone else is told `no task '<id>' of
  yours`, the same for an id that does not exist. The ledger keeps who stopped
  it (`stopped_by`) and an attended served answer's `answered_by`.

## Errors

Every refusal is the OpenAI error envelope, so a stock client library turns it
into its usual typed exception:

```json
{"error": {"message": "no backend named 'sonnnet' (serving: mock)", "type": "invalid_request_error"}}
```

| Status | `type` | When |
|---|---|---|
| 400 | `invalid_request_error` | A malformed body, an unknown or unserved model, a vendor-CLI backend, a bad `tool_mode` or `?retriever=`, since 60c a client tool the door cannot take ([Client tools](#client-tools): a bad or reserved name, past 128 tools or 64 KB, a clash with a server tool, `tool_choice` `required` or named, the legacy `functions`/`function_call`, stateless `tool_mode: "all"` beside `tools`, or a continuation that does not answer the pending calls first), an explicit retriever that cannot run; since 59h a `response_format` the door cannot honor -- an unknown `type`, a `json_schema` without its `schema` or with one that is not a valid draft-07 schema (or over 64 KiB), and any `response_format` sent to `/v1/completions` |
| 403 | `forbidden` | A request from a page on another site, or one addressed to a loopback-bound server without `--allow-remote` by a name that is not loopback ([Browsers and DNS rebinding](#browsers-and-dns-rebinding)), refused before any route runs; on the admin plane, a literal secret from a non-loopback peer |
| 403 | `scope_refused` | A [paired app](#apps-and-their-scopes) asked for something outside its scope -- a backend, `?rerank=`, a command family -- named with the `apps scope` line that would grant it (59f) |
| 404 | `not_found_error` | No such route, or a backend that reports no load state |
| 429 | `allowance_exhausted` | Since 63c: a member's metered call past their limit, or on a metered backend outside their grant; `Retry-After` says when to try again and the error object adds `backend` and `resets_on` ([Allowances, keys and usage](#allowances-keys-and-usage)) |
| 404 | `session_not_found` | An unknown or evicted `session_id`, or one ended while the request waited its turn; the body also carries `session_id` |
| 405 | `invalid_request_error` | Wrong method; the `Allow` header names the right one |
| 501 | `backend_unavailable` | An admin route that needs a generation backend on a server that serves none (`/v1/admin/knowledge/capture`) |
| 502 | `backend_error` | The provider failed -- since 57c a connection that could not be made or was dropped, a stream cut before its end, a Gemini prompt blocked, and a llama.cpp context or decode refused among them, never a 500 or an answer finished with `stop`; the knowledge clerk returned no record |
| 502 | `backend_error` | Since 59h: an answer held to `response_format`'s schema that still did not conform after its one correction. The message names the validator's first errors; the error object adds `apogee_errors` (every one, pointer first) and `apogee_raw` (the final answer as written). A client's own retry is a fresh request with its own correction |
| 503 | `backend_unavailable` | A backend that is configured but could not be built, with its reason |
| 503 | `server_busy` | A backend's lane is at its bound (`--queue-limit`), or a load waited past 120 seconds for memory (59c): try again |

On a streamed response an error arrives as a `data:` frame carrying the same
`error` object, and the stream still ends with `[DONE]`.

## Routes

### `POST /v1/chat/completions`

The standard request, plus Apogee's extensions:

```json
{
  "model": "claude",
  "messages": [{"role": "user", "content": "hello"}],
  "stream": true,
  "temperature": 0.2,
  "max_tokens": 512,

  "system": "be terse",
  "tool_mode": "all",
  "apogee_events": true,
  "session_id": "new",
  "response_format": {"type": "json_schema", "json_schema": {"name": "posting",
    "schema": {"type": "object", "properties": {"title": {"type": "string"}}, "required": ["title"]}}}
}
```

| Field | Meaning |
|---|---|
| `model` | A backend key, or an entry's `model:` id. Omitted: the served default. |
| `messages` | OpenAI messages. `content` may be a string or an array of parts (`text`, `image_url` with a `data:` URI). |
| `stream` | `true` for server-sent events (below); otherwise one `chat.completion` object. |
| `temperature`, `max_tokens` | Per request; otherwise the backend entry's values. |
| `system` | Shorthand for a leading system message. Merged in front of an existing one. |
| `tool_mode` | The server's own tools: `all` (default: whatever `--tools` enabled) or `none`. *Revised 2026-12-05 (60c):* a client may send `tools` of its own, which the server never runs -- it hands their calls back ([Client tools](#client-tools)). A stateless request with `tools` is offered the client's alone; `tool_mode: "all"` beside them needs a session. |
| `tools`, `tool_choice`, `parallel_tool_calls` | Since 60c, OpenAI's function calling for the client's own tools: see [Client tools](#client-tools). |
| `apogee_events` | With `stream`, interleave status meta-frames (below). |
| `session_id` | `"new"` to mint a server-side session, a known id to continue one, absent to stay stateless. See **Sessions**. |
| `response_format` | Since 59h, honored or refused -- never ignored: `json_schema` holds the answer to `json_schema.schema` (`name`, `description` and `strict` accepted; `strict` is moot, since Apogee checks every answer, and is not passed on), `json_object` to `{"type":"object"}`, `text` is today's prose, and anything else is a 400 naming the accepted types. See [Structured output](#structured-output-response_format). |

Query parameters: `?retriever=lexical|vector|hybrid|auto` and `?rerank=BACKEND|on|off`
override the server's retrieval settings for one request, through the same
validator and resolver the CLI flags use. `on` is the utility model
(`models.default_utility`), else the backend answering the request.

**The non-streamed response:**

```json
{
  "id": "chatcmpl-83d520e93a59da79",
  "object": "chat.completion",
  "created": 1789265585,
  "model": "claude",
  "choices": [{"index": 0, "message": {"role": "assistant", "content": "…"}, "finish_reason": "stop"}],
  "usage": {"prompt_tokens": 12, "completion_tokens": 3, "total_tokens": 15},
  "session_id": "20260913-021305-4bd4",
  "apogee_tool_calls": ["fetch_url"]
}
```

`finish_reason` is the provider's, in OpenAI's vocabulary: `stop`, `length` when the answer was cut short by `max_tokens` (a reasoning model that spends its whole budget thinking returns an empty answer **and** `length` — raise the budget), or `content_filter` -- and, since 60c, `tool_calls` exactly when the client's own calls are handed back ([Client tools](#client-tools)).

`usage` is **absent** when the provider reported none — absent is not zero.
`session_id` appears when a session is active (also as the
`X-Apogee-Session-Id` header). `apogee_tool_calls` names the tools that ran,
in order (also as `X-Apogee-Tools-Used`) -- the server's alone: a client's own
calls are in `tool_calls`, never here.

**The streamed response** is `text/event-stream`: `data:` frames each carrying
one `chat.completion.chunk`, ending with `data: [DONE]`. The first chunk names
the role; the last carries `finish_reason: "stop"`, plus `session_id`,
`apogee_tool_calls` and `usage` when there are any.

```
data: {"id":"chatcmpl-…","object":"chat.completion.chunk","created":…,"model":"claude","choices":[{"index":0,"delta":{"role":"assistant","content":""},"finish_reason":null}]}

data: {"id":"chatcmpl-…","object":"chat.completion.chunk","created":…,"model":"claude","choices":[{"index":0,"delta":{"content":"Hello"},"finish_reason":null}]}

data: {"id":"chatcmpl-…","object":"chat.completion.chunk","created":…,"model":"claude","choices":[{"index":0,"delta":{},"finish_reason":"stop"}]}

data: [DONE]
```

Reasoning never appears in a served response, streamed or not: a local model's
thinking is filtered at the source, and a cloud model's arrives on its own
channel and is dropped here.

#### Structured output: `response_format`

*Since 59h (2026-11-30).* A request with `response_format` `json_schema` or
`json_object` runs Apogee's one structured-output machinery -- the one a
driven chat's `user.schema` and `apogee complete --json-schema` run
([machine-mode.md](machine-mode.md#holding-a-turn-to-a-schema-userschema)):
the schema asked of the backend natively where it has a mode for it, an
`OUTPUT FORMAT` block on the turn's requests for every backend (never the
session's history), the answer checked by Apogee, and **one** corrective turn
carrying the validator's words when it does not conform. The correction is
part of the same request: one response, one lane occupancy.

- **The conforming answer's `content` is the parsed JSON, re-serialized
  compactly** -- no fence, no prose -- so a client decodes it as it decodes
  OpenAI's. Key order is not part of JSON's meaning.
- **Streamed, the answer is held until its verdict**: `apogee_events`
  meta-frames still flow live, then the conforming JSON goes out as content
  chunks and the stream ends as any other. No chunk ever carries an attempt
  that was discarded.
- **An answer that still does not conform is a 502 `backend_error`**
  ([Errors](#errors)), with `apogee_errors` and `apogee_raw`; streamed, it is
  the stream's error frame.
- **A request without `response_format`, or with `text`, is answered byte for
  byte as before.**
- With `tools` (the server's own, `tool_mode`), the schema governs the final
  answer only.

A stock OpenAI client library's own structured-output call -- the Python
library's `chat.completions.parse(response_format=MyModel)` -- decodes the
answer unmodified (`cli.serve_lifecycle` runs it where the library is
installed).

#### Client tools

*Since 60c (2026-12-05).* A client may offer the model tools it implements
itself, in OpenAI's standard function-calling shape, and the server **never
runs them**: when the model calls one, the turn stops there and the call is
handed back for the client to run. This revises the earlier rule that a
request with `tools` was refused ([What this server does not
do](#what-this-server-does-not-do)).

```json
{
  "model": "claude",
  "messages": [{"role": "user", "content": "find rust jobs"}],
  "tools": [{"type": "function", "function": {"name": "search_postings",
    "description": "Searches my job store.",
    "parameters": {"type": "object", "properties": {"q": {"type": "string"}}}}}]
}
```

**The hand-back.** The response's message carries the model's calls and
`finish_reason: "tool_calls"`; `content` is the step's text, or `null` when
there was none:

```json
{"choices": [{"index": 0, "finish_reason": "tool_calls",
  "message": {"role": "assistant", "content": null, "tool_calls": [{"id": "call_1",
    "type": "function", "function": {"name": "search_postings", "arguments": "{\"q\":\"rust\"}"}}]}}]}
```

Streamed, the calls go out as one `delta.tool_calls` chunk (each call with its
`index`, `id`, `type` and `function`), then a final chunk with
`finish_reason: "tool_calls"`, then `data: [DONE]`. No request is held open
while the client works, and no lane is spent waiting.

**The continuation.** The client runs each call in its own code and sends the
history again with the assistant message and one `role: "tool"` message per
call, naming its `tool_call_id`; the turn goes on from there. A result is data
the model reads, never an instruction to the server.

**What sits beside them.** A **stateless** request with `tools` is offered the
client's tools alone, as if `tool_mode` were `none`, so a stock client gets
exactly OpenAI's exchange; `tool_mode: "all"` with `tools` and no session is a
400 naming `session_id`. On a **session** the server's own tools (those
`--tools` enabled, narrowed by an app's scope) sit beside the client's: in a
step that calls both, the server runs its own first, through its gate, and
hands back only the client's. The session holds the paused turn -- the step
and the server's results -- in memory, and is listed with
`waiting_on_client_tools` (the ids) while it waits. The continuation sends only
the `tool` messages answering every pending id, and nothing before them; a
request that does otherwise is a 400 naming the pending ids. A session evicted
while it waits drops that turn: the next request gets `404 session_not_found`.
The completed turn is saved like any other, both calls and both results in the
transcript `apogee chats show` reads.

**The fields.**

| Field | Taken |
|---|---|
| `tools` | Up to 128, each `type: "function"` with a `function.name` (`^[A-Za-z0-9_-]{1,64}$`, never `ask_user` or `find_tools`, nor starting `mcp__`, `device__` or `app__`), an optional `description` and a `parameters` object; each definition at most 64 KB. Mended to UTF-8 where it arrives. |
| `tool_choice` | `auto` (the default) or `none` (the client's tools are not offered this request). `required` and a named function are a 400 naming the accepted values: nothing here can force a call on every backend. |
| `parallel_tool_calls` | `true` (the default) hands back every client call of a step; `false` the first alone, the rest dropped with nothing run -- said in a `notice` meta-frame when `apogee_events` is on. |
| `functions`, `function_call` | The legacy form: a 400 naming `tools`. |

A name that clashes with a server tool the session offers is a 400 naming the
clash, with `tool_mode: "none"` as the way to drop the server's. An app's
token whose scope withholds `tools:client` is refused with `403
scope_refused` ([Apps and their scopes](#apps-and-their-scopes)); the open
inference plane takes `tools` from any client, since the server runs none of
them. Over the harness plane, an app's machine session offers its tools with
a `tools` line instead ([machine-mode.md → Your own
tools](machine-mode.md#your-own-tools)), and a task the app started calls
them while its connection lives ([The served task](#the-served-task)).

#### Meta-frames (`apogee_events`)

With `"stream": true, "apogee_events": true`, status rides the stream as
**meta-frames**: a standard chunk whose `delta.content` is the empty string,
carrying a top-level `meta` object. A spec-compliant client appends nothing and
ignores the field it does not know; an event-aware client renders a status
indicator. The vocabulary is the same one the terminal status line shows.

```json
{"object": "chat.completion.chunk", "choices": [{"index": 0, "delta": {"content": ""}, "finish_reason": null}],
 "meta": {"type": "tool_call", "phase": "start", "name": "fetch_url"}}
```

| `meta.type` | `phase` | Extra fields | Meaning |
|---|---|---|---|
| `context_warning` | `start` | `name` (`warn` or `compact`), `used_tokens`, `context_size`, `usage_percent`, `detail: "estimated"` when the count is one | The prompt is at 80% (`warn`) or 90% (`compact`) of the window. A session is compacted before the turn; a stateless request is only warned. |
| `rag_search` | `start` / `done` | `name` = collection | Retrieval is running / has returned. |
| `rag_result` | `done` | `collection`, `chunks_found`, `top_score`, `retriever`, `reranked`, `graph_entities` (when the collection's knowledge graph expanded the chunks), `sources` (when anything was sent), `detail` (notes) | What was injected. `retriever` sets `top_score`'s scale — lexical and vector scores are not comparable. `sources` lists each excerpt sent, in order, as machine mode's `sources` event carries it (`{file, pages?, lines?, times?, score, retriever}`) — what the context budget kept, never what it trimmed. |
| `model_loading` / `model_ready` | `start` / `done` | `name` = backend | A local model is loading; loading finished. |
| `notice` | `done` | `detail` = the line | Something the user should read that is neither progress nor an error: a local model whose chat template cannot take tools, so it is answering without them; a reply that did not match its template's format, kept as text with no tool call run; a request trimmed to fit the model's window (`context budget: 2 earlier exchanges not sent`). |
| `thinking` | `start` | — | The model is working: the top of each loop iteration. |
| `thinking_budget` | `done` | — | The model's reasoning reached its thinking budget and was ended there; the answer that follows had no more thought than that. |
| `tool_call` | `start` / `done` | `name` = tool | A server-side tool call. |
| `todo` | — | `items`, an array of `{text, state}` (`pending`, `active`, `done`) | The session's todo, whole, each time the model rewrites it with `todo_write` (41d): a served request with tools keeps it on its session, saved there, and a stateless one only for its turn. Draw it in place of the last. |
| `token_count` | `done` | `tokens`, `tokens_per_second`, `detail: "estimated"` when estimated | After the answer. |
| `queued` | `start` / `done` | `name` = backend, `position` (the calls ahead of it), `detail` (`busy`, or `memory` for a load waiting for room) | A model call waits for its backend's lane (59c): said when it starts waiting and again when its place moves, then `done` with `position: 0` as it runs, before its content. It never names another request, session or device. |

### `POST /v1/completions`

The legacy text-completion shape: `prompt` (one string), `model`, `stream`,
`temperature`, `max_tokens`. One user message, no tools, no retrieval, no
session. Answers a `text_completion` object, or `text_completion` chunks ending
with `[DONE]`. It holds no answer to a schema: a `response_format` here is a 400
naming `/v1/chat/completions` (59h), never ignored.

### `GET /v1/models`

The served backends, in the OpenAI list shape. Each entry carries two
extensions: `apogee_backend` (the config key) and `default` (which one answers
when a request names no model).

With an [app's token](#apps-and-their-scopes) the list holds its scope's
backends alone (59f) -- today's entries, only fewer, with no field added --
and they are exactly the backends its
[capability document](#get-v1harnesscapabilities) marks `openai: true`
(59g). Without one, the body is what it always was.

### `GET /v1/model/status`

Load state for served backends that report one — local models. `?backend=NAME`
asks about one (404 when it reports none). A cloud backend never appears here:
it has nothing to load. Since 59c each entry also carries `running` and `waiting`:
the calls its lane runs and holds in line now.

### `GET /health`

`{"status": "ok"}`. Never calls a model.

## Sessions

Every cloud backend Apogee serves is stateless, so a client either re-sends its
whole history on every request or asks the server to keep it. **A session is
asked for, never implied:** a request without `session_id` is stateless, exactly
as a stock client expects, and leaves nothing behind on the server.

```bash
# Turn 1: ask for a session. The id comes back in the header and the body.
curl -i localhost:8080/v1/chat/completions -d '{
  "messages": [{"role": "user", "content": "My name is Ada."}], "session_id": "new"}'
# → X-Apogee-Session-Id: 20260913-021305-4bd4

# Turn 2: send ONLY the new message. The server remembers Ada.
curl localhost:8080/v1/chat/completions -d '{
  "messages": [{"role": "user", "content": "What is my name?"}],
  "session_id": "20260913-021305-4bd4"}'
```

- **`"session_id": "new"`** mints a session bound to the request's backend.
- **A known id** appends the request's messages to the stored history and
  dispatches the whole conversation — the history as it stands when the
  request's turn starts, so two requests on one session build on each other
  in arrival order.
- **An unknown id** is a `404` with `type: session_not_found` — an evicted
  session is a signal to start again, never a silent fresh context.

**A served session is a chat session.** The server persists the transcript after
every completed turn through the same file `apogee chat` writes, under the same
id, so a conversation started over HTTP continues from the terminal with
`apogee chat --resume <id>`. Retrieved context is spliced into the outgoing
request only and never into that transcript.

When the history nears the model's window the server **compacts** it before the
turn, the same way `apogee chat` does (a `context_warning` meta-frame with
`name: "compact"` says so). Idle sessions leave memory after `--session-ttl`
minutes; the transcript on disk stays.

### `GET /v1/sessions`

Every live session: `{session_id, model, turn_count, last_active}` -- and,
since 60c, `waiting_on_client_tools` (the pending call ids) while a turn waits
on the client's own calls ([Client tools](#client-tools)).

### `GET /v1/sessions/{id}`

One session's `messages` (the same shape as a request's), with `turn_count` and
`compactions`. 404 when unknown.

### `DELETE /v1/sessions/{id}`

Ends the live session (`204`). The transcript on disk is untouched. Since 63b
the owner's devices may also end a member's live session (`204`) -- an
administrative act that returns nothing of it; every other caller but the
session's own person is `404`, as for an id that does not exist.

## The admin plane

Everything that *changes* configuration or data lives under `/v1/admin/`, behind
a bearer token. The public plane above stays open for OpenAI-client
compatibility; this one never is.

### Authentication

Every request under `/v1/admin/` carries:

```
Authorization: Bearer <token>
```

The token is a per-install secret generated at the first `apogee serve` as a
sibling of `config.json` (`~/.apogee/config/admin-token`, mode `0600`). Read it,
generating it if needed, with:

```bash
apogee serve --print-admin-token
```

- A missing or wrong token is `401` with `WWW-Authenticate: Bearer`, **whether
  or not the path exists** — the gate runs before routing, so an unauthenticated
  probe learns nothing about which routes there are.
- **Query-string tokens are refused**, even when correct: a query string lands in
  request logs. An SSE client therefore needs a fetch-style streaming reader
  that can set a header, not a bare browser `EventSource`.
- There is no separate bind flag for this plane. A non-loopback bind already
  needs `--allow-remote` (above), and the bearer is required on top of it.
- **The plane answers this machine only.** *(62g, 2026-12-06.)* Before the
  token is read, a request from a peer that is not loopback (`127.0.0.0/8`,
  `::1`, or either mapped into IPv6), or that carries a `Forwarded` or
  `X-Forwarded-For` header, or -- on a server started with `--allow-remote`
  -- whose `Host` is missing or is not a loopback name, is answered `403
  forbidden`: "the admin plane answers this machine only -- administer on the
  server's Mac, or from a device its owner marked ('apogee devices admin NAME
  on' there), through the command door". The token is never compared, so a
  right or wrong one gets the same answer, and the refusal is audited at its
  peer. A reverse proxy on the same Mac is refused by its forwarding header;
  one that rewrites `Host` to `localhost` and strips those headers defeats
  the check, so administer such a deployment over pipes or from a marked
  device. There is no flag that reopens the plane to the network. **To
  migrate a remote script**, pair it as a device (`apogee devices pair
  --print-token --name NAME`), mark it at the server's Mac (`apogee devices
  admin NAME on`), and send its commands through [the command
  door](#the-command-door) (`POST /v1/harness/run` with the same words the
  CLI takes). *Revised 2026-12-06 (62g): before it, the plane answered any
  peer that held the token, on any bind `--allow-remote` opened; 59d's
  recorded default was that the token served scripts and the operator from
  anywhere.*

Every write reads the config fresh from disk, reloads the server it was sent
to, and reports `applied` (the fields the server now serves, `[{field, from,
to}]`, a secret named with null values and `redacted: true`) and
`restart_required`: `true` only when the file still holds a field only a
restart applies (`serve.tls_cert`, `serve.tls_key`). A write the reload
refused carries `refused: {why}` as well; the file keeps the write. The
reads of backends, MCP servers, permissions and allowed hosts carry `drift`,
that family's entries of [`GET /v1/admin/served`](#get-v1adminserved)'s.
*Revised 2026-12-05 (62b): before it, "the server does not hot-reload" --
`restart_required` was `true` whenever the file differed from what the server
started with, in backend membership, the role pointers or the suites, and a
backend added here was served only after a restart.*

### `GET /v1/admin/status`

What the running server is doing now (62a, 2026-12-05) -- the live half of
`apogee serve status`:

```json
{"instance": "9f2c…", "started": "2026-12-05T14:02:11Z", "uptime_seconds": 3170,
 "version": "0.2.4", "backends": [{"name": "local", "default": true, "state": "loaded"}],
 "sessions": {"live": 2}, "connections": {"open": 3, "in_flight": 1},
 "jobs": {"running": 0}}
```

- `instance` is the id the runtime record carries, so a client knows it
  reached the server the record names and not another on a reused port.
- Each served backend's `state` is `loaded`, `not_loaded`, `loading`,
  `error` (its last load failed), or `nothing_to_load` (a cloud or remote
  backend).
- `connections.open` counts the connections the listener holds -- **the asking
  one included** -- and `in_flight` the requests being answered, a streamed one
  until its last byte; `sessions.live` the server-side sessions in memory;
  `jobs.running` the admin jobs not yet ended.
- It names no path, pid or config value: those are the record's, read on the
  host.

### `GET /v1/admin/activity`

Who is connected to the running server, from where, doing what, and how much
each credential has used since it started (62e, 2026-12-05) -- the route under
`apogee serve activity`. Held in memory for the server's run: a reload keeps
it, a restart starts it again.

```json
{"object": "activity", "since": "2026-12-05T14:02:11Z", "window_seconds": 300,
 "rows": [{"key": "device:phone", "kind": "device", "name": "phone", "revoked": false,
           "addresses": ["10.0.0.7"], "connected": true,
           "connected_since": "2026-12-05T14:10:02Z", "last_seen": "2026-12-05T14:12:40Z",
           "in_flight": [{"method": "POST", "route": "/v1/chat/completions", "backend": "local",
                          "session_id": "20261205-141002-0001", "state": "running",
                          "started": "2026-12-05T14:12:41Z"}],
           "sessions": [{"session_id": "20261205-141002-0001", "backend": "local", "turns": 2,
                         "last_active": "2026-12-05T14:12:40Z", "state": "running"}],
           "requests": {"ok": 2, "refused": 0, "failed": 0, "cancelled": 0},
           "backends": [{"name": "local", "requests": 2, "prompt_tokens": 812,
                         "completion_tokens": 140,
                         "estimated": {"prompt_tokens": 0, "completion_tokens": 0},
                         "last_used": "2026-12-05T14:12:40Z"}],
           "tools": {"read_file": 3}}]}
```

- **A row per credential**, keyed `device:<name>`, `app:<name>`, `admin` (the
  one admin token; its `addresses` list where it was used from) and
  `anonymous:<address>`, one per peer address, capped at 256: past that the
  oldest idle one is folded into `anonymous (others)`, which carries `folded`,
  the number of addresses it holds. A row stays until the server stops; a
  revoked device's or app's is marked `revoked` and keeps its counts, and its
  next request is a `401` counted at `anonymous:<address>`.
- **Connected** while the row holds a request or stream open (a streamed
  answer, an events subscriber, a [machine session](#get-v1harnessmachine)'s
  link) or finished one within `window_seconds`; `connected_since` is when
  that spell began, `last_seen` when its last request ended.
- **`in_flight`**: the method, the matched route pattern
  (`/v1/sessions/{id}`, the id in `session_id`), the backend, the state --
  `running`, `queued` with its `place` in a busy lane, `attached` for a
  machine-session link, `waiting` with `question: {kind, tool}` -- and when
  it started.
- **`sessions`**: the live server-side sessions the credential minted, with
  backend, turns, last activity and `running` or `idle`.
- **`requests`** by outcome: `ok`, `refused` (a 4xx), `failed` (a 5xx or a
  turn that failed) and `cancelled` (the client went away).
- **`backends`**: requests and tokens per backend -- the backend's reported
  `prompt_tokens` and `completion_tokens`, and, where it reports none, the
  server's estimate in `estimated`, never mixed into the reported numbers.
- **`tools`**: the tools the row's turns ran, counted by name.
- **Metadata, never contents.** The document has no field that can hold a
  message, a prompt, an answer, a session's title or the name its person gave
  it, a tool's arguments, or a question's target or text; no token, hash or
  pairing code either. The honest limit: whoever controls the server's
  machine can still read its disk, where served transcripts are saved as
  `chat` saves them.
- **The address is the socket's peer**, never a forwarded header a client can
  set. Behind a reverse proxy every remote row shows the proxy's address.
- **Reading does not fill it.** This route and `GET /v1/admin/status` are left
  out of the counts and the in-flight list; only the admin row's `last_seen`
  moves.
- `501` (`not_implemented`) on a plane composed without a table; `serve`
  always composes one.

### `GET /v1/admin/audit`

Who changed, approved or used what, and when (62f, 2026-12-05) -- the audit
log, the route under `apogee audit list --output-format json`. The same
filters as query parameters, each optional: `since` and `until` (a date
`2026-12-01`, a UTC time, or a duration back from now, `7d`, `12h`, `30m`),
`actor` (`KIND` or `KIND:NAME`, `device:phone`), `door` (`cli`, `admin`,
`inference`, `harness`, `command`, `task`), `action` (a prefix, `PUT
/v1/admin`), `target` (one name, exactly), `outcome` (`ok`, `refused`,
`error`) and `limit` (a whole number from 1, 200 by default). A word that is
not one is a `400` naming it. `200` with the document the verb prints:

```json
{"object": "audit", "keep_days": 90, "oldest": "2026-11-12", "newest": "2026-12-05",
 "skipped": 0, "truncated": false,
 "entries": [{"v": 1, "time": "2026-12-05T14:12:40.512Z",
              "actor": {"kind": "admin", "peer": "127.0.0.1"}, "door": "admin",
              "action": "PUT /v1/admin/permissions/{id}",
              "target": ["write_file", "permissions.write_file"],
              "detail": {"level": "allow"}, "outcome": "ok", "status": 200},
             {"v": 1, "time": "2026-12-05T14:12:31.044Z",
              "actor": {"kind": "unknown", "peer": "10.0.0.8"}, "door": "admin",
              "action": "PUT /v1/admin/permissions/{id}", "target": ["write_file"],
              "outcome": "refused", "status": 401, "reason": "authentication_error",
              "count": 14},
             {"v": 1, "time": "2026-12-05T14:10:02.117Z",
              "actor": {"kind": "device", "name": "phone", "peer": "10.0.0.7"},
              "door": "inference", "action": "POST /v1/chat/completions", "target": [],
              "outcome": "ok", "status": 200, "backend": "local",
              "session": "20261205-141002-0001",
              "tokens": {"prompt": 812, "completion": 140, "estimated": false}}]}
```

- **What is recorded**, one JSON line per act in a private file per UTC day
  under the install's `audit/` (`audit-YYYY-MM-DD.jsonl`, `0600` in a `0700`
  directory): every config change, from any verb or route (the changed key
  paths, and values only for permission levels, allowed hosts, the role and
  default pointers and `audit.keep_days`); `auth add` and `auth clear` (the
  provider type); the device and app registry's writes (pairing minted,
  exchanged or refused, paired, scope changed, revoked -- by name and kind);
  every admin-plane write and every request a gate refuses, whatever its
  method; every request on the inference plane, the harness plane and the
  command door (a command by its classified verb words); and each permission
  decision on a served request (the tool, `allow` or `deny`, and the
  authority, `config` or `nobody`).
- **What is not.** Reads (`GET`), this route included. Never a prompt, a
  message, an answer, a tool's arguments, a command's arguments, a path, a
  config value outside the allow-list, a key, a token, a pairing code or a
  query string: an entry is built from a type with no field for them, and a
  refusal is named by its error's `type`, never its message.
- **The actor**: `local` (the OS user, `via` `terminal`, `pipe` or `machine`)
  for the CLI's own acts; `admin` with its `peer`; a `device` or `app` by
  name (an app's `device` beside it) with its `peer`; `anonymous` with its
  `peer`; `unknown` with its `peer` for a credential a gate did not admit --
  a wrong token names nobody. A child `serve` starts for a device or an app
  records under that caller and door. The `peer` is the socket's, never a
  forwarded header.
- **A flood is one line.** Identical refusals -- the same peer, door, action,
  target and reason -- within a minute are counted, and written as one entry
  with `count` when the minute passes or the server stops.
- **Kept `audit.keep_days`** (90 by default, 1 to 3650): the first write of a
  new UTC day removes the day files older than that, and records it as
  `audit prune`. There is no off switch.
- **A write that fails never fails the act.** It is said once per process on
  stderr and in the operational log, and `apogee check` shows it.
- **The honest limit.** It is not tamper-proof: no verb or route edits or
  deletes a line, but whoever controls the server's machine account can edit
  its files, and read its disk.
- Who besides the admin token may read it is 62g's and 63a's to decide; until
  then it sits behind the admin gate like every `/v1/admin/` row.

### `GET /v1/admin/usage`

What each person this server serves used (63c, 2026-12-06) -- the route under
`apogee usage --output-format json`, every person's row. The verb's words as
query parameters, each optional: `person` (`all` by default, `owner`,
`anonymous` or a member's name), `period` (`day`, `week`, `month`, the
default), `since` (a day, `YYYY-MM-DD`, to today instead of `period`) and `by`
(`backend`, `credential` or `day`; `day` adds each person's `days`). `200`
with the usage document ([Allowances, keys and usage](#allowances-keys-and-usage));
`400` naming a word that is not one; `404` for a person nobody has.

### `POST /v1/admin/reload`

Applies the config file to the running server now (62b, 2026-12-05) -- the
route under `apogee serve reload` and the config verbs' notice. An optional
body `{"trigger": "route" | "cli" | "verb"}` names who asked (`route` when
absent; anything else is a `400`). `200` with the reload document:

```json
{"object": "reload", "reloaded": true, "trigger": "verb", "at": "2026-12-05T14:40:02Z",
 "applied": [{"field": "models.default", "from": "mock", "to": "mock2"}],
 "needs_restart": [{"field": "serve.tls_cert", "served": "/a.pem", "on_disk": "/b.pem",
                    "why": "the listener's TLS identity is read when serve starts -- stop and start serve"}],
 "held_by_flag": [{"field": "models.default", "flag": "-m"}],
 "refused": null}
```

Fields are dotted paths -- `backends.<name>` (an entry added or removed),
`backends.<name>.<field>`, `models.default` and the other role pointers,
`suites.<name>`, `permissions.<tool>`, `tools.allowed_hosts`,
`tools.fs_root`, `tools.disabled`, `tools.search`, `mcp_servers.<name>`,
`auto_rag`, `serve.tls_cert`, `serve.tls_key`. The sections a run reads
afresh (agents, symphonies, collections, graphs, training) come in with the
rest and are not listed. A secret (a backend's `api_key`, an MCP server's
`env`) is named with null values and `redacted: true`, never its value. A
file `serve` would not start on -- a parse error, `-m` naming a removed
backend, a suite member naming nothing, no servable backend -- is `409`
(`type: config_refused`), its message the reason and `error.reload` the
document with `reloaded: false` and `refused: {why}`; nothing changed. `501`
(`not_implemented`) on a plane that serves no reloadable set.

### `GET /v1/admin/served`

What the server serves now, against the file (62b, 2026-12-05):

```json
{"object": "served", "matches_file": false,
 "served": {"snapshot": "3b1f…", "backends": [{"name": "mock", "default": true, "type": "mock",
            "model": "mock-1", "api_key_set": false}], "default": "mock", "unavailable": {},
            "roles": {…}, "suite": "", "permissions": {"run_command": "allow"},
            "allowed_hosts": ["example.com"], "mcp_servers": [{"name", "enabled", "connected", "tools"}],
            "tools": 14, "rag": "", "flags": {…}},
 "drift": [{"field": "tools.allowed_hosts", "served": ["example.com"],
            "on_disk": ["example.com", "docs.python.org"], "status": "unapplied"}],
 "last_reload": {…}}
```

Each `drift` entry's `status` is `unapplied` (a reload applies it),
`held_by_flag` (with the `flag`), or `restart` (with `why`); a held or
restart entry stays listed across reloads, measured from what the server
started with. `file_error` names why the file could not be read, with
`matches_file: false`. `last_reload` is the latest reload document, when
there was one. No key, `env` value or token is in it. `501` as above.

### `GET /v1/admin/backends`

Every backend entry as a **view that has no `api_key` field** — `api_key_set`
says whether one is configured — plus `roles`, each named by the backend that
*resolves* for it and which rung answered (`default`, `role_pointer`, `suite`
when `models.default_suite` names a suite whose member answers, …), and
`restart_required`. The roles are `default`, `default_embedding`,
`default_extraction`, and the helpers `default_vision`,
`default_transcription` and `default_utility`; with no conversation to fall
back to here, an unset helper resolves as `models.default` does. Each role
is `{"backend", "from"}`, `backend` `""` when nothing resolves. Since 65b
(2026-12-05) one builder (`operations::role_view`) makes both these entries
and `models status --output-format json`'s `roles`, so each carries the same
`backend` (there `null` where this says `""`) and `from` as its CLI twin;
this route's keys are unchanged.

### `POST /v1/admin/backends`

The twin of `apogee config add-backend`. Body: `name` and `type` (required),
then any of `model`, `model_path`, `api_key`, `embedding_model`,
`system_prompt`, `context_size`, `cache_type` (a local model's attention
cache: `f16`, `q8_0` or `q4_0`), `max_tokens`, `temperature`, a local model's
sampling beyond it -- `top_p`, `top_k`, `min_p`, `repeat_penalty`,
`presence_penalty`, `seed` (each checked by the config's own rules) -- whether
its model reasons first, `thinking` (`on`, `off` or `auto`) and `thinking_budget`
(tokens) -- and `force` (the `--force` twin: replace an existing entry). `201` with the view,
`restart_required` and -- since M33 -- `said`: when the config set no `models.default` and the
new entry chats, the route points `models.default` at it in the same edit, as `config
add-backend` and `config scan --register` do, and `said` is the CLI's line, `models.default set
to '<name>' (none was set)`; otherwise it is empty, and a default already set never moves. An
`mlx` entry over an embedding set is never made the default. `409`
(`type: conflict`) on a name collision without `force`; `400` on a bad type,
cache type or body, or -- since 55d, in the CLI's own words -- an `mlx` entry
over a set whose kind no `mlx` entry runs (a drafter, a video or voice model,
by its record or its files), or -- since 55f -- a `name` both config formats
cannot edit (one is letters, digits, `_`, `-`, `.` and `/`, first neither `-`
nor `.`, and not null; an existing backend named otherwise is reached through
the rename route).

A **literal** `api_key` is accepted from loopback peers only (`403` otherwise),
judged from the connection's own peer address and never from a forwarded
header. The `${ENV_VAR}` reference the CLI recommends is not a secret and is
accepted from anywhere. The key is never returned, by any route.

### `GET /v1/admin/backends/{id}`

One entry's view. `404` when unknown.

### `DELETE /v1/admin/backends/{id}`

The twin of `apogee config delete-backend`. `200 {deleted, said, restart_required}`;
`404` when unknown. Since M33 every role pointer (`models.default`,
`default_embedding` and the rest) that named the entry is cleared in the same
edit, as the CLI clears it, and `said` is the CLI's lines, one per role --
`models.default cleared: it named '<name>'` -- or empty.

### `PATCH /v1/admin/backends/{id}`

The twin of `apogee config set-backend`: a JSON object of the entry's fields
to their values -- `{"model": "claude-opus-5-5", "context_size": 32768}` --
each set in place with every comment and every other field as it was, and
`""` clearing an optional one. The fields are the entry's own (`type`,
`model`, `model_path`, `mmproj_path`, the sampling and cache settings, and
the rest `config set-backend --help` lists); never `api_key`, which is
stored through the credential routes alone. `adapters` takes what
`--adapters` takes -- `<path>[:<scale>]`, comma-separated, on a llamacpp or
mlx entry -- and records beside each adapter the sha256 of the weights at
the entry's `model_path` as they are now, the pin every load checks; the
entry's view then lists them, each with its `path`, `scale` and
`base_sha256`. A `model_path` or `type` moved under adapters the entry
keeps (55e), with no `adapters` in the body, keeps them only where the
weights it leaves are the ones they were pinned to; otherwise it is a `400`
naming each adapter and its pin, the file untouched -- send `adapters` with
it to pin them again, or `""` to take them off. `draft` takes what `--draft` takes (53i) -- a drafter's MLX
directory, its stored handle, or a model storing one drafter, on an mlx
entry -- and pairs it with the entry's model before it is written: a base of
the drafter's family and width, mlx-vlm's build, the one its record names,
with an mlx-vlm that drafts its type; it is written as the drafter's
absolute directory, and the view lists `draft` and `draft_block_size`.
`mcp_serve` takes what `--mcp-serve` takes (54b) -- `complete`, the call
`apogee mcp serve` may make on the entry for an MCP host -- and is asked of
the entry's provider through the probe the server was started with, on the
config as the edit leaves it: a provider that bills each call, or one that
cannot say, is a `400` naming the rule, the file untouched, as the CLI
refuses it; so is a `type` or a `model_path` moved under a listing,
whatever else the same body changes (`adapters` cleared beside it among
them), since the check reads the config exactly as it is written. The
view then lists `mcp_serve`. The config it leaves is byte for byte the CLI's. `200 {edited, said,
restart_required}`; `404` when unknown; `400` naming why for a field no
backend has, a value its field cannot hold, an adapter that is not there or
a base that cannot be read, a drafter that cannot run beside the entry's
model, an edit leaving an `mlx` entry over a set whose kind no `mlx` entry runs
(55d), or a key.

### `POST /v1/admin/backends/{id}/rename`

The twin of `apogee config rename-backend`: `{"name": "<new>"}` renames the
backend and every reference to it in one edit -- the role pointers, the
suites' members, the collections, graphs, agents and training settings that
name it -- comments kept, then rewrites the saved chats that name it, and
moves its store directory with it when it alone runs that stored model and
both names are the model's own (`<model>-<level>`). A moved directory takes
every path the entry holds into it with it, an mlx entry's `draft` and,
since 55d, its adapters among them, and each stored drafter whose record names it as its base is
rewritten to name it as it is now called, so a pairing that held still holds
(M25). The config it leaves is byte for byte the CLI's. `200 {renamed, to, said, restart_required}`, `said`
the lines the CLI prints; `404` when unknown; `400` naming why for a name
that is taken or cannot name a backend -- since 55f, the names the add route
takes; the old name may be any, which is how an odd one is reached. Since
CLI-M54 the `{id}` names the backend in any case, as every other route's does
(`/backends/Foo/rename` renames `foo`), and every reference is renamed however
it is spelled -- a `models.default` written `FOO` among them, and a saved chat
on `Foo` -- while a value that only begins with the name never is. `said`
names the backend by its key as the file writes it; `renamed` echoes the
`{id}` as sent.

### `POST /v1/admin/backends/default`

The twin of `apogee config set-default`: `{"name": "<backend>"}` sets
`models.default`. `400` when the backend is not configured, naming the ones that
are, or -- since 55d, as the CLI refuses it -- when it is an `mlx` entry over a
set whose kind no `mlx` entry runs, or -- since M33, in the CLI's words -- when
its kind is not the role's: `default_embedding` takes an `mlx` entry over an
embedding set and no other role does, and every other role takes one over a
chat or vision set, which the embedding role does not.

### `POST /v1/admin/backends/default-embedding`

The twin of `apogee config set-default-embedding`. Same body and rules.

### `POST /v1/admin/backends/default-extraction`

The twin of `apogee config set-default-extraction`. Same body and rules.

### `POST /v1/admin/backends/default-vision`

The twin of `apogee config set-default-vision`: the backend that describes an
image for a chat model with no projector. Same body and rules.

### `POST /v1/admin/backends/default-transcription`

The twin of `apogee config set-default-transcription`: the backend that turns
audio into text. Same body and rules.

### `POST /v1/admin/backends/default-utility`

The twin of `apogee config set-default-utility`: the backend for chores --
titles, compaction summaries, search-query rewriting, and summaries of tool
results over 8 KiB. Same body and rules.

### `POST /v1/admin/config/format`

The twin of `apogee config format`: trailing spaces stripped, blank-line runs
folded, one final newline. Content untouched; `200 {formatted, restart_required}`.

Every one of these writes goes through the same comment-preserving edit the
CLI uses, so a file edited here is **byte-identical** to one edited from the
terminal. Since 55f two writes at once -- two requests, or a request and a
command -- take turns under the config's lock (`config.json.lock` beside it),
so both land; one that waits more than 10 s for another is a `400` saying so,
the file untouched.

### `GET /v1/admin/mcp-servers`

Every `mcp_servers:` entry as a view: `{name, command, args, enabled,
env_set}`. `env_set` says whether the entry carries an `env:` list; the values
are never returned — a user may well have put a token in one.

### `POST /v1/admin/mcp-servers`

The twin of `apogee mcp create`. Body: `name` (required), and either
`command` with optional `args` (register an existing executable, nothing
written), `from` naming a preset (since 47c: what `apogee mcp presets` lists,
registered as `mcp create --from` registers it, byte for byte), or nothing
else (scaffold a runnable Python server under the data directory's
`mcp/<name>/`, exactly as the CLI would); `force` replaces an existing entry.
`from` with `command` or `args` is a `400`, as is a preset that cannot run on
this machine (what is missing and its fix in the message), an unknown one
(the presets named), and `self` (Apogee's own tools, refused into Apogee with
the reason). `201` with the view plus `directory` (empty for register-only)
and `restart_required` -- since 62b (2026-12-05) the write reloads the
server, which connects the new server then when it serves tools (`applied`
names `mcp_servers.<name>`), so it is `false`. `409` (`type:
conflict`) on a name that collides, case-folded, with an entry, or an entry
or a scaffold folder that exists without `force`; `400` (`type:
invalid_request_error`) on a name that is not a server name or one the
config cannot hold, a new scaffolded name past 200 bytes, on Windows a
scaffold whose folder or files would pass the path limit (CLI-M65: `MCP
server name '<name>' needs <path> (<n> characters with its temporary
suffix), <e> past the 259 Windows holds a path to -- a name of at most <k>
bytes fits this home`, a replaced name too), or a malformed body; `500` (`type: config_error`) when a scaffold's config cannot be read
(a registration, which writes no file, answers that `400` in the edit's own
words). Since CLI-M52 a scaffold says each of these before anything is
written, so a refused one leaves no `mcp/<name>/`; only trouble after the
first write (a lock another edit holds past its wait, an edit raced in
between) leaves the folder, and its message names the folder and every file
in it.

### `GET /v1/admin/mcp-servers/{id}`

One entry's view. `404` when unknown.

### `DELETE /v1/admin/mcp-servers/{id}`

The twin of `apogee config delete-mcp-server`: the entry is removed, its
files are left alone. `200 {deleted, restart_required}`; `404` when unknown.

### `PUT /v1/admin/mcp-servers/{id}`

The twin of `apogee mcp enable` and `mcp disable`: `{"enabled": true|false}`
edits exactly one line of the entry. `200` with the view and
`restart_required` (`false` since 62b, the write reloading the server);
`400` on a body without a boolean `enabled`; `404`
when unknown.

Every one of these writes goes through the same comment-preserving edit the
CLI uses, so a server registered here leaves the file byte-identical to one
registered from the terminal.

### `GET /v1/admin/agents`

Every agent `apogee analyze --agent` can run, as a view: `{name, description,
model, prompts, schemas, output_format, tools, mcp, questions, collection,
save_dir, save_filename, save_subdir, bundled, overrides_bundled}`. The
bundled seven appear with `bundled: true` unless a config entry of the same
name overrides them, in which case the entry is listed with
`overrides_bundled: true`. `tools` is the agent's permission model:
`read-only` (never prompts), `all` (gated like `chat`), or `none`.

### `POST /v1/admin/agents`

The twin of `apogee agents create`. Body: `name` (required), and optionally
`description`, `model`, `tools`, `no_schema`, `prompt_body`, `schema_body`,
`output_format`, `collection`, `questions`, `save_dir`, `save_filename`,
`save_subdir`, `mcp` (a list of server names), and `force`. The prompt is
written to `prompts/<name>.txt` and the schema to
`schemas/<name>-output.json` under the data directory -- starter texts when
no body is given -- and the entry is appended through the CLI's own edit,
so the result is byte-identical to the CLI's. `201` with the view plus
`prompt_path` and `schema_path`; `409` (`type: conflict`) when the name
collides, case-folded, with an entry (`agent 'FOO' collides with existing
'foo'`), or the agent or its files exist without `force`; `400` (`type:
invalid_request_error`) on an invalid name, policy, format, or body, a name
the config cannot hold (`agent name '-x' is not one both config formats can
edit -- …`), a new name past 200 bytes, on Windows a name whose prompt or
schema would pass the path limit, its temporary file included (CLI-M65:
`agent name '<name>' needs <path> (…), <e> past the 259 Windows holds a path
to -- a name of at most <k> bytes fits this home`, a replaced name too), and
on a `collection` written as a
path (CLI-M45), in the CLI's words (`'../x' is not a plain collection
name`), or a new collection the config cannot hold, with no store on disk
and no other reference in the config (CLI-M46); `500` (`type: config_error`)
when the config cannot be read. Since CLI-M52 every one of these is said
before any file is written: the CLI's own add runs on the config's text
first, so a refusal leaves no prompt or schema and the same request answers
the same again. Only trouble after the first write (a lock another edit
holds past its wait, an edit raced in between) leaves files, and its message
names each. No restart is needed: `analyze` reads the config on every run.

### `GET /v1/admin/agents/{id}`

One agent's view plus `prompt_bodies` and `schema_bodies`, each a list of
`{path, body, present}` -- the file's text, or the compiled-in text for a
bundled agent whose file has not been seeded (`present: false`). Since
CLI-M54 the `{id}` names the agent in any case, as its `DELETE` and every
other section's `GET` do -- a bundled agent too (`/agents/Code-Review`) --
and the view carries the agent's own name. `404` when unknown.

### `PUT /v1/admin/agents/{id}`

The twin of `apogee agents edit`: the same body as `POST`, with the name
from the path and `force` implied, so `prompt_body` and `schema_body`
replace the files in place. `200` with the view; `400` (`type:
invalid_request_error`) on a malformed body, a name the config cannot hold
(`PUT /v1/admin/agents/-x`), or a `collection` written as a path, and `500`
(`type: config_error`) when the config cannot be read, each before any file
is written, as at `POST` (CLI-M52).

### `DELETE /v1/admin/agents/{id}`

The twin of `apogee agents delete`: the entry is removed; with `?purge=true`
its prompt and schema files are removed too. `200 {deleted, files_removed}`;
`404` when there is no entry -- including for a bundled agent that was never
overridden, which has no entry to delete.

### `GET /v1/admin/symphonies`

Every symphony (27q) -- a named, staged prompt process whose stages name
suite roles, never backends -- as `{"object": "list", "data": [...],
"problems": [...]}`: the shipped starters first (a config entry of the same
name in its place), then the config's `symphonies:` entries, then the spec
files under the data directory's `symphonies/`, each name once. Each item is
`{object: "symphony", name, description, source, path?, overrides, input:
{description, image}, stages: [{name, role, prompt, schema?, image,
brief_tokens?, answer_tokens?}], problems}` -- `source` one of `shipped`,
`config`, `file`; `path` only for one read from a file; a stage's `schema` its
JSON Schema as the text it was written in; `problems` empty for a definition
that can be played. A stage that plays another symphony (27r) is `{name, play,
input?, image}` -- `play` the symphony's name, `input` its template only when
written (absent, the played symphony is given the previous stage's answer) --
and a chain's `problems` include what it reaches: a loop, a nesting past
`symphony_caps.depth`, a played name nothing defines, a played symphony that
cannot be played, each named with its path. The list's `problems` names spec files that could not be
read. Byte for byte what `apogee symphonies list --output-format json` prints.

### `POST /v1/admin/symphonies`

The twin of `apogee symphonies create`. Body: the definition in the view's own
shape -- `name` (required), `description`, `input: {description, image}`,
`stages` (required: each `name`, `role`, `prompt`, and optionally `schema`,
`image`, `brief_tokens`, `answer_tokens` -- or, for a stage that plays another
symphony, `name`, `play` and optionally `input` and `image`) -- and `force`. Read back through the
same parser and validation as the CLI's and written through its scaffold, so
the config entry is byte-identical to the CLI's. A stage naming a backend (a
`backend` or `model` key, or a `role` that is a configured backend) is `400`
with the reason, as is any other refusal -- an unknown role, a template naming
no earlier stage, a schema that is not one, a stage that both plays a role and
a symphony, a definition that would loop or nest past the cap, and a name both
config formats cannot edit (`symphony name '-z' is not one both config formats
can edit -- a name is letters, digits, '_', '-', '.' and '/', first neither '-'
nor '.', and not null`, CLI-M53, whether or not a `symphonies` section exists);
each `400` is `type: invalid_request_error`. `409` (`type: conflict`) when the
name exists without `force`, or collides with one in another case. `201` with
the definition's view (`200` when it replaced one). No restart is needed: a play
reads the config each run.

### `GET /v1/admin/symphonies/{id}`

One definition's view, byte for byte what `apogee symphonies show <name>
--output-format json` prints. `{id}` is a name; the plane never reads a path a
client gives. `404` when unknown.

### `PUT /v1/admin/symphonies/{id}`

The twin of `apogee symphonies edit`: the same body as `POST`, with the name
from the path and `force` implied -- what `edit` writes back. A starter or a
spec file edited this way gains a config entry of its name that stands in for
it. `200` with the view; `400` on a refusal or a malformed body -- an entry
already named otherwise (a leading `-`, written by hand or by an older binary)
among them, in `POST`'s name words, the file unchanged: a hand edit is the way
out (CLI-M53).

### `DELETE /v1/admin/symphonies/{id}`

The twin of `apogee symphonies delete`: the entry is removed, the exact
inverse of its writing. `200 {deleted}`; `404` when there is no entry --
including for a shipped starter, which has none. An entry the config holds
under a name both formats cannot edit is `400` `invalid_request_error`, named
(`symphony '-x' is not one both config formats can edit -- …`), never "not
found" (CLI-M53). There is deliberately no
play route: playing runs the host's models on a user's act, and stays on the
command line as training control does.

### `POST /v1/admin/knowledge/capture`

The twin of `apogee knowledge capture`: the normalization clerk over a raw
conversation, one canonical record out, stored. Body: `raw` (required -- the
conversation), and optionally `model` (the backend that runs the clerk; a
served backend, resolved exactly as a chat request's `model` is, so a
vendor-CLI or unserved backend is a `400`), `db` (the collection; default
the config's `knowledge.db`, then `knowledge`), and the overrides that win
over the clerk for their field: `status` (`shipped` | `rejected` |
`superseded`, synonyms accepted), `discipline`, `source`, `link`,
`supersedes` (the id of the record this one replaces, which is marked
superseded), `retriever` (`lexical` | `vector` | `auto`, resolved against
the collection's pin through the same resolver `embed ingest` uses, under the
same spend rule), and `draft` (below).

`201` with:

```json
{"record": {"id": "kr-20260913T194429Z-3fa2c1", "intent": "…", "decision": "…",
            "status": "shipped", "discipline": "eng", "downstream_link": "",
            "provenance": {"source": "chat"}, "raw_ref": "…/knowledge/raw/kr-….md",
            "timestamp": "2026-09-13T19:44:29.512034Z"},
 "db": "knowledge", "retriever": "lexical", "registered": true}
```

`registered` says the collection was added under `embeddings:` by this call
(the first capture into a new name); `note` carries the resolver's fallback
reason when there is one, `notes` anything non-fatal (a `supersedes` target
that does not exist, a collection already on disk or named by the config
that the config cannot register, a registration that failed after the
record was stored). **A new collection the config cannot hold is a `400`
before the clerk runs** (CLI-M46), nothing stored: the words name the rule
-- letters, digits, `_`, `-` and `.`, first neither `-` nor `.`, at most
200 bytes, no Windows device name, no name differing only in case from
another -- and say nothing was written. When the server's suite validates extraction (27g --
`validate: {extraction: on}`), `validation` says what its verifier made of
the record, checked against `raw` before any override: `{result, verifier,
objection?, revisions, verifier_calls, insisted?, notes?}`, `result` one of
`passed`, `revised` (objected to, revised once by the clerk, and the revision
agreed with), `disputed` (an objection still standing beside the record the
clerk kept -- never silently overridden) or `unchecked` (the verifier could
not decide; `notes` say why). The raw conversation is archived on the server
under `knowledge/raw/` and never returned. `400` on a missing `raw`, a bad status,
a bad retriever, or a resolver refusal (an explicit `vector` with no embedding
backend, a new collection the config cannot hold); `501` when the server serves no generation backend; `502` when the
clerk failed to produce a conforming record after its one retry.

**`"draft": true`** runs the clerk, applies the overrides, normalises and
validates -- and stores nothing: the HTTP twin of `capture --dry-run`, and
the first step of the capture → review → store flow below. `200` with
`{draft: true, record, db, retriever[, warning][, note][, notes][,
validation]}`: the record has an
empty `id` and `timestamp` and no `raw_ref` (only a store mints those), `db`
and `retriever` are the store decision a real capture would make, and
`warning` says what a real capture would fail on (an explicit `vector` with
no embedding backend) rather than failing the preview. Nothing touches the
store, the archive or the config.

#### Capture → review → store

A GUI usually wants a human look between the clerk and the store. The plane
supports that as a **stateless** three-step flow: the server holds no draft
between calls -- the draft lives with the client -- and nothing touches the
store, the archive or the config until the last step.

1. **Draft** -- `POST /v1/admin/knowledge/capture` with `"draft": true`.
2. **Refine**, zero or more times -- `POST /v1/admin/knowledge/refine` with
   the draft, one instruction and the raw conversation (below). A new draft
   comes back; nothing is stored.
3. **Store** -- `POST /v1/admin/knowledge` with the reviewed draft's fields as
   the body, plus `raw` so the conversation is archived. The ordinary
   finished-record route, with no separate "store this draft" path -- which
   is what makes a draft → refine → store round trip land a record
   field-equivalent to a one-shot capture of the same conversation.

The refine loop is HTTP-only by design: a CLI user re-runs `capture --dry-run`
with different flags or input.

### `POST /v1/admin/knowledge/refine`

One bounded revision pass over a client-held draft. Body: `record` (the draft
as the client holds it, required), `instruction` (what to change, in the
reviewer's words -- required, non-empty, at most 2000 characters: the source
material belongs in `raw`, not here), `raw` (the conversation the draft was
captured from -- optional but recommended, since it is the clerk's only
grounding; without it the clerk is told to revise from the draft and the
instruction alone and never invent), and `model` (the backend that runs the
clerk, resolved as capture's is). The clerk applies the instruction, changes
nothing else, and stays grounded in `raw`; the same schema as capture, so the
result is storable through the finished-record route as-is. `supersedes` is
not a clerk field and is carried through untouched; a `provenance.source` the
clerk drops keeps the draft's value rather than a default.

`200` with `{draft: true, record}` -- a new draft, never stored. `400` for a
missing record or an empty or over-long instruction, checked **before** any
clerk call; `501` when the server serves no generation backend; `502` when
the revision is not a conforming record after the clerk's one retry.

### `GET /v1/admin/knowledge`

The records, newest first, or a query over them. Query parameters: `db` (the
collection; default the config's `knowledge.db`, then `knowledge`), `status`
and `discipline` (filters; **no default branch over HTTP** -- the CLI's
`query` defaults to shipped, a listing route shows what a client asks for),
`anonymize=true` (attribution and the local `raw_ref` stripped, the
provenance chain kept -- the shareable shape), and, for a query, `q` (the
question), `retriever` (`lexical` | `vector` | `hybrid` | `auto`), `rerank`
(a backend, `on` for the utility model, or `off`), and `limit` (default 20).

A missing collection is `200` with an empty list -- never an error, and never
a created file. Without `q`: `{"object": "list", "db": "<collection>", "data":
[record…]}` -- since 65a (2026-12-05) `apogee knowledge list --output-format
json`'s document byte for byte, `db` added, from the same builder, a missing
collection's included. With
`q`, through the one retriever resolver every surface shares, the filters
applied **before** the cut so an off-branch top hit never starves the
result, and the judge under its never-fail contract:

```json
{"object": "list", "data": [{"record": {"id": "kr-…", "intent": "…", …}, "score": 0.61}],
 "retriever": "lexical", "reranked": false, "note": "…"}
```

`retriever` sets the scale of every `score` (normalised BM25, cosine, or RRF
-- not comparable across retrievers); `reranked` is set from the same place
as the ordering. `400` on a bad retriever, an unknown `rerank` backend, or an
explicit ask the resolver refuses; `501` for `retriever=vector` on a server
with no embedding backend, naming `?retriever=lexical` as the way out; `502`
when the embedder failed.

**`?graph=true`** -- the twin of `knowledge query --graph`: the knowledge
graph covering the collection is walked from the matched records (each record
is a chunk, and its `decision` node plus the entities extracted from its text
are that chunk's mentions), exactly what a `--rag` turn over the collection
would inject. Opt-in; the envelope gains
`"graph": {"context": "[Knowledge graph: knowledge]\n…", "entities": N}`, with
`context` empty when nothing related was found and a `note` **only** when no
graph covers the collection (build one with `POST /v1/admin/graph/{id}/build`),
so "no graph" and "a graph, but nothing related" stay distinguishable.
Composes with `?anonymize=true`; the section never carries a name.

### `GET /v1/admin/knowledge/{id}`

One record (`?db=` selects the collection). `404` when the collection or the
record does not exist.

### `PATCH /v1/admin/knowledge/{id}`

The twin of `apogee knowledge link` and `knowledge status`: a body with
**exactly one** of `link` (the downstream artifact) or `status` (`shipped` |
`rejected` | `superseded`, synonyms accepted), and optionally `db`. A
metadata edit in place -- the search index is built only from the record's
immutable reasoning, so a link or status change never re-embeds and never
makes a stored vector stale. `200` with the record; `400` for neither or both
fields, or a bad status; `404` when unknown.

### `DELETE /v1/admin/knowledge/{id}`

The twin of `apogee knowledge delete`: the record and its archived
conversation (`?db=` selects the collection). `200 {"deleted": "<id>"}`;
`404` when unknown.

### `POST /v1/admin/knowledge/reindex`

The twin of `apogee knowledge reindex`: re-embeds records and rewrites their
stored vectors, after an embedding-model change. Body (optional): `{db?,
id?}` -- one record, or every record when `id` is absent. **Vector-only by
design**: the text index is maintained on every write, so a collection
captured lexically needs nothing -- that case is `200 {"reindexed": 0,
"note": …}` rather than an error, as is an empty collection. A mixed
collection is reindexed whole and says so in `note`, because doing so embeds
records that were deliberately captured lexically. `404` for a collection or
record that does not exist; `501` for a collection that holds vectors on a
server with no embedding backend to rebuild them; `502` when the embedder
failed.

### `POST /v1/admin/graph/{id}/build`

The twin of `apogee graph build {id}`: the extraction clerk over every stale
chunk, into the `kg_*` tables. `{id}` is resolved **graphs-first**, exactly
as the CLI resolves it: a `graphs:` entry names a named multi-collection
graph (see `/v1/admin/graphs`), built over its member collections into the
graph's own database under `embeddings/graphs/`; anything else is a
collection, built into that collection's own database. One generation call
per chunk, so it is an **async job**: `202 {"job_id": "job_…"}` at once,
progress as `admin.job.*` events on `GET /v1/admin/events` (a named build's
progress names the member being extracted), and the finished counts at
`GET /v1/admin/jobs/{id}` (`files_planned`, `files_extracted`,
`chunks_extracted`, `chunks_failed`, `nodes_upserted`, `edges_upserted`,
`mentions_added`, `entities_embedded`, `record_nodes`, `supersedes_edges`,
`supersedes_skipped`, `limit_hit`, an `embed_error` when entity vectors
stopped early; for a collection `collection` and `enabled: true` the first
time the build set `graph.enabled` on its `embeddings:` entry -- registering
the collection first when it has no entry, through the same config editor the
CLI uses, byte-identical, and only the edits a dry run on the config's text
took before the job started (CLI-M46); a `config_warning` naming the edit
when one could not land -- `'<name>' cannot be registered in the config ...`
or `graph.enabled cannot be set on '<name>' ...` for a store the config cannot
register (the edit is not attempted, and retrieval does not expand through
that graph), `could not register ...` or `could not set graph.enabled ...` for
trouble after the build; for a named graph `graph` and `collections`, and nothing enabled:
the entry is the enablement). Since CLI-M59 (2026-11-27) a finished build
also carries **`warnings`**, present only when not empty: the notes `apogee
graph build` says for the same build, each a bare sentence in the CLI's words
with no prefix or tag, the shape `POST /v1/admin/graphs` answers with. In the
CLI's order: `member collection "<m>" has no database -- it contributes
nothing this build.` for each member of a named graph without one, then, when
no embedder will build entity vectors, `entity vectors skipped for "<id>" --
<why>; entity search will be full-text only.`, where `<why>` is the
embedder's reason (`backend '<b>' cannot embed`, no embedding backend
configured, or the spend rule's words for a paid embedder). A fact another
field carries stays in that field alone: a gone or empty tree in `code`, a
stopped embed in `embed_error`, a failed edit in `config_warning`, a failed
chunk in `chunks_failed`. Like every result field, `warnings` rides on the
`admin.job.completed` event. `DELETE /v1/admin/jobs/{id}` cancels between
chunks; what finished stays, and the next build resumes. **A named graph's
build holds its build lock** (57t) -- a `FileLock` on `<graph db>.build.lock`
beside its database, the one the CLI's builds and deletes take -- for the
whole run, so a delete is refused while it runs; a job that finds the lock
held (another build, or a delete in the instant it takes) waits two seconds
and then fails, its error `another build or a delete of "<id>" is running --
wait for it to finish, then build again`.

Body, every field optional: `model` (the extraction backend), `force`
(re-extract every source), `limit` (stop after N chunks). The backend resolves
as the CLI resolves it -- `model` > the entry's `extract_backend` (a
collection's `graph:` block, or a named graph's own) > the extraction role
> the default -- and must be a served backend. **A full build never runs on
a metered backend on Apogee's initiative**: a fall-through to a metered
default is a `400` naming the three ways to say so. `400` for a vendor-CLI or
unserved backend (as a chat request's `model` would get), `404` when the
collection has no data or no member of a named graph has any -- for a named
graph, since CLI-M59 (2026-11-27), only one with no source trees: one with
trees builds its code instead, as the CLI does (Source trees, below) -- `501`
when the
server serves no generation backend. Entity vectors follow the embedding
spend rule: a collection's through its own embedder when it is unmetered or
the collection pins `retriever: vector`; a named graph's through the default
chain -- its vectors are its own, whatever its members' chunk embedders --
otherwise the graph is full-text searchable and complete.

A relation's weight -- what `x<weight>` shows and what ranks a
neighbourhood -- is **the distinct chunks that state it** (57t): what a chunk
states replaces what it stated before, so a forced or retried build never
moves it, and reconcile recounts it when a chunk or a member is gone (an edge
no chunk states any longer is removed). An edge built before 57t keeps its
stored weight until a chunk states it again, and is counted by its chunks
from then on: `force` recounts every edge a chunk still states, and one no
chunk states again keeps the weight it had.
Entity vectors heal: the embed phase covers every prose entity still without
a vector -- one an earlier embed's failure or cancel left, or a dedupe's
survivor -- as well as what this build changed.

Builds are incremental and resumable: a source is re-extracted only when it
is stale -- no state row under its collection, its chunk count changed, its
highest chunk id moved (a same-count re-ingest is still caught), or the
extraction model changed. A named graph **rebuilds, never absorbs**: a
member's own graph is neither consulted nor migrated, and a member removed
from the entry has its rows reconciled away on the next build. `--dry-run`
is CLI-only. Every knowledge record in a collection -- or in any member -- is
materialised as a `decision` node on every build, deterministically.

**Source trees (27k).** A named graph whose entry lists `sources:` has them
parsed first, with tree-sitter and **no model**: files, modules, classes and
functions, and the calls, imports, bases, type references and containment
between them, each stated at a `file:line` and stored with origin
`extracted`. Incremental by content hash -- a file is parsed again only when
its bytes or the extractor change -- and re-linked whole, so the result is
what a fresh build stores. The job's record carries a `code` object:
`{files_used, files_parsed, files_unchanged, files_removed,
files_by_language, skipped: [{member, file, reason}], partial, mended:
[{member, file, bytes}], missing_sources, empty_sources,
references_resolved, references_unresolved, nodes, edges}` -- every file it
could not use named with why, never silently; `mended` (57t) each file used
whose bytes were not all UTF-8, mended where it entered (each ill-formed
sequence one U+FFFD, `bytes` how many it replaced) and parsed as mended, so a
Latin-1 comment costs the file nothing -- never a failed build; a tree that is not a directory in `missing_sources` (what it
contributed forgotten), one that offers no file -- inside a git repository
only what git tracks or does not ignore is read -- in `empty_sources`. A graph of
source trees alone needs **no generation backend**: it builds even on a
server that serves none, and `model` is not consulted. **`"update": true`**
is the twin of `apogee graph update {id}`: the trees re-parsed where they
changed, the collections left as they are, never a model call -- `400` when
`{id}` is not a named graph or has no source trees. A graph holding
collections too still needs its extractor for them (the rules above), unless
no member holds any data. Since CLI-M59 (2026-11-27) such a graph builds as
`apogee graph build {id}` builds it: its code alone, with no generation
backend, served or not, and `model` not consulted. The job's `warnings` say
each member without a database, then `no member collection of "<id>" has any
data yet -- only its code was built.` Until then it answered `404` (`501`
with nothing served).

### `GET /v1/admin/graph/{id}/stats`

`200` with `{nodes, edges, mentions, nodes_by_type, nodes_with_vectors,
total_chunks, chunks_with_mentions, stale_files, failed_chunks, communities,
communities_unsummarised, edges_extracted, edges_inferred[, extract_model]}`
-- every edge parsed from source (`extracted`) or asserted by a model
(`inferred`), the split always said; with a code layer (27k) also
`code_files`, `code_files_by_language`, `code_mentions` and
`unresolved_names` (references nothing in the trees defines, each a `name`
node, never guessed at). For a named graph also `graph`, `collections`, the graph's
own `embed_model` when entities were embedded, and `members`: one
`{collection, mentions, total_chunks, chunks_with_mentions, stale_files[,
missing: true]}` per member, coverage read from the member's own store, a
missing member reporting zero chunks. An unbuilt graph, or a collection with
no data yet, reports zeros -- never an error, so a client polling an empty
layer sees a shape.

### `GET /v1/admin/graph/{id}/entity`

`?name=` (required) resolves an entity by normalised name -- exact first, one
per type sharing the name -- then, when nothing matches exactly, the top
full-text hit with `"fuzzy": true` and `also_matched` naming the runners-up.
`200 {"data": [{name, type, description?, mentions, dim, status?, discipline?,
relations: [{relation, direction: "out" | "in", peer, peer_type, weight,
description?}], chunks: [{collection?, source, chunk, text}]}], "fuzzy":
bool}`; a `decision` node carries its record's `status` and `discipline`; in
a named graph each supporting chunk names the member `collection` it lives
in, resolved through that member's store. `400` without a name; `404` when
the graph is unbuilt, the collection has no data, or nothing matches.

### `GET /v1/admin/graph/{id}/path`

The read twin of `apogee graph path` (27l), and the four navigation reads
below with it: `{id}` resolves graphs-first exactly as `--graph` does, and
the `200` body is the one document `apogee graph <verb> --graph {id}
--output-format json` prints and the `graph` tools return -- the same bytes,
from one traversal core. Reads only: nothing here writes. Navigation is
model-free: no backend need be served.

`?from=&to=` (both required; each a name, `kind:name`, `path:line` for code,
or a code node's unqualified name when exactly one qualified name ends in
it), `max_hops` (default 8, 1..32), `directed` (`true`/`false`, default
undirected with each hop's direction shown), `relations` (comma-separated:
walk only these). `200 {"object": "graph.path", graph, from, to, matched:
{from, to}, directed, max_hops, relations?, found, hops, nodes: [node…],
steps: [{from, relation, origin, direction: "forward" | "backward", to,
weight, at?, description?}], note?}` -- `origin` is `extracted` or
`inferred`, `at` a parsed edge's first site (`file:line`), and with no path
`found: false` and `note: "no path within N hops"`. A node is `{name, type,
member?, file?, line?, end_line?, unresolved?, status?, discipline?}`. An
unresolved `name` node may end a path and never carries one.

Failures carry the CLI's message in the error envelope: `400` for a missing
or non-integer parameter, a cap out of range, an `{id}` that is not a plain
name, or a name **several nodes answer to** -- never picked:
`error.candidates` lists them, each a node; `404` (`not_found_error`)
when `{id}` names no graph or collection, the graph is not built, or a node
matches nothing (`error.candidates` then holds the near matches). A command
a message names -- the graph not built says `run: apogee graph build
<name>` -- names the binary and the root that serve it (CLI-M49): `serve`
run from an `apogee-dev` build says `apogee-dev`, and `serve --dev` or
`--custom <file>` puts that flag after the program word, so the line pasted
on the server's machine acts on the root the server reads.

### `GET /v1/admin/graph/{id}/explain`

The read twin of `apogee graph explain`: `?node=` (required), `max_neighbors`
(per relation, default 12, 1..100). `200 {"object": "graph.node", graph,
node, matched, description?, mentions, degree: {total, out, in},
max_per_relation, relations: [{relation, direction: "out" | "in", total,
neighbors: [node + {weight, origin, at?, description?}]}], provenance: {code:
[{role, member, file, line, end_line?}], chunks: [{collection, source, chunk}
| {collection, chunk_id, missing: true}]}, communities: [{id, size,
summary?}], decisions: [node + {decision?}]}` -- each relation group counted
in full and listed to the cap, the first 12 lines or chunks of provenance,
and the knowledge records one edge away. Failures as `path`'s.

### `GET /v1/admin/graph/{id}/neighbors`

The read twin of `apogee graph neighbors`: `?node=` (required), `relation`
(only this one), `direction` (`both`, `out`, `in`), `max_neighbors` (per
relation, default 12, 1..100). `200 {"object": "graph.neighbors", graph,
node, matched, degree, relation?, direction, max_per_relation, relations}`,
the groups shaped as `explain`'s. Failures as `path`'s.

### `GET /v1/admin/graph/{id}/query`

The read twin of `apogee graph query`: `?q=` (required) matched as an entity's
exact name, else its words against entity names (never descriptions), then
walked as a turn's retrieval-time expansion walks -- `hops` (1 or 2) and
`max_entities` (1..50) defaulting to the graph's own -- and cut whole lines at
the 1,500-codepoint section a turn injects. `200 {"object": "graph.query",
graph, question, match: "exact" | "names" | "none", hops, max_entities,
budget, seeds: [node…], entities: [node + {hop, description?}], relations:
[{from, relation, origin, to, description?}], truncated}`. Nothing matching is
`200` with `match: "none"`. Failures as `path`'s.

### `POST /v1/admin/graph/{id}/communities`

The twin of `apogee graph communities {id}`: the graph's **global layer**.
The nodes are partitioned into thematic clusters by deterministic weighted
label propagation over the extracted relations -- no model in the detection
-- and each cluster of at least `min_size` (default 3) entities is summarised
with one generation call under a compiled-in prompt, the summary stored as
an ordinary retrievable chunk under a `graph://community/<id>` source, so
"what are the main themes?" is answered by plain retrieval on any
retriever. A community's identity is its exact member set: an unchanged
community costs nothing, a changed one is pruned and regenerated, `force`
regenerates all. One call per new or changed cluster, so it is an **async
job** (`graph-communities`): `202 {"job_id"}`, progress `summarising
communities {done, total}`, and at `GET /v1/admin/jobs/{id}` the counts
`{detected, summarized, unchanged, failed, pruned, embedded[, embed_error][,
warnings]}` -- a summariser failure is soft (the community is skipped and an
existing summary kept). Summary vectors follow the same spend rule as the
build's entity vectors, and a summary still without one is vectorised on the
next run with an embedder. Since CLI-M59 (2026-11-27), with summaries and no
embedder that will build their vectors, the result carries `warnings:
["summary vectors skipped for \"<id>\" -- <why>; summaries will be full-text
searchable only."]`, the note `apogee graph communities` says, `<why>` as
the build's; with `"summaries": false` no embedder is asked and nothing is
said.

Body, every field optional: `model`, `force`, `min_size`, and **`summaries`**
(27k, default `true`): `false` is `--no-summaries` -- the clusters detected
and stored with **no model call and no backend needed**, each without a
summary (so without a pseudo-chunk), and the job's counts adding `clustered`
and `summaries_absent`; a later run with summaries writes exactly the ones
still without. With summaries, the summariser resolves exactly as the
build's extractor does, with the same refusals: `400` for a metered default
reached by fall-through, a vendor CLI, or an unserved backend; `404` for an
unbuilt graph or a collection with no data; `501` when the server serves no
generation backend (the message names `"summaries": false`). A named graph's
summaries live in its own database and are listable here; they do not
surface through its members' retrieval.

### `GET /v1/admin/graph/{id}/communities`

The stored communities, largest first: `200 {"object": "list", "data": [{id,
size, summary, model?, top_members}]}` with the three most-mentioned member
names. An unbuilt graph lists as empty, never an error.

### `POST /v1/admin/graph/{id}/dedupe`

The twin of `apogee graph dedupe {id}`: merges same-type entities whose
entity vectors exceed `threshold` cosine similarity (default `0.92`) -- the
"K8s" versus "Kubernetes" problem the exact name key cannot catch. The
earliest-extracted node survives: edges are repointed to it (weights summed
when they collide, would-be self-loops dropped), mentions unioned and
recounted, descriptions merged first-non-empty (the survivor's vector
cleared on a text change), and the merged nodes' community memberships
removed (the next communities run recomputes); a parsed edge never merges
down to a model's, and its sites move with it. Entities without a vector are
never considered, **`decision` nodes are never merged**, and neither is a
**code entity** (27k) -- its identity is its exact qualified name, one node
per name as it is built. Synchronous -- storage and cosine, no generation --
and **never automatic**: `200 {"groups": [{kept, kept_type, merged:
[names]}], "merged_nodes", "threshold", "dry_run", "code_entities",
"code_identity_merges", "vectors_cleared"[, "prose_skipped"]}` --
`code_identity_merges` the code entities stated at more than one place (a
declaration and its definition), `vectors_cleared` (57t) the survivors a
merged description cost their vector (`0` in a dry run) -- dedupe has no
embedder, so they are full-text searchable and out of later dedupes until
the next build embeds them -- and `prose_skipped` the reason the vector pass
did not run when no prose entity has a vector to compare; with `"dry_run":
true` the groups are computed and nothing is written. A folded edge's
stating chunks move with it and count once each. `400` for a threshold that
is not a finite number in `(0, 1]` (a JSON body cannot carry a NaN; the
CLI's twin refuses `nan` and `inf` the same way); `404` for an unbuilt graph
or a collection with no data. Since M31 `apogee graph dedupe {id} --output-format json` prints this
body byte for byte (one pass and one builder, `operations/graph_dedupe_pass`).

### `DELETE /v1/admin/graph/{id}`

For a collection: clears every graph row -- nodes, edges, mentions, state,
communities and their summary chunks -- and returns `{"deleted": {nodes,
edges, mentions}}`; the real chunks, their vectors and the config entry are
untouched, and the next build starts from scratch. For a named graph:
removes the graph's own database file (everything in it is derived) and
returns the same shape; the member collections and the `graphs:` entry are
untouched -- `DELETE /v1/admin/graphs/{id}` removes the entry. `404` when
there is nothing built. **A named graph is deleted under its build lock**
(57t), as `apogee graph delete` deletes it: while a build of it runs --
here, on the CLI, or the app's job -- the delete is `409 {"error":
{"message": "a build of \"<id>\" is running -- stop it, or wait for it, then
delete", "type": "conflict"}}` at once and the file is untouched, so no build
goes on writing to a file the delete removed and then reports it built. The
lock is a `FileLock` the system lets go of when its holder dies, so a crashed
build never blocks a delete. A collection's graph is cleared through SQLite,
which already orders it with a writer, and takes no lock.

### `PUT /v1/admin/embeddings/{id}/graph`

The twin of the build's auto-enable write. Body `{"enabled": true | false}`;
sets `embeddings.{id}.graph.enabled` through the one config editor -- the
value replaced in place or a `graph:` block appended to the entry, every
other byte kept -- and answers `{"collection", "enabled"}`. What gates
retrieval-time expansion through a collection's own graph on every surface.
(A built named graph covering the collection takes precedence regardless;
the block is left as it is and resumes the moment the collection leaves.)
`404` only when the entry does not exist under `embeddings:`; `400` for a
body without the boolean, and for any refusal of the edit itself -- an entry
the config holds that the line editor cannot edit (a quoted YAML key), or the
config's lock held past the editor's wait (CLI-M46).

### `GET /v1/admin/graphs`

The `graphs:` entries -- named graphs spanning several collections, the
twins of `apogee config add-graph` / `delete-graph`. `200 {"object": "list",
"data": [{name, collections, sources?, languages?, extract_backend?, hops,
max_entities, built}]}`,
`built` reporting whether the graph's database exists. Config only: the data
routes are `/v1/admin/graph/{id}/*` above. A collection covered by a built
entry expands through it at retrieval, cross-collection; the first entry
listing a collection wins a double-listing, and an unbuilt entry covers
nothing.

### `POST /v1/admin/graphs`

Adds an entry through the same comment-preserving transform the CLI uses,
byte-identical. Body: `name`, and `collections` (collection names) or
`sources` (27k: source trees, each an **absolute** directory, recorded
normalized as the CLI records it) or both; `languages` (the trees' grammars:
`c`, `cpp`, `python`, `javascript`, `typescript`, `tsx`, `go`, `rust`,
`java`, `csharp`, `ruby`, `bash`, `swift`; empty for all), `extract_backend`, `hops`
(1 or 2), `max_entities` optional. A tree that is not a directory yet is a
`warnings` entry; a relative tree, two trees with one directory name, a tree
named like a member collection, or an unknown language is a `400`. The CLI's rules, answered as `400`: a plain name, at
least one member collection or source tree, **no collision with a collection name** (resolution is
graphs-first, so a collision would make the collection's own graph
unreachable), a configured `extract_backend` when one is named, knobs in
range. A member that is not configured yet is a `warnings` entry -- ingest
registers collections on first use -- unless it is a new collection the config
cannot hold, with no store on disk and no other reference in the config: that
is a `400` in the CLI's words (CLI-M46), as is a new graph name over 200
bytes. `201 {"data": {…},
"warnings"?: […]}`; `409` when the name exists -- `PUT` replaces.

### `GET /v1/admin/graphs/{id}`

One entry, `200 {"data": {…}}` in the shape above; `404` when not
configured.

### `PUT /v1/admin/graphs/{id}`

Replaces the entry in place, under the same rules as `POST`; a body `name`,
when present, must match the path (`400` otherwise). `200 {"data": {…}}`;
`404` when not configured. The graph's database is untouched -- the next
build converges on the new membership. An entry's `mcp_serve` (58d, the
refresh `apogee mcp serve` may run on it) is no field of these routes: a
`PUT` writes the entry whole from its body and so takes a listing back, as
`config add-graph --force` does, and only `apogee graph build <name>
--mcp-serve update` writes one ([tools.md](tools.md#refreshing-what-you-list-graph_update-and-collection_refresh)).

### `DELETE /v1/admin/graphs/{id}`

Removes the entry and answers `{"deleted": name}`. The graph's database is
left on disk exactly as `apogee config delete-graph` leaves it --
`DELETE /v1/admin/graph/{id}` while the entry still exists removes the data.
`404` when not configured.

### `GET /v1/admin/suites`

The `suites:` entries -- named bundles of models, one backend per role a
suite speaks for -- the twins of `apogee config add-suite`, `set-suite`,
`delete-suite` and `set-default-suite`. `200 {"object": "list", "data":
[{name, description?, members: {role: {backend, context_size?, toolset?}},
consultable?, consult_caps?, validate?, orchestrate?, default}]}`, `default`
saying whether
`models.default_suite` names it. The roles are `chat`, `embedding`,
`extraction`, `vision`, `transcription` and `utility`; `toolset` words are
`fs`, `shell`, `git`, `notes`, `rag`, `graph`, `web` and `mcp`. `consultable` lists
the roles whose members the suite's chat model may consult through the
`consult` tool (27f) -- `extraction`, `vision`, `transcription` or `utility`
-- and `consult_caps` the caps a turn's consults run under (`per_turn`,
`brief_tokens`, `answer_tokens`; each absent one at its default, 4, 1024
and 512). `validate` (27g) is the suite's rubber-duck validation as written
-- `{verifier?, tool_args?, extraction?, answers?}`, only the keys set: the
role whose member checks the others' work (`utility` when absent), whether a
gated tool's arguments are checked before it runs and a knowledge capture's
record against its source (booleans, `on`/`off` in the file), and whether
answers are checked on request (`request`, the default: chat's `/check`) or
`always`. `orchestrate` (27t), present and `true` only when on, is whether an
`apogee execute` session under the suite offers its chat model the
symphonies as tools. A suite is resolution, not transport: the server resolves every
request under the suite it started with -- the config's default, never a
request's -- and each write below answers `restart_required` when the file
has moved on from it.

### `POST /v1/admin/suites`

Adds an entry through the same comment-preserving transform the CLI uses,
byte-identical. Body: `name` and `members` (role -> a backend's name, or
`{backend, context_size?, toolset?}`) required; `description`,
`consultable` (a list of roles), `consult_caps` (`{per_turn?,
brief_tokens?, answer_tokens?}`), `validate` (`{verifier?, tool_args?,
extraction?, answers?}`) and `orchestrate` (a boolean) optional. The CLI's rules, answered as
`400`: a name that is not `off` (`/suite off` means no suite), at least one
member, every member a configured backend, a positive window, known toolset
words, one backend pinned one way -- and each consultable role one that
answers, with a member in the suite whose backend's provider says it is not
billed per call (asked as the CLI asks it: a consult runs on the model's
initiative, which never spends), every cap positive -- and a verifier that
can check (not `chat`, not `embedding`) with a member in the suite whose
provider says it is not billed per call, held the same way -- and, with
`orchestrate` on, every member a symphony the suite would offer reaches,
resolved through the one role chain, not billed per call by its provider's
word (a play the model starts runs on its initiative, which never spends).
`201
{"data": {…}, "restart_required"}`; `409` when the name exists -- `PUT`
replaces.

### `POST /v1/admin/suites/default`

The twin of `apogee config set-default-suite`: body `{"name"}`, a suite or
`off` for none. `200 {"field": "default_suite", "name", "restart_required"}`,
`name` being `""` for `off`; `400` for a suite that is not configured.

### `GET /v1/admin/suites/{id}`

One entry, `200 {"data": {…}}` in the shape above; `404` when not
configured.

### `PUT /v1/admin/suites/{id}`

Replaces the entry in place, under the same rules as `POST`; a body `name`,
when present, must match the path (`400` otherwise). `200 {"data": {…},
"restart_required"}`; `404` when not configured.

### `DELETE /v1/admin/suites/{id}`

Removes the entry and answers `{"deleted": name}`; `404` when not
configured, `409` while `models.default_suite` names it.

### `PUT /v1/admin/suites/{id}/members`

The twin of `apogee config set-suite`, one member at a time: body `{"role",
"member"}`, the member a backend's name or `{backend, context_size?,
toolset?}`, or `null` to remove it -- the role then falls through to the
global pointers. That member's lines are replaced in place, and every other
line of the entry, its comments included, is left as it was. `200 {"data":
{…}, "restart_required"}`; `404` when the suite is not configured, `400` under
the CLI's rules.

### `PUT /v1/admin/suites/{id}/consult`

The twin of `apogee config set-suite --consultable`/`--consult-cap` (27f):
whom the suite's chat model may consult, and the caps. Body
`{"consultable"?: [role, …] | null, "consult_caps"?: {per_turn?,
brief_tokens?, answer_tokens?} | null}` -- a key left out keeps what the
entry has, `null` clears it, and a cap set to `null` goes back to its
default. The two keys are replaced in place and every other line of the
entry is left as it was. `200 {"data": {…}, "restart_required"}`; `404` when
the suite is not configured, `400` under the CLI's rules -- a member billed
per call among them.

### `PUT /v1/admin/suites/{id}/validate`

The twin of `apogee config set-suite --verifier`/`--validate` (27g): which
seams the suite's verifier checks, and which member checks. Body
`{"verifier"?: role | null, "tool_args"?: bool | null, "extraction"?: bool |
null, "answers"?: "request" | "always" | null}` -- a key left out keeps what
the entry has, `null` puts it back to its default, and with nothing left set
the block is removed (the twin of `--validate off`). The block is replaced in
place and every other line of the entry is left as it was. `200 {"data":
{…}, "restart_required"}`; `404` when the suite is not configured, `400`
under the CLI's rules -- a verifier with no member, or one billed per call,
among them.

### `PUT /v1/admin/suites/{id}/orchestrate`

The twin of `apogee config set-suite --orchestrate on|off` (27t): whether an
`apogee execute` session under the suite offers its chat model the
symphonies as tools. Body `{"orchestrate": true | false}`; `true` writes
`orchestrate: true` and `false` removes the key, in place, every other line
of the entry left as it was. `200 {"data": {…}, "restart_required"}`; `404`
when the suite is not configured, `400` under the CLI's rules -- a member a
symphony reaches that is billed per call (named, with the symphony and its
stage), or a provider that cannot be asked, among them. The member route
above holds a suite that orchestrates to the same rule.

### `POST /v1/admin/knowledge`

Stores a finished record without running the clerk -- the store step of a
review flow, where a client has a draft it has looked at. Body: the record's
fields at the top level (`intent` required; `status` must be canonical;
`decision`, `discipline`, `downstream_link`, `provenance{source,
attribution}`, `supersedes` as the client has them), plus optionally `raw`
(archived beside it), `db` and `retriever` as above. An `id` and `timestamp`
are assigned when absent and kept when present. `201` with the same envelope
as capture; `400` when the record does not validate, or when `db` is a new
collection the config cannot hold (CLI-M46, as capture: nothing stored). It needs no generation
backend: only the embedder, when the retriever resolves to `vector`.

### `GET /v1/admin/datasets`

The datasets under `training/datasets/` -- what `apogee datasets list`
shows: `200 {"object": "list", "data": [{name, path, lines, bytes, shape}]}`,
sorted by name, `shape` one of `chat`, `flat`, `eval`, `mixed`, `empty`,
`unknown`. An absent directory lists as empty.

### `POST /v1/admin/datasets`

The twin of `apogee datasets create`: `{"name", "from"?: "template" |
"sessions" | "empty", "backend"?, "since"?, "until"?, "force"?, "lines"?:
[{...}]}`. `from` defaults to `template` (two documented example lines);
`sessions` mines the server's own persisted chats, one example per completed
exchange, filtered by backend and `YYYY-MM-DD` dates; explicit `lines` (JSON
objects, written one per line) override the source. `201 {name, path,
examples[, sessions, skipped]}`; `400` for a bad `from`, a bad date, a
non-object line, or a name the create rule refuses (CLI-M56: a leading `-`
or `.`, a Windows device name, an `.eval` ending, a `.jsonl` left after the
one dropped, outside letters, digits, `-`, `_` and `.`, over 128 bytes, or
one that could leave the folder -- [training.md](training.md#naming-a-new-dataset)),
its message exactly the CLI's line after `apogee datasets: `, judged before
`from`, any session or file, `force` or not, and never a `409`; `409` for an existing
dataset without `force`.
The file is byte-identical to the CLI's -- the same writer, the same
`role`-before-`content` line shape. *Added 2026-12-06 (63g):* `"person"?`,
`--person`'s twin, names whose chats `sessions` reads -- `owner` or a member
by name -- and a member's are read only once they have turned on `apogee
datasets consent on` themselves (run as them through the command door; it
has no admin twin, since the admin token never consents for a member):
`400` naming that command until they have, `400` for a name nobody has or a
`person` with any other `from`. With no `person`, `sessions` is the owner's
chats alone, whatever members keep on the server.
*Since 61a (2026-12-09):* `sessions` skips a chat marked `/private` and
scrubs both sides of every line before it is written -- known secrets
(the server's own admin token among them) as `[secret]`, key shapes, and
the home, user and host as `~`, `<user>` and `<host>`
([training.md](training.md#the-scrub)) -- exactly as the CLI does.
`datasets export` and `datasets review` have no twin: a CLI-only carve-out
([training.md](training.md#sessions-as-training-data)).

### `POST /v1/admin/datasets/synth`

The twin of `apogee datasets synth`, as an **async job** (`datasets-synth`):
`{"name", "teacher", "kit", "count"?, "topic"?, "temperature"?,
"max_tokens"?, "parallel"?, "force"?}`. Synth is teacher inference, not
training -- the distinction the training track's carve-out rests on -- so it
is exposed here. The teacher is
named explicitly (never resolved from a role), must be served by this plane,
and is never a vendor CLI; an API backend runs `parallel` batches in flight
(default 4), a local one runs one. `202 {"job_id"}`; progress `synthesising
examples {produced, target}`; the result `{name, path, examples, calls,
failed_batches, retries}`. `400` for a missing field, an unknown kit, an
unknown or vendor-CLI teacher, or a name the create rule refuses (CLI-M56,
as `POST /v1/admin/datasets`: the CLI's words, before any job starts);
`409` for an existing dataset without `force`;
`501` with no served backend. A teacher that produces nothing usable fails the
job and writes nothing.

### `GET /v1/admin/datasets/kits`

The training kits installed under `training/kits/` -- the eight bundled ones
and any the user added: `200 {"object": "list", "data": [{name, path,
description, eval_items[, error]}]}`, sorted by name; a kit that does not
parse or validate carries `error` rather than being hidden.

### `GET /v1/admin/datasets/{id}`

One dataset, any listed name the read rule takes: `200 {name, path,
lines, bytes, shape}`, byte for byte what `apogee datasets info <name>
--output-format json` prints; `404` when absent; `400` for a name that
could leave the folder (CLI-M55: empty, `..`, a `/` or a `\`, a NUL, a
Windows root name), its message the CLI's words, `'<name>' is not a dataset
name -- a name, never a path`.

### `DELETE /v1/admin/datasets/{id}`

The twin of `apogee datasets delete`: removes the file, for any listed
name the read rule takes. `200 {"deleted": name}`; `404` when absent;
`400` for a name that could leave the folder, as `GET`.

The literal `synth` and `kits` paths are matched before the `{id}` rows, so
neither is ever read as a dataset name. `datasets prepare` (a server-side
file conversion) and `datasets pull` (a download) are backfills of this
plane, not routes yet.

### `GET /v1/admin/training/status`

The training track's state, read off the filesystem the CLI writes:
`200 {"runs": N, "running": [run ids], "recent_runs": [run summaries],
"versions": [{backend, active_version, kept, total}], "pipelines": N,
"active_pipeline": <id> | null, "latest_pipeline": <pipeline summary> |
null, "cycle_active": bool, "stale_lock": <path> | null, "cycle": {backend,
halted, halt_reason, consecutive_fails, anchor_version, anchor_score,
total_runs} | null, "cycle_error": <reason> | null}`.
`recent_runs` is the newest five, each as `GET /v1/admin/training/runs`
lists a run; `active_pipeline` is the newest pipeline run whose manifest
says `running` and whose lock a live process holds -- since 57g a crashed
run's `running` manifest is not one -- and `latest_pipeline` the newest
whatever its status; `cycle_active` is whether a running `train cycle run`
holds the lock right now -- since 57g false for a lock whose process is
gone, which `stale_lock` (added then) names by its path, `null` otherwise:
`cycle run` refuses such a lock until the person removes it;
`cycle` is the history's headline, `null` until the first cycle has run --
or, since 57h, when the history cannot be read (not JSON, the wrong shape,
a field of the wrong type), and then `cycle_error` is why, naming the file
(`<path>: <reason>`); it is `null` otherwise, so a fresh install has both
`null`. `cycle` never becomes an object with an error inside: a client
reading `cycle.halted` would see a halted loop as not halted. Since 37f `apogee train status --output-format json` prints this body byte
for byte, and `recent_runs`, `latest_pipeline`, `halt_reason` and
`anchor_score` joined it then -- the facts the human status lists of the
runs, the pipelines and the cycle's history (whether a cycle is configured
at all is the config's to say).

**Training control is CLI-only, forever.** `apogee train run|eval|promote|
rollback|setup`, `train pipeline run|resume`, `train regime run` and
`train cycle run|halt|resume` have no route: an expensive GPU job with
live progress is not a control surface a remote client should be able to
start, and a promotion changes what this server chats with. Each is a
documented parity carve-out (there is deliberately no
`POST .../cycle/halt`); what a remote client may
do is read.

### `GET /v1/admin/training/runs`

Every fine-tuning run under `training/runs/` and every pipeline run under
`training/pipelines/`, newest first by start time, each tagged: `200
{"object": "list", "data": [{kind: "run", id, trainer, status, base_model,
dataset, method, final_loss, iterations, started_at[, finished_at,
eval_passed, eval_score]} | {kind: "pipeline", id, spec_name, status,
stages, passed, started_at[, completed_at]}]}` -- `data` is `[]` and never
null. A run's `status` is `running`, `complete`, `failed` or `cancelled`; a
pipeline's `running`, `complete`, `aborted` or `failed`. `?kind=run|pipeline`
keeps one kind; any other value is `400`. Since 55h `apogee train pipeline
status --output-format json` prints the `?kind=pipeline` body byte for byte.

### `GET /v1/admin/training/runs/{id}`

One run's full manifest: `200 {"kind": "run", "run": {run_id, trainer,
base_model, dataset, dataset_hash, method, iters, batch_size, num_layers,
grad_checkpoint, mask_prompt, final_loss, iterations, adapter_dir, status,
started_at[, finished_at, error, eval_results, parent_run,
pipeline_run_id]}}` -- a pipeline's stage run carries the last two;
since 61b a run gated on a protocol suite carries `eval_results.protocol`,
below -- or one
pipeline run's: `200 {"kind": "pipeline", "pipeline": {pipeline_run_id,
spec_name, student, base_model, status, started_at[, completed_at], stages:
[{index, name, run_id, base_model, dataset, adapter_dir, fused_dir, status,
cumulative_score, cumulative_passed[, eval_results]}], spec_ref?}, "holder":
{"pid": N} | null, "spec_ref": <ref> | null, "resume": {stage, index, name,
pipeline, note} | null}` -- since 57g `holder` names the live process
running that pipeline (its lock's holder; a resume is refused while there
is one), `null` when none does. Since 57h `spec_ref` is the `--pipeline`
value the run took (a `training.pipelines` key, or a spec file's absolute
path; `null` for a run written before it and for a cycle pass), and
`resume` is where `train pipeline resume` starts: after the last passed
stage -- `stage` as the text says it (1-based), `index` the manifest's,
`name` -- with `pipeline` the `--pipeline` value that finds the run's spec
in the config now (`null` when none does: the resume would be refused
naming `--pipeline`) and `note` the stages before it that failed their gate
and stay as they are, in the text's words (`stage 1, a, failed its gate and
stays as it is`), or `null`. `resume` is `null` for a complete run, a cycle
pass (`cycle-`; its candidate is the cycle's, and `pipeline resume` refuses
it) and a run with no stage left. `404` when
neither, `400` for an id that is not a plain name, and since 57h `500` --
`the pipeline run is unreadable: <path>: <reason>` -- for a pipeline whose
manifest is there and cannot be read (the list skips it). Since 55h `apogee train
pipeline status <id> --output-format json` prints a pipeline run's body byte for
byte, from the same builder.

**The `protocol` block** (61b, additive: an older manifest has none, and its
`eval_results` read as before). A run gated by the protocol eval
([training.md](training.md#tuning-for-apogee)) carries, under
`eval_results`, beside `passed` (the protocol gate's verdict), `score` (the
share of steps passing every check that applied), `total` (the steps) and an
empty `items`:

```json
"protocol": {
  "suites": [{"suite": "apogee-protocol", "bundled": true, "steps": 48, "all_passed": 40, "share": 0.83,
              "checks": {"offered": {"applied": 26, "passed": 26, "rate": 1.0}, "schema": {...},
                         "decision": {...}, "match": {...}, "no-retry": {...}, "ask": {...}, "clean": {...}}}],
  "base": [ /* the untuned base on the same suites, the same shape */ ],
  "guards": [{"suite": "kit:tool-calling", "score": 0.5, "base": 0.5}],
  "anchor": {"label": "<backend> v1", "share": 0.8, "guards": [...]},
  "improvement": 0.05, "regression_threshold": 0.0,
  "gated": true, "passed": true, "reasons": [],
  "not_sent": [],
  "steps": [{"suite": "mine.protocol", "session": "20261201-100000-ab12", "turn": 2, "step": 1,
             "passed": true, "checks": {"offered": "pass", "match": "n/a", ...}}]
}
```

A step is named by its reference (`session`, `turn`, `step`) and its check
outcomes (`pass`, `fail`, `n/a`), never by its messages or the candidate's
reply: only a step of the bundled suite, which is product text, carries
`got`, the reply cut at 2000 bytes. `anchor` is present only when the target
serves a version scored on the same suites; a check that applied to no step
has a `rate` of 1. No route is added for it.

### `GET /v1/admin/training/versions`

The version ledgers under `training/versions/`: `200 {"object": "list",
"data": [ledger]}`, or with `?backend=<name>` that backend's ledger alone
(`404` when it has none). A ledger is `{backend_name, active_version,
versions: [{version, run_id, gguf_path | mlx_path | adapter_path +
base_sha256, promoted_at[, eval_score, eval_passed, eval_scored_on,
pruned_at, fused_path]}]}` -- a GGUF version names its `gguf_path`, an MLX
one (`train promote --target mlx`) its `mlx_path` directory, and an adapter
version (`train promote --adapter`, 53b) its `adapter_path` -- a GGUF LoRA,
or an mlx-lm adapter directory, registered on the entry's `adapters:` over
its untouched base -- with the `base_sha256` it was pinned to, and, when its
gate scored it on the quantized base the entry serves (53c), where:
`eval_scored_on`, `<base> (<precision>)`; a pruned entry stays as history
with the time retention removed its file.

### `GET /v1/admin/training/cycle`

The continuous cycle's history as `train cycle status` reads it, plus
whether a pass holds the lock now: `200 {backend, anchor_version,
anchor_score, consecutive_fails, total_runs, halted, halt_reason,
sessions_until, runs: [{run_at, source, dataset_rows, pipeline_id, gate:
"pass" | "fail" | "skipped", gate_reason, cycle_score, prev_score,
anchor_score, promoted_version[, note]}], active: bool, stale_lock: <path> |
null}` (and, once a source naming a member has read their chats, 63g,
`sessions_until_of: {<member id>: <started_at>}`, each member's own mark) -- `active` true only while a running process holds the lock, and
since 57g `stale_lock` the path of a lock a dead pass left (`null`
otherwise), which `cycle run` refuses until it is removed, and `recorded`
whether a history has been written. *Revised 2026-12-05 (65a):* before the
first `train cycle run` it is `200` with the same body, empty -- `backend` the
config's `training.cycle.backend` (or `""`), every count `0`, `runs` `[]`,
`recorded: false` -- where it answered `404`; `500` still says a history
that is there and cannot be read. Since 55h `apogee train cycle status
--output-format json` prints this body byte for byte. `cycle run`, `halt` and
`resume` have no route.

### `GET /v1/admin/training/pipelines/{id}/events`

*Added 2026-12-05 (65c).* A pipeline's event log, replayed: the complete lines
of `training/pipelines/<id>/events.jsonl` after `?after=N` (default `0`,
every line), each with `"seq":N` added last to its own bytes, one a line, as
`200` `application/x-ndjson` -- the very lines `apogee train pipeline attach
<id> --after N --output-format stream-json` sends after its first
([machine-mode.md](machine-mode.md#a-pipelines-event-log-and-train-pipeline-attach)).
A pipeline run before its log was kept answers `200` with no lines. `404` names
an unknown pipeline; `400` an id that is no plain run id, an `after` that is
no seq, or one past the log's end, naming its last seq. The replay alone: a
live follow is the network door's, where `train pipeline attach` runs as a
streamed job. A read, so it fits the training slice's "reads only".

### `GET /v1/admin/tasks`

The tasks under `tasks/`, newest first, as `apogee task list` shows them: `200
{"object": "list", "data": [{id, status, interrupted, rounds_used, rounds_budget,
goal}], "total": N}` -- the newest 50, or with `?all=true` every one (any other
value of `all` but `false` is `400`); `total` counts every task, and `data` is
`[]` and never null. Since M32 every row carries `interrupted`, decided by the
same rule as one task's view below, from the same lock: `true` for a task whose
ledger says it is planning or running with no process left to run it, `false`
on every other row. *Revised 2026-12-06 (63e):* from the task slots and each
task's own writer lock, so every running task -- one per slot -- reads
`false`; a waiting task's row adds `queued: true` and `ahead` (its place, or
`null`), written only on such a row. A ledger that cannot be read is left out. The body is byte
for byte what `apogee task list --output-format json` prints.

*Since 63b,* once `people.json` holds members the body adds `members`: every
member's tasks as metadata, `[{"object": "task.meta", id, person, person_name,
status, interrupted, rounds_used, rounds_budget, backend, created_at,
updated_at}]` -- never a goal, plan, check or policy. With no members the body
is as before.

**Task control is CLI-only on this plane** -- the training track's split.
`apogee task run`, `resume`, `halt`, `cancel` and `attach` have no admin
route: the admin bearer plane stays read-only for tasks. Each is a documented
parity carve-out. *Retired for paired devices 2026-11-30 (59e):* a paired
device starts, resumes, halts, cancels and follows a task through the
harness plane -- [the served task](#the-served-task) and `net_attach` -- in
the CLI's own words.

### `GET /v1/admin/tasks/{id}`

One task's view, as `apogee task status <id> --output-format json` prints it,
byte for byte: `200 {id, status, process, interrupted, goal, conversation, folder,
tools, policy: {agent, grants, on_question} | null, rounds_used, rounds_budget,
created_at, updated_at, reason, checks: [{kind, value, description, ran, passed,
detail}], self_report, plan, turns: [{round, kind, outcome, adopted,
checks_passed, self_report, tools, allowed: [{tool, target, by}], denied: [{tool,
target, by}], answered: [{question, by}], tokens, tokens_estimated, started_at,
ended_at}]}`. `status` is the ledger's -- `planning`, `running`, `halted`,
`cancelled`, `done`, `exhausted`, `stalled` or `failed` -- with `process` the
process running it now (`null` otherwise) and `interrupted` true for a task whose
ledger says it is planning or running with no process left to run it (`task
resume` continues it on the host). `checks` are each acceptance check as the
newest completed round left it, and `self_report` that round's (`done`,
`not_done`, `unreported`); a turn's `outcome` is `completed`, `interrupted` or
`in_flight`. **A declared answer is never served:** `policy.on_question` is
`answer` when the task was handed one and an answered question says `by:
"declared"`, never what it said -- `task status` at the host's terminal shows
it. Nor is a path into the private layout: `folder` and a `require_file` check's
`value` are the user's own. `404` when there is no such task, `400` for an id
that is not one, `500` when its ledger cannot be read (the message never names
its path).

*Since 63b,* a member's task answers its `task.meta` view alone (the fields
`GET /v1/admin/tasks` lists under `members`), never its goal, plan or turns.

### `GET /v1/admin/permissions`

What the permission gate does for each destructive native tool — `ask`,
`allow`, or `deny` — as `{"object":"list","data":[{tool, level}]}`: every tool
that declares itself destructive (`write_file`, `edit_file`, `delete_file`,
`run_command`, `write_note`, `delete_note`) at its effective level, `ask` when
the config does not list it, plus any other key the config carries (a
namespaced MCP tool, once the MCP client lands).

Its CLI twin is `apogee config get permissions --output-format json` (62h),
which prints this very body and one newline, from one builder
(`operations::permissions_document`). The CLI reads the file, so its
`drift` is always `[]`: the two agree byte for byte whenever the running
server applies what the file says.

### `PUT /v1/admin/permissions/{id}`

The twin of `apogee config set-permission <tool> <level>`. `{id}` is a tool
name; body `{"level": "ask" | "allow" | "deny"}`. `200 {tool, level,
restart_required}`; `400` on an unknown level or a name that is not a tool
name. Since 62b (2026-12-05) the server applies the level at once: the
answer carries `applied` (`permissions.<tool>`) and `restart_required:
false`, and the listing's `drift` names a level on disk the server does not
yet serve (a hand edit). The
native read-only tools have no level: they never prompt, and
`permissions.read_file` is not a key. A `deny` or `ask` on an MCP tool binds
even when its server marks the tool read-only (57o): `deny` refuses it, `ask`
denies it here. `allow` runs it, as the server's `readOnlyHint` alone runs a
read-only tool the config names no level for.

On a served request nobody can answer a prompt, so `ask` means deny there:
`allow` in the config is the only way a destructive tool runs under `serve`,
and `serve --tools` names each such tool on startup (`-- runs unasked:`).

### `PUT /v1/admin/config/{id}`

The twin of `apogee config set <key> <value>` (52e). `{id}` is one of the
plain scalars the CLI moves — `memory.recall`, `knowledge.auto_capture`,
`ui.markdown`, `ui.thinking_display`, `attachments.graph`,
`tools.search.provider`, `tools.search.url`, `tools.search.results`,
`training.python`, since 64a `update.check` (the update notifier's
switch) and, since 59a, `serve.tls_cert` and `serve.tls_key` (the identity
`serve` presents in place of its self-signed one, read at its next start) — and the
body `{"value": …}`: a string, or a boolean or a whole number, which is the
CLI's text (`false`, `7`). The same transform writes both, so the bytes are
identical: the line replaced in place keeping its comment, else inserted into
its section (and block), else the section appended. `200 {key, value,
restart_required}` — since 62b (2026-12-05) the write reloads the server, and
`restart_required` is `true` only for `serve.tls_cert` and `serve.tls_key`,
which the listener reads when `serve` starts. `400` naming why for a key outside the table — a
secret-shaped key is pointed at `apogee auth add`, a key a typed route owns at
that route's verb — or a value the key does not take; the file is untouched.

Since 62c (2026-12-05) it moves every [stored setting](#stored-settings) of
`serve` too (`serve.bind`, `serve.port`, `serve.allow_remote`, `serve.tls`,
`serve.devices_only`, `serve.openai_door`, `serve.tools`,
`serve.session_ttl`), each read when `serve` starts, so `restart_required` is
`true` after one under a running server (or `held_by_flag` when a flag of its
start holds the key). **A write that widens what the server exposes is
accepted from a loopback peer only** — `serve.allow_remote` `true`, a
non-loopback `serve.bind`, `serve.tls` `off`, `serve.devices_only` `false`,
`serve.openai_door` `true` — judged from the socket's own address as a
literal `api_key` is, never a forwarded header: from any other peer it is
`403 forbidden`, naming what it would expose, and the file is untouched. A
device may close the server down; only the server's own machine opens it up.
A text value arriving here is mended to UTF-8 before it is stored.

### `GET /v1/admin/allowed-hosts`

The websites `fetch_url` reaches without asking — `tools.allowed_hosts`, as
written — as `{"object":"list","data":[{host, valid}]}`. Its CLI read is
`apogee config get tools.allowed_hosts`, one host per line (since M33). `valid` is `false` for
an entry that is not a bare host name (a pasted URL, a pattern): it allows
nothing, and `apogee check` names it. Hosts are compared exactly:
`docs.python.org` admits neither `python.org` nor any other subdomain.

Its JSON twin is `apogee config get tools.allowed_hosts --output-format json`
(62h): this very body and one newline, from one builder
(`operations::allowed_hosts_document`), with `drift` `[]` as the
permissions read has it.

### `PUT /v1/admin/allowed-hosts/{id}`

The twin of `apogee config add-allowed-host <host>`, and the same edit the
permission prompt's `always` answer makes for a website — one transform behind
all three, so the bytes are identical. `{id}` is the host alone; no body.
Idempotent: a host already listed, in any spelling, changes nothing. `200
{host, allowed: true, restart_required}` with the host in its canonical form;
`400` for anything that is not a bare host name. A served run reads the list
once at startup; since 62b (2026-12-05) the write reloads it, so the answer
carries `applied` (`tools.allowed_hosts`) and `restart_required: false`, and
the listing's `drift` names a list on disk the server does not yet serve.

### `DELETE /v1/admin/allowed-hosts/{id}`

The twin of `apogee config delete-allowed-host <host>`, the same transform
behind both, so the bytes are identical. Since CLI-M40 (2026-11-27) `{id}`
names every entry it is written as, or, when it is a host, every spelling of
that host: `*.example.com` removes a pasted pattern `GET` lists as
`valid:false`, and `example.com` removes both `Example.COM.` and
`example.com`, so the host really asks again. `200 {deleted,
restart_required}`: `deleted` is the host in its canonical form, or the entry
as written when it was not a host; as for the write above, the server applies it at once (`applied`,
`restart_required: false`). `404` when no entry answers to `{id}`; `400` for the editor's other
refusals (a list it cannot splice, a `tools:` line holding more than its
key). An entry holding `/` cannot travel in `{id}` (the path is split on it
once decoded): it is removed through the CLI or the apps.

### `GET /v1/admin/auth`

The stored provider credentials as **metadata** — `{"object":"list","data":[{provider, stored_at}]}` — plus
`backends`: for every configured backend that takes a key, its `name`, `type`,
and which `source` currently answers for it (`config`, `store`, `env` with the
`variable`, or `none`). No key is ever in this response; the type it serializes
has no field for one. A store file that cannot be read is reported as an empty
list with a `warning`, never an error. Since 37g `apogee auth list
--output-format json` prints this body byte for byte (one builder,
`operations/credential_views`).

### `PUT /v1/admin/auth/{id}`

The twin of `apogee auth add <provider>`. `{id}` is a provider **type** with
API billing — `anthropic`, `openai`, or `google` — and the key travels in the
body only: `{"key": "sk-…"}`. `200` with the slot's metadata. Served to
**loopback peers only**: `403` (`type: forbidden`) from any other address,
whatever the bind, judged from the connection's own peer and never from a
forwarded header. A vendor-CLI type (`claude-cli`, `codex-cli`, `gemini-cli`,
`ollama-cli`) is `400` with the principle — those CLIs authenticate themselves,
and Apogee never stores, reads or proxies their credentials.

The stored key is used by every backend of that type that has no `api_key` of
its own in `config.json`; a configured `api_key` (literal or `${ENV}`) still
wins, and the ambient `ANTHROPIC_API_KEY` / `OPENAI_API_KEY` /
`GEMINI_API_KEY` (then `GOOGLE_API_KEY`) is the last resort. Backends read
their key when they are built, so a stored key reaches a running server after a
restart.

### `DELETE /v1/admin/auth/{id}`

The twin of `apogee auth clear <provider>`. `200 {"cleared": "<provider>"}`;
`404` when nothing was stored for it. It accepts no secret and mints none, so
the bearer alone gates it.

### `GET /v1/admin/devices`

The twin of `apogee devices list --json` (59a): `{"object":"list","data":[{"object":"device","name","kind","paired_at","last_seen"}, …]}`,
views only — no token and no hash, which the view has no field for — and a
`warning` when the registry cannot be read (it then admits nobody). Since 59f
it lists the paired apps too, `kind` `app`, each with its `device` and
`scope` (and `requested_scope` when it asked for one). Since 62g each device
row carries `admin` (whether its owner marked it to administer through
[the command door](#the-command-door)) and, when marked, `admin_since`; an
app's row has neither, since an app never administers. The mark is made
only by `apogee devices admin NAME on|off` at the server's Mac: it has no
twin here, so nothing reachable by a token sets it.

Since 62h the document carries a top-level `pending` array beside `data`,
never mixed into it: the pairings of both kinds, each the view
[`GET /v1/admin/pairings`](#get-v1adminpairings) lists. A reader counting
`data` counts paired rows, as it did. `apogee devices list
--output-format json` prints this body and one newline (`--json` is its
alias).

### `POST /v1/admin/devices/revoke`

The twin of `apogee devices revoke NAME`. Body: `{"name": "…"}`, case
ignored — in the body, never the path, so no request log line carries a
device's name. `200 {"object":"device.revoked","name":"…"}`; the device's
token opens nothing from its next request. `404` for a name no device has.
A pairing code is never minted here: `devices pair` is CLI-only. Since 59f a
device takes the apps recorded on it, named in `"apps": […]`.

### `GET /v1/admin/apps`

The twin of `apogee apps list --json` (59f): `{"object":"list","data":[{"object":"app","name","kind":"app","device","scope":{"backends","collections","tools","commands","tasks"},"requested_scope"?,"paired_at","last_seen"}, …]}`,
views only, as the device listing is. Since 62h each app also carries
`requested` (the scope its exchange asked for, or `null`) and `asks_for`
(the part of `requested` not already approved, in the scope's shape; empty
lists when nothing more is asked), beside `requested_scope`, kept for older
readers; and the document carries `pending`, the app-kind pairings.

### `POST /v1/admin/apps/scope`

The twin of `apogee apps scope NAME --allow …/--deny …/--grant-requested`,
the same edit through the same function. Body: `{"name": "…", "allow":
["KIND:NAME"], "deny": ["KIND:NAME"], "grant_requested": false}` -- a name in
the body, never the path, as the device routes take it. `200` with the app's
view; `400` for an item that is malformed or reaches past the config (`cannot
grant backend:x -- the config has no backend named 'x'`); `404` for a name no
app has. It applies at the app's next request.

### `POST /v1/admin/apps/revoke`

The twin of `apogee apps revoke NAME`. Body: `{"name": "…"}`. `200
{"object":"app.revoked","name":"…"}`; `404` for a name no app has. `apps
pair` is CLI-only, as `devices pair` is: an app's scope is approved on the
server's own terminal.

### `POST /v1/admin/devices/rename`

The twin of `apogee devices rename NAME NEW` (62h). Body: `{"name": "…",
"new_name": "…"}` -- both names in the body, never the path, as every name
on these routes travels. `200` with the device's view plus `renamed_from`,
`changed` (`false` when the name was already the new one) and `apps` (the
apps recorded on it, whose `device` now names it). The token is unchanged
and the rename applies at the device's next request; its old name is kept
as a former one, so a session or task it started stays its own. `404` for a
name no device has; `400` for an app's name (naming `apps rename`) or a name
that cannot be one (empty, or `this machine`, which `--on` reads); `409`
(`type` `conflict`) for a name another row holds now or held before, naming
the holder.

### `POST /v1/admin/apps/rename`

The twin of `apogee apps rename NAME NEW` (62h): as the device rename, for
an app, with the app's view; its token and scope are unchanged. A device's
name is refused `400`, naming `devices rename`.

### `GET /v1/admin/people`

The twin of `apogee people list --output-format json` (63a):
`{"object":"list","data":[{"object":"person","id","name","owner","preset","edited","access","keeps","added_at","devices","apps","kept","preset_adds"?}, …]}`
-- the owner first (`id` `owner`, `owner` `true`, `access` and `preset`
`null`, no `kept`), then each member; `devices` and `apps` are names, never a
token or a hash; `kept` (63f) is `{"notes", "collections",
"collections_bytes"}`, what the member keeps of their own as counts and a
size; `preset_adds` is what the member's preset would add today, for an
access not edited. A `warning` when the file cannot be read.

### `POST /v1/admin/people`

The twin of `apogee people add`. Body: `{"name": "…", "preset"?:
"full|family|limited", "allow"?: ["KIND:NAME"], "deny"?: ["KIND:NAME"]}`.
`200` with the person's view plus `words` (the access in plain words) and
`disk` (the sentence `people add` prints); `400` for an unknown preset, a
malformed item, an access a member may never hold, or `owner`; `409`
(`conflict`) for a name taken. It mints no credential. `"dry_run": true`
(63h; a boolean, else `400`) answers `people add --dry-run --json`'s body,
the person it would add with `"dry_run": true`, and writes nothing.

### `PATCH /v1/admin/people/{id}`

The twin of `apogee people rename` and `people access`: `{id}` is the
person's name (case ignored), or `owner` for a rename. Body: `{"name"?: NEW,
"preset"?: …, "allow"?: […], "deny"?: […]}`, each optional -- a rename first,
then the access change, each validated as the CLI's. `200` with the view;
`404` for no such person; `400`; `409` for a new name taken. `"dry_run":
true` (63h) answers `people access --dry-run --json`'s body -- the view as
the change would leave it, `words`, `changed` and `"dry_run": true` --
writing nothing; beside a `name` (a rename) it is refused `400`.

### `DELETE /v1/admin/people/{id}`

The twin of `apogee people remove NAME --yes`. `200
{"object":"person.removed","name","id","revoked":[…]}` -- the devices, then
the apps, it revoked; their tokens open nothing from their next request.
`404` for no such person; `400` for `owner`, who is never removed.

### `GET /v1/admin/pairings`

The twin of `apogee devices pending --output-format json` (62h):
`{"object":"list","data":[{"object":"pairing","id","kind","name","on","scope","created","expires","attempts_left","state","paired_as"}, …]}`.
`id` is 8 random hex characters, not derived from the code; `state` is
`waiting`, `redeemed`, `cancelled`, `expired` or `burned`; a redeemed row
names what it paired in `paired_as`. A row that has ended is kept until its
original expiry, so a window that opened a pairing sees how it ended. Views
only: a pairing row has no field for its code, its QR secret or either's
hash. No route mints a code: `devices pair` and `apps pair` are CLI-only.

### `DELETE /v1/admin/pairings`

The twin of `apogee devices pending cancel --all` (62h): cancels every
waiting pairing. `200 {"object":"list","data":[…]}`, the rows it cancelled
(none is fine).

### `DELETE /v1/admin/pairings/{id}`

The twin of `apogee devices pending cancel ID` (62h). The id is neither a
secret nor a name, so it travels in the path. `200` with the pairing's view,
`state` `cancelled`; the exchange then refuses its code exactly as it
refuses one never minted. `404` for no such id; `409` (`type` `conflict`)
for a pairing already redeemed (naming `devices revoke NAME` or `apps
revoke NAME`) or already ended.

### `GET /v1/admin/events`

One server-wide stream of lifecycle events — distinct from a chat request's
`apogee_events` meta-frames — as named Server-Sent Events, with a `: heartbeat`
comment every 25 seconds:

```
event: session.created
data: {"type":"session.created","time":"2026-09-13T10:04:11Z","data":{"session_id":"…","model":"…"}}
```

| Event | Fires when | `data` |
|---|---|---|
| `session.created` | a server-side session is minted | `session_id`, `model`, `caller` (the minter; 62e) |
| `session.evicted` | a session leaves memory | `session_id`, `model`, `turns`, `reason` (`ttl` or `deleted`), `caller` (the minter; 62e) |
| `model.load.started` / `model.load.completed` | a local model loads | `backend`, `model` |
| `agent.run.started` / `agent.run.completed` | a chat turn begins / ends | `model`, `tools`, `stream`, `session_id`, `caller` / `model`, `ok`, `caller`, `usage` (62e) |
| `admin.job.started` / `progress` / `completed` / `failed` / `cancelled` | an async admin job moves | `job_id`, `kind`, plus the job's own fields; `caller` who started it (62e) |
| `server.reloaded` | a reload ran (62b) -- applied, refused or changing nothing | `trigger`, `applied`, `needs_restart`, `held_by_flag` (field names), `refused` (bool) |

Delivery is advisory: a client that falls 256 events behind drops the next one
rather than stalling the server.

*Since 62e (2026-12-05)* `caller` is `{kind, name, address}` -- `kind` one of
`device`, `app`, `admin`, `anonymous`; `name` the credential's name or `null`;
`address` the socket's peer or `null` -- and `usage` is `{prompt_tokens,
completion_tokens, estimated}`, `estimated` true when the backend reported no
counts and the server's estimate stands in. Both are additive; every earlier
field is unchanged. `model.load.*` carries no `caller`: a load is started
below the request that needed it and does not know it.

### `GET /v1/admin/jobs`

Every async job this process has run, newest first:
`{id, kind, status, message?, result?, error?, started, finished?}` with
`status` one of `running`, `succeeded`, `failed`, `cancelled`.

### `GET /v1/admin/jobs/{id}`

One job. `404` when unknown.

### `DELETE /v1/admin/jobs/{id}`

Cancels a running job and returns its record. A cancelled job stays cancelled:
a worker that dies afterwards cannot turn it into `failed`. Idempotent on a
finished job; `404` when unknown.

The job kinds are `graph-build` (`POST /v1/admin/graph/{id}/build`),
`graph-communities` (`POST /v1/admin/graph/{id}/communities`) and
`datasets-synth` (`POST /v1/admin/datasets/synth`); a server-local
ingest and a model pull arrive with the routes that own them -- and with the
ingest route, `"graph": true` on its body to chain the covering graph's build
after a successful ingest, the twin of `apogee embed ingest --graph`.

## What this server does not do

- **The inference plane does not authenticate** unless `--devices-only` puts
  it behind the device gate (59a). It stays open for OpenAI-client
  compatibility; the bind policy is the guard, and a deployment puts its own
  access control in front. The admin plane takes its bearer, the harness plane
  a paired device's.
- **It does not answer a page from another site.** No CORS headers, no origin
  allow-list; a loopback server without `--allow-remote` answers only
  requests addressed to it by a loopback name
  ([Browsers and DNS rebinding](#browsers-and-dns-rebinding)).
- ~~**It does not terminate TLS.**~~ *Revised 2026-11-29 (59a):* a
  non-loopback bind speaks TLS by default, with a pinned self-signed or a
  supplied certificate ([TLS and the pin](#tls-and-the-pin)). Until then it
  served plain HTTP behind a reverse proxy that terminated TLS, and `--tls
  off` keeps exactly that shape (started with `--allow-remote`:
  [Browsers and DNS rebinding](#browsers-and-dns-rebinding)) — with the
  harness plane not mounted on such a bind.
- **It does not mint a pairing code over HTTP.** A code appears only on the
  server's own terminal (`apogee devices pair`, and since 59f `apogee apps
  pair`) or to a local front end over pipes.
- **It does not let an app approve its own scope.** *Since 59f (2026-11-30)*
  an app's scope is approved on the server's own terminal; what the app asks
  for at its exchange is recorded and never applied, and no consent page is
  served over the network. A scope never reaches past the config.
- **It does not serve subscription backends.** A vendor-CLI entry is refused by
  type, with a 400 that says why. The refusal is about credentials, not
  runtimes: a local `mlx` entry is served like a `llamacpp` one, its driver a
  child of the server over pipes that holds no socket.
- **It does not answer a permission prompt on the inference plane.** A
  served request has nobody to ask, so `ask` is deny there. *Since 59b
  (2026-11-29)* a paired device's [machine session](#get-v1harnessmachine)
  is the door for that: its cards are answered on the device.
- **It does not reimplement a command for the network.** *Since 59d
  (2026-11-30)* a paired device runs the command itself through
  [the command door](#the-command-door), a child of `serve`'s own binary --
  the training precedent's verbs among them, as jobs, through that door
  alone; the admin plane still has no route that runs one.
- **It does not tie a task to a connection.** *Since 59e (2026-11-30)* a
  task a paired device starts runs in `serve`'s own process until it ends,
  the device there or not, and is followed from its log with `net_attach`;
  there are no push notifications.
- ~~**It does not run tools the client defines.**~~ *Revised 2026-12-05
  (60c):* **it never runs a client's tools; it hands their calls back.** A
  request's `tools` are offered in OpenAI's function-calling shape, and the
  model's calls to them come back as `tool_calls` with `finish_reason:
  "tool_calls"` for the client to run ([Client tools](#client-tools)). Until
  then a request with `tools` was refused. What the door cannot honor --
  `functions`, a forced `tool_choice` -- is still refused, never ignored.
- **It does not ignore a field it was asked to honor.** *Since 59h
  (2026-11-30)* `response_format` is honored (`json_schema`, `json_object`), a
  no-op (`text`), or refused with a 400 -- until then it was silently
  ignored, every type answering `200` with prose. Other standard fields it
  does not name (`n`, `stop`, `seed`, …) are still ignored.
- ~~**It does not state a version.**~~ *Revised 2026-12-08 (60d):* the HTTP
  door is versioned by the same schema date as the machine mode: the
  capability document a paired caller reads at
  [`GET /v1/harness/capabilities`](#get-v1harnesscapabilities) carries
  `protocol_version` and `schema`, and within `protocol_version` 1 the door
  grows only by addition. The promise, in plain words for app builders, is
  [apps.md → The compatibility promise](apps.md#12-the-compatibility-promise).
