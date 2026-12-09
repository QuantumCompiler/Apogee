"""The token for a cookie, the cookie on every path but /open, the header on
every /api/ request, no CORS, and the headers on every answer."""
import unittest

from support import EventStream, InProcess, request

OPEN_IT = 'open it from Claude: /apogee web'
CSP = ("default-src 'none'; script-src 'self'; style-src 'self'; img-src 'self' data:; connect-src 'self'; frame-src 'self'; "
       "frame-ancestors 'none'; base-uri 'none'; form-action 'none'")


class TheSession(unittest.TestCase):

    def setUp(self):
        self.running = InProcess(self)
        self.port = self.running.port

    def test_without_the_cookie_every_path_but_open_is_403(self):
        for path in ['/', '/index.html', '/api/state', '/api/read/models', '/events', '/nothing']:
            answer = request(self.port, 'GET', path, headers=[('X-Apogee-Web', '1')])
            self.assertEqual(answer.status, 403, path)
            self.assertIn(OPEN_IT, answer.body.decode('utf-8'), path)
            self.assertIsNone(answer.header('Set-Cookie'))
        self.assertEqual(self.running.fake.runs(), [])

    def test_the_page_without_a_cookie_is_a_short_static_page_naming_nothing_of_the_server(self):
        answer = request(self.port, 'GET', '/')
        self.assertEqual(answer.header('Content-Type'), 'text/html; charset=utf-8')
        body = answer.body.decode('utf-8')
        self.assertNotIn('0.2.3', body)
        self.assertNotIn(self.running.fake.path, body)

    def test_a_wrong_token_is_403_and_sets_nothing(self):
        for query in ['token=wrong', 'token=', '', 'token=%s&token=%s' % (self.running.app.token, self.running.app.token),
                      'token=' + self.running.app.token + 'x']:
            answer = request(self.port, 'GET', '/open?' + query)
            self.assertEqual(answer.status, 403, query)
            self.assertIsNone(answer.header('Set-Cookie'), query)

    def test_the_right_token_is_a_303_to_the_page_with_the_cookie_holding_the_session_secret(self):
        answer = request(self.port, 'GET', '/open?token=' + self.running.app.token)
        self.assertEqual(answer.status, 303)
        self.assertEqual(answer.header('Location'), '/')
        cookie = answer.header('Set-Cookie')
        name, _, rest = cookie.partition('=')
        value, _, attributes = rest.partition('; ')
        self.assertEqual(name, 'apogee_web_%d' % self.port)
        self.assertEqual(attributes, 'HttpOnly; SameSite=Strict; Path=/')
        self.assertNotEqual(value, self.running.app.token)
        self.assertNotIn(self.running.app.token, cookie)
        self.assertGreaterEqual(len(value), 40)
        # The token stays good for the server's life: a second Open works too.
        self.assertEqual(request(self.port, 'GET', '/open?token=' + self.running.app.token).status, 303)

    def test_with_the_cookie_the_page_is_served(self):
        cookie = self.running.opened()
        answer = request(self.port, 'GET', '/', headers=[('Cookie', 'other=1; ' + cookie)])
        self.assertEqual(answer.status, 200)
        self.assertIn(b'Apogee', answer.body)
        self.assertEqual(answer.header('Content-Type'), 'text/html; charset=utf-8')

    def test_another_ports_cookie_or_a_wrong_secret_is_refused(self):
        cookie = self.running.opened()
        value = cookie.partition('=')[2]
        for wrong in ['apogee_web_%d=%s' % (self.port + 1, value), 'apogee_web_%d=%s' % (self.port, value + 'x'),
                      'apogee_web_%d=%s' % (self.port, self.running.app.token)]:
            self.assertEqual(request(self.port, 'GET', '/', headers=[('Cookie', wrong)]).status, 403, wrong)

    def test_an_api_request_without_the_header_is_403_and_runs_nothing(self):
        cookie = self.running.opened()
        for value in [None, '0', 'yes', '1 ']:
            headers = [('Cookie', cookie)]
            if value is not None:
                headers.append(('X-Apogee-Web', value))
            answer = request(self.port, 'GET', '/api/read/models', headers=headers)
            self.assertEqual(answer.status, 403, value)
            self.assertIn('X-Apogee-Web', answer.json()['error'])
        answer = request(self.port, 'POST', '/api/plan/rollback', headers=[('Cookie', cookie)], body={'backend': 'llamacpp'})
        self.assertEqual(answer.status, 403)
        self.assertEqual(self.running.fake.runs(), [])

    def test_options_is_405_with_no_cors_header_and_no_answer_sends_one(self):
        cookie = self.running.opened()
        answers = [
            request(self.port, 'OPTIONS', '/api/state', headers=[('Access-Control-Request-Method', 'POST')]),
            request(self.port, 'OPTIONS', '/api/plan/rollback', headers=[('Cookie', cookie), ('X-Apogee-Web', '1')]),
            request(self.port, 'PUT', '/api/state', headers=[('Cookie', cookie), ('X-Apogee-Web', '1')]),
        ]
        for answer in answers:
            self.assertEqual(answer.status, 405)
        answers.append(self.running.api('GET', '/api/state', cookie=cookie))
        answers.append(request(self.port, 'GET', '/', headers=[('Cookie', cookie)]))
        for answer in answers:
            self.assertEqual([name for name, _ in answer.headers if name.lower().startswith('access-control-')], [])

    def test_every_answer_carries_the_security_headers(self):
        cookie = self.running.opened()
        answers = [
            request(self.port, 'GET', '/', headers=[('Cookie', cookie)]),
            request(self.port, 'GET', '/'),
            request(self.port, 'GET', '/', host='evil.example'),
            request(self.port, 'GET', '/open?token=' + self.running.app.token),
            self.running.api('GET', '/api/state', cookie=cookie),
            self.running.api('GET', '/api/nothing', cookie=cookie),
            request(self.port, 'OPTIONS', '/'),
        ]
        for answer in answers:
            self.assertEqual(answer.header('Content-Security-Policy'), CSP, answer)
            self.assertEqual(answer.header('X-Content-Type-Options'), 'nosniff')
            self.assertEqual(answer.header('Referrer-Policy'), 'no-referrer')
            self.assertEqual(answer.header('Cache-Control'), 'no-store')
            self.assertEqual(answer.header('Server'), 'apogee-web')

    def test_the_state_is_the_state_files_fields_but_the_token(self):
        state = self.running.api('GET', '/api/state').json()
        self.assertNotIn('token', state)
        self.assertNotIn(self.running.app.token, str(state))
        self.assertEqual(state['host'], '127.0.0.1')
        self.assertEqual(state['port'], self.port)
        self.assertEqual(state['binary'], {'path': self.running.fake.path, 'channel': 'dev',
                                           'version': 'apogee 0.2.3 (fake, 2026-12-05)'})

    def test_events_takes_the_cookie_without_the_header_and_says_hello(self):
        stream = EventStream(self.port, self.running.opened())
        self.addCleanup(stream.close)
        self.assertEqual(stream.status, 200)
        self.assertIn('Content-Type: text/event-stream', stream.head)
        name, data = stream.next()
        self.assertEqual(name, 'hello')
        self.assertEqual(data['port'], self.port)
        self.assertNotIn('token', data)

    def test_static_files_stay_inside_the_static_root(self):
        cookie = self.running.opened()
        for path in ['/../server/main.py', '/%2e%2e/server/main.py', '/..%2fserver/main.py', '//etc/hosts',
                     '/.hidden', '/missing.html']:
            answer = request(self.port, 'GET', path, headers=[('Cookie', cookie)])
            self.assertEqual(answer.status, 404, path)


if __name__ == '__main__':
    unittest.main()
