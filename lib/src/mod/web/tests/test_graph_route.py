"""The embedded graph's route (the mod's 3e): `GET /graph/<name>` serves the
`graph-html` row's page under a policy of its own -- sandboxed to scripts
with an opaque origin, reaching nothing, framed only by the page -- behind
the session cookie; the name is held to the table's pattern before anything
runs; a failed export is said in the CLI's words; and the page's own policy
lets it frame the route, and nothing else."""
import json
import os
import unittest

from support import InProcess, request

import commands
import httpd

FIXTURES = os.path.join(os.path.dirname(os.path.abspath(__file__)), 'fixtures')

GRAPH_CSP = ("sandbox allow-scripts; default-src 'none'; script-src 'unsafe-inline'; style-src 'unsafe-inline'; "
             "img-src data:; connect-src 'none'; frame-ancestors 'self'; base-uri 'none'; form-action 'none'")


def fixture(name):
    with open(os.path.join(FIXTURES, name + '.json'), encoding='utf-8') as file:
        return json.load(file)


class TheGraphRoute(unittest.TestCase):

    def setUp(self):
        self.page = fixture('graph-html-ingest')['text']
        self.running = InProcess(self, config={'answers': {'graph export html': {'stdout': self.page}}})
        self.cookie = self.running.opened()

    def get(self, path, cookie=True):
        headers = [('Cookie', self.cookie)] if cookie else []
        return request(self.running.port, 'GET', path, headers=headers)

    def test_the_exported_page_is_served_whole_under_its_own_sandboxed_policy(self):
        answer = self.get('/graph/ingest')
        self.assertEqual(answer.status, 200, answer)
        self.assertEqual(answer.body.decode('utf-8'), self.page)
        self.assertEqual(answer.header('Content-Type'), 'text/html; charset=utf-8')
        self.assertEqual(answer.all('Content-Security-Policy'), [GRAPH_CSP])
        self.assertEqual(answer.header('X-Content-Type-Options'), 'nosniff')
        self.assertEqual(answer.header('Cache-Control'), 'no-store')
        self.assertEqual(self.running.fake.runs(), [['graph', 'export', 'html', '--graph', 'ingest', '-o', '-']])

    def test_the_policy_sandboxes_to_scripts_alone_and_reaches_nothing(self):
        policy = dict((part.strip().split(' ', 1) + [''])[:2] for part in GRAPH_CSP.split(';'))
        self.assertEqual(policy['sandbox'], 'allow-scripts')  # no allow-same-origin: an opaque origin, no cookie
        self.assertEqual(policy['connect-src'], "'none'")
        self.assertEqual(policy['default-src'], "'none'")
        self.assertEqual(policy['frame-ancestors'], "'self'")
        self.assertEqual(httpd.GRAPH_HEADERS[0], ('Content-Security-Policy', GRAPH_CSP))

    def test_a_name_is_unquoted_and_held_to_the_tables_pattern(self):
        self.assertEqual(self.get('/graph/my%2Fgraph').status, 200)
        self.assertEqual(self.running.fake.runs()[-1], ['graph', 'export', 'html', '--graph', 'my/graph', '-o', '-'])
        self.running.fake.forget()
        for bad in ['/graph/-x', '/graph/--graph', '/graph/', '/graph/a%20b', '/graph/a%0Ab', '/graph/' + 'x' * 129,
                    '/graph/%C3%A9', '/graph/%FF', '/graph/a%2F..%2F-b%3F']:
            answer = self.get(bad)
            self.assertEqual(answer.status, 400, bad)
            self.assertIn('graph', answer.json()['error'])
        self.assertEqual(self.running.fake.runs(), [])

    def test_without_the_cookie_it_is_refused_and_nothing_runs(self):
        answer = self.get('/graph/ingest', cookie=False)
        self.assertEqual(answer.status, 403)
        self.assertNotIn(b'graph-data', answer.body)
        self.assertEqual(self.running.fake.runs(), [])

    def test_only_get_serves_it(self):
        answer = request(self.running.port, 'POST', '/graph/ingest', headers=[('Cookie', self.cookie)], body={})
        self.assertEqual(answer.status, 404)
        self.assertEqual(self.running.fake.runs(), [])

    def test_a_failed_export_is_said_in_the_clis_words(self):
        said = "apogee graph: no graph or collection named 'nope' -- no graph is built yet\n"
        self.running.fake.configure({'answers': {'graph export html': {'stderr': said, 'exit': 1}}})
        answer = self.get('/graph/nope')
        self.assertEqual(answer.status, 502)
        self.assertEqual(answer.header('Content-Type'), 'text/plain; charset=utf-8')
        self.assertEqual(answer.all('Content-Security-Policy'), [GRAPH_CSP])
        self.assertEqual(answer.body.decode('utf-8'),
                         "apogee graph: no graph or collection named 'nope' -- no graph is built yet (exited with status 1)\n")

    def test_an_older_binary_is_said_as_too_old(self):
        self.running.fake.configure({'answers': {'graph export html': {'stderr': 'A subcommand is required\n', 'exit': 106}}})
        answer = self.get('/graph/ingest')
        self.assertEqual(answer.status, 502)
        self.assertEqual(answer.body.decode('utf-8'),
                         'This apogee is too old to export a graph as a page: it refused graph export html.\n')

    def test_an_empty_export_is_not_served_as_a_page(self):
        self.running.fake.configure({'answers': {'graph export html': {'stdout': ''}}})
        answer = self.get('/graph/ingest')
        self.assertEqual(answer.status, 502)
        self.assertEqual(answer.body.decode('utf-8'), 'apogee printed no page (exited with status 0)\n')


class ThePagesPolicy(unittest.TestCase):

    def setUp(self):
        self.running = InProcess(self)
        self.cookie = self.running.opened()

    def test_the_page_may_frame_its_own_server_and_nothing_else(self):
        answer = request(self.running.port, 'GET', '/', headers=[('Cookie', self.cookie)])
        policy = answer.all('Content-Security-Policy')
        self.assertEqual(len(policy), 1)
        self.assertIn("frame-src 'self'", policy[0])
        self.assertIn("frame-ancestors 'none'", policy[0])

    def test_the_route_runs_the_tables_graph_html_row(self):
        self.assertEqual(commands.READS['graph-html'].argv({'graph': 'g'}),
                         (['graph', 'export', 'html', '--graph', 'g', '-o', '-'], None))


if __name__ == '__main__':
    unittest.main()
