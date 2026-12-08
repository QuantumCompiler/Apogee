"""The HTTP side: a ThreadingHTTPServer on ("127.0.0.1", 0) and its handler --
the gate, the cookie, the header, the routes and the security headers.

Named httpd.py, not http.py: main.py's folder is the first entry of
sys.path, where an http.py would stand in for the standard library's http.

Every request, in order:

1. The gate (gate.py, the CLI's Host and Origin rules): 403 and the CLI's
   words, before anything else.
2. GET and POST only: anything else is 405, and no `Access-Control-*`
   header is ever sent, so no cross-site preflight is granted.
3. `GET /open?token=<t>`: the launch token, from the 0600 state file,
   exchanged for the session cookie by a 303 to `/`.
4. Every other path needs the cookie `apogee_web_<port>` (its value the
   session secret, never the token); without it, 403 saying to open it from
   Claude.
5. Every `/api/` request needs `X-Apogee-Web: 1`, which a page on another
   site cannot send without a preflight; `/events` (an EventSource, which
   sets no header) is a read-only GET that runs nothing.
6. `GET /graph/<name>` (3e; a frame sets no header either): the
   `graph-html` row's page, under GRAPH_HEADERS' policy in place of the
   page's -- sandboxed to scripts with an opaque origin, so its inline
   script runs and reaches no cookie, no `/api/` and nothing else, and
   framed only by the page.
"""
import hmac
import json
import logging
import logging.handlers
import os
import secrets
import socketserver
import sys
import threading
import time
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
from urllib.parse import parse_qs, unquote

import commands
import gate
import state as state_file
import training
from events import Broker
from state import utc_now

SECURITY_HEADERS = [
    ('Content-Security-Policy', "default-src 'none'; script-src 'self'; style-src 'self'; img-src 'self' data:; "
                                "connect-src 'self'; frame-src 'self'; frame-ancestors 'none'; base-uri 'none'; "
                                "form-action 'none'"),
    ('X-Content-Type-Options', 'nosniff'),
    ('Referrer-Policy', 'no-referrer'),
    ('Cache-Control', 'no-store'),
]

#: The embedded graph's headers (3e): the CLI's exported page runs its own
#: inline script and style, so it gets a policy of its own -- in a sandbox
#: with scripts alone (no allow-same-origin: an opaque origin, which sends no
#: cookie and reads nothing of the page's), reaching nothing (the export has
#: no URL to allow), and framed only by the page.
GRAPH_HEADERS = [
    ('Content-Security-Policy', "sandbox allow-scripts; default-src 'none'; script-src 'unsafe-inline'; "
                                "style-src 'unsafe-inline'; img-src data:; connect-src 'none'; frame-ancestors 'self'; "
                                "base-uri 'none'; form-action 'none'"),
] + SECURITY_HEADERS[1:]

#: The exits with which the binary's parser refuses words it lacks (the mod's REFUSED_WORDS_EXIT_CODES).
REFUSED_WORDS_EXIT_CODES = (106, 109)

OPEN_IT = 'open it from Claude: /apogee web'
CLOSED_PAGE = ('<!doctype html>\n<html lang="en"><head><meta charset="utf-8"><title>Apogee</title></head>\n'
               '<body><p>This page is not open here. To see Apogee, ' + OPEN_IT + '</p></body></html>\n').encode('utf-8')

#: A plan id lives this long, and is used once.
PLAN_SECONDS = 120
#: The most of a POST body the server reads.
BODY_LIMIT = 16 * 1024
#: The log's size before it is rotated, once.
LOG_BYTES = 1024 * 1024

TYPES = {
    '.html': 'text/html; charset=utf-8', '.js': 'text/javascript; charset=utf-8', '.css': 'text/css; charset=utf-8',
    '.json': 'application/json', '.svg': 'image/svg+xml', '.png': 'image/png', '.ico': 'image/x-icon',
    '.woff2': 'font/woff2', '.txt': 'text/plain; charset=utf-8',
}


class App(object):
    """What the server knows and keeps: its binary, its secrets, its plans,
    jobs and streams."""

    def __init__(self, binary, channel, version_line, data, static_root, idle_seconds, clock, read_timeout,
                 keepalive_seconds, log, watch_seconds=5.0):
        self.binary = binary
        self.channel = channel
        self.version_line = version_line
        self.data = data
        self.static_root = os.path.realpath(static_root)
        self.idle_seconds = idle_seconds
        self.clock = clock
        self.read_timeout = read_timeout
        self.log = log
        self.port = 0
        # The launch token goes only to the 0600 state file; the session secret
        # only into the cookie. Each is drawn afresh by every server.
        self.token = secrets.token_urlsafe(32)
        self.session = secrets.token_urlsafe(32)
        self.started_at = utc_now()
        self.heartbeat_at = self.started_at
        self.broker = Broker(keepalive_seconds)
        self.jobs = commands.Jobs(binary, self.broker.publish, log)
        # The training watch (3c): runs only while a tab holds /events.
        self.watch = training.Watch(binary, self.broker, log, interval=watch_seconds, read_timeout=read_timeout)
        self.plans = {}
        self.plans_lock = threading.Lock()

    def running_jobs(self):
        return len(self.jobs.running())

    def state(self):
        """The state file's fields (the token among them)."""
        return {
            'shape': state_file.SHAPE,
            'host': '127.0.0.1',
            'port': self.port,
            'token': self.token,
            'pid': os.getpid(),
            'binary': {'path': self.binary, 'channel': self.channel, 'version': self.version_line},
            'python': {'path': sys.executable, 'version': '%d.%d.%d' % sys.version_info[:3]},
            'started_at': self.started_at,
            'heartbeat_at': self.heartbeat_at,
            'tabs': self.broker.tabs(),
            'jobs': self.running_jobs(),
            'idle_stop_seconds': self.idle_seconds,
        }

    def plan(self, row, argv):
        plan_id = secrets.token_urlsafe(16)
        now = self.clock()
        with self.plans_lock:
            for old in [key for key, held in self.plans.items() if now - held['at'] > PLAN_SECONDS]:
                del self.plans[old]
            self.plans[plan_id] = {'row': row, 'argv': argv, 'at': now}
        return plan_id

    def run(self, plan_id):
        """`(200, {"job"})`, or `(409, {"error"})`: no such plan, a used or
        expired one, or an action already running."""
        with self.plans_lock:
            held = self.plans.get(plan_id)
            if held is None:
                return 409, {'error': 'no such plan: plan the action first (a plan runs once)'}
            if self.clock() - held['at'] > PLAN_SECONDS:
                del self.plans[plan_id]
                return 409, {'error': 'the plan is older than %d s: plan the action again' % PLAN_SECONDS}
            job, busy = self.jobs.start(held['row'], held['argv'])
            if job is None:
                return 409, {'error': 'an action is running: %s' % busy}
            del self.plans[plan_id]
        return 200, {'job': job}


class Server(ThreadingHTTPServer):
    daemon_threads = True

    def server_bind(self):
        # HTTPServer's own asks the resolver for a name (getfqdn), which can
        # take seconds; the server's name is its address.
        socketserver.TCPServer.server_bind(self)
        self.server_name, self.server_port = self.server_address[:2]

    def close(self):
        """The watch stopped, every stream ended, the socket closed, the log let go."""
        self.app.watch.stop()
        self.app.broker.close()
        self.server_close()
        for handler in list(self.logger.handlers):
            handler.close()
            self.logger.removeHandler(handler)


class Handler(BaseHTTPRequestHandler):
    error_content_type = 'application/json'

    def version_string(self):
        return 'apogee-web'

    def log_message(self, format, *args):
        # The request line can hold the launch token (/open?token=...): never logged.
        pass

    #: This answer's security headers: the page's, or the graph route's in their place.
    security_headers = SECURITY_HEADERS

    def end_headers(self):
        for name, value in self.security_headers:
            self.send_header(name, value)
        BaseHTTPRequestHandler.end_headers(self)

    def send_error(self, code, message=None, explain=None):
        # http.server's own refusals (a malformed request line, an unknown method), as JSON.
        self.close_connection = True
        self._json(code, {'error': message or 'the request could not be read'})

    # --- answering ---------------------------------------------------------

    @property
    def app(self):
        return self.server.app

    def _send(self, code, body, content_type, extra=()):
        self.send_response(code)
        self.send_header('Content-Type', content_type)
        self.send_header('Content-Length', str(len(body)))
        for name, value in extra:
            self.send_header(name, value)
        self.end_headers()
        if self.command != 'HEAD':
            self.wfile.write(body)

    def _json(self, code, document, extra=()):
        self._send(code, (json.dumps(document, sort_keys=True) + '\n').encode('utf-8'), 'application/json', extra)

    # --- the methods -------------------------------------------------------

    def do_GET(self):
        self._handle()

    def do_POST(self):
        self._handle()

    def do_HEAD(self):
        self._handle()

    do_OPTIONS = do_PUT = do_DELETE = do_PATCH = do_TRACE = do_CONNECT = do_HEAD

    def _handle(self):
        refusal = gate.request_refusal(self.headers.get_all('Host') or [], self.headers.get_all('Origin') or [])
        if refusal:
            self.app.log('refused: ' + refusal)
            return self._json(403, {'error': refusal})
        if self.command not in ('GET', 'POST'):
            return self._json(405, {'error': '%s is not a method this server answers' % self.command},
                              [('Allow', 'GET, POST')])
        path, _, query = self.path.partition('?')
        if path == '/open' and self.command == 'GET':
            return self._open(query)
        if not self._has_session():
            self.app.log('refused: no session (%s)' % gate.echo(path))
            if path.startswith('/api/') or path == '/events':
                return self._json(403, {'error': 'request refused: no session -- ' + OPEN_IT})
            return self._send(403, CLOSED_PAGE, TYPES['.html'])
        if path == '/events' and self.command == 'GET':
            return self._events()
        if path.startswith('/api/'):
            if self.headers.get_all('X-Apogee-Web') != ['1']:
                self.app.log('refused: an API request without its header')
                return self._json(403, {'error': 'request refused: an API request carries the header X-Apogee-Web: 1'})
            return self._api(path[len('/api/'):], query)
        if path.startswith('/graph/') and self.command == 'GET':
            return self._graph(path[len('/graph/'):])
        if self.command == 'GET':
            return self._static(path)
        return self._json(404, {'error': 'no such page'})

    def _has_session(self):
        name = 'apogee_web_%d' % self.app.port
        wanted = self.app.session.encode('ascii')
        for header in self.headers.get_all('Cookie') or []:
            for part in header.split(';'):
                key, equals, value = part.strip().partition('=')
                if equals and key == name and hmac.compare_digest(value.encode('latin-1', 'replace'), wanted):
                    return True
        return False

    def _open(self, query):
        given = parse_qs(query, keep_blank_values=True)
        tokens = given.get('token', [])
        if (list(given) == ['token'] and len(tokens) == 1
                and hmac.compare_digest(tokens[0].encode('utf-8', 'replace'), self.app.token.encode('ascii'))):
            self.app.log('opened: a session cookie set')
            cookie = 'apogee_web_%d=%s; HttpOnly; SameSite=Strict; Path=/' % (self.app.port, self.app.session)
            return self._send(303, b'', TYPES['.txt'], [('Location', '/'), ('Set-Cookie', cookie)])
        self.app.log('refused: a link with the wrong token')
        return self._send(403, CLOSED_PAGE, TYPES['.html'])

    def _events(self):
        self.send_response(200)
        self.send_header('Content-Type', 'text/event-stream')
        self.send_header('X-Accel-Buffering', 'no')
        self.end_headers()
        self.close_connection = True

        def write(frame):
            self.wfile.write(frame)
            self.wfile.flush()

        self.app.broker.serve(write, state_file.public(self.app.state()))

    def _static(self, path):
        relative = 'index.html' if path == '/' else path[1:]
        parts = relative.split('/')
        if any(part in ('', '.', '..') or part.startswith('.') for part in parts):
            return self._json(404, {'error': 'no such page'})
        full = os.path.realpath(os.path.join(self.app.static_root, *parts))
        if not full.startswith(self.app.static_root + os.sep) or not os.path.isfile(full):
            return self._json(404, {'error': 'no such page'})
        with open(full, 'rb') as file:
            body = file.read()
        return self._send(200, body, TYPES.get(os.path.splitext(full)[1], 'application/octet-stream'))

    def _graph(self, quoted):
        """The `graph-html` row's page for one graph, under GRAPH_HEADERS; or why
        not, as plain text under the same policy (the frame shows it)."""
        name = unquote(quoted, errors='replace')  # a bad escape becomes U+FFFD, which no name holds
        row = commands.READS['graph-html']
        argv, refusal = row.argv({'graph': name}) if commands.is_name(name) else (None, None)
        if argv is None:
            self.app.log('refused: a graph name outside the pattern')
            return self._json(400, {'error': refusal or 'graph-html: graph is not one name takes'})
        self.security_headers = GRAPH_HEADERS
        code, answer = commands.run_read(self.app.binary, row, argv, timeout=self.app.read_timeout)
        self.app.log('graph page: %s' % ('exit %s' % answer['exit_code'] if code == 200 else answer.get('error')))
        page = answer.get('text') or ''
        if code == 200 and answer['exit_code'] == 0 and page.strip():
            return self._send(200, page.encode('utf-8'), TYPES['.html'])
        return self._send(502, (_graph_failure(code, answer) + '\n').encode('utf-8'), TYPES['.txt'])

    # --- the API -----------------------------------------------------------

    def _api(self, route, query):
        method = self.command
        if route == 'state' and method == 'GET':
            return self._json(200, state_file.public(self.app.state()))
        if route == 'jobs' and method == 'GET':
            return self._json(200, {'jobs': self.app.jobs.listing()})
        if route.startswith('read/') and method == 'GET':
            return self._read(route[len('read/'):], query)
        if route.startswith('plan/') and method == 'POST':
            return self._plan(route[len('plan/'):])
        if route.startswith('run/') and method == 'POST':
            code, answer = self.app.run(route[len('run/'):])
            self.app.log('run: %s' % ('a job started' if code == 200 else 'refused (409)'))
            return self._json(code, answer)
        return self._json(404, {'error': 'no such route'})

    def _read(self, name, query):
        row = commands.READS.get(name)
        if row is None:
            return self._json(404, {'error': 'no read named %s' % gate.echo(name)})
        given = parse_qs(query, keep_blank_values=True)
        if any(len(values) != 1 for values in given.values()):
            return self._json(400, {'error': '%s: a parameter is given more than once' % name})
        argv, refusal = row.argv({key: values[0] for key, values in given.items()})
        if refusal is not None:
            return self._json(400, {'error': refusal})
        code, answer = commands.run_read(self.app.binary, row, argv, timeout=self.app.read_timeout)
        self.app.log('read %s: %s' % (name, 'exit %s' % answer['exit_code'] if code == 200 else answer.get('error')))
        return self._json(code, answer)

    def _plan(self, name):
        row = commands.ACTIONS.get(name)
        if row is None:
            return self._json(404, {'error': 'no action named %s' % gate.echo(name)})
        try:
            length = int(self.headers.get('Content-Length') or 0)
        except ValueError:
            length = -1
        if length < 0 or length > BODY_LIMIT:
            return self._json(400, {'error': 'the body is not a JSON object of at most %d bytes' % BODY_LIMIT})
        try:
            given = json.loads(self.rfile.read(length).decode('utf-8'))
        except ValueError:
            given = None
        if not isinstance(given, dict):
            return self._json(400, {'error': '%s takes a JSON object of its parameters' % name})
        argv, refusal = commands.action_argv(row, given, self.app.version_line)
        if refusal is not None:
            return self._json(400, {'error': refusal})
        plan_id = self.app.plan(row, argv)
        self.app.log('planned: %s' % name)
        return self._json(200, {'plan': plan_id, 'command': commands.shown_command(self.app.binary, argv)})


def _graph_failure(code, answer):
    """Why the export gave no page, as the page says a failed read: an older
    binary, the CLI's last line and how it exited, or the server's words."""
    if code != 200:
        return answer.get('error') or 'the export did not run'
    exit_code = answer['exit_code']
    if exit_code in REFUSED_WORDS_EXIT_CODES:
        return 'This apogee is too old to export a graph as a page: it refused graph export html.'
    lines = [line.strip() for line in (answer.get('stderr') or '').splitlines() if line.strip()]
    how = 'ended by signal %d' % -exit_code if exit_code < 0 else 'exited with status %d' % exit_code
    return '%s (%s)' % (lines[-1] if lines else 'apogee printed no page', how)


def _logger(data):
    logger = logging.getLogger('apogee-web-%d-%d' % (os.getpid(), id(data)))
    logger.propagate = False
    logger.setLevel(logging.INFO)
    for old in list(logger.handlers):
        logger.removeHandler(old)
    handler = logging.handlers.RotatingFileHandler(os.path.join(data, 'web.log'), maxBytes=LOG_BYTES, backupCount=1)
    formatter = logging.Formatter('%(asctime)s %(message)s', '%Y-%m-%dT%H:%M:%SZ')
    formatter.converter = time.gmtime
    handler.setFormatter(formatter)
    logger.addHandler(handler)
    return logger


def make_server(binary, channel, version_line, data, static_root, idle_seconds=1800, clock=time.monotonic,
                read_timeout=commands.READ_SECONDS, keepalive_seconds=15.0, watch_seconds=5.0):
    """The server, bound to 127.0.0.1 on a port the OS picks, not yet serving
    (its training watch started, idle until a tab connects)."""
    logger = _logger(data)
    app = App(binary, channel, version_line, data, static_root, idle_seconds, clock, read_timeout, keepalive_seconds,
              logger.info, watch_seconds)
    server = Server(('127.0.0.1', 0), Handler)
    server.app = app
    server.logger = logger
    app.port = server.server_address[1]
    app.watch.start()
    return server
