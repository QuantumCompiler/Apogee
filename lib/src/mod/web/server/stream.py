"""The one decoder of the CLI's stream-json lines (machine-mode.md, "A run as
a stream" and "A pipeline's event log"): `job`, `notice`, `stage`,
`iteration`, `document`, `error` and `train pipeline attach`'s
`pipeline_attached`, with each line's `seq` where the log numbered it.

Tolerant, as every read of the mod is: a line that is no JSON object, or an
event of a type not known here (a cycle's `pass`, anything added later), is
passed over (None); a known event keeps only its known fields, and a field of
the wrong type is left out, never guessed. Used for `train pipeline attach`
now (training.py) and for a run the server holds later: one parser.
"""
import json

#: Each known event's fields and their kinds: 'text', 'number', 'flag' or 'object'.
EVENTS = {
    'job': {'verb': 'text', 'protocol_version': 'number', 'schema': 'text'},
    'notice': {'text': 'text'},
    'stage': {'index': 'number', 'count': 'number', 'label': 'text', 'state': 'text', 'pipeline_run_id': 'text',
              'run_id': 'text', 'cumulative_score': 'number'},
    'iteration': {'iteration': 'number', 'iterations': 'number', 'loss': 'number', 'lr': 'number',
                  'throughput': 'number', 'stage': 'number'},
    'document': {'document': 'object'},
    'error': {'message': 'text'},
    'pipeline_attached': {'pipeline_id': 'text', 'after': 'number', 'status': 'text', 'live': 'flag',
                          'logged': 'flag', 'last_seq': 'number', 'pipeline': 'object'},
}
#: What every logged line may carry: its place in the log.
COMMON = {'seq': 'number'}


def _is(kind, value):
    if kind == 'text':
        return isinstance(value, str)
    if kind == 'number':
        return isinstance(value, (int, float)) and not isinstance(value, bool)
    if kind == 'flag':
        return isinstance(value, bool)
    return isinstance(value, dict)


def decode(line):
    """One line (bytes or text, no newline) as `{type, ...}`, or None."""
    if isinstance(line, bytes):
        line = line.decode('utf-8', 'replace')
    try:
        raw = json.loads(line)
    except ValueError:
        return None
    if not isinstance(raw, dict):
        return None
    kind = raw.get('type')
    fields = EVENTS.get(kind) if isinstance(kind, str) else None
    if fields is None:
        return None
    event = {'type': kind}
    for table in (fields, COMMON):
        for name, of in table.items():
            if name in raw and _is(of, raw[name]):
                event[name] = raw[name]
    return event


class Lines(object):
    """Bytes in, whole lines out: a torn last line is held until its newline
    (a line is whole only once written whole, the log's own rule)."""

    def __init__(self):
        self._held = b''

    def feed(self, data):
        """The lines `data` completes, without their line ends; empty lines dropped."""
        self._held += data
        *whole, self._held = self._held.split(b'\n')
        return [line.rstrip(b'\r') for line in whole if line.rstrip(b'\r')]

    def held(self):
        return self._held
