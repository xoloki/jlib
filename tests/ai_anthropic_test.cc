/* -*- mode: C++ c-basic-offset: 4 -*-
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

// Anthropic's own protocol (#548): what is sent, and what a reply comes to. The
// server is tests/scripted.hh's, which refuses what theirs would; see
// app_juanaco_test for the two of them together.

#include <jlib/ai/anthropic.hh>
#include <jlib/util/json.hh>

#include "scripted.hh"

#include <iostream>
#include <string>
#include <vector>

namespace anthropic = jlib::ai::anthropic;
namespace oa = jlib::ai::openai;
namespace json = jlib::util::json;

static int failures = 0;

static void ok(const std::string& what, bool good, const std::string& detail = "") {
    std::cout << (good ? "  ok   " : "  FAIL ") << what << (good || detail.empty() ? "" : ": " + detail) << "\n";
    if(!good) failures++;
}

static bool has(const std::string& all, const std::string& some) { return all.find(some) != std::string::npos; }

static std::size_t times(const std::string& all, const std::string& some) {
    std::size_t n = 0;
    for(std::size_t at = 0; (at = all.find(some, at)) != std::string::npos; at += some.size()) n++;
    return n;
}

static std::string failure(const std::function<void()>& f) {
    try { f(); } catch(std::exception& e) { return e.what(); }
    return "";
}

static const std::string KEEP = "\"cache_control\":{\"type\":\"ephemeral\"}";
static const std::string TOOLS = "[{\"type\":\"function\",\"function\":{\"name\":\"look\",\"description\":\"Looks.\",\"parameters\":"
                                 "{\"type\":\"object\",\"properties\":{\"at\":{\"type\":\"string\"}}}}}]";

/** What the server says to it: empty, or why it is refused. */
static std::string refused(const anthropic::request& r) {
    jlib::tests::native_request q;
    try { return q.read(r.str()); } catch(std::exception& e) { return e.what(); }
}

static void sent() {
    std::cout << "what is sent:\n";

    anthropic::request r;
    r.model = "claude-sonnet-5-6";
    r.max_tokens = 1000;
    r.messages = { { "system", "be brief" }, { "user", "hello" } };

    ok("one prompt", r.str() == "{\"model\":\"claude-sonnet-5-6\",\"max_tokens\":1000,\"system\":[{\"type\":\"text\",\"text\":\"be brief\"," + KEEP +
       "}],\"messages\":[{\"role\":\"user\",\"content\":[{\"type\":\"text\",\"text\":\"hello\"," + KEEP + "}]}]}", r.str());
    r.cache = false;
    r.stream = true;
    ok("  with nothing kept, and as a stream", r.str() == "{\"model\":\"claude-sonnet-5-6\",\"max_tokens\":1000,\"stream\":true,\"system\":[{\"type\":\"text\","
       "\"text\":\"be brief\"}],\"messages\":[{\"role\":\"user\",\"content\":[{\"type\":\"text\",\"text\":\"hello\"}]}]}", r.str());
    r.cache = true;

    r.tools = TOOLS;
    ok("a tool, by their names for it", has(r.str(), "\"tools\":[{\"name\":\"look\",\"description\":\"Looks.\",\"input_schema\":{") && !has(r.str(), "function") &&
       refused(r).empty(), r.str());

    jlib::ai::message calls{ "assistant", "I will look." }, first{ "tool", "one" }, second{ "tool", "" };
    calls.tool_calls = { { "a", "look", "{\"at\":\"x\"}" }, { "b", "look", "" } };
    first.tool_call_id = "a";
    second.tool_call_id = "b";
    r.messages.push_back(calls);
    r.messages.push_back(first);
    r.messages.push_back(second);

    ok("calls, and what came of them in one turn", refused(r).empty() &&
       has(r.str(), "{\"role\":\"assistant\",\"content\":[{\"type\":\"text\",\"text\":\"I will look.\"},{\"type\":\"tool_use\",\"id\":\"a\",\"name\":\"look\",\"input\":{\"at\":\"x\"}},"
                    "{\"type\":\"tool_use\",\"id\":\"b\",\"name\":\"look\",\"input\":{}}]},{\"role\":\"user\",\"content\":[{\"type\":\"tool_result\",\"tool_use_id\":\"a\",\"content\":\"one\"},"
                    "{\"type\":\"tool_result\",\"tool_use_id\":\"b\"," + KEEP + "}]}"), refused(r) + r.str());

    r.messages.back().content = "\xc3\xa9 \xff\xc0\x80 \xed\xa0\x80 \"\\\n\x01\x7f\xf0\x9f\x98\x80";
    ok("what is not UTF-8 is not sent, and what is goes as it is",
       has(r.str(), "\"\xc3\xa9 \xef\xbf\xbd\xef\xbf\xbd\xef\xbf\xbd \xef\xbf\xbd\xef\xbf\xbd\xef\xbf\xbd \\\"\\\\\\n\\u0001\\u007f\xf0\x9f\x98\x80\""), r.str());

    r.messages[2].tool_calls[0].arguments = "{\"at\":";
    ok("a call that is no JSON is sent as one that says so", refused(r).empty() && has(r.str(), "\"input\":{\"INVALID_JSON\":\"{\\\"at\\\":\"}"), refused(r));

    r.messages.push_back({ "assistant", " \n" });
    r.messages.push_back({ "user", "and?" });
    ok("a turn with nothing in it is left out", refused(r).empty() && !has(r.str(), "\"text\":\" "), refused(r));
}

static void kept() {
    std::cout << "what is to be kept:\n";

    anthropic::request r;
    r.messages = { { "system", "s" } };
    for(int i = 0; i < 6; i++) { r.messages.push_back({ "user", "q" + std::to_string(i) }); r.messages.push_back({ "assistant", "a" + std::to_string(i) }); }
    r.messages.push_back({ "user", "last" });

    r.marks = { 2, 4, 6 };
    ok("no more than four", times(r.str(), KEEP) == 4 && refused(r).empty(), refused(r));
    ok("  the last two that were named", !has(r.str(), "\"a0\"," + KEEP) && has(r.str(), "\"a1\"," + KEEP) && has(r.str(), "\"a2\"," + KEEP), r.str());
    ok("  and the end", has(r.str(), "\"last\"," + KEEP));

    r.lasting = 1;
    ok("a system turn that is all the same is one", times(r.str(), "\"text\":\"s\"") == 1 && has(r.str(), "\"system\":[{\"type\":\"text\",\"text\":\"s\"," + KEEP + "}]"), r.str());
    r.messages[0].content = "s and more";
    ok("  and otherwise what is not is apart", has(r.str(), "\"system\":[{\"type\":\"text\",\"text\":\"s\"," + KEEP + "},{\"type\":\"text\",\"text\":\" and more\"}]") &&
       refused(r).empty(), r.str());
    r.lasting = 0;

    r.marks = { 12, 13 };
    ok("each once where they are not the same", times(r.str(), KEEP) == 3 && refused(r).empty(), r.str());
    r.marks = { 13, 13 };
    ok("one that is named twice is marked once", times(r.str(), KEEP) == 2 && refused(r).empty(), r.str());

    r.marks = { 12 };
    r.ends_same = false;
    r.max_tokens = 0;
    ok("where the end is another each time, not that", times(r.str(), KEEP) == 2 && !has(r.str(), "\"last\"," + KEEP) && has(r.str(), "\"max_tokens\":0,") && refused(r).empty(), r.str());
    r.ends_same = true;

    r.messages[4].content = "";
    r.marks = { 4 };
    ok("one that is left out is the one before it", has(r.str(), "\"q1\"," + KEEP), r.str());
}

static std::string event(const std::string& type, const std::string& rest) { return "{\"type\":\"" + type + "\"" + (rest.empty() ? "" : ",") + rest + "}"; }

static void came() {
    std::cout << "a reply:\n";

    const std::vector<std::string> begin = {
        event("message_start", "\"message\":{\"id\":\"msg_1\",\"model\":\"m\",\"usage\":{\"input_tokens\":3,\"cache_creation_input_tokens\":20,\"cache_read_input_tokens\":1000,\"output_tokens\":1}}"),
        event("content_block_start", "\"index\":0,\"content_block\":{\"type\":\"thinking\",\"thinking\":\"\",\"signature\":\"\"}"),
        event("ping", ""),
        event("content_block_delta", "\"index\":0,\"delta\":{\"type\":\"thinking_delta\",\"thinking\":\"\"}"),
        event("content_block_delta", "\"index\":0,\"delta\":{\"type\":\"signature_delta\",\"signature\":\"ab/\"}"),
        event("content_block_delta", "\"index\":0,\"delta\":{\"type\":\"signature_delta\",\"signature\":\"cd==\"}"),
        event("content_block_stop", "\"index\":0"),
        event("content_block_start", "\"index\":1,\"content_block\":{\"type\":\"redacted_thinking\",\"data\":\"xyz\"}"),
        event("content_block_stop", "\"index\":1"),
        event("content_block_start", "\"index\":2,\"content_block\":{\"type\":\"text\",\"text\":\"\"}"),
        event("content_block_delta", "\"index\":2,\"delta\":{\"type\":\"text_delta\",\"text\":\"I will \"}"),
        event("content_block_delta", "\"index\":2,\"delta\":{\"type\":\"text_delta\",\"text\":\"look.\"}"),
        event("content_block_stop", "\"index\":2"),
        event("something_new", "\"index\":77"),
        event("content_block_start", "\"index\":3,\"content_block\":{\"type\":\"tool_use\",\"id\":\"toolu_1\",\"name\":\"look\",\"input\":{}}"),
        event("content_block_delta", "\"index\":3,\"delta\":{\"type\":\"input_json_delta\",\"partial_json\":\"{\\\"at\\\":\"}"),
    };
    const std::vector<std::string> end = {
        event("content_block_delta", "\"index\":3,\"delta\":{\"type\":\"input_json_delta\",\"partial_json\":\"1.50}\"}"),
        event("content_block_stop", "\"index\":3"),
        event("message_delta", "\"delta\":{\"stop_reason\":\"tool_use\",\"stop_sequence\":null,\"stop_details\":null,\"container\":null},\"usage\":{\"output_tokens\":44}"),
        event("message_stop", ""),
    };

    anthropic::reader r;
    std::string seen;
    for(const std::string& e : begin) seen += r.take(e);
    ok("the text, as it comes", seen == "I will look.", seen);
    ok("one that has not ended is none", !r.done() && has(failure([&] { r.answer(); }), "cut off before its end"));

    anthropic::reader cut = r, bad = r, no = r;
    for(const std::string& e : end) seen += r.take(e);
    const oa::answer a = r.answer();

    ok("what it says and what it asks for", r.done() && a.content == "I will look." && a.calls.size() == 1 && a.calls[0].id == "toolu_1" && a.calls[0].name == "look" &&
       a.calls[0].arguments == "{\"at\":1.50}" && a.why == oa::finish::tool_calls);
    ok("what it came to, what was kept with it", a.prompt_tokens == 1023 && a.cache_read == 1000 && a.cache_written == 20 && a.completion_tokens == 44);
    ok("all of it, to go back as it came", a.blocks == "[{\"type\":\"thinking\",\"thinking\":\"\",\"signature\":\"ab/cd==\"},{ \"type\": \"redacted_thinking\", \"data\": \"xyz\" },"
       "{\"type\":\"text\",\"text\":\"I will look.\"},{\"type\":\"tool_use\",\"id\":\"toolu_1\",\"name\":\"look\",\"input\":{\"at\":1.50}}]", a.blocks);

    anthropic::request again;
    jlib::ai::message back{ "tool", "x" };
    again.messages = { { "user", "q" }, { "assistant", "not this" } };
    again.messages[1].blocks = a.blocks;
    back.tool_call_id = "toolu_1";
    again.messages.push_back(back);
    ok("  and it does", has(again.str(), "{\"role\":\"assistant\",\"content\":" + a.blocks + "}") && !has(again.str(), "not this"), again.str());

    cut.take(event("message_delta", "\"delta\":{\"stop_reason\":\"max_tokens\"},\"usage\":{\"output_tokens\":44}"));
    cut.take(event("message_stop", ""));
    ok("half of a call is none", cut.answer().calls.empty() && cut.answer().why == oa::finish::length && !has(cut.answer().blocks, "tool_use") && has(cut.answer().blocks, "I will look."), cut.answer().blocks);

    bad.take(event("error", "\"error\":{\"type\":\"overloaded_error\",\"message\":\"Overloaded\"}"));
    ok("an error in the middle", failure([&] { bad.answer(); }) == "the server could not go on: Overloaded");

    for(const std::string& e : { end[0], end[1] }) no.take(e);
    no.take(event("message_delta", "\"delta\":{\"stop_reason\":\"refusal\",\"stop_details\":{\"type\":\"refusal\",\"category\":\"cyber\",\"explanation\":null}}"));
    no.take(event("message_stop", ""));
    ok("one that would not answer has no calls to run", failure([&] { no.answer(); }) == "the model would not answer: cyber", failure([&] { no.answer(); }));

    anthropic::reader odd;
    ok("what is no event", !failure([&] { odd.take("[1]"); }).empty() && !failure([&] { odd.take("{"); }).empty());
    ok("  nor a number that none has", !failure([&] { odd.take(event("content_block_stop", "\"index\":99999999999")); }).empty());

    const oa::answer whole = anthropic::parse("{\"id\":\"msg_2\",\"model\":\"m\",\"stop_reason\":\"tool_use\",\"stop_details\":null,\"content\":[{\"type\":\"thinking\",\"thinking\":\"\",\"signature\":\"s\"},"
        "{\"type\":\"text\",\"text\":\"Yes.\"},{\"type\":\"tool_use\",\"id\":\"t\",\"name\":\"look\",\"input\":{\"at\":\"x\"}},{\"type\":\"tool_use\",\"id\":\"u\",\"name\":\"look\",\"input\":{}}],"
        "\"usage\":{\"input_tokens\":7,\"output_tokens\":9}}");
    ok("one that comes whole", whole.content == "Yes." && whole.calls.size() == 2 && json::object::create(whole.calls[0].arguments)->get("at").str_or("") == "x" &&
       whole.calls[1].arguments == "{}" && whole.prompt_tokens == 7 && has(whole.blocks, "\"signature\":\"s\""), whole.blocks);
}

int main() {
    sent();
    kept();
    came();

    std::cout << "\n" << (failures ? "FAILED" : "PASSED") << ": " << failures << " failure(s)\n";

    return failures ? 1 : 0;
}
