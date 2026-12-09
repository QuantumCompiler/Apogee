"""What the web server's tests share: the server's modules on the path, a fake
`apogee` in a temp folder, a server run in this process on loopback, plain
HTTP requests (a raw socket where http.client would add a header), an
`/events` reader, and `main.py` run as the mod runs it.

Hermetic: every folder is a `tempfile.mkdtemp` (HOME and APOGEE_HOME
included), every socket is on 127.0.0.1, and every wait has a deadline.
"""
import http.client
import json
import os
import shutil
import signal
import socket
import stat
import subprocess
import sys
import tempfile
import threading
import time
import unittest

TESTS = os.path.dirname(os.path.abspath(__file__))
WEB = os.path.dirname(TESTS)
SERVER = os.path.join(WEB, 'server')
STATIC = os.path.join(WEB, 'static')
MAIN = os.path.join(SERVER, 'main.py')
if SERVER not in sys.path:
    sys.path.insert(0, SERVER)

#: How long any one wait in these tests may take before it fails.
DEADLINE = 10.0


def eventually(check, deadline=DEADLINE, every=0.05, what='the condition'):
    """`check()`'s first truthy answer, polled until the deadline; fails after it."""
    end = time.monotonic() + deadline
    while True:
        answer = check()
        if answer:
            return answer
        if time.monotonic() > end:
            raise AssertionError('%s did not hold within %.1f s' % (what, deadline))
        time.sleep(every)


class Scratch(object):
    """A temp folder for one test: a home, an Apogee home and the data folder."""

    def __init__(self):
        self.folder = os.path.realpath(tempfile.mkdtemp(prefix='apogee-web-'))
        self.home = os.path.join(self.folder, 'home')
        self.data = os.path.join(self.folder, 'data')
        os.makedirs(self.home)

    def env(self, **extra):
        env = {
            'HOME': self.home,
            'APOGEE_HOME': os.path.join(self.home, '.apogee-dev'),
            'APOGEE_NO_UPDATE_CHECK': '1',
            'PATH': '/usr/bin:/bin',
            'TMPDIR': self.folder,
        }
        env.update(extra)
        return env

    def remove(self):
        shutil.rmtree(self.folder, ignore_errors=True)


class FakeBinary(object):
    """fake_apogee.py copied to `<folder>/<name>`, executable, run by this Python."""

    def __init__(self, folder, name='apogee', config=None):
        self.path = os.path.join(folder, name)
        with open(os.path.join(TESTS, 'fake_apogee.py')) as source:
            body = source.read()
        with open(self.path, 'w') as out:
            # One argument after the interpreter: Linux hands everything after it to
            # Python as a single word, so `-E -s` would be refused there (exit 2).
            out.write('#!' + sys.executable + ' -Es\n' + body)
        os.chmod(self.path, stat.S_IRWXU)
        self.configure(config or {})

    def configure(self, config):
        with open(self.path + '.json', 'w') as out:
            json.dump(config, out)

    def runs(self):
        """Each run's argv after the binary's path, in order."""
        try:
            with open(self.path + '.log') as log:
                return [json.loads(line) for line in log if line.strip()]
        except OSError:
            return []

    def forget(self):
        for suffix in ('.log', '.counts'):
            try:
                os.remove(self.path + suffix)
            except OSError:
                pass


class Answer(object):
    def __init__(self, status, headers, body):
        self.status = status
        self.headers = headers
        self.body = body

    def header(self, name):
        values = self.all(name)
        return values[0] if values else None

    def all(self, name):
        return [value for key, value in self.headers if key.lower() == name.lower()]

    def json(self):
        return json.loads(self.body.decode('utf-8'))

    def __repr__(self):
        return 'Answer(%d, %r)' % (self.status, self.body[:300])


HOST = object()


def request(port, method, path, headers=(), body=None, host=HOST):
    """One request to 127.0.0.1:`port`. `host` HOST sends `127.0.0.1:<port>`,
    None sends no Host, and anything else (text or bytes) is sent as given."""
    connection = http.client.HTTPConnection('127.0.0.1', port, timeout=DEADLINE)
    try:
        connection.putrequest(method, path, skip_host=True, skip_accept_encoding=True)
        if host is HOST:
            connection.putheader('Host', '127.0.0.1:%d' % port)
        elif host is not None:
            connection.putheader('Host', host)
        for name, value in headers:
            connection.putheader(name, value)
        if body is not None:
            data = body if isinstance(body, bytes) else json.dumps(body).encode('utf-8')
            connection.putheader('Content-Type', 'application/json')
            connection.putheader('Content-Length', str(len(data)))
            connection.endheaders(data)
        else:
            connection.endheaders()
        answer = connection.getresponse()
        return Answer(answer.status, answer.getheaders(), answer.read())
    finally:
        connection.close()


def raw_request(port, data):
    """`data` written to the server as is; the status and body it answered."""
    with socket.create_connection(('127.0.0.1', port), timeout=DEADLINE) as conn:
        conn.sendall(data)
        received = b''
        while True:
            piece = conn.recv(65536)
            if not piece:
                break
            received += piece
    head, _, body = received.partition(b'\r\n\r\n')
    status = int(head.split(b' ')[1])
    return status, body


class EventStream(object):
    """An `/events` stream, read event by event with a deadline."""

    def __init__(self, port, cookie):
        self.sock = socket.create_connection(('127.0.0.1', port), timeout=DEADLINE)
        self.sock.sendall(('GET /events HTTP/1.1\r\nHost: 127.0.0.1:%d\r\nCookie: %s\r\n'
                           'Accept: text/event-stream\r\n\r\n' % (port, cookie)).encode('ascii'))
        self.buffer = b''
        head = self._until(b'\r\n\r\n')
        self.status = int(head.split(b' ')[1])
        self.head = head.decode('latin-1')

    def _until(self, mark):
        while mark not in self.buffer:
            piece = self.sock.recv(65536)
            if not piece:
                raise AssertionError('the stream ended before %r' % mark)
            self.buffer += piece
        found, _, self.buffer = self.buffer.partition(mark)
        return found

    def next(self, deadline=DEADLINE):
        """The next event as (name, data), skipping comments."""
        self.sock.settimeout(deadline)
        while True:
            block = self._until(b'\n\n').decode('utf-8')
            name, data = None, []
            for line in block.split('\n'):
                if line.startswith('event: '):
                    name = line[len('event: '):]
                elif line.startswith('data: '):
                    data.append(line[len('data: '):])
            if name is not None:
                return name, json.loads('\n'.join(data))

    def next_raw_block(self, deadline=DEADLINE):
        self.sock.settimeout(deadline)
        return self._until(b'\n\n').decode('utf-8')

    def close(self):
        try:
            self.sock.close()
        except OSError:
            pass


class InProcess(object):
    """The server run in this process, on a thread: `httpd.make_server` with a
    fake binary. `opened()` exchanges the token for the cookie."""

    def __init__(self, test, config=None, version_line='apogee 0.2.3 (fake, 2026-12-05)', **options):
        import httpd
        self.scratch = Scratch()
        test.addCleanup(self.scratch.remove)
        self.fake = FakeBinary(self.scratch.folder, config=config)
        os.makedirs(self.scratch.data)
        self.server = httpd.make_server(
            binary=self.fake.path, channel='dev', version_line=version_line,
            data=self.scratch.data, static_root=STATIC, **options)
        self.port = self.server.server_address[1]
        self.app = self.server.app
        self.thread = threading.Thread(target=self.server.serve_forever, kwargs={'poll_interval': 0.05})
        self.thread.daemon = True
        self.thread.start()
        test.addCleanup(self.stop)
        self.fake.forget()

    def stop(self):
        self.server.shutdown()
        self.server.close()
        self.thread.join(DEADLINE)

    @property
    def cookie_name(self):
        return 'apogee_web_%d' % self.port

    def opened(self):
        """The cookie the token is exchanged for, as a Cookie header's value."""
        answer = request(self.port, 'GET', '/open?token=' + self.app.token)
        assert answer.status == 303, answer
        cookie = answer.header('Set-Cookie').split(';')[0]
        return cookie

    def api(self, method, path, body=None, cookie=None):
        cookie = cookie or self.opened()
        return request(self.port, method, path, headers=[('Cookie', cookie), ('X-Apogee-Web', '1')], body=body)


def run_main(args, env, timeout=30):
    """`python3 -E -s web/server/main.py <args>`, as the mod runs it."""
    return subprocess.run([sys.executable, '-E', '-s', MAIN] + list(args), env=env, stdin=subprocess.DEVNULL,
                          stdout=subprocess.PIPE, stderr=subprocess.PIPE, timeout=timeout,
                          universal_newlines=True)


def pid_running(pid):
    try:
        os.kill(pid, 0)
    except ProcessLookupError:
        return False
    except PermissionError:
        return True
    return True


def end_server(data, env):
    """A test's cleanup: `stop`, then SIGKILL whatever pid the state still names."""
    try:
        run_main(['stop', '--data', data], env, timeout=15)
    except subprocess.TimeoutExpired:
        pass
    try:
        with open(os.path.join(data, 'web.json')) as file:
            pid = json.load(file).get('pid')
        if isinstance(pid, int) and pid > 1 and pid_running(pid):
            os.kill(pid, signal.SIGKILL)
    except (OSError, ValueError):
        pass


class TestCase(unittest.TestCase):
    maxDiff = None
