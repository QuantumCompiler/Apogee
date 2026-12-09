"""The gate: the CLI's Host and Origin rules (mux.cpp's `request_refusal`),
held value by value, and at the wire, before any route runs."""
import json
import unittest

import support
from support import InProcess, raw_request, request

import gate

HOST_WORDS = 'request refused: this server answers only requests addressed to it on loopback (Host %s)'
ORIGIN_WORDS = 'request refused: this server answers no request from a page on another site (Origin %s)'

PASSING_HOSTS = ['localhost', '127.0.0.1:{port}', '127.1.2.3', '[::1]:80', 'LOCALHOST', '127.000.0.1']
REFUSED_HOSTS = ['127.attacker.example', '127.0.0.256', '0177.0.0.1', '127.0.0', 'evil.example',
                 '127.0.0.1:8080:9', '[]', '127.0.0.1:123456', '127.0.0.1.', 'localhost.', '[::1']
PASSING_ORIGINS = ['http://127.0.0.1:{other}', 'http://localhost', 'http://[::1]:9', 'HTTP://LOCALHOST:1']
REFUSED_ORIGINS = ['null', 'https://evil.example', 'http://127.0.0.1/x', 'http://a@127.0.0.1', 'http://127.0.0.1?x',
                   'http://127.0.0.1#x', '://127.0.0.1', 'http://127.attacker.example', '127.0.0.1']


class TheRules(unittest.TestCase):
    """gate.py's functions, as mux.cpp words them."""

    def test_a_loopback_host_passes_and_every_other_is_refused(self):
        for host in PASSING_HOSTS:
            self.assertEqual(gate.request_refusal([host.format(port=8080)], []), '', host)
        for host in REFUSED_HOSTS:
            self.assertEqual(gate.request_refusal([host], []), HOST_WORDS % host, host)

    def test_no_host_passes_and_the_host_check_can_be_off(self):
        self.assertEqual(gate.request_refusal([], []), '')
        self.assertEqual(gate.request_refusal(['evil.example'], [], check_host=False), '')

    def test_an_origin_passes_when_it_is_loopback_or_the_requests_own_host(self):
        for origin in PASSING_ORIGINS:
            self.assertEqual(gate.request_refusal(['127.0.0.1:1'], [origin.format(other=9)]), '', origin)
        for origin in REFUSED_ORIGINS:
            self.assertEqual(gate.request_refusal(['127.0.0.1:1'], [origin]), ORIGIN_WORDS % origin, origin)
        # Its own Host, ports aside, with the host check off (the CLI's --allow-remote).
        self.assertEqual(gate.request_refusal(['apogee.example:1'], ['https://apogee.example'], check_host=False), '')
        self.assertNotEqual(gate.request_refusal([], ['https://apogee.example']), '')

    def test_host_of_authority_keeps_brackets_lowers_case_and_takes_one_short_numeric_port(self):
        self.assertEqual(gate.host_of_authority('[::1]:80'), '[::1]')
        self.assertEqual(gate.host_of_authority('LocalHost:65535'), 'localhost')
        self.assertEqual(gate.host_of_authority('a:'), '')
        self.assertEqual(gate.host_of_authority('a:x1'), '')
        self.assertEqual(gate.host_of_authority('[::1]x'), '')
        self.assertEqual(gate.host_of_authority(''), '')

    def test_every_value_of_a_repeated_header_is_held_to_the_rule(self):
        self.assertNotEqual(gate.request_refusal(['localhost', 'evil.example'], []), '')
        self.assertNotEqual(gate.request_refusal([], ['http://localhost', 'null']), '')

    def test_the_echo_is_200_bytes_mended_to_utf8(self):
        long = 'x' * 300
        self.assertEqual(gate.request_refusal([long], []), HOST_WORDS % ('x' * 200))
        # A character cut by the bound is one U+FFFD, as valid_utf8 mends an unfinished one.
        cut = ('y' * 199 + 'é').encode('utf-8').decode('latin-1')
        self.assertEqual(gate.echo(cut), 'y' * 199 + '�')
        # Each maximal subpart of an ill-formed sequence is one U+FFFD (E0 80: two).
        self.assertEqual(gate.echo(b'a\xe0\x80b'.decode('latin-1')), 'a��b')
        self.assertEqual(gate.echo(b'\xf0\x9f\x98'.decode('latin-1')), '�')
        self.assertEqual(gate.echo(b'\xc3\xa9'.decode('latin-1')), 'é')


class AtTheWire(unittest.TestCase):
    """Each refusal a 403 with `{"error": <the CLI's words>}`, before any route."""

    def setUp(self):
        self.running = InProcess(self)

    def test_each_refused_host_is_403_with_the_words_and_no_route_runs(self):
        cookie = self.running.opened()
        for host in REFUSED_HOSTS:
            answer = request(self.running.port, 'GET', '/api/read/models', host=host,
                             headers=[('Cookie', cookie), ('X-Apogee-Web', '1')])
            self.assertEqual(answer.status, 403, host)
            self.assertEqual(answer.json(), {'error': HOST_WORDS % host})
        self.assertEqual(self.running.fake.runs(), [])

    def test_each_passing_host_passes(self):
        cookie = self.running.opened()
        for host in PASSING_HOSTS:
            answer = request(self.running.port, 'GET', '/api/state', host=host.format(port=self.running.port),
                             headers=[('Cookie', cookie), ('X-Apogee-Web', '1')])
            self.assertEqual(answer.status, 200, host)

    def test_no_host_passes_over_a_raw_socket(self):
        cookie = self.running.opened()
        status, body = raw_request(self.running.port, ('GET /api/state HTTP/1.0\r\nCookie: %s\r\nX-Apogee-Web: 1\r\n\r\n'
                                                       % cookie).encode('ascii'))
        self.assertEqual(status, 200)
        self.assertEqual(json.loads(body)['port'], self.running.port)

    def test_each_refused_origin_is_403_and_each_passing_one_passes(self):
        cookie = self.running.opened()
        for origin in REFUSED_ORIGINS:
            answer = request(self.running.port, 'POST', '/api/plan/rollback', body={'backend': 'llamacpp'},
                             headers=[('Cookie', cookie), ('X-Apogee-Web', '1'), ('Origin', origin)])
            self.assertEqual(answer.status, 403, origin)
            self.assertEqual(answer.json(), {'error': ORIGIN_WORDS % origin})
        for origin in PASSING_ORIGINS + [None]:
            headers = [('Cookie', cookie), ('X-Apogee-Web', '1')]
            if origin is not None:
                headers.append(('Origin', origin.format(other=self.running.port + 1)))
            self.assertEqual(request(self.running.port, 'GET', '/api/state', headers=headers).status, 200, origin)
        self.assertEqual(self.running.fake.runs(), [])

    def test_a_refused_open_sets_no_cookie(self):
        answer = request(self.running.port, 'GET', '/open?token=' + self.running.app.token, host='evil.example')
        self.assertEqual(answer.status, 403)
        self.assertIsNone(answer.header('Set-Cookie'))

    def test_the_echo_at_the_wire_is_bounded_and_mended(self):
        value = b'\xff' + b'z' * 300
        answer = request(self.running.port, 'GET', '/', host=value)
        self.assertEqual(answer.status, 403)
        self.assertEqual(answer.json(), {'error': HOST_WORDS % ('�' + 'z' * 199)})


if __name__ == '__main__':
    unittest.main()
