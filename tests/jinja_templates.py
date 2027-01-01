#!/usr/bin/env python3
#
# Copyright (c) 2026 Joey Yandle <xoloki@gmail.com>
#
# Licensed under the Apache License, Version 2.0 (the "License");
# you may not use this file except in compliance with the License.
# You may obtain a copy of the License at
#
#     http://www.apache.org/licenses/LICENSE-2.0
#
# Unless required by applicable law or agreed to in writing, software
# distributed under the License is distributed on an "AS IS" BASIS,
# WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
# See the License for the specific language governing permissions and
# limitations under the License.
#
# SPDX-License-Identifier: Apache-2.0
#
# Whether what jinja_templates.hh expects is what Jinja makes of it.
#
#     pip install jinja2==3.1.6
#     python3 jinja_templates.py            says which differ
#     python3 jinja_templates.py --write    and puts what Jinja says in their place
#
# With the settings that transformers has, and its tojson, which is Python's and
# not Jinja's own. No part of `make check`, which has no Jinja.

import json
import pathlib
import re
import sys

import jinja2
from jinja2.sandbox import ImmutableSandboxedEnvironment

HERE = pathlib.Path(__file__).with_name("jinja_templates.hh")

ONE = [{"role": "user", "content": "Hi"}]
TWO = [{"role": "user", "content": "A"}, {"role": "assistant", "content": "B"}]

# As in util_jinja_test.cc, where it is made by hand. The keys are in order, for
# the values there have them so.
TOOLS = {
    "opened": "09:30",
    "tools": [
        {"name": "saw", "parameters": {"length": 40, "wood": {"kind": "oak", "wet": False}}},
        {"function": {"name": "glue"}},
    ],
    "messages": [
        {"role": "system", "content": "  Wear gloves.\n"},
        {"role": "user", "content": " A shelf, \"40\" long "},
        {"role": "assistant", "tool_calls": [{"function": {"arguments": {"length": 40, "why": None}, "name": "saw"}}]},
        {"role": "tool", "content": {"done": True, "left": [3, "splinters"]}},
        {"role": "result", "content": 7},
        {"role": "assistant", "content": "It is done."},
    ],
}


def refuse(why):
    raise jinja2.TemplateError(why)


def tojson(x, indent=None):
    return json.dumps(x, ensure_ascii=False, indent=indent)


def render(source, **context):
    env = ImmutableSandboxedEnvironment(trim_blocks=True, lstrip_blocks=True)
    env.filters["tojson"] = tojson
    env.globals["raise_exception"] = refuse
    return env.from_string(source).render(bos_token="", eos_token="</s>", **context)


def main():
    text = HERE.read_text()
    raw = re.compile(r'R"(SRC|OUT)\((.*?)\)\1"', re.S)
    out, at, source, turn, wrong = [], 0, None, 0, 0

    for m in raw.finditer(text):
        if m[1] == "SRC":
            source, turn = m[2], 0
            continue

        want = [lambda: render(source, messages=ONE, add_generation_prompt=True),
                lambda: render(source, messages=ONE, add_generation_prompt=False),
                lambda: render(source, messages=TWO, add_generation_prompt=True),
                lambda: render(source, add_generation_prompt=True, **TOOLS)][turn]()
        turn += 1

        if want != m[2]:
            wrong += 1
            line = text.count("\n", 0, m.start()) + 1
            print(f"{HERE.name}:{line}: Jinja {jinja2.__version__} says\n{want}<end>\n")

        out += [text[at:m.start()], f'R"OUT({want})OUT"']
        at = m.end()

    if "--write" in sys.argv[1:]:
        HERE.write_text("".join(out) + text[at:])

    print(f"{wrong} differ")
    return 1 if wrong else 0


sys.exit(main())
