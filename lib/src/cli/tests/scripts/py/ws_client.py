"""A WebSocket client in the standard library alone, for the machine mode over
the network (59b): what a paired device speaks to `serve`'s
`/v1/harness/machine` -- one text message per JSONL line.

Enough of RFC 6455 for the checks and no more: the upgrade, masked text
frames out, text, ping and close frames in (a ping answered with its pong),
an abrupt drop (`drop`, no close frame, as a phone leaving the network does),
and TLS through `ssl` for `wss://`. No third-party module, so the suite needs
nothing installed.
"""

import base64
import json
import os
import socket
import ssl
import struct
import time


class UpgradeRefused(Exception):
    """The server answered the upgrade with something other than 101."""

    def __init__(self, status, body):
        super().__init__(f"upgrade refused: {status} {body[:200]!r}")
        self.status = status
        self.body = body


class Closed(Exception):
    """The server closed the connection; `reason` is its close frame's."""

    def __init__(self, reason=""):
        super().__init__(f"closed: {reason}")
        self.reason = reason


def http_get(host, port, path, token=None, tls=False, timeout=10):
    """A plain GET -- the listing -- answered as (status, body)."""
    sock = _open(host, port, tls, timeout)
    try:
        headers = [f"GET {path} HTTP/1.1", f"Host: {host}:{port}", "Connection: close"]
        if token:
            headers.append(f"Authorization: Bearer {token}")
        sock.sendall(("\r\n".join(headers) + "\r\n\r\n").encode())
        data = b""
        while True:
            chunk = sock.recv(65536)
            if not chunk:
                break
            data += chunk
    finally:
        sock.close()
    head, _, body = data.partition(b"\r\n\r\n")
    status = int(head.split(b" ")[1])
    if b"transfer-encoding: chunked" in head.lower():
        body = _dechunk(body)
    return status, body.decode("utf-8", "replace")


def _dechunk(body):
    out = b""
    while body:
        size_line, _, rest = body.partition(b"\r\n")
        size = int(size_line.split(b";")[0], 16)
        if size == 0:
            break
        out += rest[:size]
        body = rest[size + 2:]
    return out


def _open(host, port, tls, timeout):
    sock = socket.create_connection((host, port), timeout=timeout)
    if tls:
        context = ssl.create_default_context()
        # The device trusts the pin, not a chain: the check compares the
        # certificate's key itself where it cares.
        context.check_hostname = False
        context.verify_mode = ssl.CERT_NONE
        sock = context.wrap_socket(sock, server_hostname=host)
    return sock


class Connection:
    """One device's connection to `/v1/harness/machine`."""

    def __init__(self, host, port, token=None, tls=False, path="/v1/harness/machine",
                 timeout=10, extra_headers=()):
        self.sock = _open(host, port, tls, timeout)
        self.buffer = b""
        self.closed = False
        key = base64.b64encode(os.urandom(16)).decode()
        headers = [f"GET {path} HTTP/1.1", f"Host: {host}:{port}", "Upgrade: websocket",
                   "Connection: Upgrade", f"Sec-WebSocket-Key: {key}",
                   "Sec-WebSocket-Version: 13"]
        if token:
            headers.append(f"Authorization: Bearer {token}")
        headers.extend(extra_headers)
        self.sock.sendall(("\r\n".join(headers) + "\r\n\r\n").encode())
        head = self._read_until(b"\r\n\r\n")
        status = int(head.split(b" ")[1])
        if status != 101:
            body = self.buffer
            try:
                self.sock.settimeout(2)
                while True:
                    chunk = self.sock.recv(65536)
                    if not chunk:
                        break
                    body += chunk
            except (socket.timeout, OSError):
                pass
            self.sock.close()
            self.closed = True
            raise UpgradeRefused(status, body.decode("utf-8", "replace"))

    def _read_until(self, marker):
        while marker not in self.buffer:
            chunk = self.sock.recv(65536)
            if not chunk:
                raise Closed("eof during the upgrade")
            self.buffer += chunk
        head, _, rest = self.buffer.partition(marker)
        self.buffer = rest
        return head

    def _read_exact(self, size):
        while len(self.buffer) < size:
            chunk = self.sock.recv(65536)
            if not chunk:
                raise Closed("eof")
            self.buffer += chunk
        out, self.buffer = self.buffer[:size], self.buffer[size:]
        return out

    def _send_frame(self, opcode, payload):
        mask = os.urandom(4)
        header = bytes([0x80 | opcode])
        size = len(payload)
        if size < 126:
            header += bytes([0x80 | size])
        elif size < 65536:
            header += bytes([0x80 | 126]) + struct.pack(">H", size)
        else:
            header += bytes([0x80 | 127]) + struct.pack(">Q", size)
        masked = bytes(b ^ mask[i % 4] for i, b in enumerate(payload))
        self.sock.sendall(header + mask + masked)

    def send(self, line):
        """One JSONL line: a dict is dumped, a string sent as it is."""
        text = line if isinstance(line, str) else json.dumps(line)
        self._send_frame(0x1, text.encode("utf-8"))

    def recv(self, timeout=10):
        """The next text message, parsed; Closed when the server closed."""
        deadline = time.monotonic() + timeout
        message = b""
        while True:
            remaining = deadline - time.monotonic()
            if remaining <= 0:
                raise TimeoutError("no message in time")
            self.sock.settimeout(remaining)
            first, second = self._read_exact(2)
            opcode = first & 0x0F
            size = second & 0x7F
            if size == 126:
                size = struct.unpack(">H", self._read_exact(2))[0]
            elif size == 127:
                size = struct.unpack(">Q", self._read_exact(8))[0]
            payload = self._read_exact(size)
            if opcode == 0x9:
                self._send_frame(0xA, payload)
                continue
            if opcode == 0xA:
                continue
            if opcode == 0x8:
                self.closed = True
                reason = payload[2:].decode("utf-8", "replace") if len(payload) > 2 else ""
                try:
                    self._send_frame(0x8, payload[:2])
                except OSError:
                    pass
                self.sock.close()
                raise Closed(reason)
            message += payload
            if first & 0x80:
                return json.loads(message.decode("utf-8"))

    def until(self, predicate, timeout=20):
        """Every message up to and including the first `predicate` takes."""
        seen = []
        deadline = time.monotonic() + timeout
        while True:
            event = self.recv(max(0.1, deadline - time.monotonic()))
            seen.append(event)
            if predicate(event):
                return seen

    def until_type(self, kind, timeout=20):
        return self.until(lambda e: e.get("type") == kind, timeout)

    def close(self):
        if not self.closed:
            try:
                self._send_frame(0x8, struct.pack(">H", 1000))
            except OSError:
                pass
            self.sock.close()
            self.closed = True

    def drop(self):
        """Gone with no close frame, as a phone leaving the network."""
        if not self.closed:
            try:
                self.sock.shutdown(socket.SHUT_RDWR)
            except OSError:
                pass
            self.sock.close()
            self.closed = True
