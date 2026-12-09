"""The training watch (the mod's 3c): a training run started elsewhere (the
CLI, the TUI, the app; the browser starts none in v0.2.4), watched for the
page while a tab is connected, and not at all when none is.

Each pass, every `interval` seconds (5) while a tab holds /events:

1. `train status` names the active pipeline (`active_pipeline`).
2. A pipeline newly active is followed: `following` is published, and what
   was kept for the last one is let go.
3. Followed from its stream where it can be: `train pipeline attach <id>
   --output-format stream-json` (the CLI's 65c), the binary's own tail of
   `training/pipelines/<id>/events.jsonl` -- its lines so far, then each as it
   is written, ending once the run lets go of its lock. The server never
   opens the file itself: the mod reaches Apogee through the binary. Each
   line is decoded by stream.py and published at once as an `event`.
4. Otherwise polled: an apogee older than attach (exit 106 or 109, no line),
   or a run from before the log (`logged: false`), is read through `train
   pipeline status <id>` each pass and published as `polled`.
5. A run's end is published once as `ended`: from its stream's `document`, or
   when `train status` no longer names it active, from its status read then.

Everything published for the followed pipeline is kept (the `following`
frame, each stage's latest, the last 5,000 others, the end), so a tab that
joins late gets it first (events.Broker.replay). Published on /events as
`training`: `{"kind": "following" | "event" | "polled" | "ended", "pipeline"}`
with `source` (`stream` or `poll`, and a poll's `why`: `older` or
`unlogged`), `event`, `document`, or `status` and `cancelled`.
"""
import collections
import subprocess
import threading

import commands
import stream

#: How many of the followed pipeline's events (other than its stages') a late tab gets.
KEPT_EVENTS = 5000
#: The exits of a binary whose parser refused the words: older than attach.
REFUSED_WORDS = (106, 109)
#: How long a stopped attach (and the watch's own thread) has to end: the
#: server's `stop` waits 5 s for the whole server.
STOP_SECONDS = 1.0


class Kept(object):
    """What a tab joining late is sent, in order: the `following` frame, each
    stage's latest, the latest poll, the last KEPT_EVENTS other events, the end.
    Changed and read only under the broker's lock."""

    def __init__(self):
        self._reset(None)

    def _reset(self, head):
        self.head = head
        self.stages = {}
        self.polled = None
        self.ring = collections.deque(maxlen=KEPT_EVENTS)
        self.ended = None

    def keep(self, data, frame):
        kind = data.get('kind')
        event = data.get('event') or {}
        if kind == 'following':
            self._reset(frame)
        elif kind == 'event' and event.get('type') == 'stage':
            self.stages[event.get('index')] = frame
        elif kind == 'polled':
            self.polled = frame
        elif kind == 'ended':
            self.ended = frame
        else:
            self.ring.append(frame)

    def frames(self):
        if self.head is None:
            return []
        stages = [self.stages[key] for key in sorted(self.stages, key=lambda key: (key is None, key or 0))]
        tail = [self.ended] if self.ended is not None else []
        return [self.head] + stages + ([self.polled] if self.polled is not None else []) + list(self.ring) + tail


class Attach(object):
    """One `train pipeline attach` child, read line by line on its own thread."""

    def __init__(self, binary, pipeline, after, on_event, on_done):
        self.pipeline = pipeline
        self.on_event = on_event
        self.on_done = on_done
        self.lines = 0
        self.last_seq = after
        self.logged = True
        self.document = None
        self.error = None
        self.exit_code = None
        argv, _ = commands.WATCHES['attach'].argv({'id': pipeline})
        if after > 0:
            argv = argv + ['--after', str(after)]
        self.child = subprocess.Popen([binary] + argv, stdin=subprocess.DEVNULL, stdout=subprocess.PIPE,
                                      stderr=subprocess.DEVNULL, shell=False)
        self.thread = threading.Thread(target=self._read)
        self.thread.daemon = True
        self.thread.start()

    def _read(self):
        lines = stream.Lines()
        for data in iter(lambda: self.child.stdout.read1(65536), b''):
            for line in lines.feed(data):
                self.lines += 1
                event = stream.decode(line)
                if event is None:
                    continue
                if isinstance(event.get('seq'), int):
                    self.last_seq = max(self.last_seq, event['seq'])
                if event['type'] == 'pipeline_attached':
                    self.logged = event.get('logged', True)
                    continue
                if event['type'] == 'error':
                    self.error = event.get('message')
                if event['type'] == 'document':
                    self.document = event.get('document')
                self.on_event(self, event)
        self.child.stdout.close()
        self.exit_code = self.child.wait()
        self.on_done()

    def alive(self):
        return self.exit_code is None

    def refused(self):
        """Whether the binary's parser refused attach: older than 65c."""
        return self.lines == 0 and self.exit_code in REFUSED_WORDS

    def stop(self):
        if self.child.poll() is None:
            self.child.terminate()
            try:
                self.child.wait(STOP_SECONDS)
            except subprocess.TimeoutExpired:
                self.child.kill()
        self.thread.join(STOP_SECONDS)


def _status_of(document):
    """A pipeline document's own status (`train pipeline status`'s, or a stream's closing one)."""
    inner = document.get('pipeline') if isinstance(document, dict) else None
    value = inner.get('status') if isinstance(inner, dict) else None
    return value if isinstance(value, str) else None


class Watch(object):

    def __init__(self, binary, broker, log, interval=5.0, read_timeout=commands.READ_SECONDS):
        self.binary = binary
        self.broker = broker
        self.log = log
        self.interval = interval
        self.read_timeout = read_timeout
        self.kept = Kept()
        self.lock = threading.Lock()
        self._wake = threading.Event()
        self._stopped = threading.Event()
        self._thread = None
        self.attach = None
        self.attach_refused = False
        self.followed = None
        self.source = None
        self.ended = False
        self._seq = 0
        self.unlogged = set()
        broker.replay = self.kept.frames
        broker.listeners.append(self.wake)

    # --- its life ----------------------------------------------------------

    def start(self):
        self._thread = threading.Thread(target=self._loop)
        self._thread.daemon = True
        self._thread.start()

    def wake(self):
        self._wake.set()

    def stop(self):
        self._stopped.set()
        self._wake.set()
        self._end_attach()
        if self._thread is not None:
            self._thread.join(STOP_SECONDS)
        # One a pass under way started since.
        self._end_attach()

    def child_pid(self):
        """The attach child's pid while one runs (for the tests), else None."""
        attach = self.attach
        return attach.child.pid if attach is not None and attach.child.poll() is None else None

    def _sleep(self, seconds):
        self._wake.wait(seconds)
        self._wake.clear()

    def _loop(self):
        while not self._stopped.is_set():
            try:
                if self.broker.tabs() == 0:
                    # Nothing runs without a tab. What was followed is kept: a tab back
                    # (a reload) gets it, and the stream is taken up after its last seq.
                    self._end_attach()
                    self._sleep(None)
                    continue
                if self.attach is not None and self.attach.alive():
                    self._sleep(self.interval)
                    continue
                if self.attach is not None:
                    self._attach_ended()
                    continue
                self._pass()
            except Exception as error:  # the watch outlives a bad pass
                self.log('training watch: %s' % error)
            self._sleep(self.interval)

    # --- a pass ------------------------------------------------------------

    def _read(self, name, **given):
        row = commands.READS[name]
        argv, _ = row.argv(given)
        code, answer = commands.run_read(self.binary, row, argv, timeout=self.read_timeout)
        document = answer.get('document') if code == 200 else None
        return document if isinstance(document, dict) else None

    def _pass(self):
        status = self._read('training')
        if status is None:
            return
        active = status.get('active_pipeline')
        active = active if commands.is_name(active) else None
        if active is not None:
            if active != self.followed or self.ended:
                if self.attach_refused:
                    self._follow(active, 'poll', 'older')
                elif active in self.unlogged:
                    self._follow(active, 'poll', 'unlogged')
                else:
                    self._follow(active, 'stream')
            if self.source == 'stream':
                self.attach = Attach(self.binary, active, self._last_seq(), self._on_event, self.wake)
                return
            document = self._read('pipeline', id=active)
            if document is not None:
                self._publish({'kind': 'polled', 'pipeline': active, 'document': document})
            return
        if self.followed is not None and not self.ended:
            document = self._read('pipeline', id=self.followed)
            self._end(_status_of(document), False)

    def _last_seq(self):
        return self._seq if self.source == 'stream' else 0

    def _follow(self, pipeline, source, why=None):
        """`why` a poll: `older` (this apogee cannot attach) or `unlogged` (a run from before the log)."""
        self.followed = pipeline
        self.source = source
        self.ended = False
        self._seq = 0
        self.log('training watch: following %s (%s)' % (pipeline, source))
        data = {'kind': 'following', 'pipeline': pipeline, 'source': source}
        if why is not None:
            data['why'] = why
        self._publish(data)

    def _on_event(self, attach, event):
        if isinstance(event.get('seq'), int):
            self._seq = max(self._seq, event['seq'])
        self._publish({'kind': 'event', 'pipeline': attach.pipeline, 'event': event})

    def _attach_ended(self):
        attach, self.attach = self.attach, None
        attach.stop()
        if attach.document is not None and attach.pipeline == self.followed:
            # Its end, from its closing document: the error after it, if any, says
            # whether a Ctrl-C (recorded as aborted) cancelled it.
            self._end(_status_of(attach.document), (attach.error or '').startswith('cancelled'))
        elif attach.refused():
            self.attach_refused = True
            self.log('training watch: this apogee cannot attach (exit %s): polling' % attach.exit_code)
            self._follow(attach.pipeline, 'poll', 'older')
        elif not attach.logged:
            self.unlogged.add(attach.pipeline)
            self._follow(attach.pipeline, 'poll', 'unlogged')

    def _end(self, state, cancelled):
        if self.ended or self.followed is None:
            return
        self.ended = True
        self._publish({'kind': 'ended', 'pipeline': self.followed, 'status': state, 'cancelled': cancelled})

    def _end_attach(self):
        attach, self.attach = self.attach, None
        if attach is not None:
            attach.stop()

    def _publish(self, data):
        self.broker.publish('training', data, keep=lambda frame: self.kept.keep(data, frame))
