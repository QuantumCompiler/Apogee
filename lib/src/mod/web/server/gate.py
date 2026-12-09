"""The request gate: the CLI's `request_refusal`, copied rule for rule.

Every rule here is the CLI's (lib/src/cli/source/presentation/httpserver/
mux.cpp, documented at mux.h's `request_refusal`), not re-derived: a page on
another site, or one reached through a rebinding name, is refused before any
route runs, in the CLI's words. The one divergence is the server's, not this
file's: it also asks for its cookie and its header (httpd.py), having no
device tokens.

Header values arrive as http.server parses them, ISO-8859-1 text, so each is
turned back into its bytes before it is read or echoed.
"""

# mux.cpp:677 -- `kEchoLimit`: the most of a refused value a refusal echoes back.
ECHO_LIMIT = 200


def _all_digits(text):
    # mux.cpp:687-694 -- `all_digits`: ASCII digits only, and at least one.
    return text != '' and all('0' <= c <= '9' for c in text)


def host_of_authority(authority):
    """The host of an authority -- `name`, `name:port`, `[v6]`, `[v6]:port` --
    lower-cased, brackets kept; empty when it is not one (mux.cpp:696-729)."""
    if authority.startswith('['):
        close = authority.find(']')
        if close == -1:
            return ''
        host = authority[:close + 1]
        rest = authority[close + 1:]
    else:
        colon = authority.find(':')
        host = authority if colon == -1 else authority[:colon]
        rest = '' if colon == -1 else authority[colon:]
    if rest != '':
        # One port, of digits only: `127.0.0.1:8080:9` is no address (mux.cpp:713-721).
        if rest[0] != ':':
            return ''
        rest = rest[1:]
        if not _all_digits(rest) or len(rest) > 5:
            return ''
    if host == '' or host == '[]':
        return ''
    # mux.cpp:679-685 -- `lower`: ASCII letters only, as std::tolower in the C locale.
    return ''.join(chr(ord(c) + 32) if 'A' <= c <= 'Z' else c for c in host)


def host_of_origin(origin):
    """The host of a serialized origin -- `scheme://authority` and nothing
    after it -- or empty: `null` names no host (mux.cpp:731-741)."""
    separator = origin.find('://')
    if separator == -1 or separator == 0:
        return ''
    authority = origin[separator + 3:]
    if any(c in authority for c in '/?#@'):
        return ''
    return host_of_authority(authority)


def is_dotted_loopback(host):
    """`127.a.b.c`, written as four decimal numbers each at most 255 (mux.cpp:743-772)."""
    octets = host.split('.')
    for octet in octets:
        if not _all_digits(octet) or len(octet) > 3 or int(octet) > 255:
            return False
    return len(octets) == 4 and int(octets[0]) == 127


def is_loopback_name(host):
    """A name only this machine answers to -- strictly: no prefix or suffix of
    one is one (mux.cpp:774-776)."""
    return host == 'localhost' or host == '[::1]' or is_dotted_loopback(host)


def echo(value):
    """A value the client set, safe to put back in a JSON body: its first 200
    bytes, mended to UTF-8 (mux.cpp:779-781, `harness::valid_utf8`). Python's
    decoder replaces each maximal subpart of an ill-formed sequence with one
    U+FFFD, the Unicode policy the CLI's `valid_utf8` follows, and an unfinished
    last character with one."""
    raw = value.encode('latin-1', 'replace') if isinstance(value, str) else bytes(value)
    return raw[:ECHO_LIMIT].decode('utf-8', 'replace')


def _text(value):
    """A header's bytes as the CLI reads them: each byte one character."""
    return value if isinstance(value, str) else bytes(value).decode('latin-1')


def request_refusal(hosts, origins, check_host=True):
    """Why a request is refused before any route runs, or '' when it may go on
    (mux.cpp:785-808). `hosts` and `origins` are every value of each header
    the request carried (none, usually one).

    A request with no Host is no browser's and passes; a present Origin passes
    when its host is a loopback name or the request's own Host (ports aside).
    Where a request repeats a header -- the CLI's map keeps one -- every value
    is held to the rule, the stricter reading."""
    host = ''
    for value in hosts:
        host = host_of_authority(_text(value))
        if check_host and not is_loopback_name(host):
            return ('request refused: this server answers only requests addressed to it on '
                    'loopback (Host ' + echo(value) + ')')
    for value in origins:
        origin = host_of_origin(_text(value))
        trusted = origin != '' and (is_loopback_name(origin) or (host != '' and origin == host))
        if not trusted:
            return ('request refused: this server answers no request from a page on another '
                    'site (Origin ' + echo(value) + ')')
    return ''
