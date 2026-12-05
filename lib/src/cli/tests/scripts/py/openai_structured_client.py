#!/usr/bin/env python3
"""A stock OpenAI client library's structured-output call against `serve` (59h).

The `openai` package, unmodified, pointed at Apogee's OpenAI-compatible door:
`chat.completions.parse` with a Pydantic model (the library sends
`response_format` `json_schema`, strict, and decodes the answer's content
into the model itself), then `chat.completions.create` with `json_object`,
decoded with `json.loads`. Run by `serve_e2e.sh` with whichever interpreter
on this machine has the package; the caller says so when none does.

Usage: openai_structured_client.py <base-url> <model>
Exit 0 and one line on stdout when both decode; nonzero with why otherwise.
"""

import json
import sys

import openai
import pydantic


class Person(pydantic.BaseModel):
    name: str


def main():
    base, model = sys.argv[1], sys.argv[2]
    client = openai.OpenAI(base_url=base + "/v1", api_key="unused-on-loopback", max_retries=0)
    parsed = client.chat.completions.parse(
        model=model,
        messages=[{"role": "user", "content": "Who wrote the first program?"}],
        response_format=Person,
    )
    person = parsed.choices[0].message.parsed
    if not isinstance(person, Person) or person.name != "Ada":
        print(f"parse decoded {person!r}", file=sys.stderr)
        return 1
    plain = client.chat.completions.create(
        model=model,
        messages=[{"role": "user", "content": "Again, as an object."}],
        response_format={"type": "json_object"},
    )
    decoded = json.loads(plain.choices[0].message.content)
    if decoded.get("name") != "Ada":
        print(f"json_object decoded {decoded!r}", file=sys.stderr)
        return 1
    print(f"openai {openai.__version__}: parse and json_object decoded unmodified")
    return 0


if __name__ == "__main__":
    sys.exit(main())
