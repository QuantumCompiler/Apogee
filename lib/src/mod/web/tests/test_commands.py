"""The command table: each read's exact argv, run with no shell; a parameter
outside its pattern or an unknown name runs nothing; the document returned
whatever the exit status; a hung read ended at its bound."""
import json
import unittest
from urllib.parse import quote

from support import InProcess

import commands

READS = [
    ('version', '', ['version']),
    ('roles', '', ['models', 'status', '--output-format', 'json']),
    ('models', '', ['models', 'list', '--output-format', 'json']),
    ('training', '', ['train', 'status', '--output-format', 'json']),
    ('ledger', '', ['train', 'versions', '--output-format', 'json']),
    ('graphs', '', ['graph', 'list', '--output-format', 'json']),
    ('knowledge', '', ['knowledge', 'list', '--output-format', 'json']),
    ('pipeline', '?id=20261205-1', ['train', 'pipeline', 'status', '20261205-1', '--output-format', 'json']),
    ('graph-report', '?graph=code', ['graph', 'report', '--graph', 'code', '--output-format', 'json']),
    ('graph-stats', '?graph=code', ['graph', 'stats', 'code', '--output-format', 'json']),
    ('graph-html', '?graph=code', ['graph', 'export', 'html', '--graph', 'code', '-o', '-']),
    ('knowledge-query', '?question=' + quote('what is -x? "quoted"'),
     ['knowledge', 'query', '--top-k', '5', '--rerank', 'off', '--output-format', 'json', '--', 'what is -x? "quoted"']),
]


class TheTable(unittest.TestCase):

    def test_the_table_is_the_tickets_rows_and_no_more(self):
        self.assertEqual(sorted(commands.READS), sorted(name for name, _, _ in READS))
        self.assertEqual(sorted(commands.ACTIONS), ['promote', 'rollback'])
        self.assertEqual(sorted(commands.WATCHES), ['attach'])

    def test_the_watch_row_follows_one_pipeline_by_its_id(self):
        attach = commands.WATCHES['attach']
        self.assertEqual(attach.argv({'id': 'pipe-20261208-123058'}),
                         (['train', 'pipeline', 'attach', 'pipe-20261208-123058', '--output-format', 'stream-json'], None))
        for bad in ['-x', '', 'a b', 'x' * 129]:
            self.assertIsNone(attach.argv({'id': bad})[0], bad)

    def test_a_name_never_starts_with_a_dash_and_is_at_most_128_characters(self):
        for good in ['a', 'llamacpp', 'run_1.2:x@y/z-w', 'A' * 128, '0']:
            self.assertTrue(commands.is_name(good), good)
        for bad in ['', '-x', '--as', '.x', 'a b', 'a\nb', 'a\x00', 'A' * 129, 'a\n', 'é', 'a;b', 'a$b']:
            self.assertFalse(commands.is_name(bad), repr(bad))

    def test_a_question_is_one_line_of_at_most_1000_characters(self):
        for good in ['what?', '-x', 'q' * 1000, 'à la "carte"']:
            self.assertTrue(commands.is_question(good), good)
        for bad in ['', 'q' * 1001, 'a\nb', 'a\rb', 'a\x00b', 'a b', 'a\x85b']:
            self.assertFalse(commands.is_question(bad), repr(bad))

    def test_the_shown_command_quotes_as_the_mods_shown_command_does(self):
        self.assertEqual(commands.shown_command('/x/apogee', ['train', 'rollback', 'llamacpp']), '/x/apogee train rollback llamacpp')
        self.assertEqual(commands.shown_command('/my bin/apogee', ['--', "it's"]), "'/my bin/apogee' -- 'it'\\''s'")


class Reads(unittest.TestCase):

    def setUp(self):
        self.running = InProcess(self)
        self.cookie = self.running.opened()

    def read(self, path):
        return self.running.api('GET', '/api/read/' + path, cookie=self.cookie)

    def test_each_row_runs_exactly_its_argv_after_the_binary_with_no_shell(self):
        for name, query, argv in READS:
            self.running.fake.forget()
            answer = self.read(name + query)
            self.assertEqual(answer.status, 200, (name, answer))
            self.assertEqual(self.running.fake.runs(), [argv], name)
            body = answer.json()
            self.assertEqual(sorted(body), ['at', 'command', 'document', 'exit_code', 'ms', 'name', 'stderr', 'text'])
            self.assertEqual(body['name'], name)
            self.assertEqual(body['command'], commands.shown_command(self.running.fake.path, argv))
            self.assertEqual(body['exit_code'], 0)
            if name in ('version', 'graph-html'):
                self.assertIsNone(body['document'])
                self.assertIsInstance(body['text'], str)
            else:
                self.assertIsInstance(body['document'], dict, name)
                self.assertIsNone(body['text'])

    def test_a_shell_word_in_a_question_is_one_argument_never_run(self):
        answer = self.read('knowledge-query?question=' + quote('$(touch x); `id` | cat'))
        self.assertEqual(answer.status, 200)
        self.assertEqual(self.running.fake.runs()[0][-2:], ['--', '$(touch x); `id` | cat'])

    def test_a_parameter_outside_its_pattern_is_400_and_nothing_runs(self):
        for path in ['pipeline?id=-x', 'pipeline?id=--output-format', 'pipeline?id=a%0Ab', 'pipeline?id=a%00b',
                     'pipeline?id=' + 'a' * 129, 'pipeline', 'pipeline?id=', 'pipeline?id=a&id=b', 'pipeline?id=a&extra=1',
                     'graph-stats?name=code', 'knowledge-query?question=a%0Ab', 'knowledge-query?question=a%00',
                     'knowledge-query?question=' + 'q' * 1001, 'models?x=1', 'version?graph=code']:
            answer = self.read(path)
            self.assertEqual(answer.status, 400, path)
            self.assertIn('error', answer.json())
        self.assertEqual(self.running.fake.runs(), [])

    def test_an_unknown_name_is_404_and_nothing_runs(self):
        for path in ['check', 'promote', 'rollback', 'models/extra', '..%2Fmodels', 'MODELS', '']:
            answer = self.read(path)
            self.assertEqual(answer.status, 404, path)
        self.assertEqual(self.running.api('GET', '/api/nothing', cookie=self.cookie).status, 404)
        self.assertEqual(self.running.api('POST', '/api/read/models', cookie=self.cookie).status, 404)
        self.assertEqual(self.running.fake.runs(), [])

    def test_the_document_is_returned_whatever_the_exit_status_and_stderr_is_bounded(self):
        document = {'object': 'check', 'rows': [{'name': 'binary', 'ok': False}]}
        self.running.fake.configure({'answers': {'models list': {
            'stdout': json.dumps(document), 'stderr': 'e' * 70000 + 'the end\n', 'exit': 1}}})
        body = self.read('models').json()
        self.assertEqual(body['exit_code'], 1)
        self.assertEqual(body['document'], document)
        self.assertEqual(len(body['stderr'].encode('utf-8')), 64 * 1024)
        self.assertTrue(body['stderr'].endswith('the end\n'))

    def test_output_that_is_not_json_is_a_null_document(self):
        self.running.fake.configure({'answers': {'models list': {'stdout': 'not json\n', 'exit': 0}}})
        body = self.read('models').json()
        self.assertIsNone(body['document'])
        self.assertIsNone(body['text'])
        self.assertEqual(body['exit_code'], 0)


class TheBound(unittest.TestCase):

    def test_a_hung_read_is_ended_at_its_bound(self):
        running = InProcess(self, read_timeout=0.5)
        running.fake.configure({'answers': {'train status': {'sleep': 30}}})
        answer = running.api('GET', '/api/read/training')
        self.assertEqual(answer.status, 504)
        body = answer.json()
        self.assertIsNone(body['exit_code'])
        self.assertIn('did not answer within 0.5 s', body['error'])
        self.assertLess(body['ms'], 5000)


if __name__ == '__main__':
    unittest.main()
