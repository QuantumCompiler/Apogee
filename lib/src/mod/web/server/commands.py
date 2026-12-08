"""The command table: the only argv the server ever runs, after the one binary
the mod handed it, with no shell.

A row is added only by the item that needs it, with its argv test (3a's
ticket); a row never takes a free-form string except the question after `--`.
Each argv mirrors the mod's own (src/business/commands/plan.ts, pane.ts,
status.ts), so the browser runs what the pane runs.
"""
import json
import re
import subprocess
import threading
import time

from state import utc_now

#: A name or id: never a leading dash (so never a flag), at most 128 characters.
NAME = re.compile(r'[A-Za-z0-9_][A-Za-z0-9._:@/-]{0,127}')
#: What str.splitlines breaks at, and NUL: a question is one line.
BREAKS = frozenset('\x00\n\r\x0b\x0c\x1c\x1d\x1e\x85  ')
QUESTION_LIMIT = 1000

#: A read's bound (the hung binary's end), and how much of its stderr is kept.
READ_SECONDS = 30
STDERR_LIMIT = 64 * 1024
#: How many of a job's lines each stream keeps for /api/jobs, and how many ended jobs are kept.
TAIL_LINES = 200
KEPT_JOBS = 20


def is_name(value):
    return isinstance(value, str) and NAME.fullmatch(value) is not None


def is_question(value):
    return (isinstance(value, str) and 0 < len(value) <= QUESTION_LIMIT
            and not any(c in BREAKS for c in value))


class Row(object):
    """One row: its argv after the binary, built from its checked parameters."""

    def __init__(self, name, kind, argv, params=None):
        self.name = name
        self.kind = kind  # 'json', 'text', 'html' or 'action'
        self._argv = argv
        self.params = params or {}

    def argv(self, given):
        """The argv for `given` (each parameter once), or a refusal's words."""
        if sorted(given) != sorted(self.params):
            wanted = ', '.join(sorted(self.params)) or 'no parameter'
            return None, '%s takes %s' % (self.name, wanted)
        for key, check in self.params.items():
            if not check(given[key]):
                return None, '%s: %s is not one %s takes' % (self.name, key, 'question' if check is is_question else 'name')
        return self._argv(given), None


def _fixed(*words):
    return lambda given: list(words)


READS = {row.name: row for row in [
    Row('version', 'text', _fixed('version')),
    Row('roles', 'json', _fixed('models', 'status', '--output-format', 'json')),
    Row('models', 'json', _fixed('models', 'list', '--output-format', 'json')),
    Row('training', 'json', _fixed('train', 'status', '--output-format', 'json')),
    Row('ledger', 'json', _fixed('train', 'versions', '--output-format', 'json')),
    Row('graphs', 'json', _fixed('graph', 'list', '--output-format', 'json')),
    Row('knowledge', 'json', _fixed('knowledge', 'list', '--output-format', 'json')),
    Row('pipeline', 'json', lambda p: ['train', 'pipeline', 'status', p['id'], '--output-format', 'json'], {'id': is_name}),
    Row('graph-report', 'json', lambda p: ['graph', 'report', '--graph', p['graph'], '--output-format', 'json'],
        {'graph': is_name}),
    Row('graph-stats', 'json', lambda p: ['graph', 'stats', p['graph'], '--output-format', 'json'], {'graph': is_name}),
    Row('graph-html', 'html', lambda p: ['graph', 'export', 'html', '--graph', p['graph'], '-o', '-'], {'graph': is_name}),
    Row('knowledge-query', 'json',
        lambda p: ['knowledge', 'query', '--top-k', '5', '--rerank', 'off', '--output-format', 'json', '--', p['question']],
        {'question': is_question}),
]}

ACTIONS = {row.name: row for row in [
    Row('promote', 'action', lambda p: ['train', 'promote', p['run'], '--as', p['backend']], {'run': is_name, 'backend': is_name}),
    Row('rollback', 'action', lambda p: ['train', 'rollback', p['backend']], {'backend': is_name}),
]}

#: The release whose promote and rollback answer in JSON (the CLI's 65d): a binary
#: at it or past it runs the action rows with `--output-format json`; an older one
#: (or one whose release its version line does not say) runs the text form, and
#: the page reads the ledger again either way (3c). The 2b precedent:
#: plan.ts's GRAPH_AND_KNOWLEDGE_READS_SINCE.
JSON_ACTIONS_SINCE = (0, 2, 4)

#: What the training watch runs (3c): the active pipeline's stream, replayed from
#: its log and followed while it runs (the CLI's 65c). Read-only; never a job.
WATCHES = {row.name: row for row in [
    Row('attach', 'stream', lambda p: ['train', 'pipeline', 'attach', p['id'], '--output-format', 'stream-json'],
        {'id': is_name}),
]}

_RELEASE = re.compile(r'apogee (\d+)\.(\d+)\.(\d+)(?:\s|$)')


def version_of(line):
    """The release `(major, minor, patch)` a `version` report's first line names, or None."""
    found = _RELEASE.match(line) if isinstance(line, str) else None
    return None if found is None else tuple(int(part) for part in found.groups())


def action_argv(row, given, version_line):
    """An action row's argv for `given`, with `--output-format json` for a binary
    at JSON_ACTIONS_SINCE or past it; or `(None, refusal)`."""
    argv, refusal = row.argv(given)
    if argv is None:
        return None, refusal
    release = version_of(version_line)
    if release is not None and release >= JSON_ACTIONS_SINCE:
        argv = argv + ['--output-format', 'json']
    return argv, None


def _quoted(word):
    # plan.ts's `quoted`: a word quoted for a POSIX shell where it must be.
    if re.fullmatch(r'[A-Za-z0-9_./:@%+=,-]+', word):
        return word
    return "'" + word.replace("'", "'\\''") + "'"


def shown_command(path, argv):
    """The command as the person would type it in a shell (plan.ts's `shownCommand`)."""
    return ' '.join(_quoted(word) for word in [path] + list(argv))


def _text(data):
    return data.decode('utf-8', 'replace')


def _bounded(data):
    """stderr's last STDERR_LIMIT bytes, mended to UTF-8 (the end says why)."""
    return _text(data[-STDERR_LIMIT:])


def run_read(binary, row, argv, timeout=READ_SECONDS):
    """One read: `(status, answer)`, the answer `/api/read/<name>`'s document.

    The document is parsed whatever the exit status (the mod's rule); `null`
    when the output is not JSON. A read that does not end within `timeout` is
    killed and answered 504; one that cannot start, 502."""
    began = time.monotonic()
    answer = {'name': row.name, 'command': shown_command(binary, argv), 'exit_code': None, 'document': None,
              'text': None, 'stderr': '', 'ms': 0, 'at': utc_now()}
    try:
        ran = subprocess.run([binary] + argv, stdin=subprocess.DEVNULL, stdout=subprocess.PIPE, stderr=subprocess.PIPE,
                             timeout=timeout, shell=False)
    except subprocess.TimeoutExpired as expired:
        answer['ms'] = int((time.monotonic() - began) * 1000)
        answer['stderr'] = _bounded(expired.stderr or b'')
        answer['error'] = '%s did not answer within %s s' % (row.name, _seconds(timeout))
        return 504, answer
    except OSError as error:
        answer['ms'] = int((time.monotonic() - began) * 1000)
        answer['error'] = 'could not run %s: %s' % (row.name, error.strerror or error)
        return 502, answer
    answer['ms'] = int((time.monotonic() - began) * 1000)
    answer['exit_code'] = ran.returncode
    answer['stderr'] = _bounded(ran.stderr)
    if row.kind == 'json':
        try:
            answer['document'] = json.loads(_text(ran.stdout))
        except ValueError:
            answer['document'] = None
    else:
        answer['text'] = _text(ran.stdout)
    return 200, answer


def _seconds(value):
    return ('%g' % value)


class Jobs(object):
    """The actions run: one at a time, each a child read line by line, its
    lines and end published, its tails kept for /api/jobs."""

    def __init__(self, binary, publish, log, on_end=None):
        self.binary = binary
        self.publish = publish
        self.log = log
        self.on_end = on_end or (lambda: None)
        self.lock = threading.Lock()
        self.jobs = []
        self.counter = 0

    def running(self):
        with self.lock:
            return [job for job in self.jobs if job['state'] == 'running']

    def listing(self):
        with self.lock:
            return [self._public(job) for job in self.jobs]

    @staticmethod
    def _public(job):
        shown = {key: value for key, value in job.items() if not key.startswith('_')}
        shown['stdout'] = '\n'.join(job['_stdout'])
        shown['stderr'] = '\n'.join(job['_stderr'])
        return shown

    def start(self, row, argv):
        """`(job id, None)`, or `(None, the running job's command)` when one runs."""
        with self.lock:
            busy = [job for job in self.jobs if job['state'] == 'running']
            if busy:
                return None, busy[0]['command']
            self.counter += 1
            job = {'id': 'job-%d' % self.counter, 'name': row.name, 'command': shown_command(self.binary, argv),
                   'state': 'running', 'exit_code': None, 'started_at': utc_now(), 'ended_at': None,
                   '_stdout': [], '_stderr': []}
            try:
                child = subprocess.Popen([self.binary] + argv, stdin=subprocess.DEVNULL, stdout=subprocess.PIPE,
                                         stderr=subprocess.PIPE, shell=False)
            except OSError as error:
                child = None
                job.update(state='ended', ended_at=utc_now())
                job['_stderr'].append('could not run %s: %s' % (row.name, error.strerror or error))
            self.jobs.append(job)
            self._trim()
        # Told outside the lock: what hears it reads the jobs again.
        if child is None:
            self.on_end()
            self.log('job %s could not start: %s' % (job['id'], row.name))
            self.publish('job', {'job': job['id'], 'kind': 'ended', 'exit_code': None})
            return job['id'], None
        self.log('job %s started: %s' % (job['id'], row.name))
        self.publish('job', {'job': job['id'], 'kind': 'started', 'name': row.name, 'command': job['command']})
        readers = [threading.Thread(target=self._read, args=(job, child.stdout, 'stdout')),
                   threading.Thread(target=self._read, args=(job, child.stderr, 'stderr'))]
        for reader in readers:
            reader.daemon = True
            reader.start()
        waiter = threading.Thread(target=self._wait, args=(job, child, readers))
        waiter.daemon = True
        waiter.start()
        return job['id'], None

    def _read(self, job, stream, name):
        for raw in iter(stream.readline, b''):
            line = _text(raw).rstrip('\r\n')
            with self.lock:
                kept = job['_' + name]
                kept.append(line)
                del kept[:-TAIL_LINES]
            self.publish('job', {'job': job['id'], 'kind': 'line', 'stream': name, 'line': line})
        stream.close()

    def _wait(self, job, child, readers):
        code = child.wait()
        for reader in readers:
            reader.join()
        with self.lock:
            job.update(state='ended', exit_code=code, ended_at=utc_now())
        self.on_end()
        self.log('job %s ended: %s, exit %d' % (job['id'], job['name'], code))
        self.publish('job', {'job': job['id'], 'kind': 'ended', 'exit_code': code})

    def _trim(self):
        ended = [job for job in self.jobs if job['state'] == 'ended']
        for job in ended[:max(0, len(ended) - KEPT_JOBS)]:
            self.jobs.remove(job)
