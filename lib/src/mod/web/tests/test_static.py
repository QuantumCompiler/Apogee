"""The page as the server serves it (the mod's 3b): its files with their types
and 3a's CSP; every module it imports served; no inline script or style and
nothing loaded from outside the server; each read the page makes reaching
the fake binary with its row's argv; a failed read's stderr and exit code
answered as they were."""
import os
import re
import unittest

from support import STATIC, InProcess, request

import commands

#: The page's files, by the type the server must answer each with.
TYPES = {'.html': 'text/html; charset=utf-8', '.js': 'text/javascript; charset=utf-8', '.css': 'text/css; charset=utf-8',
         '.svg': 'image/svg+xml'}
CSP = ("default-src 'none'; script-src 'self'; style-src 'self'; img-src 'self' data:; connect-src 'self'; "
       "frame-ancestors 'none'; base-uri 'none'; form-action 'none'")
IMPORT = re.compile(r'''^\s*(?:import|export)\b[^'"]*?\bfrom\s*['"]([^'"]+)['"]|^\s*import\s*['"]([^'"]+)['"]''', re.M)


def static_files():
    """Every file under web/static/, as its served path."""
    found = []
    for folder, _, files in os.walk(STATIC):
        for name in files:
            relative = os.path.relpath(os.path.join(folder, name), STATIC)
            found.append('/' + relative.replace(os.sep, '/'))
    return sorted(found)


def text_of(path):
    with open(os.path.join(STATIC, path.lstrip('/')), encoding='utf-8') as file:
        return file.read()


class ThePage(unittest.TestCase):

    def setUp(self):
        self.running = InProcess(self)
        self.cookie = self.running.opened()

    def get(self, path):
        return request(self.running.port, 'GET', path, headers=[('Cookie', self.cookie)])

    def test_every_file_is_served_with_its_type_and_the_csp(self):
        files = static_files()
        for wanted in ['/index.html', '/app.js', '/api.js', '/page.js', '/styles.css', '/icon.svg', '/actions.js',
                       '/live.js', '/words/live.js', '/draw/dialog.js']:
            self.assertIn(wanted, files)
        for path in ['/'] + files:
            answer = self.get(path)
            self.assertEqual(answer.status, 200, path)
            extension = os.path.splitext(path)[1] or '.html'
            self.assertEqual(answer.header('Content-Type'), TYPES[extension], path)
            self.assertEqual(answer.header('Content-Security-Policy'), CSP, path)
            self.assertEqual(answer.header('X-Content-Type-Options'), 'nosniff', path)

    def test_the_page_loads_one_module_and_one_stylesheet_and_nothing_inline(self):
        html = text_of('/index.html')
        scripts = re.findall(r'<script\b([^>]*)>(.*?)</script>', html, re.S)
        self.assertEqual(len(scripts), 1)
        attributes, body = scripts[0]
        self.assertIn('type="module"', attributes)
        self.assertIn('src="/app.js"', attributes)
        self.assertEqual(body.strip(), '')
        self.assertEqual(re.findall(r'<link\b[^>]*rel="stylesheet"[^>]*>', html), ['<link rel="stylesheet" href="/styles.css">'])
        self.assertNotRegex(html, r'<style\b')
        self.assertNotRegex(html, r'\sstyle=')
        self.assertNotRegex(html, r'\son[a-z]+=')

    def test_every_module_the_page_imports_is_served_from_the_server(self):
        seen, waiting = set(), ['/app.js']
        while waiting:
            path = waiting.pop()
            if path in seen:
                continue
            seen.add(path)
            answer = self.get(path)
            self.assertEqual(answer.status, 200, path)
            self.assertEqual(answer.header('Content-Type'), TYPES['.js'], path)
            for match in IMPORT.finditer(answer.body.decode('utf-8')):
                target = match.group(1) or match.group(2)
                self.assertTrue(target.startswith('./') or target.startswith('../'), (path, target))
                waiting.append(os.path.normpath(os.path.join(os.path.dirname(path), target)))
        self.assertEqual(sorted(seen), sorted(path for path in static_files() if path.endswith('.js')))

    def test_nothing_is_loaded_from_outside_the_server(self):
        for path in static_files():
            text = text_of(path)
            if path.endswith('.html'):
                for reference in re.findall(r'\s(?:src|href)="([^"]*)"', text):
                    self.assertTrue(reference.startswith('/') and not reference.startswith('//'), (path, reference))
            if path.endswith('.css'):
                self.assertNotRegex(text, r'@import|url\(', path)
            if path.endswith('.js'):
                self.assertNotRegex(text, r'\bimport\s*\(|innerHTML|outerHTML|insertAdjacentHTML|document\.write|\beval\(|new Function', path)
                self.assertNotRegex(text, r'\.style\b|setAttribute\([\'"]style', path)
                if path != '/api.js':
                    self.assertNotRegex(text, r'\bfetch\(|XMLHttpRequest|EventSource|WebSocket', path)
        api = text_of('/api.js')
        self.assertEqual(re.findall(r"fetch\(\s*[`']([^`']*)[`']", api),
                         ['/api/read/${encodeURIComponent(name)}', '/api/jobs', '/api/plan/${encodeURIComponent(action)}',
                          '/api/run/${encodeURIComponent(planId)}'])
        self.assertEqual(re.findall(r"new EventSource\(\s*'([^']*)'", api), ['/events'])
        self.assertNotRegex(api, r'WebSocket|XMLHttpRequest')

    def test_the_svg_runs_nothing(self):
        self.assertNotRegex(text_of('/icon.svg'), r'<script|\son[a-z]+=|href=')


class TheReads(unittest.TestCase):
    """The reads the page makes (words/words.js's READS) are rows of the table,
    and each reaches the fake binary with exactly its row's argv."""

    def setUp(self):
        self.running = InProcess(self)
        self.cookie = self.running.opened()

    def page_reads(self):
        found = re.search(r"export const READS = \[([^\]]*)\]", text_of('/words/words.js'))
        return re.findall(r"'([a-z-]+)'", found.group(1))

    def test_each_read_of_the_page_runs_its_rows_argv(self):
        reads = self.page_reads()
        self.assertEqual(reads, ['version', 'roles', 'models', 'training', 'ledger', 'graphs', 'knowledge'])
        for name in reads:
            self.running.fake.forget()
            answer = self.running.api('GET', '/api/read/' + name, cookie=self.cookie)
            self.assertEqual(answer.status, 200, name)
            self.assertEqual(self.running.fake.runs(), [commands.READS[name].argv({})[0]], name)

    def test_the_actions_the_page_plans_are_the_tables_and_a_plan_runs_nothing(self):
        planned = set(re.findall(r"this\.ask\('([a-z]+)'", text_of('/actions.js')))
        self.assertEqual(planned, set(commands.ACTIONS))
        self.running.fake.forget()
        answer = self.running.api('POST', '/api/plan/rollback', body={'backend': 'tuned'}, cookie=self.cookie)
        self.assertEqual(answer.status, 200)
        self.assertEqual(answer.json()['command'], self.running.fake.path + ' train rollback tuned')
        self.assertEqual(self.running.fake.runs(), [])

    def test_the_jobs_the_page_reads_are_the_servers_own_and_run_nothing(self):
        self.running.fake.forget()
        answer = self.running.api('GET', '/api/jobs', cookie=self.cookie)
        self.assertEqual(answer.status, 200)
        self.assertEqual(answer.json(), {'jobs': []})
        self.assertEqual(self.running.fake.runs(), [])

    def test_a_failed_read_answers_its_stderr_and_exit_code(self):
        said = "apogee knowledge: no knowledge collection named 'knowledge' -- capture a record first\n"
        self.running.fake.configure({'answers': {'knowledge list': {'stderr': said, 'exit': 1}}})
        answer = self.running.api('GET', '/api/read/knowledge', cookie=self.cookie)
        self.assertEqual(answer.status, 200)
        body = answer.json()
        self.assertEqual((body['exit_code'], body['stderr'], body['document']), (1, said, None))

    def test_a_refused_word_answers_its_exit_with_no_document(self):
        self.running.fake.configure({'answers': {'graph list': {'stderr': 'A subcommand is required\n', 'exit': 106}}})
        body = self.running.api('GET', '/api/read/graphs', cookie=self.cookie).json()
        self.assertEqual((body['exit_code'], body['document']), (106, None))


if __name__ == '__main__':
    unittest.main()
