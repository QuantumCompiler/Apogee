"""The daemon and its state file: `main.py start | stop | status` run as the mod
runs them, against a fake binary, in temp folders, on loopback."""
import io
import json
import os
import shutil
import signal
import stat
import subprocess
import sys
import time
import unittest
from contextlib import redirect_stderr

import support
from support import EventStream, FakeBinary, Scratch, end_server, eventually, pid_running, request, run_main

import daemon
import main

FIELDS = sorted(['shape', 'host', 'port', 'token', 'pid', 'binary', 'python', 'started_at', 'heartbeat_at', 'tabs', 'jobs',
                 'idle_stop_seconds'])


@unittest.skipUnless(hasattr(os, 'fork'), 'the daemon needs fork (macOS or Linux)')
class Daemon(unittest.TestCase):

    def setUp(self):
        self.scratch = Scratch()
        self.addCleanup(self.scratch.remove)
        self.fake = FakeBinary(self.scratch.folder)
        self.env = self.scratch.env()
        self.addCleanup(end_server, self.scratch.data, self.env)
        self.state_path = os.path.join(self.scratch.data, 'web.json')

    def start(self, *extra, **kwargs):
        binary = kwargs.get('binary', self.fake.path)
        return run_main(['start', '--binary', binary, '--channel', kwargs.get('channel', 'dev'),
                         '--data', self.scratch.data] + list(extra), self.env)

    def state(self):
        with open(self.state_path) as file:
            return json.load(file)

    def opened(self, state):
        answer = request(state['port'], 'GET', '/open?token=' + state['token'])
        self.assertEqual(answer.status, 303)
        return answer.header('Set-Cookie').split(';')[0]

    def test_start_returns_with_the_state_and_writes_web_json_0600_on_loopback_alone(self):
        began = time.monotonic()
        ran = self.start()
        self.assertLess(time.monotonic() - began, 10)
        self.assertEqual(ran.returncode, 0, ran.stderr)
        lines = ran.stdout.splitlines()
        self.assertEqual(len(lines), 1)
        printed = json.loads(lines[0])
        self.assertEqual(printed['reused'], False)
        self.assertNotIn('token', printed)
        self.assertEqual(stat.S_IMODE(os.stat(self.state_path).st_mode), 0o600)
        state = self.state()
        self.assertEqual(sorted(state), FIELDS)
        self.assertEqual(state['shape'], 'web-1')
        self.assertEqual(state['host'], '127.0.0.1')
        self.assertEqual((printed['pid'], printed['port']), (state['pid'], state['port']))
        self.assertEqual(state['binary'], {'path': self.fake.path, 'channel': 'dev', 'version': 'apogee 0.2.3 (fake, 2026-12-05)'})
        self.assertEqual(state['python']['path'], sys.executable)
        self.assertEqual(state['python']['version'], '%d.%d.%d' % sys.version_info[:3])
        self.assertEqual(state['idle_stop_seconds'], 1800)
        self.assertEqual((state['tabs'], state['jobs']), (0, 0))
        self.assertRegex(state['started_at'], r'^\d{4}-\d\d-\d\dT\d\d:\d\d:\d\dZ$')
        self.assertGreaterEqual(len(state['token']), 40)
        self.assertEqual(stat.S_IMODE(os.stat(self.scratch.data).st_mode), 0o700)
        self.assertEqual(request(state['port'], 'GET', '/').status, 403)
        cookie = self.opened(state)
        self.assertEqual(request(state['port'], 'GET', '/', headers=[('Cookie', cookie)]).status, 200)
        if shutil.which('lsof'):
            listening = subprocess.run(['lsof', '-a', '-nP', '-p', str(state['pid']), '-iTCP', '-sTCP:LISTEN', '-Fn'],
                                       stdout=subprocess.PIPE, universal_newlines=True).stdout
            self.assertEqual([line for line in listening.splitlines() if line.startswith('n')],
                             ['n127.0.0.1:%d' % state['port']])

    def test_the_server_outlives_its_launchers_process_group_in_its_own_session_with_its_streams_closed(self):
        launcher = subprocess.Popen(
            ['/bin/sh', '-c', '"$0" -E -s "$1" start --binary "$2" --channel dev --data "$3"; exec sleep 60',
             sys.executable, support.MAIN, self.fake.path, self.scratch.data],
            env=self.env, stdin=subprocess.PIPE, stdout=subprocess.PIPE, stderr=subprocess.PIPE, start_new_session=True)
        self.addCleanup(launcher.wait)
        line = launcher.stdout.readline()
        printed = json.loads(line)
        pid = printed['pid']
        self.assertNotEqual(os.getsid(pid), os.getsid(launcher.pid))
        os.killpg(launcher.pid, signal.SIGKILL)
        launcher.wait(support.DEADLINE)
        launcher.stdout.close()
        launcher.stderr.close()
        launcher.stdin.close()
        time.sleep(0.2)
        self.assertTrue(pid_running(pid))
        self.assertEqual(request(printed['port'], 'GET', '/').status, 403)
        streams = self.standard_streams(pid)
        if streams is not None:
            self.assertEqual(streams, ['/dev/null'] * 3)

    def standard_streams(self, pid):
        if os.path.isdir('/proc/%d/fd' % pid):
            return [os.readlink('/proc/%d/fd/%d' % (pid, fd)) for fd in (0, 1, 2)]
        if shutil.which('lsof'):
            listed = subprocess.run(['lsof', '-a', '-p', str(pid), '-d', '0,1,2', '-Fn'], stdout=subprocess.PIPE,
                                    universal_newlines=True).stdout
            return [line[1:] for line in listed.splitlines() if line.startswith('n')]
        return None

    def test_a_start_whose_streams_are_pipes_returns_at_once_the_daemon_holding_none_of_them(self):
        # run() reads stdout and stderr to their end: a daemon holding either would hang it.
        ran = subprocess.run([sys.executable, '-E', '-s', support.MAIN, 'start', '--binary', self.fake.path,
                              '--channel', 'dev', '--data', self.scratch.data], env=self.env, stdin=subprocess.PIPE,
                             stdout=subprocess.PIPE, stderr=subprocess.PIPE, timeout=15)
        self.assertEqual(ran.returncode, 0, ran.stderr)

    def test_a_second_start_reuses_the_live_server(self):
        first = json.loads(self.start().stdout)
        ran = self.start()
        self.assertEqual(ran.returncode, 0, ran.stderr)
        second = json.loads(ran.stdout)
        self.assertEqual((second['pid'], second['port'], second['reused']), (first['pid'], first['port'], True))

    def test_two_starts_at_once_make_one_server(self):
        args = [sys.executable, '-E', '-s', support.MAIN, 'start', '--binary', self.fake.path, '--channel', 'dev',
                '--data', self.scratch.data]
        both = [subprocess.Popen(args, env=self.env, stdin=subprocess.DEVNULL, stdout=subprocess.PIPE,
                                 stderr=subprocess.PIPE, universal_newlines=True) for _ in range(2)]
        answers = []
        for launched in both:
            out, err = launched.communicate(timeout=20)
            self.assertEqual(launched.returncode, 0, err)
            answers.append(json.loads(out))
        self.assertEqual(answers[0]['pid'], answers[1]['pid'])
        self.assertEqual(answers[0]['port'], answers[1]['port'])
        self.assertEqual(sorted(answer['reused'] for answer in answers), [False, True])

    def test_a_live_server_for_another_binary_refuses_start_with_5(self):
        self.assertEqual(self.start().returncode, 0)
        other = FakeBinary(self.scratch.folder, name='apogee-other')
        ran = self.start(binary=other.path)
        self.assertEqual(ran.returncode, 5)
        self.assertIn(self.fake.path, ran.stderr)
        self.assertEqual(self.state()['binary']['path'], self.fake.path)

    def test_the_heartbeat_advances(self):
        self.assertEqual(self.start('--heartbeat-seconds', '1').returncode, 0)
        first = self.state()['heartbeat_at']
        eventually(lambda: self.state()['heartbeat_at'] != first, what='the heartbeat advancing')

    def test_the_idle_stop_ends_the_server_and_removes_its_state(self):
        ran = self.start('--idle-seconds', '2', '--heartbeat-seconds', '1')
        self.assertEqual(ran.returncode, 0, ran.stderr)
        pid = json.loads(ran.stdout)['pid']
        eventually(lambda: not os.path.exists(self.state_path) and not pid_running(pid), what='the idle stop')

    def test_an_open_events_stream_holds_the_idle_stop_off(self):
        ran = self.start('--idle-seconds', '2', '--heartbeat-seconds', '1', '--keepalive-seconds', '0.5')
        self.assertEqual(ran.returncode, 0, ran.stderr)
        state = self.state()
        stream = EventStream(state['port'], self.opened(state))
        self.addCleanup(stream.close)
        stream.next()
        eventually(lambda: self.state()['tabs'] == 1, what='the tab counted')
        time.sleep(3.5)
        self.assertTrue(pid_running(state['pid']))
        self.assertTrue(os.path.exists(self.state_path))
        stream.close()
        eventually(lambda: not os.path.exists(self.state_path) and not pid_running(state['pid']), what='the idle stop')

    def test_stop_ends_the_server_within_5_s_and_removes_its_state(self):
        pid = json.loads(self.start().stdout)['pid']
        began = time.monotonic()
        ran = run_main(['stop', '--data', self.scratch.data], self.env)
        self.assertEqual(ran.returncode, 0, ran.stderr)
        self.assertLess(time.monotonic() - began, 5.5)
        self.assertFalse(os.path.exists(self.state_path))
        self.assertFalse(pid_running(pid))
        ran = run_main(['stop', '--data', self.scratch.data], self.env)
        self.assertEqual(ran.returncode, 0)
        self.assertIn('no web server was running', ran.stdout)

    def plant_stale_state(self):
        gone = subprocess.Popen(['/usr/bin/true'])
        gone.wait()
        os.makedirs(self.scratch.data, exist_ok=True)
        with open(self.state_path, 'w') as file:
            json.dump({'shape': 'web-1', 'host': '127.0.0.1', 'port': 9, 'pid': gone.pid, 'token': 't',
                       'binary': {'path': self.fake.path, 'channel': 'dev'}, 'heartbeat_at': '2026-01-01T00:00:00Z'}, file)
        return gone.pid

    def test_stop_cleans_up_a_state_whose_pid_is_dead(self):
        self.plant_stale_state()
        ran = run_main(['stop', '--data', self.scratch.data], self.env)
        self.assertEqual(ran.returncode, 0, ran.stderr)
        self.assertFalse(os.path.exists(self.state_path))

    def test_start_cleans_up_a_state_whose_pid_is_dead(self):
        dead = self.plant_stale_state()
        ran = self.start()
        self.assertEqual(ran.returncode, 0, ran.stderr)
        printed = json.loads(ran.stdout)
        self.assertNotEqual(printed['pid'], dead)
        self.assertFalse(printed['reused'])

    def test_a_live_pid_with_a_stale_heartbeat_is_never_signalled(self):
        # A pid the system gave to another process since: stop removes the state and leaves the process be.
        stranger = subprocess.Popen(['/bin/sleep', '30'])
        self.addCleanup(stranger.wait)
        self.addCleanup(stranger.kill)
        os.makedirs(self.scratch.data, exist_ok=True)
        with open(self.state_path, 'w') as file:
            json.dump({'shape': 'web-1', 'pid': stranger.pid, 'heartbeat_at': '2026-01-01T00:00:00Z'}, file)
        ran = run_main(['stop', '--data', self.scratch.data], self.env)
        self.assertEqual(ran.returncode, 0, ran.stderr)
        self.assertIsNone(stranger.poll())
        self.assertFalse(os.path.exists(self.state_path))

    def test_status_says_the_state_without_the_token_and_whether_it_is_alive(self):
        ran = run_main(['status', '--data', self.scratch.data], self.env)
        self.assertEqual((ran.returncode, json.loads(ran.stdout)), (0, {'alive': False}))
        self.start()
        status = json.loads(run_main(['status', '--data', self.scratch.data], self.env).stdout)
        self.assertTrue(status['alive'])
        self.assertNotIn('token', status)
        self.assertEqual(status['pid'], self.state()['pid'])

    def test_a_binary_on_another_channel_is_refused_with_4_and_no_state(self):
        self.fake.configure({'version': ['apogee 0.2.3 (fake)', 'channel: release']})
        ran = self.start()
        self.assertEqual(ran.returncode, 4)
        self.assertIn('channel: release', ran.stderr)
        self.assertIn('dev', ran.stderr)
        self.assertFalse(os.path.exists(self.state_path))

    def test_a_binary_that_is_not_apogee_is_refused_with_4_and_no_state(self):
        for config in [{'version': ['something 1.0']}, {'version': [], 'version_exit': 3}]:
            self.fake.configure(config)
            ran = self.start()
            self.assertEqual(ran.returncode, 4, config)
            self.assertFalse(os.path.exists(self.state_path))
        ran = self.start(binary=os.path.join(self.scratch.folder, 'missing'))
        self.assertEqual(ran.returncode, 4)
        self.assertIn('could not run', ran.stderr)

    def test_a_release_line_with_no_channel_passes_as_the_channel_asked(self):
        self.fake.configure({'version': ['apogee 0.2.1 (older, 2026-11-01)']})
        ran = self.start(channel='release')
        self.assertEqual(ran.returncode, 0, ran.stderr)

    def test_usage_is_2(self):
        for args in [[], ['serve'], ['start', '--binary', self.fake.path], ['start', '--binary', self.fake.path,
                     '--channel', 'beta', '--data', self.scratch.data]]:
            self.assertEqual(run_main(args, self.env).returncode, 2, args)

    def test_the_foreground_form_serves_until_sigterm_and_then_removes_its_state(self):
        served = subprocess.Popen([sys.executable, '-E', '-s', support.MAIN, 'start', '--binary', self.fake.path,
                                   '--channel', 'dev', '--data', self.scratch.data, '--foreground'],
                                  env=self.env, stdin=subprocess.DEVNULL, stdout=subprocess.PIPE,
                                  stderr=subprocess.PIPE, universal_newlines=True)
        self.addCleanup(served.wait)
        printed = json.loads(served.stdout.readline())
        self.assertEqual(printed['pid'], served.pid)
        served.send_signal(signal.SIGTERM)
        self.assertEqual(served.wait(support.DEADLINE), 0)
        served.stdout.close()
        served.stderr.close()
        self.assertFalse(os.path.exists(self.state_path))

    def test_nothing_secret_is_logged(self):
        state = json.loads(self.start().stdout)
        full = self.state()
        cookie = self.opened(full)
        request(state['port'], 'GET', '/open?token=wrong')
        request(state['port'], 'GET', '/', host='evil.example')
        request(state['port'], 'GET', '/api/read/models', headers=[('Cookie', cookie), ('X-Apogee-Web', '1')])
        run_main(['stop', '--data', self.scratch.data], self.env)
        with open(os.path.join(self.scratch.data, 'web.log')) as file:
            log = file.read()
        self.assertNotIn(full['token'], log)
        self.assertNotIn(cookie.partition('=')[2], log)
        self.assertIn('models', log)
        self.assertIn('evil.example', log)
        self.assertIn('started', log)
        self.assertIn('stopped', log)


class TheLifetime(unittest.TestCase):
    """The idle count, by an injected clock: from the start, held off by a tab or a job."""

    def test_idle_counts_from_the_start_and_a_tab_or_a_job_holds_it_off(self):
        now = [0.0]
        tabs = [0]
        jobs = [0]
        life = daemon.Lifetime(idle_seconds=10, clock=lambda: now[0], tabs=lambda: tabs[0], jobs=lambda: jobs[0])
        now[0] = 9.9
        self.assertFalse(life.idle_expired())
        now[0] = 10
        self.assertTrue(life.idle_expired())
        tabs[0] = 1
        self.assertFalse(life.idle_expired())
        now[0] = 100
        self.assertFalse(life.idle_expired())
        tabs[0] = 0
        jobs[0] = 1
        self.assertFalse(life.idle_expired())
        now[0] = 200
        self.assertFalse(life.idle_expired())
        jobs[0] = 0
        self.assertFalse(life.idle_expired())  # counted again from the job's end
        now[0] = 209.9
        self.assertFalse(life.idle_expired())
        now[0] = 210
        self.assertTrue(life.idle_expired())


class TheVersionGate(unittest.TestCase):

    def test_python_older_than_3_9_exits_3_saying_what_it_found_and_needs(self):
        said = io.StringIO()
        with redirect_stderr(said):
            self.assertEqual(main.main(['status', '--data', '/nonexistent'], found=(3, 8, 10)), 3)
        self.assertEqual(said.getvalue(), 'web: the Apogee web server needs Python 3.9 or newer; this is Python 3.8.10\n')
        self.assertIsNone(main.version_refusal((3, 9, 0)))
        self.assertIsNone(main.version_refusal((4, 0, 0)))
        self.assertIsNotNone(main.version_refusal((2, 7, 18)))

    def test_main_py_imports_nothing_of_the_server_before_the_check(self):
        with open(support.MAIN) as file:
            source = file.read()
        before_check = source[:source.index('def main(')]
        self.assertEqual([line for line in before_check.splitlines() if line.startswith(('import ', 'from '))], ['import sys'])
        self.assertNotIn("f'", source)
        self.assertNotIn('f"', source)


if __name__ == '__main__':
    unittest.main()
