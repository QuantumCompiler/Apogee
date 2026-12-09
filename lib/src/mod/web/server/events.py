"""`/events`: the Server-Sent Events every open tab holds, and the publish
function the server's events go through (3a: `job` started, line, ended; 3c:
`training`, the watch's, some kept for a tab that joins late).

The open streams are the tabs the idle stop counts. A stream is dropped when a
write to it fails, so a keep-alive comment goes out every `keepalive` seconds
(15) and a closed tab is noticed by the next one.
"""
import json
import queue
import threading

#: What a stream's queue gets when the server ends: the stream returns.
_END = object()
#: The most frames a stream may have waiting (3c): a tab that falls this far
#: behind (a long log replayed faster than it reads) is let go, its stream
#: ended; the browser opens it again and gets the kept events first.
QUEUE_LIMIT = 10000


class Broker(object):

    def __init__(self, keepalive=15.0, queue_limit=QUEUE_LIMIT):
        self.keepalive = keepalive
        self.queue_limit = queue_limit
        self.behind = set()
        self.lock = threading.Lock()
        self.queues = []
        self.closed = False
        self.on_change = lambda: None
        #: Told when a tab opens or closes (3c: the training watch wakes).
        self.listeners = []
        #: The frames a new stream gets before the live ones, asked under the lock (3c).
        self.replay = lambda: []

    def tabs(self):
        with self.lock:
            return len(self.queues)

    def publish(self, name, data, keep=None):
        """`data` sent to every open stream as the event `name`; `keep(frame)`,
        when given, is called under the same lock, so a stream opening now gets
        the frame either from the replay or live, never both or neither."""
        frame = ('event: %s\ndata: %s\n\n' % (name, json.dumps(data, sort_keys=True))).encode('utf-8')
        with self.lock:
            if keep is not None:
                keep(frame)
            for waiting in self.queues:
                if id(waiting) in self.behind:
                    continue
                if waiting.qsize() >= self.queue_limit:
                    self.behind.add(id(waiting))
                    waiting.put(_END)
                    continue
                waiting.put(frame)

    def _told(self):
        self.on_change()
        for listener in list(self.listeners):
            listener()

    def close(self):
        """Every stream ends: the server is stopping."""
        with self.lock:
            self.closed = True
            for waiting in self.queues:
                waiting.put(_END)

    def serve(self, write, hello):
        """One stream: `hello` first, then every published event and a
        keep-alive comment when nothing was sent for `keepalive` seconds, until
        a write fails or the server ends. `write(bytes)` raises OSError once
        the tab is gone."""
        waiting = queue.Queue()
        with self.lock:
            if self.closed:
                return
            self.queues.append(waiting)
            for frame in self.replay():
                waiting.put(frame)
        self._told()
        try:
            write(('event: hello\ndata: %s\n\n' % json.dumps(hello, sort_keys=True)).encode('utf-8'))
            while True:
                try:
                    frame = waiting.get(timeout=self.keepalive)
                except queue.Empty:
                    frame = b': keep-alive\n\n'
                if frame is _END:
                    return
                with self.lock:
                    if id(waiting) in self.behind:
                        return
                write(frame)
        except OSError:
            return
        finally:
            with self.lock:
                if waiting in self.queues:
                    self.queues.remove(waiting)
                self.behind.discard(id(waiting))
            self._told()
