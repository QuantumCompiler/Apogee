---
name: apogee
description: Use when the person asks about their own material that Apogee holds on this machine -- the documents, notes and decisions they indexed with it, how code in a project they built a graph of connects (what matches, how two things are linked, what one is and what touches it), or which local models they have and where those stand -- or when a bounded side task could go to one of their local models, or a graph or collection they listed for refresh has gone stale. Apogee's MCP server, apogee, answers these from the person's own setup.
---

# Apogee

Apogee is the person's local AI harness: their models, and the material they have indexed with it, on this machine. This plugin registers its MCP server, `apogee`, with Apogee's knowledge profile: Apogee's own reads, without the file and git tools Claude Code already has.

When the server connects it introduces itself. Its introduction says what this setup holds as the server started (each collection with its size and embedder, each graph with its kind and size, how many decision records there are, the local models it may run) and which of its tools answers what. That introduction is the inventory: read it there, since the server composes it fresh at each start, and this skill never repeats it.

## When to reach for it

For the person's own material, never in place of Claude Code's own tools: reading, searching and editing files, and git, stay with Claude Code.

- Questions about the documents and decisions they indexed with Apogee: `search_documents` searches their collections, `knowledge_query` their decision records.
- How code in a project they built a graph of connects: `graph_query` finds what matches, `graph_path` how two things are linked, `graph_explain` what one is and what touches it.
- What local models they have and where those stand: `models_status`.
- What exists now, beyond what the server said when it started: `list_collections`, `list_graphs`, `knowledge_list`.

## Only where the server offers them

The server lists these only where the person's Apogee config offers them, so a session may have none of them. If one is not among the server's tools, it is not offered here: say so, rather than reaching for it another way.

- A bounded side task for a local model, such as a summary, a draft or a classification that need not be Claude's own: `complete`. Each call runs on one of the person's local models, within the bound its description states.
- A graph or collection the person listed for refresh, once it has gone stale (after edits to the code a graph describes, say): `graph_update` re-parses a listed code graph's source trees, with no model; `collection_refresh` re-ingests the files a listed collection records, through its local embedder. Each takes the listed name alone, never a path.

## Using them

- Each tool belongs to the `apogee` server. Find it by its name among the session's tools; where tools are deferred, tool search finds it by that name.
- Each read answers with what its Apogee command prints. Quote what it says rather than guessing past it.
- A read that answers with a reason, such as Apogee not being set up here or nothing being indexed yet, is the answer: `check` says what is missing.
