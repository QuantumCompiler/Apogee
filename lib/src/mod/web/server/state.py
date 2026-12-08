"""The state file, `<data>/web.json`: what the mod reads to find the server.

Written whole each time (a temp file in the same folder, mode 0600, then
`os.replace`), so a reader sees the last state or the one before it, never a
torn one; read tolerantly (anything that is not a JSON object is no state);
removed on exit only by the process it names.
"""
import calendar
import json
import os
import tempfile
import time

SHAPE = 'web-1'
NAME = 'web.json'

#: The mod treats a server as alive while its heartbeat is at most this old (3d's rule).
ALIVE_SECONDS = 30


def path_of(data):
    return os.path.join(data, NAME)


def utc_now():
    """UTC, ISO 8601 to the second."""
    return time.strftime('%Y-%m-%dT%H:%M:%SZ', time.gmtime())


def age_of(stamp):
    """Seconds since an ISO 8601 UTC stamp, or None when it is not one."""
    try:
        parsed = time.strptime(stamp, '%Y-%m-%dT%H:%M:%SZ')
    except (TypeError, ValueError):
        return None
    return time.time() - calendar.timegm(parsed)


def write(data, state):
    """`state` written atomically to `<data>/web.json`, mode 0600."""
    handle, temp = tempfile.mkstemp(prefix='.web.json.', dir=data)
    try:
        with os.fdopen(handle, 'w') as file:
            os.fchmod(file.fileno(), 0o600)
            json.dump(state, file, sort_keys=True)
            file.write('\n')
            file.flush()
            os.fsync(file.fileno())
        os.replace(temp, path_of(data))
    except BaseException:
        try:
            os.remove(temp)
        except OSError:
            pass
        raise


def read(data):
    """The state as a dict, or None: missing, unreadable or not a JSON object."""
    try:
        with open(path_of(data)) as file:
            state = json.load(file)
    except (OSError, ValueError):
        return None
    return state if isinstance(state, dict) else None


def remove(data):
    try:
        os.remove(path_of(data))
    except FileNotFoundError:
        pass


def remove_if_mine(data, pid):
    """Removes the state only when it names `pid` (a newer server's is left)."""
    state = read(data)
    if state is not None and state.get('pid') == pid:
        remove(data)


def pid_running(pid):
    if not isinstance(pid, int) or isinstance(pid, bool) or pid <= 1:
        return False
    try:
        os.kill(pid, 0)
    except ProcessLookupError:
        return False
    except PermissionError:
        return True
    return True


def is_alive(state):
    """A server is alive when its pid runs and its heartbeat is fresh: a live
    pid with a stale heartbeat is another process the system gave the number
    to since, never signalled."""
    if state is None or not pid_running(state.get('pid')):
        return False
    age = age_of(state.get('heartbeat_at'))
    return age is not None and age <= ALIVE_SECONDS


def public(state):
    """The state without its token: what `status`, `start`'s answer and
    `/api/state` say."""
    return {key: value for key, value in state.items() if key != 'token'}
