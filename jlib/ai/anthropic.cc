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

#include <jlib/ai/anthropic.hh>

#include <algorithm>
#include <cstdint>
#include <stdexcept>

namespace jlib {
namespace ai {
namespace anthropic {

const char* const VERSION = "2026-10-21";

namespace {

namespace json = util::json;

/** How long the character at `at` is, or 0 if there is none that is UTF-8. */
std::size_t character(const std::string& s, std::size_t at) {
    const auto byte = [&](std::size_t i) { return i < s.size() ? static_cast<unsigned char>(s[i]) : 0u; };
    const auto rest = [&](std::size_t i) { return (byte(i) & 0xc0) == 0x80; };

    const unsigned int a = byte(at), b = byte(at + 1);

    if(a < 0x80) return 1;
    if(a >= 0xc2 && a <= 0xdf) return rest(at + 1) ? 2 : 0;

    // Neither one that is longer than it need be nor half of a pair.
    if(a >= 0xe0 && a <= 0xef)
        return rest(at + 1) && rest(at + 2) && !(a == 0xe0 && b < 0xa0) && !(a == 0xed && b > 0x9f) ? 3 : 0;

    if(a >= 0xf0 && a <= 0xf4)
        return rest(at + 1) && rest(at + 2) && rest(at + 3) && !(a == 0xf0 && b < 0x90) && !(a == 0xf4 && b > 0x8f) ? 4 : 0;

    return 0;
}

/**
 * `text` as a string in JSON.
 *
 * **The same text is the same bytes each time**, which a cache hangs on. And what
 * a command wrote may be anything: a body that is not UTF-8 is refused, all of it.
 */
std::string in_json(const std::string& text) {
    static const char* const HEX = "0123456789abcdef";

    std::string out = "\"";

    for(std::size_t i = 0; i < text.size(); ) {
        const unsigned char c = static_cast<unsigned char>(text[i]);

        if(c == '"' || c == '\\') { out += '\\'; out += char(c); i++; }
        else if(c == '\n') { out += "\\n"; i++; }
        else if(c < 0x20 || c == 0x7f) { out += "\\u00"; out += HEX[c >> 4]; out += HEX[c & 15]; i++; }
        else if(const std::size_t n = character(text, i)) { out.append(text, i, n); i += n; }
        else { out += "\xef\xbf\xbd"; i++; }
    }

    return out + "\"";
}

/** Whether there is anything in it to be read: an empty block is refused. */
bool says_something(const std::string& text) { return text.find_first_not_of(" \t\r\n") != std::string::npos; }

/** `text` if it is an object, and otherwise one that says what it was. */
std::string object_of(const std::string& text) {
    if(!says_something(text)) return "{}";

    try {
        const json::object::ptr o = json::object::create(text);

        if(o && o->is(json::object::type_object)) return text;
    }
    catch(json::exception&) {}

    return "{\"INVALID_JSON\":" + in_json(text) + "}";
}

/** What `o` has by that name, if it is an object. **Theirs is often null**, which
 *  is there and is none. */
json::object::ptr part(const json::object::ptr& o, const char* name) {
    if(!o->has(name) || !o->get(name).present() || o->kind(name) != json::object::type_object) return json::object::ptr();

    return o->obj(name);
}

const char* const KEEP = ",\"cache_control\":{\"type\":\"ephemeral\"}";

/** One turn as it is sent. */
struct turn {
    std::string role;
    std::vector<std::string> blocks;

    /** Whether the last of them can be marked: what was thought cannot. */
    bool markable = true;

    /** The last in request::messages that is in it. */
    std::size_t upto = 0;
};

/** A block, with the mark in it. */
std::string marked(const std::string& block) { return block.substr(0, block.size() - 1) + KEEP + "}"; }

}

std::string request::str() const {
    std::string system;
    std::vector<turn> turns;

    for(std::size_t i = 0; i < messages.size(); i++) {
        const message& m = messages[i];

        if(m.role == "system") {
            if(says_something(m.content)) system += (system.empty() ? "" : "\n\n") + m.content;

            continue;
        }

        turn t;

        t.role = m.role == "assistant" ? "assistant" : "user";
        t.upto = i;

        if(m.role == "tool") {
            // With nothing in it where it wrote nothing, which is allowed.
            t.blocks.push_back("{\"type\":\"tool_result\",\"tool_use_id\":" + in_json(m.tool_call_id) +
                               (m.content.empty() ? "" : ",\"content\":" + in_json(m.content)) + "}");

            // **All that a turn asked for is answered in one**, and before
            // anything else that is said.
            if(!turns.empty() && turns.back().role == "user" && i && messages[i - 1].role == "tool") {
                turns.back().blocks.push_back(t.blocks[0]);
                turns.back().upto = i;

                continue;
            }
        }
        else if(!m.blocks.empty()) {
            // As it came. Not taken apart, so that no mark can be put in it; it
            // is never the last, and nor is it one that a next prompt has.
            const std::size_t from = m.blocks.find('['), to = m.blocks.rfind(']');

            if(from != std::string::npos && to != std::string::npos && to > from + 1) t.blocks.push_back(m.blocks.substr(from + 1, to - from - 1));

            t.markable = false;
        }
        else {
            if(says_something(m.content)) t.blocks.push_back("{\"type\":\"text\",\"text\":" + in_json(m.content) + "}");

            for(const tool_call& c : m.tool_calls)
                t.blocks.push_back("{\"type\":\"tool_use\",\"id\":" + in_json(c.id) + ",\"name\":" + in_json(c.name) +
                                   ",\"input\":" + object_of(c.arguments) + "}");
        }

        // One that had nothing but an edit in it, which has been taken out.
        if(!t.blocks.empty()) turns.push_back(t);
    }

    if(cache) {
        const auto mark = [&](std::size_t i) {
            // To the end of what there is of it, which may be in the one before.
            for(std::size_t k = turns.size(); k-- > 0; ) {
                if(turns[k].upto > i) continue;

                std::string& last = turns[k].blocks.back();

                if(turns[k].markable && last.find(KEEP, last.size() - std::min(last.size(), std::string(KEEP).size() + 1)) == std::string::npos)
                    last = marked(last);

                return;
            }
        };

        for(std::size_t k = marks.size() > 2 ? marks.size() - 2 : 0; k < marks.size(); k++) mark(marks[k]);

        if(ends_same && !messages.empty()) mark(messages.size() - 1);
    }

    std::string out = "{\"model\":" + in_json(model) + ",\"max_tokens\":" + std::to_string(max_tokens);

    if(stream) out += ",\"stream\":true";

    // What is kept is what is the same from the start, and it is read in this
    // order whatever order it is written in.
    if(!tools.empty()) {
        const json::array::ptr all = json::array::create(tools);

        std::string list;

        for(int i = 0; all && i < all->size(); i++) {
            const json::object::ptr f = all->obj(unsigned(i))->obj("function");

            if(!f) continue;

            const std::string about = f->get("description").str_or("");

            list += (list.empty() ? "" : ",") + ("{\"name\":" + in_json(f->get("name").str_or(""))) +
                    (about.empty() ? "" : ",\"description\":" + in_json(about)) + ",\"input_schema\":" +
                    (f->has("parameters") ? f->obj("parameters")->str() : "{\"type\":\"object\",\"properties\":{}}") + "}";
        }

        if(!list.empty()) out += ",\"tools\":[" + list + "]";
    }

    if(!system.empty()) {
        // In two where the end of it is another each time, or that would have all
        // of it written again.
        const std::size_t same = lasting && lasting < system.size() && says_something(system.substr(lasting)) ? lasting : system.size();
        const std::string one = "{\"type\":\"text\",\"text\":" + in_json(system.substr(0, same)) + "}";

        out += ",\"system\":[" + (cache ? marked(one) : one) +
               (same < system.size() ? ",{\"type\":\"text\",\"text\":" + in_json(system.substr(same)) + "}" : "") + "]";
    }

    out += ",\"messages\":[";

    for(std::size_t k = 0; k < turns.size(); k++) {
        out += (k ? ",{\"role\":\"" : "{\"role\":\"") + turns[k].role + "\",\"content\":[";

        for(std::size_t b = 0; b < turns[k].blocks.size(); b++) out += (b ? "," : "") + turns[k].blocks[b];

        out += "]}";
    }

    return out + "]}";
}

reader::block& reader::at(std::size_t index) {
    // A number out of a stranger's stream, and none has a thousand.
    if(index >= 4096) throw json::exception("a block with the number " + std::to_string(index));

    if(index >= m_blocks.size()) m_blocks.resize(index + 1);

    return m_blocks[index];
}

void reader::begin(const json::object::ptr& from, block& into) {
    into.type = from->get("type").str_or("");

    if(into.type == "text") into.text = from->get("text").str_or("");
    else if(into.type == "thinking") {
        into.text = from->get("thinking").str_or("");
        into.signature = from->get("signature").str_or("");
    }
    else if(into.type == "tool_use") {
        into.id = from->get("id").str_or("");
        into.name = from->get("name").str_or("");

        // Empty in a stream, where it comes after.
        if(const json::object::ptr given = part(from, "input"); given && given->size()) into.input = given->str();
    }
    else into.whole = from->str();
}

void reader::count(const json::object::ptr& usage) {
    const auto read = [&](const char* name, unsigned int& into) {
        const std::int64_t n = usage->get(name).int_or(-1);

        // The last that was said counts: they are totals and not what is new.
        if(n >= 0 && n <= 0xffffffffLL) into = unsigned(n);
    };

    read("input_tokens", m_fresh);
    read("cache_creation_input_tokens", m_written);
    read("cache_read_input_tokens", m_read);
    read("output_tokens", m_out);
}

std::string reader::take(const std::string& event) {
    const json::object::ptr e = json::object::create(event);

    if(!e || !e->is(json::object::type_object)) throw json::exception("an event that is not an object");

    const std::string type = e->get("type").str_or("");

    if(type == "message_start") {
        if(const json::object::ptr m = part(e, "message")) {
            m_id = m->get("id").str_or("");
            m_model = m->get("model").str_or("");

            if(const json::object::ptr u = part(m, "usage")) count(u);
        }
    }
    else if(type == "content_block_start") {
        block& b = at(std::size_t(std::max<std::int64_t>(0, e->get("index").int_or(0))));

        if(const json::object::ptr c = part(e, "content_block")) begin(c, b);

        return b.type == "text" ? b.text : "";
    }
    else if(type == "content_block_delta") {
        block& b = at(std::size_t(std::max<std::int64_t>(0, e->get("index").int_or(0))));
        const json::object::ptr d = part(e, "delta");

        if(!d) return "";

        const std::string what = d->get("type").str_or("");

        if(what == "text_delta") {
            const std::string more = d->get("text").str_or("");

            b.text += more;

            return more;
        }

        if(what == "thinking_delta") b.text += d->get("thinking").str_or("");
        else if(what == "signature_delta") b.signature += d->get("signature").str_or("");
        else if(what == "input_json_delta") b.input += d->get("partial_json").str_or("");
    }
    else if(type == "content_block_stop")
        at(std::size_t(std::max<std::int64_t>(0, e->get("index").int_or(0)))).ended = true;
    else if(type == "message_delta") {
        if(const json::object::ptr d = part(e, "delta")) {
            m_stop = d->get("stop_reason").str_or(m_stop);

            if(const json::object::ptr s = part(d, "stop_details")) {
                m_declined = s->get("explanation").str_or("");

                if(m_declined.empty()) m_declined = s->get("category").str_or("");
            }
        }

        if(const json::object::ptr u = part(e, "usage")) count(u);
    }
    else if(type == "message_stop") m_done = true;
    else if(type == "error") {
        if(const json::object::ptr x = part(e, "error")) m_failed = x->get("message").str_or("");
        if(m_failed.empty()) m_failed = "it did not say why";
    }

    return "";
}

openai::answer reader::answer() const {
    if(!m_failed.empty()) throw std::runtime_error("the server could not go on: " + m_failed);
    if(!m_done) throw std::runtime_error("the reply was cut off before its end");

    // What there is of one is not to be used, and least of all run.
    if(m_stop == "refusal") throw std::runtime_error("the model would not answer" + (m_declined.empty() ? "" : ": " + m_declined));

    openai::answer a;

    a.id = m_id;
    a.model = m_model;
    a.prompt_tokens = m_fresh + m_written + m_read;
    a.cache_written = m_written;
    a.cache_read = m_read;
    a.completion_tokens = m_out;
    a.why = m_stop == "tool_use" ? openai::finish::tool_calls
          : m_stop == "max_tokens" || m_stop == "model_context_window_exceeded" ? openai::finish::length
                                                                               : openai::finish::stop;

    std::string all;

    for(const block& b : m_blocks) {
        std::string one;

        if(b.type == "text") {
            a.content += b.text;

            if(!b.text.empty()) one = "{\"type\":\"text\",\"text\":" + in_json(b.text) + "}";
        }
        else if(b.type == "thinking")
            one = "{\"type\":\"thinking\",\"thinking\":" + in_json(b.text) + ",\"signature\":" + in_json(b.signature) + "}";
        else if(b.type == "tool_use") {
            // Cut off in the middle of it.
            if(a.why == openai::finish::length && (!b.ended || object_of(b.input) != b.input) && !(b.ended && b.input.empty())) continue;

            openai::call c;

            c.id = b.id;
            c.name = b.name;
            c.arguments = b.input.empty() ? "{}" : b.input;
            c.index = int(a.calls.size());

            a.calls.push_back(c);

            one = "{\"type\":\"tool_use\",\"id\":" + in_json(b.id) + ",\"name\":" + in_json(b.name) + ",\"input\":" + object_of(b.input) + "}";
        }
        else one = b.whole;

        if(!one.empty()) all += (all.empty() ? "" : ",") + one;
    }

    if(!all.empty()) a.blocks = "[" + all + "]";

    return a;
}

openai::answer parse(const std::string& body) {
    const json::object::ptr root = json::object::create(body);

    if(!root || !root->is(json::object::type_object)) throw json::exception("a reply that is not an object");

    reader r;

    r.m_id = root->get("id").str_or("");
    r.m_model = root->get("model").str_or("");
    r.m_stop = root->get("stop_reason").str_or("");
    r.m_done = true;

    if(const json::object::ptr s = part(root, "stop_details")) r.m_declined = s->get("explanation").str_or("");
    if(const json::object::ptr u = part(root, "usage")) r.count(u);

    const json::array::ptr content = root->arr("content");

    for(int i = 0; content && i < content->size(); i++) {
        reader::block& b = r.at(std::size_t(i));

        r.begin(content->obj(unsigned(i)), b);
        b.ended = true;
    }

    return r.answer();
}

}
}
}
