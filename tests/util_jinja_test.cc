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

#include <jlib/util/jinja.hh>

#include "jinja_templates.hh"

#include <iostream>
#include <string>
#include <thread>
#include <map>
#include <utility>
#include <vector>

using jlib::util::abnf::grammar;
using jlib::util::abnf::parse_result;

static int failures = 0;

static void ok(const std::string& what, bool good, const std::string& detail = "") {
    if(!good) ++failures;
    std::cout << (good ? "  ok   " : "  FAIL ") << what;
    if(!detail.empty()) std::cout << ": " << detail;
    std::cout << "\n";
}

/** Does the grammar accept the whole of this template? */
static bool parses(const std::string& tmpl) {
    return static_cast<bool>(
        jlib::util::jinja::grammar().at("template").try_parse(tmpl));
}

static void why(const std::string& tmpl, std::string& out) {
    const parse_result r =
        jlib::util::jinja::grammar().at("template").try_parse(tmpl);

    out = r ? std::string() : r.why().what();
}

static void accepts(const std::string& what, const std::string& tmpl) {
    std::string reason;

    why(tmpl, reason);
    ok(what, reason.empty(), reason);
}

/**
 * The grammar compiles, and every rule it names is defined.
 *
 * raw-text and comment-text are supplied in combinators rather than in ABNF,
 * so a check() that passes is also the assertion that jinja.cc supplied them.
 */
static void the_grammar_is_whole() {
    std::cout << "\nthe grammar is whole:\n";

    bool built = true;
    std::size_t rules = 0;

    try { rules = jlib::util::jinja::grammar().rules().size(); }
    catch(std::exception& e) { built = false; ok("compiles", false, e.what()); }

    if(built) ok("compiles and check()s clean", true);

    ok("has the rules a template needs", rules > 30,
       std::to_string(rules) + " rules");

    ok("nothing left undefined",
       jlib::util::jinja::grammar().undefined().empty());
}

/**
 * The families of chat template that exist in the wild.
 *
 * These are the point of the grammar.  The scanner this replaces looked for
 * <|role|> and could read only the first of them; the other five it either
 * rejected outright or could not see at all.
 */
static void it_reads_the_template_families() {
    std::cout << "\nit reads the template families:\n";

    accepts("Zephyr, which is TinyLlama's",
            "{% for message in messages %}\n"
            "{% if message['role'] == 'user' %}\n"
            "{{ '<|user|>\n' + message['content'] + eos_token }}\n"
            "{% endif %}\n"
            "{% if loop.last and add_generation_prompt %}\n"
            "{{ '<|assistant|>' }}\n"
            "{% endif %}\n"
            "{% endfor %}");

    // The role names sit outside the markers here, which is exactly why the
    // scanner rejected it: it read "im_start" as the role and found no "user".
    accepts("ChatML, as Qwen and Yi use it",
            "{% for message in messages %}{{ '<|im_start|>' + message['role']"
            " + '\n' + message['content'] + '<|im_end|>' + '\n' }}{% endfor %}"
            "{% if add_generation_prompt %}{{ '<|im_start|>assistant\n' }}"
            "{% endif %}");

    accepts("Llama 3, with set and a filter",
            "{% set loop_messages = messages %}{% for message in loop_messages %}"
            "{% set content = '<|start_header_id|>' + message['role'] +"
            " '<|end_header_id|>\n\n' + message['content'] | trim + '<|eot_id|>' %}"
            "{{ content }}{% endfor %}");

    // No pipes at all in the delimiters -- the scanner saw no markers here.
    accepts("Gemma, whose turns are not pipe-delimited",
            "{% for message in messages %}{% if message['role'] == 'user' %}"
            "{{ '<start_of_turn>user\n' + message['content'] | trim +"
            " '<end_of_turn>\n' }}{% endif %}{% endfor %}");

    accepts("Llama 2 and Mistral, which mark turns with [INST]",
            "{% for message in messages %}{% if message['role'] == 'user' %}"
            "{{ '[INST] ' + message['content'] + ' [/INST]' }}{% endif %}"
            "{% endfor %}");
}

/** The pieces those families are built from, one at a time. */
static void it_reads_the_constructs() {
    std::cout << "\nit reads the constructs:\n";

    accepts("bare text with no tags at all", "just text");
    accepts("a lone output", "{{ x }}");
    accepts("an if with elif and else",
            "{% if a %}1{% elif b %}2{% else %}3{% endif %}");
    accepts("a for with its own else", "{% for x in y %}a{% else %}b{% endfor %}");
    accepts("for over two names", "{% for k, v in items %}{{ k }}{% endfor %}");
    accepts("set", "{% set x = 'a' + b %}");
    accepts("comments", "{# nothing to see #}text");
    accepts("whitespace control on both sides",
            "{#- c -#}{%- if x -%}\n  {{- y -}}\n{%- endif -%}");
    accepts("and, or, not, in, and comparison",
            "{% if loop.last and not m.hidden %}{{ 1 }}"
            "{% elif 'x' in m.role or m.n >= 3 %}{{ 2 }}{% endif %}");
    accepts("not in", "{% if 'x' not in y %}a{% endif %}");
    accepts("attribute and subscript together", "{{ messages[0]['content'].strip }}");
    accepts("a call with arguments",
            "{{ raise_exception('first message must be system') }}");
    accepts("a filter with arguments", "{{ x | join(', ') }}");
    accepts("nested blocks",
            "{% for a in b %}{% if c %}{% for d in e %}{{ d }}"
            "{% endfor %}{% endif %}{% endfor %}");
    accepts("a brace that is not a tag", "a { b {c} d");
    accepts("an empty template", "");
    accepts("newlines inside a tag", "{% if a\n    and b %}x{% endif %}");
}

/**
 * What it refuses.
 *
 * A template using a construct outside the subset must fail to parse rather
 * than parse into something that renders almost right.  A chat template that
 * is almost right produces a prompt the model was not tuned on, and no error.
 */
static void it_refuses_what_it_does_not_implement() {
    std::cout << "\nit refuses what it does not implement:\n";

    ok("an unclosed if", !parses("{% if a %}x"));
    ok("an unclosed for", !parses("{% for a in b %}x"));
    ok("endif with no if", !parses("x{% endif %}"));
    ok("a macro", !parses("{% macro m() %}x{% endmacro %}"));
    ok("include", !parses("{% include 'other.j2' %}"));
    ok("an unterminated output", !parses("{{ x "));
    ok("an unterminated comment", !parses("{# x"));
    ok("an empty output", !parses("{{ }}"));
}


/** Is there a node of this name anywhere in the tree? */
static bool contains(const jlib::util::abnf::match& m, const std::string& name) {
    if(m.name() == name) return true;

    const jlib::util::abnf::match::list kids = m.children();

    for(std::size_t i = 0; i < kids.size(); i++)
        if(contains(kids[i], name)) return true;

    return false;
}

static void shaped(const std::string& what, const std::string& tmpl,
                   const std::string& node) {
    const parse_result r =
        jlib::util::jinja::grammar().at("template").try_parse(tmpl);

    ok(what, r && contains(r.root(), node),
       r ? "no " + node + " in the tree" : r.why().what());
}

/**
 * A tag is parsed as a tag, not swallowed as text.
 *
 * This section exists because its absence cost an afternoon.  An earlier
 * raw-text took one byte unconditionally and then ran to the next opener, so
 * when output failed -- on a construct the grammar got wrong -- raw-text
 * consumed the "{{" and the whole tag as literal characters.  Every template
 * still "parsed", and a test that asked only whether it parsed said so.
 *
 * Asking whether it parsed is not the same as asking whether it parsed into
 * the right thing, and only the second question would have caught it.
 */
static void it_parses_tags_as_tags() {
    std::cout << "\nit parses tags as tags:\n";

    shaped("an output is an output, not text", "{{ x }}", "output");
    shaped("a for is a block", "{% for a in b %}x{% endfor %}", "for-block");
    shaped("an if is a block", "{% if a %}x{% endif %}", "if-block");
    shaped("a set is a statement", "{% set x = 'a' %}", "set-stmt");
    shaped("a comment is a comment", "{# c #}", "comment");

    // The construct that hid behind the bug: a quoted newline inside an
    // output.  Read as text, this looks like a parse; read as a tree, the
    // output node is either there or it is not.
    shaped("an output whose string holds a newline",
           "{{ '<|user|>\n' + x }}", "output");

    // And the converse: text that merely looks like a tag stays text.
    shaped("a lone brace stays text", "a { b", "raw-text");
}


// ---------------------------------------------------------------- the evaluator

using jlib::util::jinja::value;
using jlib::util::jinja::tmpl;
using jlib::util::jinja::text;

/**
 * TinyLlama-1.1B-chat's template, taken verbatim out of its GGUF.
 *
 * Embedded rather than read from the model file so that this test needs
 * nothing on disk.  Note the newlines *inside* the quoted strings -- that is
 * how the file has it, and a grammar that assumes Python's string rules
 * rejects it.
 */
static const char* const TINYLLAMA = R"JINJA({% for message in messages %}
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
{% endfor %})JINJA";

/** A context shaped the way a chat template expects one. */
static value context(const std::vector<std::pair<std::string, std::string> >& turns,
                     bool add_generation_prompt)
{
    std::vector<value> msgs;

    for(std::size_t i = 0; i < turns.size(); i++) {
        std::map<std::string, value> m;

        m["role"] = value(turns[i].first, true);

        // A message's content is the one thing here that is not the
        // template's own text, and it is marked so.
        m["content"] = value(turns[i].second, false);

        msgs.push_back(value::of(m));
    }

    std::map<std::string, value> c;

    c["messages"] = value::of(msgs);
    c["eos_token"] = value(std::string("</s>"), true);
    // Empty, because that is what ai::chat passes: encode() puts the
    // beginning-of-sequence token in by id, so a template that also writes
    // bos_token would give the model two.  Gemma's template writes it, which
    // is how the mismatch showed up -- the reference renderings were made with
    // the same empty value.
    c["bos_token"] = value(std::string(""), true);
    c["add_generation_prompt"] = value(add_generation_prompt);

    return value::of(c);
}

static void renders(const std::string& what, const std::string& source,
                    const value& ctx, const std::string& want)
{
    std::string got;

    try { got = tmpl(source).str(ctx); }
    catch(std::exception& e) { ok(what, false, e.what()); return; }

    ok(what, got == want, got == want ? "" : "got '" + got + "'");
}

/**
 * raise_exception, rendered rather than merely parsed.
 *
 * It parsed from the beginning and had never been *evaluated* here, which is
 * how it came to read the wrong child name and index an empty list -- a
 * segfault rather than a refusal, in the one construct whose whole job is to
 * refuse.  Gemma 2's template calls it for a system role, so every request
 * carrying one crashed the process.
 */
static void a_template_that_refuses_says_so() {
    std::cout << "\nit renders a template that refuses:\n";

    const value ctx = value::of(std::map<std::string, value>());

    std::string got;
    bool threw = false;

    try { tmpl("{{ raise_exception('no system role here') }}").str(ctx); }
    catch(std::exception& e) { threw = true; got = e.what(); }

    ok("  it throws rather than rendering", threw);

    // The template's own words, which are the only thing that says which of
    // several raise_exception calls fired.
    ok("  and carries the reason the template gave",
       got.find("no system role here") != std::string::npos, got);

    // Legal Jinja, and the argument list is empty -- which is the second way
    // the old code would have indexed past the end.
    threw = false;

    try { tmpl("{{ raise_exception() }}").str(ctx); }
    catch(std::exception&) { threw = true; }

    ok("  and one with no argument at all still throws", threw);
}

/** The constructs, evaluated rather than merely parsed. */
static void it_evaluates_the_constructs() {
    std::cout << "\nit evaluates the constructs:\n";

    std::map<std::string, value> f;

    f["a"] = value(std::string("A"), true);
    f["n"] = value(3L);
    f["yes"] = value(true);
    f["no"] = value(false);

    std::vector<value> three;

    three.push_back(value(std::string("x"), true));
    three.push_back(value(std::string("y"), true));
    three.push_back(value(std::string("z"), true));
    f["items"] = value::of(three);

    const value c = value::of(f);

    renders("text passes through", "hello", c, "hello");
    renders("a variable", "{{ a }}", c, "A");
    renders("a string literal", "{{ 'lit' }}", c, "lit");
    renders("concatenation", "{{ 'x' + a + 'y' }}", c, "xAy");
    renders("an if that is taken", "{% if yes %}t{% endif %}", c, "t");
    renders("an if that is not", "{% if no %}t{% endif %}", c, "");
    renders("elif", "{% if no %}a{% elif yes %}b{% else %}c{% endif %}", c, "b");
    renders("else", "{% if no %}a{% else %}c{% endif %}", c, "c");
    renders("a for", "{% for i in items %}{{ i }}{% endfor %}", c, "xyz");
    renders("loop.first and loop.last",
            "{% for i in items %}{% if loop.first %}<{% endif %}{{ i }}"
            "{% if loop.last %}>{% endif %}{% endfor %}", c, "<xyz>");
    renders("loop.index0", "{% for i in items %}{{ loop.index0 }}{% endfor %}", c, "012");
    renders("for over an empty list uses else",
            "{% for i in nothing %}x{% else %}empty{% endfor %}", c, "empty");
    renders("set", "{% set b = 'B' %}{{ b }}", c, "B");
    renders("equality", "{% if a == 'A' %}y{% endif %}", c, "y");
    renders("inequality", "{% if a != 'B' %}y{% endif %}", c, "y");
    renders("numeric comparison", "{% if n >= 3 %}y{% endif %}", c, "y");
    renders("and", "{% if yes and n == 3 %}y{% endif %}", c, "y");
    renders("or", "{% if no or yes %}y{% endif %}", c, "y");
    renders("not", "{% if not no %}y{% endif %}", c, "y");
    renders("in, over a list", "{% if 'y' in items %}y{% endif %}", c, "y");
    renders("not in", "{% if 'q' not in items %}y{% endif %}", c, "y");
    renders("subscript by index", "{{ items[1] }}", c, "y");
    renders("the trim filter", "{{ '  padded  ' | trim }}", c, "padded");
    renders("a comment renders nothing", "a{# gone #}b", c, "ab");
    renders("a missing name is empty, not an error", "{{ nope }}", c, "");
}

/**
 * The whitespace rules.
 *
 * transformers' defaults, not Jinja's -- see jinja.hh.  These are the
 * assertions that pin that choice down, because the difference is invisible
 * until a prompt has blank lines the model was never tuned on.
 */
static void it_lays_out_whitespace_the_way_transformers_does() {
    std::cout << "\nit lays out whitespace the way transformers does:\n";

    const value c = value::of(std::map<std::string, value>());

    renders("trim_blocks: the newline after a block tag goes",
            "{% if true %}\nx{% endif %}", c, "x");
    renders("but not the newline after an output tag",
            "{{ 'a' }}\nb", c, "a\nb");
    renders("lstrip_blocks: indent before a block tag goes",
            "a\n   {% if true %}b{% endif %}", c, "a\nb");
    renders("an explicit dash strips all whitespace before",
            "a   \n\n  {%- if true %}b{% endif %}", c, "ab");
    renders("and after", "{% if true -%}   \n  b{% endif %}", c, "b");
    renders("a dash on an output tag too", "a  \n {{- 'b' }}", c, "ab");
}

/** The whole point: the same prompt the hand-written scanner produced. */
static void it_renders_tinyllama_exactly() {
    std::cout << "\nit renders TinyLlama's template exactly:\n";

    typedef std::pair<std::string, std::string> turn;
    std::vector<turn> t;

    t.push_back(turn("user", "Hello"));
    renders("one user turn", TINYLLAMA, context(t, true),
            "<|user|>\nHello</s>\n<|assistant|>\n");
    renders("one user turn, no generation prompt", TINYLLAMA, context(t, false),
            "<|user|>\nHello</s>\n");

    t.clear();
    t.push_back(turn("system", "Be brief."));
    t.push_back(turn("user", "Hi"));
    renders("system and user", TINYLLAMA, context(t, true),
            "<|system|>\nBe brief.</s>\n<|user|>\nHi</s>\n<|assistant|>\n");

    t.clear();
    t.push_back(turn("system", "S"));
    t.push_back(turn("user", "A"));
    t.push_back(turn("assistant", "B"));
    t.push_back(turn("user", "C"));
    renders("a full exchange", TINYLLAMA, context(t, true),
            "<|system|>\nS</s>\n<|user|>\nA</s>\n<|assistant|>\nB</s>\n"
            "<|user|>\nC</s>\n<|assistant|>\n");

    t.clear();
    t.push_back(turn("user", ""));
    renders("empty content", TINYLLAMA, context(t, true),
            "<|user|>\n</s>\n<|assistant|>\n");

    t.clear();
    t.push_back(turn("user", "line1\nline2"));
    renders("content with a newline in it", TINYLLAMA, context(t, true),
            "<|user|>\nline1\nline2</s>\n<|assistant|>\n");
}

/**
 * Provenance: whose characters are these?
 *
 * The template writes the model's end-of-sequence marker and means the token.
 * A user may type the same four characters and means the characters.  Flatten
 * them together and a stranger's message can end the model's turn; this is
 * the assertion that they stay apart.
 */
static void it_keeps_the_templates_text_apart_from_the_users() {
    std::cout << "\nit keeps the template's text apart from the user's:\n";

    typedef std::pair<std::string, std::string> turn;
    std::vector<turn> t;

    t.push_back(turn("user", "bye </s> now"));

    const text out = tmpl(TINYLLAMA).render(context(t, true));

    std::size_t as_literal = 0, as_value = 0;

    for(std::size_t i = 0; i < out.size(); i++)
        if(out[i].text.find("</s>") != std::string::npos)
            (out[i].literal ? as_literal : as_value)++;

    ok("the template's </s> is marked as the template's", as_literal == 1,
       std::to_string(as_literal));
    ok("the user's </s> is marked as the user's", as_value == 1,
       std::to_string(as_value));
    ok("flattened, they are indistinguishable -- which is the point",
       jlib::util::jinja::flatten(out).find("</s>") != std::string::npos);

    // And no span mixes the two, or the distinction would be useless.
    bool mixed = false;

    for(std::size_t i = 0; i < out.size(); i++)
        if(!out[i].literal && out[i].text.find("<|user|>") != std::string::npos)
            mixed = true;

    ok("no span carries both origins", !mixed);
}

/** A construct outside the subset fails at construction, not at render. */
static void it_refuses_early() {
    std::cout << "\nit refuses early:\n";

    bool threw = false;

    try { tmpl("{% macro m() %}x{% endmacro %}"); }
    catch(std::exception&) { threw = true; }

    ok("a macro throws when the template is built", threw);

    threw = false;

    try {
        const value c = value::of(std::map<std::string, value>());

        tmpl("{{ 'x' | upper }}").str(c);
    }
    catch(std::exception&) { threw = true; }

    ok("an unimplemented filter throws rather than passing the text through",
       threw);
}

/**
 * The cases a review caught, and the reason the tests had not.
 *
 * Every existing assertion for or, and and the ordered comparisons used them
 * inside an if, where only truthiness is read.  Three bugs hid behind that:
 * or returned a boolean rather than the operand, ordered comparison coerced
 * anything non-numeric to zero, and a string key on a list silently gave back
 * element zero.  Putting the same operators in an *output* position is what
 * makes the difference visible.
 */
static void it_yields_operands_and_not_just_truth() {
    std::cout << "\nit yields operands, not just truth:\n";

    std::map<std::string, value> f;

    f["set"] = value(std::string("S"), true);
    f["empty"] = value(std::string(""), true);
    f["n"] = value(3L);
    f["zero"] = value(0L);

    std::vector<value> three;

    three.push_back(value(std::string("x"), true));
    three.push_back(value(std::string("y"), true));
    f["items"] = value::of(three);

    const value c = value::of(f);

    // or yields the first truthy operand, else the last -- the idiom behind
    // "{{ system_message or 'default' }}".
    renders("or yields the operand, not true", "{{ missing or 'fallback' }}",
            c, "fallback");
    renders("or short-circuits to the first truthy one", "{{ set or 'other' }}",
            c, "S");
    renders("or with both falsy yields the last", "{{ empty or zero }}", c, "0");

    // and yields the first falsy operand, else the last.
    renders("and yields the last when all are truthy", "{{ set and 'last' }}",
            c, "last");
    renders("and yields the first falsy", "{{ empty and 'never' }}", c, "");

    // Ordered comparison on strings compares strings, as Python does.
    renders("strings order as strings", "{% if 'a' < 'b' %}y{% endif %}", c, "y");
    renders("and the other way", "{% if 'b' < 'a' %}y{% else %}n{% endif %}", c, "n");

    // A non-numeric subscript on a list is nothing, not element zero.
    renders("a string key on a list is empty", "{{ items['nope'] }}", c, "");
    renders("an out-of-range index is empty", "{{ items[9] }}", c, "");
    renders("a real index still works", "{{ items[1] }}", c, "y");

    // Comparing across types is refused rather than coerced.
    bool threw = false;

    try { tmpl("{% if n > 'x' %}y{% endif %}").str(c); }
    catch(std::exception&) { threw = true; }

    ok("a number ordered against a string throws rather than coercing", threw);
}

/**
 * Whole templates, against real Jinja's output.
 *
 * Everything else here is written by hand -- the family shapes, the expected
 * strings, the constructs.  This section is not: two of the sources are verbatim
 * from GGUFs, two are ours and use what the others in the wild do, and the
 * expectations come from python-jinja2 under transformers' settings.  It is the
 * only part of this file that can say the evaluator is *correct* rather than
 * merely self-consistent.
 *
 * It is also what showed the hand-written shapes were too easy.  All six of
 * them parsed against a grammar that could not read a single real file.
 */
static void it_matches_real_jinja_on_whole_templates() {
    std::cout << "\nit matches real Jinja on whole templates:\n";

    typedef std::pair<std::string, std::string> turn;

    for(std::size_t i = 0; i < jinja_fixtures::FAMILY_COUNT; i++) {
        const jinja_fixtures::family& f = jinja_fixtures::FAMILIES[i];

        std::vector<turn> one;
        one.push_back(turn("user", "Hi"));

        std::vector<turn> two;
        two.push_back(turn("user", "A"));
        two.push_back(turn("assistant", "B"));

        // bos_token is empty here because that is what ai::chat passes: the
        // beginning-of-sequence token goes in by id, so a template writing
        // bos_token must render nothing or the model sees two.  The reference
        // was rendered with the same value.
        renders(std::string("  ") + f.name + ", one user turn",
                f.source, context(one, true), f.one_user);

        renders(std::string("  ") + f.name + ", without the generation prompt",
                f.source, context(one, false), f.no_gen);

        renders(std::string("  ") + f.name + ", an exchange",
                f.source, context(two, true), f.exchange);
    }

    // And tools, of each kind, with a call and what came back. As TOOLS has it
    // in jinja_templates.py.
    typedef std::map<std::string, value> object;

    const auto text = [](const char* s) { return value(std::string(s), false); };
    const auto of = [](const object& m) { return value::of(m); };
    const auto list = [](const std::vector<value>& v) { return value::of(v); };

    const value ctx = of({
        { "bos_token", value(std::string(""), true) },
        { "add_generation_prompt", value(true) },
        { "opened", text("09:30") },
        { "tools", list({
            of({ { "name", text("saw") }, { "parameters", of({ { "length", value(40L) }, { "wood", of({ { "kind", text("oak") }, { "wet", value(false) } }) } }) } }),
            of({ { "function", of({ { "name", text("glue") } }) } }) }) },
        { "messages", list({
            of({ { "role", text("system") }, { "content", text("  Wear gloves.\n") } }),
            of({ { "role", text("user") }, { "content", text(" A shelf, \"40\" long ") } }),
            of({ { "role", text("assistant") }, { "tool_calls", list({ of({ { "function", of({ { "arguments", of({ { "length", value(40L) }, { "why", value() } }) }, { "name", text("saw") } }) } }) }) } }),
            of({ { "role", text("tool") }, { "content", of({ { "done", value(true) }, { "left", list({ value(3L), text("splinters") }) } }) } }),
            of({ { "role", text("result") }, { "content", value(7L) } }),
            of({ { "role", text("assistant") }, { "content", text("It is done.") } }) }) } });

    const jinja_fixtures::family& last = jinja_fixtures::FAMILIES[jinja_fixtures::FAMILY_COUNT - 1];

    renders(std::string("  ") + last.name + ", with tools that are used", last.source, ctx, jinja_fixtures::WITH_TOOLS);
}

/**
 * Single expressions against the same oracle.
 *
 * The templates check whole files; these check the constructs those files do
 * not reach.  Slices with negative bounds are the case in point -- no vendor
 * template here writes one, and the implementation was wrong for them.
 */
static void it_matches_real_jinja_on_expressions() {
    std::cout << "\nit matches real Jinja on expressions:\n";

    std::map<std::string, value> f;
    std::vector<value> items;

    items.push_back(value(std::string("x"), true));
    items.push_back(value(std::string("y"), true));
    items.push_back(value(std::string("z"), true));

    f["items"] = value::of(items);
    f["s"] = value(std::string("abcdef"), true);
    f["n"] = value(7L);
    f["zero"] = value(0L);
    f["bound"] = value(std::string("B"), true);
    f["nothing"] = value();

    std::map<std::string, value> d;

    d["b"] = value(2L);
    d["a"] = value(1L);
    f["d"] = value::of(d);

    const value c = value::of(f);

    for(std::size_t i = 0; i < jinja_fixtures::EXPRESSION_COUNT; i++) {
        const jinja_fixtures::expression& e = jinja_fixtures::EXPRESSIONS[i];

        renders(std::string("  ") + e.expr, e.expr, c, e.expected);
    }
}

/** It comes with a model's file, which somebody else made. */
static void a_template_cannot_take_the_program_with_it() {
    std::cout << "\na template that means harm is refused:\n";

    const auto comes_to = [](const std::string& source) -> std::string {
        std::vector<value> many(50, value(std::string("x")));

        const value ctx = value::of(std::map<std::string, value>{ { "many", value::of(many) }, { "m", value::of(std::map<std::string, value>{ { "a", value(3L) } }) } });

        try { return tmpl(source).str(ctx); }
        catch(const tmpl::exception& e) { return std::string("refused: ") + e.what(); }
        catch(std::exception& e) { return std::string("something else: ") + e.what(); }
    };
    const auto refused = [&](const std::string& what, const std::string& source, const std::string& why) {
        const std::string got = comes_to(source);
        ok(what, got.compare(0, 8, "refused:") == 0 && got.find(why) != std::string::npos, got.substr(0, 120));
    };
    const auto is = [&](const std::string& source, const std::string& want) {
        const std::string got = comes_to(source);
        ok(source, got == want, got.substr(0, 120));
    };

    // Found by tests/fuzz/jinja.cc: signed, and so undefined.
    is("{{ 9223372036854775806 + 1 }}", "9223372036854775807");
    is("{{ 0 - 9223372036854775807 - 1 }}", "-9223372036854775808");
    is("{{ (0-7) // (0-1) }} {{ (0-7) % (0-1) }} {{ 7 // 2 }} {{ 7 % 4 }}", "7 0 3 3");

    // As Python has it, which is not as C++ does.
    is("{{ (0-7) // 2 }} {{ (0-7) % 4 }} {{ 7 // (0-2) }} {{ 7 % (0-4) }} {{ (0-8) // 2 }} {{ (0-8) % 4 }}", "-4 1 -4 -1 -4 0");
    is("{{ (0 - 9223372036854775807 - 1) % (0-1) }}", "0");
    refused("a sum", "{{ 9223372036854775807 + 1 }}", "too large");

    // As much work as somebody allows it.
    const auto allowed = [](std::size_t steps) {
        try { return tmpl("{% for a in ten %}{{ a }}{% endfor %}").render(value::of(std::map<std::string, value>{ { "ten", value::of(std::vector<value>(10, value(1L))) } }), steps).size() > 0 ? std::string("read") : std::string("nothing"); }
        catch(std::exception& e) { return std::string(e.what()); }
    };
    ok("a loop within a thousand steps, and not within five", allowed(1000).find("too long") == std::string::npos && allowed(5).find("too long") != std::string::npos, allowed(1000) + ", " + allowed(5));
    refused("a difference", "{{ 0 - 9223372036854775807 - 2 }}", "too large");
    refused("a product", "{{ 9223372036854775807 * 2 }}", "too large");
    refused("the least by -1, which stops an x86", "{{ (0 - 9223372036854775807 - 1) / (0-1) }}", "too large");
    refused("a number by itself", "{{ 9223372036854775808 }}", "too large");
    refused("by nothing", "{{ 1 % 0 }}", "division by zero");

    // Each pair of brackets used to take twice as long as what is in it: here
    // that would be more steps than there are.
    std::string deep = "1";
    for(int i = 0; i < 14; i++) deep = "(" + deep + "+1)";
    is("{% for a in many %}{% for b in many %}{% if " + deep + " != 15 %}wrong{% endif %}{% endfor %}{% endfor %}{{ " + deep + " }}", "15");

    is("{{ m | tojson(indent=4) }}", "{\n    \"a\": 3\n}");
    refused("an indent of a hundred million", "{{ m | tojson(indent=100000000) }}", "indent");

    // Taken or refused, and nothing else: it is the stack that would end. On a
    // second thread, which has less of it on macOS, and which a server loads a
    // model on.
    std::vector<std::pair<std::string, std::string>> nested;

    std::thread([&] {
        for(const int n : { 15, 90, 180, 400, 900, 5000 }) {
            std::string brackets = "1", nots, fors, ends;
            for(int i = 0; i < n; i++) { brackets = "(" + brackets + ")"; nots += "not "; fors += "{% for a in m %}"; ends += "{% endfor %}"; }

            for(const std::string& source : { "{{ " + brackets + " }}", "{{ " + nots + "m }}", fors + "x" + ends })
                nested.emplace_back(source.substr(0, 12) + "... " + std::to_string(n) + " deep", comes_to(source));
        }
    }).join();

    for(std::size_t i = 0; i < nested.size(); i++)
        ok(nested[i].first, i < 3 ? nested[i].second.compare(0, 7, "refused") != 0 : i < 9 || nested[i].second.compare(0, 7, "refused") == 0, nested[i].second.substr(0, 60));

    std::string doubled = "{% set x = 'aaaaaaaaaa' %}";
    for(int i = 0; i < 60; i++) doubled += "{% set x = x + x %}";
    refused("a string that doubles sixty times", doubled + "{{ x | length }}", "too much");

    std::string quoted = "{% set x = '\"' %}";
    for(int i = 0; i < 60; i++) quoted += "{% set x = x | tojson %}";
    refused("one that is quoted sixty times, which doubles it too", quoted + "{{ x | length }}", "too much");

    std::string loops = "x";
    for(int i = 0; i < 8; i++) loops = "{% for a in many %}" + loops + "{% endfor %}";
    refused("a loop in a loop, eight deep", loops, "too long");

    // Few steps, and each with sixteen million letters there to be copied or
    // read. Copied they are not; and to read them counts for what it is.
    std::string large = "{% set x = 'aaaaaaaaaaaaaaaa' %}{% set y = 'aaaaaaaab' %}";
    for(int i = 0; i < 20; i++) large += "{% set x = x + x %}";
    const auto thrice = [&large](const std::string& body) {
        return large + "{% for a in many %}{% for b in many %}{% for c in many %}" + body + "{% endfor %}{% endfor %}{% endfor %}";
    };

    is("{% set x = 1 %}{% for a in m %}{% set x = 2 %}{{ x }}{% for b in m %}{{ x }}{% set x = 3 %}{{ x }}{% endfor %}{{ x }}{% endfor %}{{ x }}", "22321");
    ok("a long name in 125,000 turns of a loop", comes_to(thrice("")).empty());
    ok("and named in each", comes_to(thrice("{% set z = x %}")).empty());
    refused("compared in each", thrice("{% if x == x %}{% endif %}"), "too long");
    refused("looked through in each", thrice("{% if y in x %}{% endif %}"), "too long");
    refused("measured in each", thrice("{% if x | length %}{% endif %}"), "too long");
    refused("and a slice of it", thrice("{% if x[1:] %}{% endif %}"), "too long");

    // Nor does it help to have it in the template itself, or to have a name
    // looked for through a hundred loops.
    const std::string much(100000, 'a'), blank(100000, ' ');
    refused("a long literal in each", thrice("{% if '" + much + "' == 1 %}{% endif %}"), "too long");
    refused("a long key", thrice("{% if m['" + much + "'] %}{% endif %}"), "too long");
    refused("blanks that come to nothing", thrice("{%- if true -%}" + blank + "{%- endif -%}"), "too long");

    std::string within = thrice("{% if no or no or no or no or no or no or no or no %}{% endif %}"), out;
    for(int i = 0; i < 60; i++) { within = "{% for z in m %}" + within; out += "{% endfor %}"; }
    refused("a name that is not there, sixty loops in", within + out, "too long");

    // Looking for what is nearly there everywhere is not the one times the other.
    std::string nearly = "{% set x = 'aaaaaaaaaaaaaaaa' %}";
    for(int i = 0; i < 16; i++) nearly += "{% set x = x + x %}";
    is(nearly + "{% set y = x + 'b' %}{% set x = x + x %}{{ y in x }}{{ 'aab' in 'aaaab' }}{{ '' in 'a' }}{{ 'abac' in 'ababac' }}", "FalseTrueTrueTrue");
}

int main() {
    the_grammar_is_whole();
    it_reads_the_template_families();
    it_reads_the_constructs();
    it_parses_tags_as_tags();
    it_refuses_what_it_does_not_implement();
    it_evaluates_the_constructs();
    a_template_that_refuses_says_so();
    it_lays_out_whitespace_the_way_transformers_does();
    it_renders_tinyllama_exactly();
    it_keeps_the_templates_text_apart_from_the_users();
    it_refuses_early();
    it_yields_operands_and_not_just_truth();
    it_matches_real_jinja_on_whole_templates();
    it_matches_real_jinja_on_expressions();
    a_template_cannot_take_the_program_with_it();

    std::cout << "\n" << failures << " failure(s)\n";

    // What a green run does not establish.
    //
    // Not that "x is defined" means what Jinja means.  It asks the scope for
    // a bare name, which is right, but for any other expression it falls back
    // to "is not none" -- so a caller who deliberately binds a name to none
    // gets False here and True from Jinja.  No template here does that.
    //
    // Not that four families is the language.  Four real templates are
    // checked against real Jinja; a fifth vendor may use a construct none of
    // them does, and nothing here would know.  What the four did establish is
    // that the hand-written family shapes were far too easy: all six parsed
    // against a grammar that could not read a single real file.
    //
    // Not the tool-calling paths.  Every real template here branches on
    // whether tools were supplied, and all three cases render without them.
    // The tojson, length and slicing support exists because those branches
    // need it to parse, and is exercised directly rather than through a
    // template that would use it.
    //
    // Not the whole of Jinja.  The subset is deliberate and listed in
    // jinja.hh; the refusals here are a sample of what is outside it, not a
    // proof that everything outside it is refused.  Macros, includes and
    // inheritance are still absent, and a template using one says so.
    //
    // Not every rendering path.  The four real templates are compared against
    // Jinja on three conversations each; the hand-written family shapes are
    // parsed only.  ai_chat_test carries the ai::chat-level renderings.
    //
    // Not that a parse is a correct parse.  it_parses_tags_as_tags() asks
    // what is in the tree rather than whether there is one, which is what an
    // earlier raw-text rule got past -- it swallowed whole tags as literal
    // text and every family still "parsed".  That section is a floor, not a
    // guarantee: a tree can hold the right node names in the wrong shape.
    return failures ? 1 : 0;
}
