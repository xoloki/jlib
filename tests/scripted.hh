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

#ifndef JLIB_TESTS_SCRIPTED_HH
#define JLIB_TESTS_SCRIPTED_HH

/**
 * @file
 *
 * An OpenAI-compatible endpoint that answers whatever it was told to.
 *
 * ## Why not jicuna
 *
 * jicuna needs a GGUF, which is #236's bargain, and the point of a client
 * test is the *client*. This answers in the real wire format over a real
 * socket and decides nothing, so what a model would actually have said stays
 * untested by anything here -- and always will be.
 *
 * ## Why it is a header and not two copies
 *
 * It was one copy, inside `app_jcode_run_test`, and #447 needed the same
 * endpoint for juanaco. Two hand-rolled servers speaking the same protocol
 * drift, and the drift shows up as one client passing against an envelope
 * the other never sends -- which is the same failure as a prompt and a parser
 * in different files.
 *
 * ## What it can be told to do
 *
 * Answer, answer in pieces, answer slowly, or **answer never**. The last two
 * are not curiosities. A wedged inference server is what a ten-minute timeout
 * exists for, and it is the only way to find out what a client does on the
 * way out while one request is still in flight. And a stream that arrives
 * *instantly* cannot show that a client renders tokens as they come: the
 * whole reply is on screen in one repaint either way, and the assertion
 * passes for a client that waited for all of it.
 *
 * So `first_delay` stands in for prefill -- head sent, then silence, which is
 * exactly what jicuna does and what #451 is about -- and `chunk_delay` stands
 * in for the decode rate.
 */

#include <jlib/ai/openai.hh>
#include <jlib/sys/server.hh>
#include <jlib/util/http.hh>
#include <jlib/util/json.hh>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <fstream>
#include <map>
#include <sstream>
#include <functional>
#include <string>
#include <vector>

#include <stdlib.h>
#include <unistd.h>

namespace jlib {
namespace tests {

/** What the scripted endpoint will answer, and what it was asked. */
struct script {
    std::string content;             ///< the model's "reply"

    /**
     * Whether to answer with SSE.  **Decided by the request, not set here.**
     *
     * This was a field a test set, and #448 found what that costs: a juanaco
     * test asked for a stream, the endpoint answered a `chat.completion`
     * object because nothing had switched the field on, and the client
     * rendered nothing. Eleven assertions failed and all of them pointed at
     * the client.
     *
     * **A client test whose server ignores the client's own request can only
     * exercise the path the test author remembered to switch on** -- and the
     * one it answers instead is the path that was already working. So it is
     * read out of the request now, the way a real server reads it, and left
     * here only for a test that wants to see what the far end was asked.
     */
    bool stream = false;

    /**
     * Seconds of silence after the response head, before the first event.
     *
     * The head goes out immediately -- a server has to send it before it can
     * stream a body -- so this is the stretch where a client has parsed the
     * status, is inside the body read, and **its sink has not been called
     * once**. Everything about prefill follows from that.
     */
    std::atomic<double> first_delay{0};

    /** Seconds between events afterwards. */
    std::atomic<double> chunk_delay{0};

    /**
     * Prefill progress to report during the silence (#451), as jicuna does:
     * each a `: prefill DONE TOTAL` comment, `first_delay` after the last
     * one before the reply. Empty is a server that says nothing.
     */
    std::vector<std::pair<std::size_t, std::size_t> > prefill;

    /**
     * What `GET /v1/models` lists (#450).
     *
     * This answered *every* request with a chat completion, including a model
     * listing -- which a client that never asked for one could not notice,
     * and juanaco, which asks at startup, would have read as a broken server.
     * Same rule as `stream` above: answer the question that was asked.
     */
    std::vector<ai::openai::listing> models =
        std::vector<ai::openai::listing>(1, ai::openai::listing{ "m", 4096 });

    /** What it says a prompt came to, or 0 for about what it did. */
    unsigned int counted = 0;

    /** Whether the last chat request asked for `include_usage`. */
    bool include_usage = false;

    /**
     * Read the request and answer nothing, until `closing`.
     *
     * **Bounded rather than forever, and that is not timidity.**
     * `sys::server::stop()` does not interrupt a handler that is already
     * running, so a handler sleeping without end would hold the test's own
     * join at the end of main and turn a client assertion into a hung suite.
     */
    std::atomic<bool> hang{false};

    /** After `first_delay`, an error of its own and no answer. */
    std::atomic<bool> fails{false};

    std::atomic<int> requests{0};
    std::string last_body;

    /**
     * The `Authorization` each kind of request carried (#497), so a test can
     * see a key was sent, and to which -- and that none was, when none was
     * asked for. Empty when the request had no such field.
     */
    std::string last_authorization;
    std::string models_authorization;

    /**
     * A field the listing must carry (#521), as Anthropic's must carry
     * `anthropic-version`: without it the answer is a 400 that says so, and a
     * line break and an escape in it, a server's text being anybody's. And
     * what it was, the last time, in a listing and in a completion.
     */
    std::string models_need;

    /** The only key that it is listed for, or any. */
    std::string models_key;
    std::string models_sent;
    std::string last_sent;

    /**
     * Calls to answer the first round with (#499): any request whose
     * conversation has no tool result yet is answered with these, and one
     * that has is answered with `content`.
     *
     * **Streamed in pieces, interleaved**, the way OpenAI's protocol sends a
     * call and Anthropic's compatibility layer does: every call's head (index,
     * id, name, empty arguments), then the first half of every call's
     * arguments, then the second. A reader that takes each chunk's calls
     * whole, as juanaco did, runs them with no arguments; one that joins by
     * position rather than by index mixes them up.
     */
    std::vector<ai::openai::call> calls;

    /**
     * Write `calls` as `<tool_call>` markup in the reply's text instead
     * (#499), as Claude did when the system prompt asked for it, and as a
     * server that does not lift them leaves them.
     */
    bool calls_as_text = false;

    /**
     * Make them again for each prompt (#519): what counts is a tool result
     * since the last thing a user said, and not one anywhere before it, which
     * a second prompt always has.
     */
    bool calls_each_prompt = false;

    /**
     * What to ask for, by how many times this prompt has been answered and
     * what the last thing said to it was (#552): none, and `content` is the
     * answer. In place of `calls`, when it is set.
     */
    std::function<std::vector<ai::openai::call>(int round, const std::string& told)> asks;

    /**
     * Why the last request was refused, or empty (#499). **A tool result
     * must name a call made before it**, as Anthropic requires: one with no
     * `tool_call_id`, or one naming no call, is answered with a 400 in that
     * server's words. jicuna never checked, so nothing here did, and the
     * first real server found it.
     */
    std::string refused;

    /**
     * What `/messages` has kept (#548), each beginning that was marked as one to
     * keep, and how long it was. And of the last request how much of it was read
     * from there and how much was written, in bytes.
     */
    std::map<std::string, std::size_t> kept;
    std::size_t cache_read = 0;
    std::size_t cache_written = 0;

    /** For how many seconds after it was last read each of them is, or 0 for as
     *  long as this runs, and when that was. */
    double kept_for = 0;
    std::map<std::string, std::chrono::steady_clock::time_point> last_read;

    /** Requests that wanted no answer and only had something kept, which are not
     *  in `requests`, and the last of them. */
    std::atomic<int> warmed{0};
    std::string warm_body;

    /** And how what was read ends, which says how far that goes. */
    std::string cache_upto;

    /** The same three of the last that did want an answer: one that only has
     *  something kept comes a moment after it, and is then the last. */
    std::size_t answered_read = 0;
    std::size_t answered_written = 0;
    std::string answered_upto;

    /** Whether what is asked through `/messages` was, and with which key. */
    bool native = false;
    std::string last_key;
    std::string last_version;

    /** How a reply through it ends, `end_turn` or `tool_use` if empty; or, as
     *  `error`, with one in the middle of the stream. */
    std::string stop;

    /** Set before stop(), so a hanging handler lets go. */
    std::atomic<bool> closing{false};

    /** All that it can be told, as it is when nothing has been: for a section of
     *  a test that is not to depend on the one before it. */
    void as_new() {
        content.clear();
        first_delay = chunk_delay = kept_for = 0;
        prefill.clear();
        models = std::vector<ai::openai::listing>(1, ai::openai::listing{ "m", 4096 });
        counted = 0;
        hang = fails = false;
        models_need.clear();
        models_key.clear();
        calls.clear();
        calls_as_text = calls_each_prompt = false;
        asks = nullptr;
        stop.clear();
        kept.clear();
        last_read.clear();
    }
};

/** Sleep, in slices, so `closing` can cut it short, and so can a test that has
 *  seen what it wanted and sets the delay to 0.  See script::hang. */
inline void nap(const script& sc, const std::atomic<double>& seconds) {
    for(int i = 0; i < int(seconds * 20) && !sc.closing.load(); i++)
        ::usleep(50 * 1000);
}

/**
 * A `POST /v1/messages` body, held to what Anthropic holds one to, and read as
 * the other protocol has it.
 *
 * **What it refuses is what they refuse, in their words**: a call with no
 * result, a result for no call, a block with nothing in it, more than four marks,
 * and a thought that comes back to a conversation which is not the one that it
 * was had in. For that last one `signature` is what this made of all that was
 * before it; see signed_for().
 *
 * @return why it is refused, or empty
 */
struct native_request {
    ai::openai::request asked;
    unsigned int max_tokens = 0;

    /** All that is before each turn, and before each mark, without the marks. */
    std::vector<std::string> before, marked;

    /** All that there is up to the end of each block, and for each mark which of
     *  those is its own. **Calls in a row are one, and so are results.** */
    std::vector<std::string> places;
    std::vector<std::size_t> marks_at;

    static std::string without_marks(std::string text) {
        for(const std::string mark : { ", \"cache_control\": { \"type\": \"ephemeral\" }", ",\"cache_control\":{\"type\":\"ephemeral\"}" })
            for(std::size_t at; (at = text.find(mark)) != std::string::npos; ) text.erase(at, mark.size());

        return text;
    }

    static std::string signed_for(const std::string& before) { return "sig-" + std::to_string(std::hash<std::string>()(before)); }

    std::string read(const std::string& body) {
        namespace json = util::json;

        const json::object::ptr root = json::object::create(body);

        asked.model = root->get("model").str_or("");
        asked.stream = root->get("stream").bool_or(false);
        max_tokens = unsigned(root->get("max_tokens").int_or(-1));

        if(!root->has("max_tokens")) return "max_tokens: Field required";
        if(!max_tokens && asked.stream) return "max_tokens: must be at least 1 when `stream` is true";

        std::string so_far = root->has("tools") ? without_marks(root->arr("tools")->str()) : "";
        std::size_t marks = 0;

        if(root->has("tools"))
            for(int i = 0; i < root->arr("tools")->size(); i++)
                if(!root->arr("tools")->obj(unsigned(i))->has("input_schema")) return "tools." + std::to_string(i) + ".input_schema: Field required";

        if(root->has("system")) {
            const json::array::ptr system = root->arr("system");

            for(int i = 0; i < system->size(); i++) {
                const json::object::ptr b = system->obj(unsigned(i));

                so_far += without_marks(b->str());
                asked.messages.push_back({ "system", b->get("text").str_or("") });

                places.push_back(so_far);

                if(b->has("cache_control")) { marks++; marked.push_back(so_far); marks_at.push_back(places.size() - 1); }
            }
        }

        const json::array::ptr turns = root->arr("messages");

        std::vector<std::string> open;

        for(int i = 0; i < turns->size(); i++) {
            const json::object::ptr t = turns->obj(unsigned(i));
            const std::string role = t->get("role").str_or(""), here = "messages." + std::to_string(i);

            if(role != "user" && role != "assistant") return here + ".role: Input should be 'user' or 'assistant'";

            before.push_back(so_far);
            so_far += "\n" + role;

            const json::array::ptr blocks = t->arr("content");

            if(!blocks->size()) return here + ": content is empty";

            ai::message m;
            m.role = role;

            std::vector<std::string> now = open;
            std::string last;
            bool spoke = false;

            for(int k = 0; k < blocks->size(); k++) {
                const json::object::ptr b = blocks->obj(unsigned(k));
                const std::string type = b->get("type").str_or(""), it = here + ".content." + std::to_string(k);

                if(type == "text") {
                    const std::string text = b->get("text").str_or("");

                    if(text.find_first_not_of(" \n\t") == std::string::npos) return it + ".text: text content blocks must be non-empty";

                    m.content += text;
                    spoke = true;
                }
                else if(type == "tool_result") {
                    const std::string id = b->get("tool_use_id").str_or("");
                    const auto at = std::find(now.begin(), now.end(), id);

                    if(at == now.end()) return it + ": unexpected `tool_use_id` found in `tool_result` blocks: " + id;
                    if(spoke) return it + ": `tool_result` blocks come before any text";

                    now.erase(at);

                    ai::message back;
                    back.role = "tool";
                    back.content = b->get("content").str_or("");
                    back.tool_call_id = id;
                    asked.messages.push_back(back);
                }
                else if(type == "tool_use") {
                    if(!b->has("input") || b->kind("input") != json::object::type_object) return it + ".input: Input should be an object";

                    m.tool_calls.push_back({ b->get("id").str_or(""), b->get("name").str_or(""), b->obj("input")->str() });
                }
                else if(type == "thinking") {
                    if(b->has("cache_control")) return it + ": cache_control cannot be set for thinking blocks";

                    if(b->get("signature").str_or("") != signed_for(before.back()))
                        return it + ": Invalid `signature` in `thinking` block. The block is bound to a different conversation.";
                }
                else return it + ".type: unknown";

                so_far += without_marks(b->str());

                if(type == last && type != "text") places.back() = so_far;
                else places.push_back(so_far);

                last = type;

                if(b->has("cache_control")) { marks++; marked.push_back(so_far); marks_at.push_back(places.size() - 1); }
            }

            if(!now.empty() && !open.empty()) return here + ": `tool_use` ids were found without `tool_result` blocks immediately after: " + now[0];

            open.clear();
            for(const ai::tool_call& c : m.tool_calls) open.push_back(c.id);

            if(m.role == "assistant" || !m.content.empty()) asked.messages.push_back(m);
        }

        if(!open.empty()) return "messages: `tool_use` ids were found without `tool_result` blocks: " + open[0];
        if(marks > 4) return "A maximum of 4 blocks with cache_control may be provided. Found " + std::to_string(marks) + ".";
        if(asked.messages.empty() || turns->obj(unsigned(turns->size() - 1))->get("role").str_or("") != "user") return "This model does not support assistant message prefill";

        // What the reply will be signed for.
        before.push_back(so_far);

        return "";
    }
};

/** The events of a reply, by Anthropic's protocol: what was thought, which is
 *  empty as it is unless it is asked for, then the text and the calls. */
inline std::vector<std::string> native_events(const script& sc, const native_request& q, const std::string& said,
                                              const std::vector<ai::openai::call>& calls, unsigned int fresh, unsigned int wrote)
{
    const auto text = [](const std::string& t) {
        const util::json::object::ptr o = util::json::object::create();
        o->add("x", t);
        const std::string all = o->str();
        return all.substr(all.find(':') + 1, all.rfind('}') - all.find(':') - 1);
    };

    std::vector<std::string> out;

    const auto event = [&out](const std::string& type, const std::string& rest) {
        out.push_back("event: " + type + "\ndata: {\"type\":\"" + type + "\"" + (rest.empty() ? "" : "," + rest) + "}\n\n");
    };

    const std::string usage = "\"input_tokens\":" + std::to_string(fresh) + ",\"cache_creation_input_tokens\":" + std::to_string(sc.cache_written / 4) +
                              ",\"cache_read_input_tokens\":" + std::to_string(sc.cache_read / 4);

    event("message_start", "\"message\":{\"id\":\"msg_1\",\"type\":\"message\",\"role\":\"assistant\",\"content\":[],\"model\":\"m\","
                           "\"stop_reason\":null,\"usage\":{" + usage + ",\"output_tokens\":1}}");
    event("ping", "");

    int index = 0;
    const auto begins = [&](const std::string& block) { event("content_block_start", "\"index\":" + std::to_string(index) + ",\"content_block\":" + block); };
    const auto goes_on = [&](const std::string& delta) { event("content_block_delta", "\"index\":" + std::to_string(index) + ",\"delta\":" + delta); };
    const auto ends = [&]() { event("content_block_stop", "\"index\":" + std::to_string(index++)); };

    begins("{\"type\":\"thinking\",\"thinking\":\"\",\"signature\":\"\"}");
    goes_on("{\"type\":\"thinking_delta\",\"thinking\":\"\"}");
    goes_on("{\"type\":\"signature_delta\",\"signature\":\"" + native_request::signed_for(q.before.back()) + "\"}");
    ends();

    if(!said.empty()) {
        begins("{\"type\":\"text\",\"text\":\"\"}");
        for(std::size_t at = 0; at < said.size(); at += 7) goes_on("{\"type\":\"text_delta\",\"text\":" + text(said.substr(at, 7)) + "}");
        if(sc.stop == "error") {
            event("error", "\"error\":{\"type\":\"overloaded_error\",\"message\":\"Overloaded\"}");
            return out;
        }
        ends();
    }

    for(const ai::openai::call& c : calls) {
        begins("{\"type\":\"tool_use\",\"id\":" + text(c.id) + ",\"name\":" + text(c.name) + ",\"input\":{}}");
        const std::size_t mid = c.arguments.size() / 2;
        goes_on("{\"type\":\"input_json_delta\",\"partial_json\":\"\"}");
        goes_on("{\"type\":\"input_json_delta\",\"partial_json\":" + text(c.arguments.substr(0, mid)) + "}");

        // Out of room in the middle of it.
        if(sc.stop == "max_tokens") break;

        goes_on("{\"type\":\"input_json_delta\",\"partial_json\":" + text(c.arguments.substr(mid)) + "}");
        ends();
    }

    event("message_delta", "\"delta\":{\"stop_reason\":\"" + (!sc.stop.empty() ? sc.stop : calls.empty() ? "end_turn" : "tool_use") + "\",\"stop_sequence\":null" +
                           (sc.stop == "refusal" ? ",\"stop_details\":{\"type\":\"refusal\",\"category\":\"cyber\",\"explanation\":\"This is not to be done\"}" : ",\"stop_details\":null") +
                           "},\"usage\":{\"output_tokens\":" + std::to_string(wrote) + "}");
    event("message_stop", "");

    return out;
}

inline void serve(sys::socketstream& s, script& sc) {
    for(;;) {
        util::http::Request q;

        try { q = util::http::read_request_head(s); }
        catch(std::exception&) { return; }

        const std::string body =
            util::http::read_body(s, q.body_framing(), q.content_length());

        // A model listing is not a completion, and is not counted as one: the
        // tests that count requests are counting what the model was asked.
        if(q.method() == "GET" &&
           q.target().find("/models") != std::string::npos)
        {
            sc.models_authorization = q.fields().get("Authorization");

            const bool enough = sc.models_need.empty() || q.fields().has(sc.models_need);

            sc.models_sent = q.fields().get(sc.models_need);

            if(!sc.models_key.empty() && sc.models_authorization != "Bearer " + sc.models_key) {
                const std::string no = "{\"error\":{\"type\":\"authentication_error\",\"message\":\"invalid key\"}}";

                s << "HTTP/1.1 401 Unauthorized\r\nContent-Type: application/json\r\nContent-Length: " << no.size() << "\r\nConnection: keep-alive\r\n\r\n" << no << std::flush;

                continue;
            }

            const std::string list =
                enough ? ai::openai::models(sc.models, 0)
                       : "{\"error\":{\"type\":\"invalid_request_error\",\"message\":\"" +
                             sc.models_need + ": header\\n\\u001b[31mis required\"}}";

            std::ostringstream out;

            out << (enough ? "HTTP/1.1 200 OK\r\n" : "HTTP/1.1 400 Bad Request\r\n")
                << "Content-Type: application/json\r\n"
                << "Content-Length: " << list.size() << "\r\n"
                << "Connection: keep-alive\r\n\r\n" << list;

            s << out.str() << std::flush;

            continue;
        }

        sc.last_authorization = q.fields().get("Authorization");
        sc.last_sent = q.fields().get(sc.models_need);
        sc.requests++;

        const std::string last = sc.last_body;

        sc.last_body = body;

        // The request decides.  Lenient about a body that will not parse:
        // one of these tests sends deliberate rubbish one day, and a server
        // that threw here would look like a client defect.
        ai::openai::request asked;
        native_request theirs;

        // **A tool result names a call made before it, or is refused**, as
        // Anthropic refuses it (#499).
        sc.refused.clear();

        sc.native = q.target().find("/messages") != std::string::npos;

        try {
            if(sc.native) {
                sc.last_key = q.fields().get("x-api-key");
                sc.last_version = q.fields().get("anthropic-version");
                sc.refused = sc.last_version.empty() ? "anthropic-version: header is required" : theirs.read(body);
                asked = theirs.asked;
            }
            else asked = ai::openai::request::parse(body);

            sc.stream = asked.stream;
            sc.include_usage = asked.include_usage;
        }
        catch(std::exception& e) {
            sc.stream = false;
            sc.include_usage = false;

            if(sc.native) sc.refused = e.what();
        }

        // **What was kept before is read, and the rest up to the last mark is
        // written.** The longest that is there counts, and it is looked for at
        // each mark and at the 19 blocks before it, and no further back.
        if(sc.native && sc.refused.empty()) {
            sc.cache_read = sc.cache_written = 0;

            sc.cache_upto.clear();

            const auto now = std::chrono::steady_clock::now();

            if(sc.kept_for > 0)
                for(auto it = sc.kept.begin(); it != sc.kept.end(); )
                    if(std::chrono::duration<double>(now - sc.last_read[it->first]).count() > sc.kept_for) it = sc.kept.erase(it);
                    else ++it;

            for(const std::size_t mark : theirs.marks_at)
                for(std::size_t back = 0; back < 20 && back <= mark; back++) {
                    const std::string& all = theirs.places[mark - back];

                    if(!sc.kept.count(all)) continue;

                    // Each mark has its own that it finds, which is then read.
                    sc.last_read[all] = now;

                    if(all.size() > sc.cache_read) {
                        sc.cache_read = all.size();
                        sc.cache_upto = all.substr(all.size() - std::min<std::size_t>(all.size(), 200));
                    }

                    break;
                }

            for(const std::string& m : theirs.marked) if(!sc.kept.count(m)) sc.last_read[m] = now;

            for(const std::string& m : theirs.marked) { sc.kept[m] = m.size(); sc.cache_written = std::max(sc.cache_written, m.size()); }

            sc.cache_written -= std::min(sc.cache_written, sc.cache_read);

            if(theirs.max_tokens) {
                sc.answered_read = sc.cache_read;
                sc.answered_written = sc.cache_written;
                sc.answered_upto = sc.cache_upto;
            }
        }

        bool answered_a_call = false;

        {
            std::vector<std::string> made;

            for(std::size_t i = 0; i < asked.messages.size(); i++) {
                const ai::message& m = asked.messages[i];

                for(const ai::tool_call& t : m.tool_calls) made.push_back(t.id);

                if(m.role == "user" && sc.calls_each_prompt) answered_a_call = false;

                if(m.role != "tool") continue;

                answered_a_call = true;

                bool known = false;

                for(const std::string& id : made) if(id == m.tool_call_id) known = true;

                if(m.tool_call_id.empty() || !known) {
                    sc.refused = "messages." + std::to_string(i) +
                                 ".tool.tool_call_id: " +
                                 (m.tool_call_id.empty() ? "Field required"
                                                         : "names no call");
                    break;
                }
            }
        }

        if(sc.hang) {
            for(int i = 0; i < 300 && !sc.closing.load() && sc.hang.load(); i++)
                ::usleep(100 * 1000);

            return;
        }

        // Nothing is to be said to it.
        if(sc.native && sc.refused.empty() && !theirs.max_tokens) {
            sc.warm_body = body;
            sc.last_body = last;
            sc.requests--;
            sc.warmed++;

            const std::string done = "{\"id\":\"msg_0\",\"type\":\"message\",\"role\":\"assistant\",\"model\":\"m\",\"content\":[],\"stop_reason\":\"max_tokens\",\"stop_details\":null,"
                                     "\"usage\":{\"input_tokens\":1,\"cache_creation_input_tokens\":" + std::to_string(sc.cache_written / 4) + ",\"cache_read_input_tokens\":" +
                                     std::to_string(sc.cache_read / 4) + ",\"output_tokens\":0}}";

            s << "HTTP/1.1 200 OK\r\nContent-Type: application/json\r\nContent-Length: " << done.size() << "\r\nConnection: keep-alive\r\n\r\n" << done << std::flush;

            continue;
        }

        if(sc.fails) { nap(sc, sc.first_delay); sc.refused = "overloaded"; }

        if(!sc.refused.empty()) {
            const std::string err = "{\"error\": {\"type\": \"invalid_request_error\", "
                                    "\"message\": \"" + sc.refused + "\"}}";

            std::ostringstream out;

            out << "HTTP/1.1 400 Bad Request\r\n"
                << "Content-Type: application/json\r\n"
                << "Content-Length: " << err.size() << "\r\n"
                << "Connection: keep-alive\r\n\r\n" << err;

            s << out.str() << std::flush;

            continue;
        }

        // The first round asks for the calls; the round after their results
        // is answered with the content.
        if(sc.asks) {
            int round = 0;

            for(const ai::message& m : asked.messages) {
                if(m.role == "user") round = 0;
                if(m.role == "assistant") round++;
            }

            sc.calls = sc.asks(round, asked.messages.empty() ? "" : asked.messages.back().content);
        }

        const bool calling = !sc.calls.empty() && (sc.asks || !answered_a_call);

        // Structured, or written into the text as the system prompt asks.
        const bool structured = calling && !sc.calls_as_text;

        std::string said = sc.content;

        if(calling && sc.calls_as_text) {
            said = "Let me look.\n";

            for(const ai::openai::call& c : sc.calls)
                said += "<tool_call>\n{\"name\": \"" + c.name + "\", \"arguments\": " +
                        c.arguments + "}\n</tool_call>\n";
        }

        std::string payload;
        std::string type;

        if(sc.stream) {
            type = "text/event-stream";

            // **One event per element, not one string.** They have to be
            // writable separately for the delays below to mean anything, and
            // the total length still has to be known before the head goes
            // out, so they are built first and sent afterwards.
            std::vector<std::string> events;

            if(sc.native) {
                const std::size_t all = theirs.before.back().size();

                events = native_events(sc, theirs, structured ? "" : said, structured ? sc.calls : std::vector<ai::openai::call>(),
                                       unsigned((all - std::min(all, sc.cache_read + sc.cache_written)) / 4), 20);
            }

            ai::openai::delta first;

            first.role = true;

            if(!sc.native) events.push_back(
                ai::openai::event(ai::openai::chunk("id", "m", 1, first)));

            // In pieces, because that is what a stream is and the reader has
            // to put them back together.
            if(!sc.native && !structured)
                for(std::size_t at = 0; at < said.size(); at += 7) {
                    ai::openai::delta d;

                    d.content = said.substr(at, 7);

                    events.push_back(
                        ai::openai::event(ai::openai::chunk("id", "m", 1, d)));
                }

            // The calls, as OpenAI streams them: heads, then each half of the
            // arguments, interleaved across calls -- see `calls`.
            const auto piece = [](std::size_t index, const ai::openai::call* head,
                                  const std::string& args) {
                namespace json = util::json;

                json::object::ptr f = json::object::create();

                if(head) f->add("name", head->name);

                f->add("arguments", args);

                json::object::ptr one = json::object::create();

                one->add("index", int(index));

                if(head) {
                    one->add("id", head->id);
                    one->add("type", std::string("function"));
                }

                one->add("function", f);

                json::array::ptr list = json::array::create();

                list->add(one);

                json::object::ptr delta = json::object::create();

                delta->add("tool_calls", list);

                json::object::ptr choice = json::object::create();

                choice->add("index", 0);
                choice->add("delta", delta);

                json::array::ptr choices = json::array::create();

                choices->add(choice);

                json::object::ptr root = json::object::create();

                root->add("id", std::string("id"));
                root->add("object", std::string("chat.completion.chunk"));
                root->add("choices", choices);

                return ai::openai::event(root->str());
            };

            if(!sc.native && structured) {
                for(std::size_t k = 0; k < sc.calls.size(); k++)
                    events.push_back(piece(k, &sc.calls[k], ""));

                for(int half = 0; half < 2; half++)
                    for(std::size_t k = 0; k < sc.calls.size(); k++) {
                        const std::string& a = sc.calls[k].arguments;
                        const std::size_t mid = a.size() / 2;

                        events.push_back(piece(k, 0, half == 0 ? a.substr(0, mid)
                                                               : a.substr(mid)));
                    }
            }

            ai::openai::delta last;

            last.done = true;

            if(structured) last.why = ai::openai::finish::tool_calls;

            if(!sc.native) events.push_back(
                ai::openai::event(ai::openai::chunk("id", "m", 1, last)));

            // Only when asked, as jicuna does -- see request::include_usage
            // for why a client that did not ask must not be sent one. The
            // counts are the same plausible ones the whole reply carries.
            if(!sc.native && sc.include_usage)
                events.push_back(ai::openai::event(ai::openai::usage(
                    "id", "m", 1, sc.counted ? sc.counted : unsigned(double(body.size()) / 3.8), 20)));

            if(!sc.native) events.push_back(ai::openai::done());

            // **Chunked, not Content-Length, and that distinction cost an
            // afternoon.** This sent an SSE body with a Content-Length, and
            // every delay above was invisible: the client read the whole
            // body and called its sink **once, at the end**, because a
            // reader given a length is entitled to fill its buffer before
            // handing anything over. Nothing was wrong with the client and
            // nothing was wrong with the delays; the response was simply not
            // shaped like a stream.
            //
            // jicuna sends chunked SSE, which is what makes incremental
            // delivery the only thing a reader can do -- a chunk is a unit
            // the framing itself delimits. So this sends chunked too, which
            // is the same rule as reading `stream` out of the request: a
            // scripted endpoint that does not behave like the real one tests
            // the client against a server that does not exist.
            std::ostringstream head;

            head << "HTTP/1.1 200 OK\r\n"
                 << "Content-Type: " << type << "\r\n"
                 << "Transfer-Encoding: chunked\r\n"
                 << "Connection: keep-alive\r\n\r\n";

            s << head.str() << std::flush;

            // How far prefill has got, each followed by the silence, so a
            // client is seen showing it rather than racing past it.
            for(const auto& p : sc.prefill) {
                if(!s) return;

                const std::string c = ai::openai::prefill(p.first, p.second);

                s << std::hex << c.size() << std::dec << "\r\n" << c << "\r\n"
                  << std::flush;

                nap(sc, sc.first_delay);
            }

            nap(sc, sc.first_delay);

            for(std::size_t i = 0; i < events.size(); i++) {
                // A client that gave up closed the socket, and writing to it
                // is how this finds out.  jlib suppresses SIGPIPE itself --
                // SO_NOSIGPIPE, or a per-thread block where there is none --
                // so the stream merely goes bad.
                if(!s) return;

                s << std::hex << events[i].size() << std::dec << "\r\n"
                  << events[i] << "\r\n" << std::flush;

                if(i + 1 < events.size()) nap(sc, sc.chunk_delay);
            }

            if(s) s << "0\r\n\r\n" << std::flush;

            continue;
        }

        {
            type = "application/json";

            if(sc.native) {
                const auto str = [](const std::string& t) {
                    const util::json::object::ptr o = util::json::object::create();
                    o->add("x", t);
                    const std::string all = o->str();
                    return all.substr(all.find(':') + 1, all.rfind('}') - all.find(':') - 1);
                };

                std::string blocks = "{\"type\":\"thinking\",\"thinking\":\"\",\"signature\":\"" + native_request::signed_for(theirs.before.back()) + "\"}";

                if(!structured) blocks += ",{\"type\":\"text\",\"text\":" + str(said) + "}";
                else for(const ai::openai::call& c : sc.calls)
                    blocks += ",{\"type\":\"tool_use\",\"id\":" + str(c.id) + ",\"name\":" + str(c.name) + ",\"input\":" + c.arguments + "}";

                payload = "{\"id\":\"msg_1\",\"type\":\"message\",\"role\":\"assistant\",\"model\":\"m\",\"content\":[" + blocks + "],\"stop_reason\":\"" +
                          (structured ? "tool_use" : "end_turn") + "\",\"stop_sequence\":null,\"stop_details\":null,\"usage\":{\"input_tokens\":5,\"cache_creation_input_tokens\":" +
                          std::to_string(sc.cache_written / 4) + ",\"cache_read_input_tokens\":" + std::to_string(sc.cache_read / 4) + ",\"output_tokens\":20}}";
            }
            else

            // A plausible count rather than a round number: a client prints
            // its estimate against this, and a made-up 40 would make the
            // drift line read like a defect in the estimator.
            payload = structured
                ? ai::openai::completion("id", "m", 1, "",
                                         ai::openai::finish::tool_calls,
                                         unsigned(double(body.size()) / 3.8), 20,
                                         sc.calls)
                : ai::openai::completion("id", "m", 1, said,
                                         ai::openai::finish::stop,
                                         unsigned(double(body.size()) / 3.8),
                                         20);
        }

        std::ostringstream out;

        out << "HTTP/1.1 200 OK\r\n"
            << "Content-Type: " << type << "\r\n"
            << "Content-Length: " << payload.size() << "\r\n"
            << "Connection: keep-alive\r\n\r\n" << payload;

        s << out.str() << std::flush;
    }
}

/** A reply in jcode's whole-file format: a name, a fence, the file, a fence. */
inline std::string listing(const std::string& name, const std::string& body) {
    return "Here you go.\n\n" + name + "\n```\n" + body + "```\n";
}

/** A directory that removes itself, and the files a test puts in it. */
struct tree {
    std::string path;

    tree() {
        char t[] = "/tmp/jlib_scripted_XXXXXX";

        path = ::mkdtemp(t) ? t : "";
    }

    ~tree() {
        if(!path.empty() && system(("rm -rf '" + path + "'").c_str())) {}
    }

    tree(const tree&) = delete;
    tree& operator=(const tree&) = delete;

    void put(const std::string& name, const std::string& body) const {
        std::ofstream o(path + "/" + name, std::ios::binary);

        o << body;
    }

    std::string get(const std::string& name) const {
        std::ifstream i(path + "/" + name, std::ios::binary);

        std::ostringstream all;

        all << i.rdbuf();

        return all.str();
    }
};

}
}

#endif // JLIB_TESTS_SCRIPTED_HH
