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
  (the longest wins), `{"stdout", "stderr", "exit", "sleep"}`.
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
            break
    if answer is None:
        answer = default_answer(words)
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
