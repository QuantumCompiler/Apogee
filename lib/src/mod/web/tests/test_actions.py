"""Actions are planned, then confirmed: a plan id is single-use and lives
120 s, one action runs at a time, and its job's lines and end go to /events."""
import os
import unittest

from support import EventStream, InProcess, eventually

import commands


class Clock(object):
    def __init__(self):
        self.now = 1000.0

    def __call__(self):
        return self.now


class Plans(unittest.TestCase):

    def setUp(self):
        self.clock = Clock()
        self.running = InProcess(self, clock=self.clock)
        self.cookie = self.running.opened()

    def api(self, method, path, body=None):
        return self.running.api(method, path, body=body, cookie=self.cookie)

    def plan(self, action, body):
        answer = self.api('POST', '/api/plan/' + action, body)
        self.assertEqual(answer.status, 200, answer)
        return answer.json()

    def test_a_plan_says_the_exact_command_and_runs_nothing(self):
        planned = self.plan('promote', {'run': '20261205-1', 'backend': 'llamacpp'})
        self.assertEqual(planned['command'], commands.shown_command(
            self.running.fake.path, ['train', 'promote', '20261205-1', '--as', 'llamacpp']))
        self.assertIsInstance(planned['plan'], str)
        planned = self.plan('rollback', {'backend': 'mlx'})
        self.assertEqual(planned['command'], self.running.fake.path + ' train rollback mlx')
        self.assertEqual(self.running.fake.runs(), [])

    def test_a_plan_with_parameters_outside_their_pattern_is_400(self):
        for action, body in [('promote', {'run': '-x', 'backend': 'llamacpp'}), ('promote', {'run': 'r'}),
                             ('rollback', {'backend': 'a b'}), ('rollback', {'backend': 'mlx', 'extra': 'x'}),
                             ('rollback', {'backend': 7}), ('rollback', ['mlx'])]:
            self.assertEqual(self.api('POST', '/api/plan/' + action, body).status, 400, (action, body))
        self.assertEqual(self.api('POST', '/api/plan/rollback', b'{not json').status, 400)
        self.assertEqual(self.api('POST', '/api/plan/delete', {'backend': 'mlx'}).status, 404)
        self.assertEqual(self.api('GET', '/api/plan/rollback').status, 404)

    def test_no_plan_a_used_plan_or_an_expired_one_is_409_and_nothing_runs(self):
        self.assertEqual(self.api('POST', '/api/run/').status, 409)
        self.assertEqual(self.api('POST', '/api/run/no-such-plan').status, 409)
        expired = self.plan('rollback', {'backend': 'mlx'})['plan']
        self.clock.now += 120.5
        answer = self.api('POST', '/api/run/' + expired)
        self.assertEqual(answer.status, 409)
        self.assertIn('120 s', answer.json()['error'])
        self.assertEqual(self.running.fake.runs(), [])

    def test_a_fresh_plan_runs_once_as_a_job(self):
        planned = self.plan('rollback', {'backend': 'mlx'})['plan']
        self.clock.now += 119
        answer = self.api('POST', '/api/run/' + planned)
        self.assertEqual(answer.status, 200, answer)
        job = answer.json()['job']
        ended = eventually(lambda: [j for j in self.api('GET', '/api/jobs').json()['jobs']
                                    if j['id'] == job and j['state'] == 'ended'], what='the job ending')[0]
        self.assertEqual(ended['exit_code'], 0)
        self.assertEqual(ended['name'], 'rollback')
        self.assertEqual(ended['command'], self.running.fake.path + ' train rollback mlx')
        self.assertIn('[rollback]', ended['stdout'])
        self.assertEqual(self.running.fake.runs(), [['train', 'rollback', 'mlx']])
        again = self.api('POST', '/api/run/' + planned)
        self.assertEqual(again.status, 409)
        self.assertEqual(self.running.fake.runs(), [['train', 'rollback', 'mlx']])

    def test_a_second_action_while_one_runs_is_409_naming_it(self):
        self.running.fake.configure({'answers': {'train promote': {'sleep': 3}}})
        first = self.plan('promote', {'run': 'r1', 'backend': 'llamacpp'})['plan']
        second = self.plan('rollback', {'backend': 'mlx'})['plan']
        self.assertEqual(self.api('POST', '/api/run/' + first).status, 200)
        eventually(lambda: self.running.fake.runs(), what='the first action starting')
        answer = self.api('POST', '/api/run/' + second)
        self.assertEqual(answer.status, 409)
        self.assertIn('train promote r1 --as llamacpp', answer.json()['error'])
        self.assertEqual(self.running.fake.runs(), [['train', 'promote', 'r1', '--as', 'llamacpp']])


class JobEvents(unittest.TestCase):

    def test_the_jobs_lines_and_end_are_published_on_events(self):
        running = InProcess(self)
        cookie = running.opened()
        running.fake.configure({'answers': {'train rollback': {
            'lines': ['one', 'two'], 'line_sleep': 0.05, 'stderr': 'a warning\n', 'exit': 1}}})
        stream = EventStream(running.port, cookie)
        self.addCleanup(stream.close)
        self.assertEqual(stream.next()[0], 'hello')
        planned = running.api('POST', '/api/plan/rollback', body={'backend': 'mlx'}, cookie=cookie).json()['plan']
        job = running.api('POST', '/api/run/' + planned, cookie=cookie).json()['job']
        seen = []
        while not seen or seen[-1].get('kind') != 'ended':
            name, data = stream.next()
            self.assertEqual(name, 'job')
            self.assertEqual(data['job'], job)
            seen.append(data)
        self.assertEqual(seen[0]['kind'], 'started')
        self.assertEqual(seen[0]['command'], running.fake.path + ' train rollback mlx')
        lines = [(event['stream'], event['line']) for event in seen if event['kind'] == 'line']
        self.assertEqual([line for line in lines if line[0] == 'stdout'], [('stdout', 'one'), ('stdout', 'two')])
        self.assertIn(('stderr', 'a warning'), lines)
        self.assertEqual(seen[-1]['exit_code'], 1)
        self.assertEqual(running.app.running_jobs(), 0)


class AMissingBinary(unittest.TestCase):

    def test_an_action_that_cannot_start_ends_at_once_and_a_read_is_502(self):
        running = InProcess(self)
        cookie = running.opened()
        os.remove(running.fake.path)
        planned = running.api('POST', '/api/plan/rollback', body={'backend': 'mlx'}, cookie=cookie).json()['plan']
        answer = running.api('POST', '/api/run/' + planned, cookie=cookie)
        self.assertEqual(answer.status, 200)
        jobs = running.api('GET', '/api/jobs', cookie=cookie).json()['jobs']
        self.assertEqual([(job['state'], job['exit_code']) for job in jobs], [('ended', None)])
        self.assertIn('could not run rollback', jobs[0]['stderr'])
        self.assertEqual(running.app.running_jobs(), 0)
        read = running.api('GET', '/api/read/models', cookie=cookie)
        self.assertEqual(read.status, 502)
        self.assertIn('could not run models', read.json()['error'])


class TheTabCount(unittest.TestCase):

    def test_an_open_stream_is_a_tab_and_a_closed_one_is_not(self):
        running = InProcess(self, keepalive_seconds=0.2)
        stream = EventStream(running.port, running.opened())
        stream.next()
        self.assertEqual(running.app.broker.tabs(), 1)
        self.assertTrue(stream.next_raw_block().startswith(':'))
        stream.close()
        eventually(lambda: running.app.broker.tabs() == 0, what='the closed tab being dropped')


if __name__ == '__main__':
    unittest.main()
