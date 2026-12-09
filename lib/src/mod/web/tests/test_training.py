"""The training watch (the mod's 3c): while a tab is connected, the active
pipeline (found by `train status`) is followed through `train pipeline
attach` (65c's tail of its events.jsonl), each event published on /events as
it is written, the events so far kept for a tab that joins late; where
attach is refused or the run has no log, `train status` and `train pipeline
status <id>` are polled every 5 s (shortened here) while a tab is connected,
and nothing runs when none is."""
import json
import os
import time
import unittest

from support import DEADLINE, EventStream, InProcess, eventually, pid_running

import training

PIPE = 'pipe-20261208-123058'
FIXTURE = os.path.join(os.path.dirname(os.path.abspath(__file__)), 'fixtures', 'pipeline-attach.jsonl')


def status(active, latest_status='running'):
    return {'stdout': json.dumps({
        'active_pipeline': active, 'cycle': None, 'latest_pipeline': {'id': PIPE, 'status': latest_status, 'stages': 2,
                                                                      'passed': 0, 'spec_name': 'spike'},
        'pipelines': 1, 'recent_runs': [], 'running': [PIPE + '-s0'] if active else [], 'runs': 1}) + '\n'}


def pipeline(state):
    return {'stdout': json.dumps({'kind': 'pipeline', 'holder': None, 'pipeline': {
        'pipeline_run_id': PIPE, 'status': state, 'stages': [
            {'index': 0, 'name': 'a', 'status': 'passed', 'run_id': PIPE + '-s0'},
            {'index': 1, 'name': 'b', 'status': 'training' if state == 'running' else 'failed', 'run_id': PIPE + '-s1'}]}}) + '\n'}


def recorded_lines():
    with open(FIXTURE) as file:
        return [line for line in file.read().split('\n') if line]


def training_events(stream, count, deadline=DEADLINE):
    """The next `count` training events' data, skipping the rest."""
    seen = []
    end = time.monotonic() + deadline
    while len(seen) < count:
        left = end - time.monotonic()
        if left <= 0:
            raise AssertionError('only %d of %d training events arrived: %r' % (len(seen), count, seen))
        name, data = stream.next(deadline=left)
        if name == 'training':
            seen.append(data)
    return seen


class Following(unittest.TestCase):
    """attach answers: the stream is followed live."""

    def setUp(self):
        self.running = InProcess(self, watch_seconds=0.2, keepalive_seconds=0.2)
        self.log = os.path.join(self.running.scratch.folder, 'events.jsonl')
        open(self.log, 'w').close()
        self.running.fake.configure({'answers': {
            'train status': [status(PIPE), status(None, 'complete')],
            'train pipeline attach': {'tail': self.log},
        }})
        self.cookie = self.running.opened()

    def append(self, *lines):
        with open(self.log, 'a') as file:
            for line in lines:
                file.write(line + '\n')

    def stream(self):
        stream = EventStream(self.running.port, self.cookie)
        self.addCleanup(stream.close)
        self.assertEqual(stream.next()[0], 'hello')
        return stream

    def test_lines_written_reach_a_tab_in_order_as_they_are_written(self):
        stream = self.stream()
        self.assertEqual(training_events(stream, 1), [{'kind': 'following', 'pipeline': PIPE, 'source': 'stream'}])
        lines = recorded_lines()
        self.append(lines[0])  # pipeline_attached: what the watch reads, not what it publishes
        for line in lines[1:4]:
            self.append(line)
            event = training_events(stream, 1)[0]
            self.assertEqual(event['kind'], 'event')
            self.assertEqual(event['event']['seq'], json.loads(line)['seq'])
        self.append(*lines[4:])
        rest = training_events(stream, len(lines) - 4 + 1)
        self.assertEqual([event['event']['type'] for event in rest[:-1]],
                         [json.loads(line)['type'] for line in lines[4:]])
        self.assertEqual(rest[-1], {'kind': 'ended', 'pipeline': PIPE, 'status': 'complete', 'cancelled': False})
        self.assertIn(['train', 'pipeline', 'attach', PIPE, '--output-format', 'stream-json'], self.running.fake.runs())

    def test_a_tab_joining_late_gets_the_events_so_far_before_the_live_ones(self):
        first = self.stream()
        training_events(first, 1)
        lines = recorded_lines()
        self.append(*lines[1:12])
        training_events(first, 11)
        late = self.stream()
        # Each stage's latest only: stage 1's `pending` (seq 3) gave way to its `training` (seq 5).
        replayed = training_events(late, 11)
        self.assertEqual(replayed[0], {'kind': 'following', 'pipeline': PIPE, 'source': 'stream'})
        self.assertEqual(sorted(event['event']['seq'] for event in replayed[1:]), [1, 2] + list(range(4, 12)))
        self.append(lines[12])
        self.assertEqual(training_events(late, 1)[0]['event']['seq'], 12)
        self.assertEqual(training_events(first, 1)[0]['event']['seq'], 12)

    def test_the_last_tab_closing_ends_the_attach(self):
        stream = self.stream()
        training_events(stream, 1)
        child = eventually(lambda: self.running.app.watch.child_pid(), what='attach running')
        stream.close()
        eventually(lambda: self.running.app.watch.child_pid() is None and not pid_running_reaped(child),
                   what='attach ended with the tab')

    def test_a_tab_back_takes_the_stream_up_after_its_last_line(self):
        self.running.fake.configure({'answers': {'train status': status(PIPE),
                                                 'train pipeline attach': {'tail': self.log}}})
        stream = self.stream()
        training_events(stream, 1)
        lines = recorded_lines()
        self.append(*lines[:6])
        training_events(stream, 5)
        child = eventually(lambda: self.running.app.watch.child_pid(), what='attach running')
        stream.close()
        eventually(lambda: self.running.app.watch.child_pid() is None and not pid_running_reaped(child),
                   what='attach ended with the tab')
        back = self.stream()
        replayed = training_events(back, 5)
        self.assertEqual(replayed[0], {'kind': 'following', 'pipeline': PIPE, 'source': 'stream'})
        eventually(lambda: ['train', 'pipeline', 'attach', PIPE, '--output-format', 'stream-json', '--after', '5']
                   in self.running.fake.runs(), what='attach again after seq 5')


def pid_running_reaped(pid):
    try:
        os.waitpid(pid, os.WNOHANG)
    except ChildProcessError:
        pass
    return pid_running(pid)


class Polling(unittest.TestCase):
    """attach refused (an apogee before 0.2.4): train status and the pipeline's status every interval."""

    def configure(self, running, statuses, pipelines, attach=None):
        running.fake.configure({'answers': {
            'train status': statuses,
            'train pipeline status': pipelines,
            'train pipeline attach': attach or {'stderr': "apogee train pipeline: unknown subcommand 'attach'\n", 'exit': 109},
        }})

    def test_no_tab_no_read(self):
        running = InProcess(self, watch_seconds=0.1)
        self.configure(running, status(PIPE), pipeline('running'))
        time.sleep(0.6)
        self.assertEqual(running.fake.runs(), [])

    def test_polls_while_a_tab_is_connected_and_stops_when_it_closes(self):
        running = InProcess(self, watch_seconds=0.2, keepalive_seconds=0.2)
        self.configure(running, status(PIPE), pipeline('running'))
        stream = EventStream(running.port, running.opened())
        self.addCleanup(stream.close)
        events = training_events(stream, 3)
        self.assertEqual(events[0], {'kind': 'following', 'pipeline': PIPE, 'source': 'stream'})
        self.assertEqual(events[1], {'kind': 'following', 'pipeline': PIPE, 'source': 'poll', 'why': 'older'})
        self.assertEqual(events[2]['kind'], 'polled')
        self.assertEqual(events[2]['document']['pipeline']['status'], 'running')
        polls = eventually(lambda: [run for run in running.fake.runs() if run[:2] == ['train', 'status']][2:],
                           what='three polls')
        self.assertTrue(polls)
        refused = [run for run in running.fake.runs() if run[:3] == ['train', 'pipeline', 'attach']]
        self.assertEqual(len(refused), 1, 'a refused attach is not asked again')
        stream.close()
        eventually(lambda: running.app.broker.tabs() == 0, what='the tab dropped')
        time.sleep(0.3)
        count = len(running.fake.runs())
        time.sleep(0.8)
        self.assertEqual(len(running.fake.runs()), count)

    def test_a_run_leaving_running_publishes_its_end(self):
        running = InProcess(self, watch_seconds=0.15)
        self.configure(running, [status(PIPE), status(PIPE), status(None, 'aborted')],
                       [pipeline('running'), pipeline('aborted')])
        stream = EventStream(running.port, running.opened())
        self.addCleanup(stream.close)
        seen = []
        while not seen or seen[-1]['kind'] != 'ended':
            seen.extend(training_events(stream, 1))
        self.assertEqual(seen[-1], {'kind': 'ended', 'pipeline': PIPE, 'status': 'aborted', 'cancelled': False})
        self.assertEqual([event['kind'] for event in seen if event['kind'] != 'polled'],
                         ['following', 'following', 'ended'])

    def test_a_run_with_no_log_is_polled(self):
        running = InProcess(self, watch_seconds=0.15)
        attached = json.dumps({'type': 'pipeline_attached', 'pipeline_id': PIPE, 'after': 0, 'status': 'running',
                               'live': True, 'logged': False, 'last_seq': 0, 'pipeline': {}})
        self.configure(running, status(PIPE), pipeline('running'), attach={'stdout': attached + '\n'})
        stream = EventStream(running.port, running.opened())
        self.addCleanup(stream.close)
        events = training_events(stream, 3)
        self.assertEqual([(event['kind'], event.get('source'), event.get('why')) for event in events],
                         [('following', 'stream', None), ('following', 'poll', 'unlogged'), ('polled', None, None)])


class TheKeptEvents(unittest.TestCase):

    def frame(self, data):
        return json.dumps(data).encode('utf-8')

    def test_the_following_frame_each_stages_latest_and_the_last_5000_others(self):
        kept = training.Kept()
        following = {'kind': 'following', 'pipeline': PIPE, 'source': 'stream'}
        kept.keep(following, self.frame(following))
        for index, state in [(1, 'pending'), (2, 'pending'), (1, 'training')]:
            data = {'kind': 'event', 'pipeline': PIPE, 'event': {'type': 'stage', 'index': index, 'state': state}}
            kept.keep(data, self.frame(data))
        for number in range(6000):
            data = {'kind': 'event', 'pipeline': PIPE, 'event': {'type': 'iteration', 'iteration': number}}
            kept.keep(data, self.frame(data))
        frames = [json.loads(frame) for frame in kept.frames()]
        self.assertEqual(frames[0], following)
        self.assertEqual([(f['event']['index'], f['event']['state']) for f in frames[1:3]], [(1, 'training'), (2, 'pending')])
        self.assertEqual(len(frames), 3 + training.KEPT_EVENTS)
        self.assertEqual(training.KEPT_EVENTS, 5000)
        self.assertEqual(frames[3]['event']['iteration'], 1000)
        again = {'kind': 'following', 'pipeline': 'other', 'source': 'poll'}
        kept.keep(again, self.frame(again))
        self.assertEqual([json.loads(frame) for frame in kept.frames()], [again])


class ATabFarBehind(unittest.TestCase):

    def test_a_stream_too_far_behind_is_ended_and_the_others_go_on(self):
        import threading
        from events import Broker
        broker = Broker(keepalive=5, queue_limit=3)
        released = threading.Event()
        written = []

        def slow(frame):
            written.append(frame)
            if b'hello' in frame:
                released.wait(DEADLINE)

        ended = threading.Event()
        thread = threading.Thread(target=lambda: (broker.serve(slow, {}), ended.set()))
        thread.daemon = True
        thread.start()
        eventually(lambda: broker.tabs() == 1, what='the slow tab open')
        for number in range(6):
            broker.publish('training', {'n': number})
        released.set()
        self.assertTrue(ended.wait(DEADLINE), 'the slow stream was not ended')
        self.assertLessEqual(len(written), 1 + 3)
        eventually(lambda: broker.tabs() == 0, what='the slow tab dropped')
        broker.close()


if __name__ == '__main__':
    unittest.main()
