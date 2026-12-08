"""The one decoder of the CLI's stream-json lines (the mod's 3c): the recorded
mock run decoded in order, unknown event types and fields passed over, a
torn last line held until its newline."""
import json
import os
import unittest

from support import TESTS

import stream

ATTACH = os.path.join(TESTS, 'fixtures', 'pipeline-attach.jsonl')


def recorded():
    with open(ATTACH, 'rb') as file:
        return file.read()


class TheRecordedRun(unittest.TestCase):

    def test_every_line_of_the_mock_run_is_decoded_in_order(self):
        lines = stream.Lines()
        events = [stream.decode(line) for line in lines.feed(recorded())]
        self.assertEqual(len(events), 65)
        self.assertNotIn(None, events)
        kinds = [event['type'] for event in events]
        self.assertEqual(kinds[0], 'pipeline_attached')
        self.assertEqual(kinds[1], 'job')
        self.assertEqual(kinds[-1], 'document')
        self.assertEqual({kind: kinds.count(kind) for kind in set(kinds)},
                         {'pipeline_attached': 1, 'job': 1, 'notice': 13, 'stage': 9, 'iteration': 40, 'document': 1})
        self.assertEqual([event['seq'] for event in events[1:]], list(range(1, 65)))

    def test_each_event_keeps_its_known_fields(self):
        events = [stream.decode(line) for line in stream.Lines().feed(recorded())]
        attached = events[0]
        self.assertEqual((attached['pipeline_id'], attached['status'], attached['live'], attached['logged'],
                          attached['last_seq']), ('pipe-20261208-123058', 'complete', False, True, 64))
        self.assertEqual(attached['pipeline']['pipeline']['status'], 'complete')
        self.assertEqual(events[1], {'type': 'job', 'verb': 'train pipeline run', 'protocol_version': 1,
                                     'schema': '2026-12-05', 'seq': 1})
        training = [event for event in events if event['type'] == 'stage'][2]
        self.assertEqual(training, {'type': 'stage', 'index': 1, 'count': 2, 'label': 'a', 'state': 'training',
                                    'pipeline_run_id': 'pipe-20261208-123058', 'run_id': 'pipe-20261208-123058-s0',
                                    'seq': 5})
        first = [event for event in events if event['type'] == 'iteration'][0]
        self.assertEqual(first, {'type': 'iteration', 'iteration': 1, 'iterations': 20, 'loss': 2.3200000000000003,
                                 'lr': 0.0001, 'throughput': 10.0, 'stage': 1, 'seq': 8})
        passed = [event for event in events if event['type'] == 'stage' and event['state'] == 'passed'][-1]
        self.assertEqual(passed['cumulative_score'], 1.0)
        self.assertEqual(events[-1]['document']['pipeline']['status'], 'complete')


class Tolerance(unittest.TestCase):

    def test_unknown_types_and_lines_that_are_no_event_are_passed_over(self):
        for line in [b'{"type":"pass","state":"collecting","text":"x"}', b'{"type":"future-thing"}', b'not json',
                     b'[1,2]', b'{"no":"type"}', b'', b'{"type":7}']:
            self.assertIsNone(stream.decode(line), line)

    def test_unknown_fields_are_dropped_and_wrongly_typed_known_ones_left_out(self):
        event = stream.decode(json.dumps({'type': 'iteration', 'iteration': 3, 'loss': 'high', 'lr': None,
                                          'colour': 'red', 'stage': 2}).encode('utf-8'))
        self.assertEqual(event, {'type': 'iteration', 'iteration': 3, 'stage': 2})
        self.assertEqual(stream.decode(b'{"type":"notice","text":"hi","extra":{"a":1}}'), {'type': 'notice', 'text': 'hi'})
        self.assertEqual(stream.decode(b'{"type":"error","message":"cancelled; recorded as aborted"}'),
                         {'type': 'error', 'message': 'cancelled; recorded as aborted'})

    def test_a_flag_is_not_a_number_and_a_number_is_not_a_flag(self):
        self.assertEqual(stream.decode(b'{"type":"iteration","iteration":true,"stage":1}'), {'type': 'iteration', 'stage': 1})
        self.assertEqual(stream.decode(b'{"type":"pipeline_attached","pipeline_id":"p","live":1,"logged":true}'),
                         {'type': 'pipeline_attached', 'pipeline_id': 'p', 'logged': True})

    def test_bytes_that_are_not_utf8_are_mended(self):
        self.assertEqual(stream.decode(b'{"type":"notice","text":"a\xffb"}'), {'type': 'notice', 'text': 'a�b'})


class TornLines(unittest.TestCase):

    def test_a_torn_last_line_is_held_until_its_newline(self):
        lines = stream.Lines()
        self.assertEqual(lines.feed(b'{"type":"notice","text":"one"}\n{"type":"noti'), [b'{"type":"notice","text":"one"}'])
        self.assertEqual(lines.feed(b'ce","text":"two"'), [])
        self.assertEqual(lines.feed(b'}\n'), [b'{"type":"notice","text":"two"}'])
        self.assertEqual(lines.held(), b'')

    def test_crlf_and_empty_lines(self):
        self.assertEqual(stream.Lines().feed(b'a\r\n\nb\n'), [b'a', b'b'])

    def test_the_whole_run_fed_a_byte_at_a_time_is_the_same_run(self):
        data = recorded()
        lines = stream.Lines()
        got = []
        for index in range(len(data)):
            got.extend(lines.feed(data[index:index + 1]))
        self.assertEqual(got, stream.Lines().feed(data))
        self.assertEqual(len(got), 65)


if __name__ == '__main__':
    unittest.main()
