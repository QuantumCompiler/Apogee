"""`/events`: the Server-Sent Events every open tab holds, and the publish
function the server's events go through (3a: `job` started, line, ended; the
siblings add theirs).

The open streams are the tabs the idle stop counts. A stream is dropped when a
write to it fails, so a keep-alive comment goes out every `keepalive` seconds
(15) and a closed tab is noticed by the next one.
"""
import json
import queue
import threading

#: What a stream's queue gets when the server ends: the stream returns.
_END = object()


class Broker(object):

    def __init__(self, keepalive=15.0):
        self.keepalive = keepalive
        self.lock = threading.Lock()
        self.queues = []
        self.closed = False
        self.on_change = lambda: None

    def tabs(self):
        with self.lock:
            return len(self.queues)

    def publish(self, name, data):
        """`data` sent to every open stream as the event `name`."""
        frame = ('event: %s\ndata: %s\n\n' % (name, json.dumps(data, sort_keys=True))).encode('utf-8')
        with self.lock:
            for waiting in self.queues:
                waiting.put(frame)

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
        self.on_change()
        try:
            write(('event: hello\ndata: %s\n\n' % json.dumps(hello, sort_keys=True)).encode('utf-8'))
            while True:
                try:
                    frame = waiting.get(timeout=self.keepalive)
                except queue.Empty:
                    frame = b': keep-alive\n\n'
                if frame is _END:
                    return
                write(frame)
        except OSError:
            return
        finally:
            with self.lock:
                if waiting in self.queues:
                    self.queues.remove(waiting)
            self.on_change()
