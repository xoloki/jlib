/* -*- mode: C++ c-basic-offset: 4  -*-
 *
 * Copyright (c) 2026 Joey Yandle <xoloki@gmail.com>
 *
 * Licensed under the Apache License, Version 2.0 (the "License");
 * you may not use this file except in compliance with the License.
 * You may obtain a copy of the License at
 *
 *     http://www.apache.org/licenses/LICENSE-2.0
 *
 * Unless required by applicable law or agreed to in writing, software
 * distributed under the License is distributed on an "AS IS" BASIS,
 * WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
 * See the License for the specific language governing permissions and
 * limitations under the License.
 *
 * SPDX-License-Identifier: Apache-2.0
 *
 */

#ifndef JLIB_TESTS_JINJA_TEMPLATES_HH
#define JLIB_TESTS_JINJA_TEMPLATES_HH

/**
 * Chat templates, and what real Jinja does with them.
 *
 * Those of TinyLlama and Qwen 2.5 are verbatim `tokenizer.chat_template` from
 * the named GGUF, and under the Apache License 2.0, as their models are.  Read
 * out of the file, that is, and not written from the family's published shape.
 * That distinction cost something to learn: templates written from the shape all
 * parsed, and every real one failed, because the real files use `is defined`,
 * `%`, `| tojson(indent=4)`, `| length` and slicing while the shapes use none of
 * them.
 *
 * Every `expected` is the output of **Jinja2 itself** -- python-jinja2 3.1.6
 * with `trim_blocks=True, lstrip_blocks=True`, which is how transformers
 * renders a chat template -- against the same context.  They are not
 * recordings of what jlib produced.  A test comparing this evaluator against
 * its own past output only catches drift; comparing it against the reference
 * implementation is what says it is right.
 *
 * "ledger" and "workshop" are ours, and no model has them.  Those of Gemma 2 and
 * Llama 3.2 were here, whose licences are not ones to pass on with this. What
 * they use of the language is in ours: a turn that is checked by its number, a
 * line end within a string, a slice, a name that is set within a condition, what
 * may not be defined, and tools with their calls and results.
 *
 * jinja_templates.py renders all of them with Jinja again and compares, and says
 * what is to be written here.  To add one of a model: fetch the first 16MB of the
 * GGUF (the metadata is at the front, so the whole file is not needed), read the
 * chat_template key, and look at the licence.
 */
namespace jinja_fixtures {

struct family {
    const char* name;
    const char* model;
    const char* from;
    const char* source;

    // add_generation_prompt = true, one user turn saying "Hi"
    const char* one_user;

    // the same, add_generation_prompt = false
    const char* no_gen;

    // user "A", assistant "B", add_generation_prompt = true
    const char* exchange;
};

static const family FAMILIES[] = {    {
        "tinyllama",
        "TinyLlama-1.1B-Chat-v1.0",
        "tinyllama-1.1b-chat-v1.0.Q8_0.gguf",
        R"SRC({% for message in messages %}
{% if message['role'] == 'user' %}
{{ '<|user|>
' + message['content'] + eos_token }}
{% elif message['role'] == 'system' %}
{{ '<|system|>
' + message['content'] + eos_token }}
{% elif message['role'] == 'assistant' %}
{{ '<|assistant|>
'  + message['content'] + eos_token }}
{% endif %}
{% if loop.last and add_generation_prompt %}
{{ '<|assistant|>' }}
{% endif %}
{% endfor %})SRC",
        R"OUT(<|user|>
Hi</s>
<|assistant|>
)OUT",
        R"OUT(<|user|>
Hi</s>
)OUT",
        R"OUT(<|user|>
A</s>
<|assistant|>
B</s>
<|assistant|>
)OUT",
    },
    {
        "ledger",
        "none: it is ours",
        "tests/jinja_templates.hh",
        R"SRC({{ bos_token }}{% for m in messages %}{% if loop.first and m['role'] != 'user' %}{{ raise_exception('a user has the first line') }}{% endif %}{% set right = loop.index0 % 2 == 1 %}{% if right != (m['role'] == 'assistant') %}{{ raise_exception('two lines on one side') }}{% endif %}{% if right %}{% set edge = '    | ' %}{% else %}{% set edge = '| ' %}{% endif %}{{ edge + m.content | trim + '
' }}{% endfor %}{% if add_generation_prompt %}{{ '    | ' }}{% endif %})SRC",
        R"OUT(| Hi
    | )OUT",
        R"OUT(| Hi
)OUT",
        R"OUT(| A
    | B
    | )OUT",
    },
    {
        "qwen2.5",
        "Qwen/Qwen2.5-0.5B-Instruct",
        "Qwen/Qwen2.5-0.5B-Instruct-GGUF, qwen2.5-0.5b-instruct-q8_0.gguf",
        R"SRC({%- if tools %}
    {{- '<|im_start|>system\n' }}
    {%- if messages[0]['role'] == 'system' %}
        {{- messages[0]['content'] }}
    {%- else %}
        {{- 'You are Qwen, created by Alibaba Cloud. You are a helpful assistant.' }}
    {%- endif %}
    {{- "\n\n# Tools\n\nYou may call one or more functions to assist with the user query.\n\nYou are provided with function signatures within <tools></tools> XML tags:\n<tools>" }}
    {%- for tool in tools %}
        {{- "\n" }}
        {{- tool | tojson }}
    {%- endfor %}
    {{- "\n</tools>\n\nFor each function call, return a json object with function name and arguments within <tool_call></tool_call> XML tags:\n<tool_call>\n{{\"name\": <function-name>, \"arguments\": <args-json-object>}}\n</tool_call><|im_end|>\n" }}
{%- else %}
    {%- if messages[0]['role'] == 'system' %}
        {{- '<|im_start|>system\n' + messages[0]['content'] + '<|im_end|>\n' }}
    {%- else %}
        {{- '<|im_start|>system\nYou are Qwen, created by Alibaba Cloud. You are a helpful assistant.<|im_end|>\n' }}
    {%- endif %}
{%- endif %}
{%- for message in messages %}
    {%- if (message.role == "user") or (message.role == "system" and not loop.first) or (message.role == "assistant" and not message.tool_calls) %}
        {{- '<|im_start|>' + message.role + '\n' + message.content + '<|im_end|>' + '\n' }}
    {%- elif message.role == "assistant" %}
        {{- '<|im_start|>' + message.role }}
        {%- if message.content %}
            {{- '\n' + message.content }}
        {%- endif %}
        {%- for tool_call in message.tool_calls %}
            {%- if tool_call.function is defined %}
                {%- set tool_call = tool_call.function %}
            {%- endif %}
            {{- '\n<tool_call>\n{"name": "' }}
            {{- tool_call.name }}
            {{- '", "arguments": ' }}
            {{- tool_call.arguments | tojson }}
            {{- '}\n</tool_call>' }}
        {%- endfor %}
        {{- '<|im_end|>\n' }}
    {%- elif message.role == "tool" %}
        {%- if (loop.index0 == 0) or (messages[loop.index0 - 1].role != "tool") %}
            {{- '<|im_start|>user' }}
        {%- endif %}
        {{- '\n<tool_response>\n' }}
        {{- message.content }}
        {{- '\n</tool_response>' }}
        {%- if loop.last or (messages[loop.index0 + 1].role != "tool") %}
            {{- '<|im_end|>\n' }}
        {%- endif %}
    {%- endif %}
{%- endfor %}
{%- if add_generation_prompt %}
    {{- '<|im_start|>assistant\n' }}
{%- endif %}
)SRC",
        R"OUT(<|im_start|>system
You are Qwen, created by Alibaba Cloud. You are a helpful assistant.<|im_end|>
<|im_start|>user
Hi<|im_end|>
<|im_start|>assistant
)OUT",
        R"OUT(<|im_start|>system
You are Qwen, created by Alibaba Cloud. You are a helpful assistant.<|im_end|>
<|im_start|>user
Hi<|im_end|>
)OUT",
        R"OUT(<|im_start|>system
You are Qwen, created by Alibaba Cloud. You are a helpful assistant.<|im_end|>
<|im_start|>user
A<|im_end|>
<|im_start|>assistant
B<|im_end|>
<|im_start|>assistant
)OUT",
    },
    {
        "workshop",
        "none: it is ours",
        "tests/jinja_templates.hh",
        R"SRC({#- What is on the bench, what was done with it, and what is asked for. -#}
{{- bos_token -}}
{%- if tools is defined and tools is not none and tools | length != 0 %}
    {%- set bench = tools %}
{%- else %}
    {%- set bench = none %}
{%- endif %}
{%- if not (opened is defined) and strftime_now is defined %}
    {%- set opened = strftime_now("%H:%M") %}
{%- endif %}
{%- if opened is defined %}
    {{- "Open since " + opened + "\n" }}
{%- endif %}
{%- if messages | length == 0 %}
    {{- raise_exception("nobody is in the workshop") }}
{%- endif %}
{%- if bench is not none %}
    {%- for tool in bench %}
        {%- if 'function' in tool %}
            {%- set tool = tool.function %}
        {%- endif %}
        {{- "On the bench: " + tool.name }}
        {%- if tool.parameters is mapping %}
            {{- "\n" + tool.parameters | tojson(indent=4) }}
        {%- endif %}
        {{- "\n" }}
    {%- endfor %}
{%- else %}
    {{- "The bench is empty\n" }}
{%- endif %}
{%- set orders = messages %}
{%- if messages[0].role == 'system' %}
    {{- "On the wall: " + messages[0]['content'] | trim + "\n" }}
    {%- set orders = messages[1:] %}
{%- endif %}
{%- for order in orders %}
    {%- if not loop.first %}
        {{- "--\n" }}
    {%- endif %}
    {%- if order.role == 'tool' or order.role == 'result' %}
        {%- if order.content is mapping or order.content is iterable %}
            {{- "Came back: " + order.content | tojson }}
        {%- else %}
            {{- "Came back: " }}{{- order.content }}
        {%- endif %}
    {%- elif 'tool_calls' in order %}
        {%- if order.tool_calls | length > 1 %}
            {{- raise_exception("one pair of hands") }}
        {%- endif %}
        {%- set use = order.tool_calls[0].function %}
        {{- "Picked up: " + use.name + ' {"with": ' }}
        {{- use.arguments | tojson }}
        {{- "}" }}
    {%- elif not (order.role == 'user' or order.role == 'assistant') %}
        {{- raise_exception("who is " + order.role + "?") }}
    {%- else %}
        {{- order['role'] + ': ' + order['content'] | trim }}
    {%- endif %}
    {{- "\n" -}}
{%- endfor %}
{%- if add_generation_prompt %}
    {{- 'assistant: ' }}
{%- endif %}
)SRC",
        R"OUT(The bench is empty
user: Hi
assistant: )OUT",
        R"OUT(The bench is empty
user: Hi
)OUT",
        R"OUT(The bench is empty
user: A
--
assistant: B
assistant: )OUT",
    },
};

static const std::size_t FAMILY_COUNT = sizeof(FAMILIES) / sizeof(FAMILIES[0]);

/** What "workshop", the last of them, makes of a bench with tools that are used. */
static const char* const WITH_TOOLS = R"OUT(Open since 09:30
On the bench: saw
{
    "length": 40,
    "wood": {
        "kind": "oak",
        "wet": false
    }
}
On the bench: glue
On the wall: Wear gloves.
user: A shelf, "40" long
--
Picked up: saw {"with": {"length": 40, "why": null}}
--
Came back: {"done": true, "left": [3, "splinters"]}
--
Came back: 7
--
assistant: It is done.
assistant: )OUT";

/**
 * Single expressions, and what Jinja renders for each.
 *
 * Same oracle as the templates above, aimed at the constructs rather than at
 * whole files -- a review pointed out that the slice code conflated "omitted"
 * with "negative", so "[:-1]" kept the last element instead of dropping it,
 * and that unary minus did not parse at all.  Neither was reachable from the
 * templates above, which is exactly why they needed asking directly.
 *
 * Rendered against: items = ["x","y","z"], s = "abcdef", n = 7, zero = 0,
 * bound = "B", d = {"b": 2, "a": 1}, nothing = None.
 */
struct expression {
    const char* expr;
    const char* expected;
};

static const expression EXPRESSIONS[] = {
    { "{{ s[1:] }}", "bcdef" },
    { "{{ s[:2] }}", "ab" },
    { "{{ s[:-1] }}", "abcde" },
    { "{{ s[1:-1] }}", "bcde" },
    { "{{ s[-2:] }}", "ef" },
    { "{{ s[:] }}", "abcdef" },
    { "{{ s[4:2] }}", "" },
    { "{{ s[10:] }}", "" },
    { "{{ items[1:] | length }}", "2" },
    { "{{ items[:-1] | length }}", "2" },
    { "{{ items[-1:] | length }}", "1" },
    { "{{ bound is defined }}", "True" },
    { "{{ nope is defined }}", "False" },
    { "{{ nope is not defined }}", "True" },
    { "{{ bound is not defined }}", "False" },
    { "{{ n is number }}", "True" },
    { "{{ s is string }}", "True" },
    { "{{ d is mapping }}", "True" },
    { "{{ nothing is none }}", "True" },
    { "{{ 7 % 3 }}", "1" },
    { "{{ 7 // 2 }}", "3" },
    { "{{ 2 - 5 }}", "-3" },
    { "{{ 3 * 4 }}", "12" },
    { "{{ -1 }}", "-1" },
    { "{{ 10 - -2 }}", "12" },
    { "{{ nope or 'fb' }}", "fb" },
    { "{{ bound or 'fb' }}", "B" },
    { "{{ zero or 'fb' }}", "fb" },
    { "{{ bound and 'last' }}", "last" },
    { "{{ '' and 'never' }}", "" },
    { "{{ s | length }}", "6" },
    { "{{ items | length }}", "3" },
    { "{{ d | tojson }}", "{\"a\": 1, \"b\": 2}" },
    { "{% if not s | length == 6 %}a{% else %}b{% endif %}", "b" },
    { "{% if not s | length == 1 %}a{% else %}b{% endif %}", "a" },
    { "{% if not nothing is none %}a{% else %}b{% endif %}", "b" },
    { "{% if not nowhere is defined %}a{% else %}b{% endif %}", "a" },
    { "{% if n == 7 and not nothing is none %}a{% else %}b{% endif %}", "b" },
};

static const std::size_t EXPRESSION_COUNT =
    sizeof(EXPRESSIONS) / sizeof(EXPRESSIONS[0]);


}

#endif // JLIB_TESTS_JINJA_TEMPLATES_HH
