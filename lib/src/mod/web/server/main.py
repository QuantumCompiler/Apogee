"""The Apogee web server: the mod's browser UI, served on 127.0.0.1 (the mod's 3a).

    python3 -E -s <plugin root>/web/server/main.py start --binary <path> --channel <release|dev> --data <dir>
        [--idle-seconds 1800] [--heartbeat-seconds 10] [--foreground]
    python3 -E -s <plugin root>/web/server/main.py stop --data <dir>
    python3 -E -s <plugin root>/web/server/main.py status --data <dir>

Exit statuses: 0 done, 1 failed (the words on stderr), 2 usage, 3 this Python
is too old, 4 the binary refused, 5 a server for another binary is running.

The zip writes every entry 0644, so this file is always run by `python3`,
never executed. This file is written in syntax any Python 3 parses, and
imports nothing but `sys` before the version check: an older Python is told
what it is and what is needed, never a syntax error.
"""
import sys

#: The floor: macOS's own /usr/bin/python3 is 3.9.6.
NEEDED = (3, 9)


def version_refusal(found):
    """The words for a Python older than NEEDED, or None when `found` will do."""
    if tuple(found[:2]) >= NEEDED:
        return None
    return 'the Apogee web server needs Python %d.%d or newer; this is Python %s' % (
        NEEDED[0], NEEDED[1], '.'.join(str(part) for part in found[:3]))


def main(argv, found=None):
    refusal = version_refusal(sys.version_info if found is None else found)
    if refusal is not None:
        sys.stderr.write('web: ' + refusal + '\n')
        return 3
    import daemon
    return daemon.main(argv)


if __name__ == '__main__':
    sys.exit(main(sys.argv[1:]))
