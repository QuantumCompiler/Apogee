"""`start`, `stop` and `status`: the server's life, kept in its state file.

One server per data folder (the mod's, per channel), reused by every session
and outliving Claude Code: `start` detaches it (fork, setsid, fork), since
nothing the mod spawns outlives the module. It stops itself when no
`/events` stream has been open for `--idle-seconds` (counted from its start
until a first tab connects), never while a job runs, and on SIGTERM or
SIGINT; either way it removes its state file.
"""
import argparse
import fcntl
import json
import os
import select
import signal
import subprocess
import sys
import threading
import time

import state

HERE = os.path.dirname(os.path.abspath(__file__))
STATIC = os.path.join(os.path.dirname(HERE), 'static')

#: How long `<binary> version` may take, and how long `start` waits for its server.
VERSION_SECONDS = 10
READY_SECONDS = 10
#: How long `stop` waits for the server to end.
STOP_SECONDS = 5


class Usage(Exception):
    pass


class Parser(argparse.ArgumentParser):
    def error(self, message):
        self.print_usage(sys.stderr)
        sys.stderr.write('web: %s\n' % message)
        sys.exit(2)


def _seconds(text):
    value = float(text)
    if value <= 0:
        raise argparse.ArgumentTypeError('must be more than 0')
    return value


def parser():
    top = Parser(prog='main.py', description="The Apogee mod's web server, on 127.0.0.1.")
    verbs = top.add_subparsers(dest='verb', parser_class=Parser)
    verbs.required = True
    start = verbs.add_parser('start', help='start the server, or reuse the one running')
    start.add_argument('--binary', required=True, help='the apogee binary the mod found')
    start.add_argument('--channel', required=True, choices=['release', 'dev'])
    start.add_argument('--data', required=True, help="the mod's data folder (CLAUDE_PLUGIN_DATA)")
    start.add_argument('--idle-seconds', type=_seconds, default=1800.0)
    start.add_argument('--heartbeat-seconds', type=_seconds, default=10.0)
    start.add_argument('--keepalive-seconds', type=_seconds, default=15.0, help=argparse.SUPPRESS)
    start.add_argument('--foreground', action='store_true', help='serve in this process (tests, development)')
    for name in ('stop', 'status'):
        verb = verbs.add_parser(name, help='%s the server' % ('end' if name == 'stop' else 'say'))
        verb.add_argument('--data', required=True)
    return top


def say(words):
    sys.stderr.write('web: %s\n' % words)


def print_line(document):
    sys.stdout.write(json.dumps(document, sort_keys=True) + '\n')
    sys.stdout.flush()


def main(argv):
    args = parser().parse_args(argv)
    if args.verb == 'start':
        return start(args)
    if args.verb == 'stop':
        return stop(args)
    return status(args)


# --- the binary --------------------------------------------------------------

def verify(binary, channel):
    """`(version line, None)`, or `(None, why it is refused)`: `<binary> version`
    must answer `apogee ...` first, and a `channel:` line, when it says one,
    must be `channel` (dev never drives production: discovery.ts's rule)."""
    try:
        ran = subprocess.run([binary, 'version'], stdin=subprocess.DEVNULL, stdout=subprocess.PIPE,
                             stderr=subprocess.PIPE, timeout=VERSION_SECONDS)
    except subprocess.TimeoutExpired:
        return None, '`%s version` did not answer within %d s' % (binary, VERSION_SECONDS)
    except OSError as error:
        return None, 'could not run `%s version`: %s' % (binary, error.strerror or error)
    if ran.returncode != 0:
        said = ran.stderr.decode('utf-8', 'replace').strip().splitlines()
        return None, '`%s version` exited with status %d%s' % (binary, ran.returncode, (': ' + said[-1]) if said else '')
    lines = [line.strip() for line in ran.stdout.decode('utf-8', 'replace').splitlines()]
    first = lines[0] if lines else ''
    words = first.split()
    if len(words) < 2 or words[0] != 'apogee':
        return None, '`%s version` printed "%s", not Apogee\'s version line' % (binary, first)
    said = [line[len('channel: '):] for line in lines if line.startswith('channel: ')]
    if said and said[0] != '' and said[0] != channel:
        return None, '%s says channel: %s, not the %s channel the server was asked to drive' % (binary, said[0], channel)
    return first, None


# --- start -------------------------------------------------------------------

def _locked(data):
    descriptor = os.open(os.path.join(data, 'web.lock'), os.O_RDWR | os.O_CREAT, 0o600)
    fcntl.flock(descriptor, fcntl.LOCK_EX)
    return descriptor


def start(args):
    if not hasattr(os, 'fork') or not hasattr(os, 'setsid'):
        say('the browser UI needs macOS or Linux')
        return 1
    binary = os.path.abspath(os.path.expanduser(args.binary))
    data = os.path.abspath(os.path.expanduser(args.data))
    version_line, refusal = verify(binary, args.channel)
    if refusal is not None:
        say(refusal)
        return 4
    try:
        os.makedirs(data, mode=0o700, exist_ok=True)
        lock = _locked(data)
    except OSError as error:
        say('could not use the data folder %s: %s' % (data, error.strerror or error))
        return 1
    try:
        current = state.read(data)
        if current is not None:
            if state.is_alive(current):
                ran = current.get('binary') or {}
                if ran.get('path') == binary and ran.get('channel') == args.channel:
                    shown = state.public(current)
                    shown['reused'] = True
                    print_line(shown)
                    return 0
                say('a web server for %s (%s) is running: stop it first (main.py stop --data %s)'
                    % (ran.get('path'), ran.get('channel'), data))
                return 5
            state.remove(data)
        config = {'binary': binary, 'channel': args.channel, 'version_line': version_line, 'data': data,
                  'idle_seconds': args.idle_seconds, 'heartbeat_seconds': args.heartbeat_seconds,
                  'keepalive_seconds': args.keepalive_seconds}
        if args.foreground:
            return serve(config, lambda: _foreground_ready(data, lock))
        return _detach(config, data, lock)
    finally:
        os.close(lock)


def _foreground_ready(data, lock):
    shown = state.public(state.read(data) or {})
    shown['reused'] = False
    print_line(shown)
    fcntl.flock(lock, fcntl.LOCK_UN)


def _detach(config, data, lock):
    """The double fork: the server in a session of its own, its streams
    /dev/null, the launcher waiting for its word through a pipe."""
    sys.stdout.flush()
    sys.stderr.flush()
    read_end, write_end = os.pipe()
    child = os.fork()
    if child == 0:
        code = 1
        try:
            os.close(read_end)
            os.close(lock)
            os.setsid()
            if os.fork() != 0:
                os._exit(0)
            os.chdir('/')
            os.umask(0o077)
            null = os.open(os.devnull, os.O_RDWR)
            for descriptor in (0, 1, 2):
                os.dup2(null, descriptor)
            if null > 2:
                os.close(null)
            # Whatever else the launcher had open (the mod's pipes) is not the server's.
            top = min(os.sysconf('SC_OPEN_MAX') if hasattr(os, 'sysconf') else 4096, 65536)
            os.closerange(3, write_end)
            os.closerange(write_end + 1, max(top, write_end + 1))

            def ready():
                os.write(write_end, b'ready\n')
                os.close(write_end)

            try:
                code = serve(config, ready)
            except BaseException as error:  # said to the launcher, when it still listens
                try:
                    os.write(write_end, ('error: %s\n' % error).encode('utf-8', 'replace'))
                except OSError:
                    pass
        finally:
            os._exit(code)
    os.close(write_end)
    os.waitpid(child, 0)
    word = b''
    deadline = time.monotonic() + READY_SECONDS
    while not word.endswith(b'\n'):
        left = deadline - time.monotonic()
        if left <= 0 or not select.select([read_end], [], [], left)[0]:
            break
        piece = os.read(read_end, 4096)
        if not piece:
            break
        word += piece
    os.close(read_end)
    word = word.decode('utf-8', 'replace').strip()
    if word != 'ready':
        say('the server did not start within %d s%s' % (READY_SECONDS, (': ' + word[len('error: '):]) if word else ''))
        return 1
    shown = state.public(state.read(data) or {})
    shown['reused'] = False
    print_line(shown)
    return 0


# --- the server's life -------------------------------------------------------

class Lifetime(object):
    """The idle count: from the start, and again from the moment the last tab
    closed or a job ended; held off while a tab is open or a job runs."""

    def __init__(self, idle_seconds, clock, tabs, jobs):
        self.idle_seconds = idle_seconds
        self.clock = clock
        self.tabs = tabs
        self.jobs = jobs
        self.idle_since = clock()

    def touch(self):
        self.idle_since = self.clock()

    def idle_expired(self):
        now = self.clock()
        if self.tabs() > 0 or self.jobs() > 0:
            self.idle_since = None
            return False
        if self.idle_since is None:
            self.idle_since = now
            return False
        return now - self.idle_since >= self.idle_seconds


def _whole(seconds):
    return int(seconds) if seconds == int(seconds) else seconds


def serve(config, ready):
    """Serves until stopped (SIGTERM, SIGINT, the idle stop); 0 once the state is removed."""
    import httpd

    os.umask(0o077)
    data = config['data']
    server = httpd.make_server(binary=config['binary'], channel=config['channel'],
                               version_line=config['version_line'], data=data, static_root=STATIC,
                               idle_seconds=_whole(config['idle_seconds']),
                               keepalive_seconds=config['keepalive_seconds'])
    app = server.app
    life = Lifetime(config['idle_seconds'], time.monotonic, app.broker.tabs, app.running_jobs)
    pid = os.getpid()
    writing = threading.Lock()
    stopping = threading.Event()

    def write_state():
        with writing:
            if not stopping.is_set():
                state.write(data, app.state())

    def changed():
        life.touch()
        write_state()

    app.jobs.on_end = changed
    app.broker.on_change = changed

    def stop_serving(*_):
        threading.Thread(target=server.shutdown, daemon=True).start()

    signal.signal(signal.SIGTERM, stop_serving)
    signal.signal(signal.SIGINT, stop_serving)

    write_state()
    app.log('started: pid %d on 127.0.0.1:%d, driving %s (%s)' % (pid, app.port, config['binary'], config['channel']))

    def tick():
        beat = config['heartbeat_seconds']
        next_beat = time.monotonic() + beat
        while not stopping.wait(min(0.25, beat)):
            if time.monotonic() >= next_beat:
                app.heartbeat_at = state.utc_now()
                write_state()
                next_beat = time.monotonic() + beat
            if life.idle_expired():
                app.log('idle: no tab for %g s, stopping' % config['idle_seconds'])
                stop_serving()
                return

    ticker = threading.Thread(target=tick, daemon=True)
    ticker.start()
    ready()
    try:
        server.serve_forever(poll_interval=0.25)
    finally:
        with writing:
            stopping.set()
            state.remove_if_mine(data, pid)
        app.log('stopped: pid %d' % pid)
        server.close()
    return 0


# --- stop and status ---------------------------------------------------------

def stop(args):
    data = os.path.abspath(os.path.expanduser(args.data))
    if not os.path.isdir(data):
        print('no web server was running')
        return 0
    lock = _locked(data)
    try:
        current = state.read(data)
        if current is None:
            print('no web server was running')
            return 0
        if not state.is_alive(current):
            state.remove(data)
            print('no web server was running (its stale state was removed)')
            return 0
        pid = current['pid']
        try:
            os.kill(pid, signal.SIGTERM)
        except ProcessLookupError:
            pass
        deadline = time.monotonic() + STOP_SECONDS
        while state.pid_running(pid) and time.monotonic() < deadline:
            time.sleep(0.05)
        if state.pid_running(pid):
            say('the web server (pid %d) did not stop within %d s' % (pid, STOP_SECONDS))
            return 1
        state.remove_if_mine(data, pid)
        print('the web server stopped (pid %d)' % pid)
        return 0
    finally:
        os.close(lock)


def status(args):
    data = os.path.abspath(os.path.expanduser(args.data))
    current = state.read(data)
    if current is None:
        print_line({'alive': False})
        return 0
    shown = state.public(current)
    shown['alive'] = state.is_alive(current)
    print_line(shown)
    return 0
