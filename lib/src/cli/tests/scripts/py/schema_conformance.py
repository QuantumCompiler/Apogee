#!/usr/bin/env python3
"""Pins the documented protocol against the one the code actually speaks.

A protocol document that drifts from its implementation is worse than none: a
GUI author trusts it, builds against it, and debugs Apogee for a fault that is
in the prose. So the document is not decorative here -- every event type the
emitter can produce must appear in it, and every type it describes must exist.

Deliberately structural, not semantic. It checks the *vocabulary* in both
directions, which is the part that silently rots when someone adds an event and
forgets the doc. Field-level meaning is pinned by machine_mode_test.cpp, where
the values are actually available to assert on.

Since 28d it also holds the declaration `capabilities` announces, and since
28g that declaration is `machine/protocol.cpp` -- read from beside
`json_reporter.cpp` -- and, given the binary, the schema it prints
(`apogee __machine-schema`): the third view of the one vocabulary, held to the
code and the document, its tolerance and its strictness checked with a stock
validator when one is installed (said when not). Since M27 the binary's reads
too: every command it names as printing a JSON document is described.

Since 59c `kChannelOutbound` too: the events only a served session's emitter
writes, held to the emitter beside kOutbound and to the schema.

Since 59e `kAttachOutbound` too: `task_attached`, the line only `task attach`
writes, held to the emitter and to the schema like the channel's.

Since 59b the network transport's own lines too: `kNetworkOutbound` and
`kNetworkInbound`, held to what serve's relay (`httpserver/machine_sessions.cpp`)
writes and reads, to the document, and to the schema.

Usage: schema_conformance.py <json_reporter.cpp> <machine-mode.md> [<apogee>]
"""

import json
import os
import re
import subprocess
import sys
import tempfile


def main():
    if len(sys.argv) not in (3, 4):
        print(__doc__)
        return 2
    source, document = sys.argv[1], sys.argv[2]
    binary = sys.argv[3] if len(sys.argv) == 4 else None
    declaration = os.path.join(os.path.dirname(source), "protocol.cpp")
    with open(declaration, encoding="utf-8") as handle:
        protocol = handle.read()

    with open(source, encoding="utf-8") as handle:
        code = handle.read()
    with open(document, encoding="utf-8") as handle:
        prose = handle.read()

    # What the emitter can produce, and what it accepts from a driver.
    emitted = set(re.findall(r'event\("([a-z_]+)"\)', code))
    accepted = set(re.findall(r'type == "([a-z_]+)"', code))

    if not emitted:
        print("schema_conformance: found no event types in the source -- has the "
              "emitter changed shape? This check is now blind.", file=sys.stderr)
        return 1

    # What the document describes: the JSONL fences plus the reference table.
    documented = set(re.findall(r'\{"type":"([a-z_]+)"', prose))
    documented |= set(re.findall(r'^\| `([a-z_]+)`', prose, re.MULTILINE))

    failures = []

    # The declarations (28d): the vocabulary `capabilities` announces is a
    # table in the source, and it must be exactly what the emitter and the
    # parser speak -- a type announced but never written, or written but not
    # announced, misleads a host that trusts the session event.
    def declared(name):
        match = re.search(name + r"\{\{(.*?)\n\}\};", protocol, re.DOTALL)
        if match is None:
            failures.append(f"{declaration} declares no {name} -- the declaration moved; "
                            f"this check is now blind to it")
            return set()
        return set(re.findall(r'LineSpec\{"([a-z_]+)"', match.group(1)))

    declared_out = declared("kOutbound")
    declared_in = declared("kInbound")
    # The events only a served session writes (59c): written by the same
    # emitter, declared apart so a standalone session announces none of them.
    declared_channel = declared("kChannelOutbound")
    # The line only `task attach` writes (59e): declared apart, so no
    # session announces it.
    declared_attach = declared("kAttachOutbound")
    declared_channel = declared_channel | declared_attach

    # The network transport's own lines (59b): declared beside the stdio
    # vocabulary, written and read by serve's relay, never by the child.
    relay_path = os.path.join(os.path.dirname(os.path.dirname(source)), "httpserver",
                              "machine_sessions.cpp")
    with open(relay_path, encoding="utf-8") as handle:
        relay = handle.read()
    net_emitted = set(re.findall(r'net_event\("(net_[a-z_]+)"\)', relay))
    net_accepted = set(re.findall(r'type == "(net_[a-z_]+)"', relay))
    if not net_emitted or not net_accepted:
        failures.append(f"{relay_path} writes or reads no net_ line -- the relay changed "
                        f"shape; this check is now blind to it")
    declared_net_out = declared("kNetworkOutbound")
    declared_net_in = declared("kNetworkInbound")
    for kind in sorted(net_emitted ^ declared_net_out):
        failures.append(f"'{kind}' is in one of kNetworkOutbound and the relay's writes but not "
                        f"the other")
    for kind in sorted(net_accepted ^ declared_net_in):
        failures.append(f"'{kind}' is in one of kNetworkInbound and the relay's reads but not "
                        f"the other")
    for field in ("seq", "line_id"):
        if f"`{field}`" not in prose:
            failures.append(f"the network's '{field}' is never named in {document}")
    for kind in sorted(emitted - declared_out - declared_channel):
        failures.append(f"the emitter produces '{kind}' but neither kOutbound nor "
                        f"kChannelOutbound declares it")
    for kind in sorted(declared_out - emitted):
        failures.append(f"kOutbound declares '{kind}' but nothing emits it")
    for kind in sorted(declared_channel - emitted):
        failures.append(f"kChannelOutbound declares '{kind}' but nothing emits it")
    for kind in sorted(declared_channel & declared_out):
        failures.append(f"'{kind}' is declared in both kOutbound and kChannelOutbound")
    # Device tools' lines (60b): declared apart, announced only by a session
    # offering them. The session writes `tool_request`/`tool_cancel` and reads
    # the device's `tools`/`tool_progress`/`tool_result`; the device's host
    # (`__device-tools`) the other way round -- one parser reads all five.
    declared_dev_out = declared("kDeviceOutbound")
    declared_dev_in = declared("kDeviceInbound")
    device_dir = os.path.join(os.path.dirname(os.path.dirname(os.path.dirname(source))),
                              "business", "devicetools")
    host_cmd = os.path.join(os.path.dirname(os.path.dirname(source)), "cli",
                            "device_tools_cmd.cpp")
    device_code = {}
    for name, path in (("server", os.path.join(device_dir, "remote.cpp")),
                       ("host", os.path.join(device_dir, "host.cpp")),
                       ("host_cmd", host_cmd)):
        with open(path, encoding="utf-8") as handle:
            device_code[name] = handle.read()
    for kind in sorted(declared_dev_out):
        if f'"{kind}"' not in device_code["server"]:
            failures.append(f"kDeviceOutbound declares '{kind}' but the session never writes it")
    for kind in sorted(declared_dev_in):
        if f'"{kind}"' not in device_code["host"] + device_code["host_cmd"]:
            failures.append(f"kDeviceInbound declares '{kind}' but the device's host never "
                            f"writes it")
    for kind in sorted((declared_dev_in | declared_dev_out) - accepted):
        failures.append(f"the device line '{kind}' is declared but the parser never reads it")
    for kind in sorted((accepted - declared_dev_in - declared_dev_out) ^ declared_in):
        failures.append(f"'{kind}' is in one of kInbound and the parser but not the other")

    # The schema the binary prints (28g): exactly the declaration, a valid
    # 2020-12 document, tolerant of what a later build adds and strict about
    # what this one promises.
    if binary is not None:
        printed = subprocess.run([binary, "__machine-schema"], capture_output=True, text=True,
                                 stdin=subprocess.DEVNULL, timeout=60)
        if printed.returncode != 0:
            failures.append(f"__machine-schema failed: {printed.stderr.strip()}")
        else:
            schema = json.loads(printed.stdout)
            defs = schema.get("$defs", {})
            schema_out = {k[len("event_"):] for k in defs if k.startswith("event_")}
            schema_in = {k[len("line_"):] for k in defs if k.startswith("line_")}
            for kind in sorted(schema_out ^ (emitted | net_emitted | declared_dev_out)):
                failures.append(f"the schema and the emitters disagree on '{kind}'")
            for kind in sorted(schema_in ^ ((accepted - declared_dev_out) | net_accepted)):
                failures.append(f"the schema and the parser disagree on inbound '{kind}'")
            for kind in sorted((schema_out | schema_in) - documented):
                failures.append(f"the schema names '{kind}' but {document} never describes it")
            try:
                from jsonschema import Draft202012Validator
            except ImportError:
                print("schema conformance: no jsonschema module -- the schema's validity and "
                      "tolerance were NOT checked (pip install jsonschema to check them)",
                      file=sys.stderr)
            else:
                Draft202012Validator.check_schema(schema)
                valid = Draft202012Validator(schema)
                def ok(event):
                    return not list(valid.iter_errors(event))
                if not ok({"type": "a_type_from_a_later_build", "anything": 1}):
                    failures.append("the schema rejects an unknown event type")
                if not ok({"type": "error", "message": "x", "field_from_later": True}):
                    failures.append("the schema rejects an unknown field on a known event")
                if ok({"type": "result", "model": "m", "finish_reason": "stop"}):
                    failures.append("the schema accepts a result with no text")
                if ok({"type": "answer_delta", "text": 7}):
                    failures.append("the schema accepts an answer_delta whose text is a number")
                # One tool, described (60a): a definition validates against
                # its $def, a later field included, and one with no name or
                # a schema that is no object does not.
                definition = defs.get("tool_definition")
                if definition is None:
                    failures.append("the schema has no $defs/tool_definition")
                else:
                    tool = Draft202012Validator({**schema, "$ref": "#/$defs/tool_definition"})
                    sample = {"name": "read_file", "description": "Reads a file.",
                              "input_schema": {"type": "object"},
                              "hints": {"read_only": True, "destructive": False,
                                        "open_world": False},
                              "permission": "read", "kind": "read", "target_is_path": True,
                              "runs": "harness", "origin": {"kind": "native"},
                              "from_a_later_build": 1}
                    if list(tool.iter_errors(sample)):
                        failures.append("the schema rejects a native tool's definition")
                    if not list(tool.iter_errors({k: v for k, v in sample.items()
                                                  if k != "name"})):
                        failures.append("the schema accepts a tool definition with no name")
                    if not list(tool.iter_errors({**sample, "input_schema": "{}"})):
                        failures.append("the schema accepts a tool definition whose input "
                                        "schema is no object")

        # The reads (28h, M27): every command that prints a JSON document is
        # named in the document as `apogee <command>`, so a host knows each
        # read exists. The binary names them itself: a JSON face asked of a
        # command with none is refused with the list, read from its parser.
        # Its own empty home, so the run reads nothing of the user's.
        with tempfile.TemporaryDirectory() as home:
            refused = subprocess.run([binary, "version", "--output-format", "json"],
                                     capture_output=True, text=True, stdin=subprocess.DEVNULL,
                                     timeout=60, env={**os.environ, "APOGEE_HOME": home})
        listed = re.search(r"--output-format json is taken by: (.+)", refused.stderr)
        if refused.returncode == 0 or listed is None:
            failures.append("the refusal that names the JSON reads moved -- this check is now "
                            f"blind to them: {refused.stderr.strip()!r}")
        else:
            readers = [name.strip() for name in listed.group(1).split(",") if name.strip()]
            if not readers:
                failures.append("the binary names no JSON read -- this check is now blind")
            for reader in readers:
                if f"apogee {reader}" not in prose:
                    failures.append(f"'{reader}' prints a JSON document but {document} never "
                                    f"describes it -- a host has no way to know it exists")

    # The session event's fields, and the capabilities object's (28d): each
    # named in the document, so a field a host reads is never undocumented.
    body = re.search(r"void JsonReporter::begin_session\(.*?\n\}\n", code, re.DOTALL)
    if body is None:
        failures.append(f"{source} has no begin_session -- the session event moved")
    else:
        for field in sorted(set(re.findall(r'\["([a-z_]+)"\]', body.group(0)))):
            if f'"{field}"' not in prose and f"`{field}`" not in prose and \
                    f"`capabilities.{field}`" not in prose:
                failures.append(f"the session event carries '{field}' but {document} never "
                                f"names it")

    # The field every event of a turn carries (28f), stamped in one place.
    writer = re.search(r"void JsonReporter::write\(.*?\n\}\n", code, re.DOTALL)
    if writer is None:
        failures.append(f"{source} has no JsonReporter::write -- the writer moved")
    else:
        for field in sorted(set(re.findall(r'\["([a-z_]+)"\]', writer.group(0)))):
            if f'"{field}"' not in prose and f"`{field}`" not in prose:
                failures.append(f"every event of a turn carries '{field}' but {document} never "
                                f"names it")
    # A cancelled turn's result says so (28f): the value a host switches on.
    if '"cancelled"' not in prose:
        failures.append(f'{document} never names finish_reason "cancelled", which a cancelled '
                        f"turn's result carries")

    for kind in sorted(net_emitted - documented):
        failures.append(f"the relay writes '{kind}' but {document} never describes it")
    for kind in sorted(net_accepted - documented):
        failures.append(f"the relay reads '{kind}' but {document} never documents how to send "
                        f"it")

    for kind in sorted(emitted - documented):
        failures.append(
            f"the emitter produces '{kind}' but {document} never describes it -- "
            f"a driver has no way to know it exists")

    for kind in sorted(accepted - documented):
        failures.append(
            f"the child accepts '{kind}' on stdin but {document} never documents "
            f"how to send it")

    # The other direction: prose promising something the code cannot deliver.
    known = emitted | accepted | net_emitted | net_accepted
    for kind in sorted(documented - known):
        failures.append(
            f"{document} describes '{kind}' but nothing emits or accepts it -- "
            f"a driver waiting for it would wait forever")

    if failures:
        print("schema conformance: the protocol document and the code disagree",
              file=sys.stderr)
        for failure in failures:
            print(f"  - {failure}", file=sys.stderr)
        return 1

    print(f"schema conformance: {len(emitted)} emitted and {len(accepted)} accepted "
          f"event types, all documented - OK")
    return 0


if __name__ == "__main__":
    sys.exit(main())
