"""A stand-in `apogee` for the web server's tests (never the real binary).

`support.fake_binary` copies this file into a test's temp folder as an
executable named `apogee`, its first line naming the Python that runs the
tests. Beside the copy, `apogee.json` says how it answers (written by the
test) and `apogee.log` gets one JSON line per run: the argv after the
binary's path. Every answer is recorded-shaped: the documents the CLI prints
for an empty store (the branch build's, 2026-12-07), small enough to read.

The configuration (`apogee.json`), every key optional:

- `version`: the `version` report's lines (default: `apogee 0.2.3 (fake,
  2026-12-05)` and `channel: dev`).
- `answers`: by the argv's words joined with spaces, or a prefix of them
  (the longest wins), `{"stdout", "stderr", "exit", "sleep"}`. An answer
  that is a list is a sequence: the key's first run answers its first item,
  the next its second, and the last item answers every run after (3c).
- An answer's `tail` (3c, a stand-in for `train pipeline attach`): the path
  of a file the test appends lines to; each whole line is written to stdout
  as it appears, until a `document` line was written or `tail_seconds` (10)
  passed.
"""
import json
import os
import sys
import time

HERE = os.path.abspath(sys.argv[0])
CONFIG = HERE + '.json'
LOG = HERE + '.log'

DOCUMENTS = {
    'models status': {'object': 'models.status', 'fields': [{'field': 'default', 'value': 'clerk'}], 'roles': {}},
    'models list': {'object': 'list', 'data': []},
    'train status': {
        'active_pipeline': None, 'cycle': None, 'cycle_active': False, 'cycle_error': None,
        'latest_pipeline': None, 'pipelines': 0, 'recent_runs': [], 'running': [], 'runs': 0,
        'stale_lock': None, 'versions': [],
    },
    'train versions': {'object': 'list', 'data': []},
    'graph list': {'object': 'list', 'data': []},
    'knowledge list': {'object': 'list', 'db': 'knowledge', 'data': []},
    'train pipeline status': {'object': 'train.pipeline', 'id': 'p1', 'status': 'complete', 'stages': []},
    'graph report': {'object': 'graph.report', 'graph': 'g', 'sections': []},
    'graph stats': {'object': 'graph.stats', 'graph': 'g', 'nodes': 0, 'edges': 0},
    'knowledge query': {'object': 'list', 'data': []},
}
TEXTS = {
    'graph export html': '<!doctype html><title>graph</title><p>the graph</p>\n',
    'train promote': '[promote] registered the run as the next version\n',
    'train rollback': '[rollback] the backend runs its previous version\n',
}


def configured():
    try:
        with open(CONFIG) as file:
            return json.load(file)
    except (OSError, ValueError):
        return {}


def default_answer(words):
    for size in (3, 2):
        key = ' '.join(words[:size])
        if key in DOCUMENTS:
            return {'stdout': json.dumps(DOCUMENTS[key]) + '\n'}
        if key in TEXTS:
            return {'stdout': TEXTS[key]}
    return {'stdout': '', 'stderr': 'apogee: no such command (the fake)\n', 'exit': 2}


def counted(key):
    """How many runs of `key` came before this one (counted in `<binary>.counts`)."""
    path = HERE + '.counts'
    try:
        with open(path) as file:
            counts = json.load(file)
    except (OSError, ValueError):
        counts = {}
    seen = counts.get(key, 0)
    counts[key] = seen + 1
    with open(path, 'w') as file:
        json.dump(counts, file)
    return seen


def tail(path, seconds):
    """`path`'s whole lines to stdout as they are written, until a document line."""
    end = time.monotonic() + seconds
    held = b''
    offset = 0
    while time.monotonic() < end:
        try:
            with open(path, 'rb') as file:
                file.seek(offset)
                data = file.read()
        except OSError:
            data = b''
        offset += len(data)
        held += data
        *whole, held = held.split(b'\n')
        for line in whole:
            sys.stdout.buffer.write(line + b'\n')
            sys.stdout.flush()
            if b'"type":"document"' in line.replace(b' ', b''):
                return
        time.sleep(0.02)


def main():
    words = sys.argv[1:]
    with open(LOG, 'a') as log:
        log.write(json.dumps(words) + '\n')
    config = configured()
    if words == ['version']:
        lines = config.get('version', ['apogee 0.2.3 (fake, 2026-12-05)', 'channel: dev'])
        sys.stdout.write(''.join(line + '\n' for line in lines))
        return config.get('version_exit', 0)
    answers = config.get('answers', {})
    answer = None
    for size in range(len(words), 0, -1):
        key = ' '.join(words[:size])
        if key in answers:
            answer = answers[key]
            if isinstance(answer, list):
                answer = answer[min(counted(key), len(answer) - 1)] if answer else {}
            break
    if answer is None:
        answer = default_answer(words)
    if answer.get('tail'):
        tail(answer['tail'], answer.get('tail_seconds', 10))
    if answer.get('sleep'):
        time.sleep(answer['sleep'])
    for line in answer.get('lines', []):
        sys.stdout.write(line + '\n')
        sys.stdout.flush()
        time.sleep(answer.get('line_sleep', 0))
    sys.stdout.write(answer.get('stdout', ''))
    sys.stderr.write(answer.get('stderr', ''))
    return answer.get('exit', 0)


if __name__ == '__main__':
    sys.exit(main())
