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

#ifndef JLIB_APPS_JICUNA_HH
#define JLIB_APPS_JICUNA_HH

/**
 * @file
 *
 * jicuna's endpoint, in a header so that something other than jicuna can hold
 * it -- which for now means a test (#236).
 *
 * It was all in `jicuna.cc` and unreachable: the only consumer of
 * `net::http::server` in the tree had no test in `make check`, because driving
 * it meant loading a GGUF, and nothing in CI can reasonably download one.
 * What was left uncovered was not the model -- `ai::generate` has its own
 * tests -- but the **glue**: an OpenAI request becoming turns, the trimming in
 * lay_out(), the system turn folded for a template that refuses one, the order
 * of events in a stream, and every refusal.
 *
 * Two changes make that drivable, and neither is a hook that exists only for
 * the test:
 *
 * - `endpoint` is templated on the **engine**, so a test supplies one whose
 *   session answers with a fixed sequence of tokens.  The default is
 *   `ai::engine<T>` and jicuna names nothing.
 * - generation goes through `session::generate()` rather than reaching in for
 *   `model()` and pairing it with a backend by hand -- which is a better call
 *   for jicuna anyway, since a session already knows which model it holds.
 *
 * What a fake engine has to provide is what the endpoint uses and no more:
 * `has`, `acquire`, `names`, a constructor taking `ai::backend<T>&`, and a
 * session with `context()`, `templ().encode()`, `tok().eos()`, `tok().piece()`
 * and `generate()`.  It is duck-typed rather than an interface on purpose --
 * an abstract base here would be a virtual call per token on the real path,
 * paid forever for a test.
 */

#include <jlib/ai/engine.hh>
#include <jlib/ai/generate.hh>
#include <jlib/ai/openai.hh>
#include <jlib/ai/sampler.hh>
#include <jlib/net/http_server.hh>
#include <jlib/sys/await.hh>
#include <jlib/sys/relay.hh>
#include <jlib/util/content_type.hh>
#include <jlib/util/http.hh>
#include <jlib/util/utf8.hh>

#include <algorithm>
#include <condition_variable>
#include <thread>
#include <ctime>
#include <optional>
#include <iostream>
#include <string>
#include <utility>
#include <vector>

#include <arpa/inet.h>

namespace jlib {
namespace apps {

namespace ai = jlib::ai;
namespace oa = jlib::ai::openai;
namespace util = jlib::util;
namespace http = jlib::net::http;
namespace sys = jlib::sys;

/** Room kept for a reply when a request does not say; see #172. */
const unsigned int DEFAULT_RESERVE = 512;

/** Below this a reply is not worth starting; #169 says why. */
const unsigned int MIN_REPLY = 16;

struct options {
    unsigned short port = 8080;
    std::string host = "127.0.0.1";

    /** Names that a request may have in `Host`, beside those in from_a_page(). */
    std::vector<std::string> allowed_hosts;

    /**
     * Pool threads, and **not zero**.
     *
     * The pool is where a model load happens: `complete()` hops to it,
     * blocks there while gigabytes are read, and hops back (#273). With zero
     * threads `job_queue` runs the hop **inline**, which is its documented
     * bargain and exactly what cannot work here -- inline means still on the
     * reactor, which is the one thread that must not block.
     *
     * **Two, not one**, and the difference is measured. Buffered handlers run
     * on the pool as well, so with a single worker a cold load blocks them
     * for its whole duration -- `/v1/models` during a 12-second load:
     *
     *     threads = 1    200 in 6.96s
     *     threads = 2    200 in 0.000768s
     *
     * One worker inside the load, one still answering. Generations do not use
     * the pool at all -- they get a thread of their own from `sys::relay` --
     * so two is enough for a server with one model.
     */
    unsigned int threads = 2;

    /**
     * Seconds a model may sit unused before it is dropped; 0 is never, and is
     * the default (#278).
     *
     * **Off by default on purpose.** A server given one model on loopback --
     * which is what this usually is -- should behave exactly as it did before
     * this existed. Ollama defaults its equivalent (`OLLAMA_KEEP_ALIVE`) to
     * five minutes, which is right for a daemon advertising many models and
     * wrong for one holding the only model a harness is talking to.
     */
    unsigned int keep_alive = 0;

    ai::sampler::config sampling;

    /** name=path, in the order given; the first is the default. */
    std::vector<std::pair<std::string, std::string> > models;
};

/**
 * Why a request may come from a web page, or "" if it does not (#702).
 *
 * Loopback keeps other machines out, and not a page in a browser on this one.
 * Tried with Chrome: a page of another site could have the model work, and one
 * whose name had been made to point at 127.0.0.1 could read the answers, as
 * the browser then takes this for the page's own server.
 *
 * - **`Origin`** is put there by a browser, on every POST and on whatever goes
 *   to another site. Programs that have no browser inside send none.
 * - **`Host`** is the page's name in the second case, where a GET has no
 *   `Origin`. An address is always let in: only a name can be made to point
 *   somewhere else.
 */
inline std::string from_a_page(const util::http::Request& q, const options& o) {
    if(q.fields().has("Origin")) return "this server does not answer web pages";

    std::string host, why;

    if(!http::server::authority_of(q, host, why)) return why;

    // HTTP/1.0 without one, which no browser sends.
    if(host.empty() || host == "localhost" || host == util::http::fold(o.host)) return "";

    for(const std::string& h : o.allowed_hosts)
        if(host == util::http::fold(h)) return "";

    std::string bare = host;

    if(bare.size() > 2 && bare.front() == '[' && bare.back() == ']')
        bare = bare.substr(1, bare.size() - 2);

    unsigned char bytes[16];

    if(::inet_pton(AF_INET, bare.c_str(), bytes) == 1 ||
       ::inet_pton(AF_INET6, bare.c_str(), bytes) == 1)
        return "";

    return "this server does not go by the name in Host; "
           "start jicuna with --allow-host and the name if it should";
}

/**
 * The prompt, and what is left of the context for a reply.
 *
 * The same arithmetic jalpaca does (#172): `max_tokens` is a floor kept free
 * for the answer, and the oldest turns are dropped until the prompt leaves
 * that much room.  The newest turn is never dropped -- a request whose own
 * question does not fit is refused rather than answered without it.
 */
struct laid_out {
    std::vector<int> ids;
    unsigned int budget = 0;
    bool fits = true;

    /**
     * What the trimmer had to give up, so somebody can be told.
     *
     * The client owns the conversation here -- it sends the whole thing every
     * turn -- so unlike jalpaca, where a person watches the transcript, it has
     * no way to learn that jicuna answered a shorter one.  `usage.prompt_tokens`
     * reflects the trimmed prompt and is the only in-band signal there is, and
     * reading it means counting your own tokens first (#256).
     */
    std::size_t turns = 0;      ///< how many were sent
    std::size_t dropped = 0;    ///< how many of them went
    unsigned int reserved = 0;  ///< what they were given up for
};

/**
 * @param tools the caller's tool definitions, or empty -- they are part of the
 *        prompt and have to be counted like one
 *
 * **A tool list is not free.** Qwen's template renders each definition as JSON
 * inside a `# Tools` section, so a handful of tools is hundreds of tokens that
 * the trimmer must account for. Laying out against the untooled prompt and
 * then rendering with tools would overshoot the context by exactly the amount
 * nobody measured.
 */
template<typename Session>
laid_out lay_out(Session& s, std::vector<ai::message> turns,
                 unsigned int req_cap,
                 const std::string& tools = std::string())
{
    laid_out out;

    out.turns = turns.size();

    const unsigned int context = s.context();

    // What to keep free while trimming: the caller's cap when it gave one,
    // since asking for a short answer should let more history survive.
    const unsigned int want = req_cap ? req_cap : DEFAULT_RESERVE;

    out.reserved = want;

    for(;;) {
        if(!context) break;

        if(s.templ().encode(turns, s.tok(), true, tools).size() + want
           <= context) break;

        std::size_t at = turns.size();

        for(std::size_t i = 0; i + 1 < turns.size(); i++)
            if(turns[i].role != "system") { at = i; break; }

        if(at == turns.size()) break;

        // **A call and its results are one unit.**
        //
        // Dropping a turn at a time cut them apart: the assistant turn
        // carrying the calls went and its `tool` results stayed, so the model
        // was shown a `<tool_response>` with no `<tool_call>` before it -- an
        // answer to a question nobody asked. That is the failure
        // ai::message::tool_calls exists to prevent (#311), arriving from the
        // trimmer rather than from the client. See #336.
        //
        // So the results go with the call. A `tool` turn that is oldest on its
        // own is dropped alone, because it is already an orphan and keeping it
        // helps nobody.
        std::size_t upto = at + 1;

        while(upto < turns.size() && turns[upto].role == "tool") upto++;

        // Never the newest: the request being answered is not droppable, and
        // a unit that would take it is left alone rather than half-taken.
        if(upto >= turns.size()) break;

        turns.erase(turns.begin() + long(at), turns.begin() + long(upto));

        out.dropped += upto - at;
    }

    out.ids = s.templ().encode(turns, s.tok(), true, tools);

    // What the context has left, which is the question MIN_REPLY is about.
    const unsigned int room = context
        ? (context > out.ids.size() ? unsigned(context - out.ids.size()) : 0u)
        : DEFAULT_RESERVE;

    // Enough room for what the caller asked for, or for MIN_REPLY when the
    // caller asked for more than that.
    //
    // `room >= MIN_REPLY` alone was wrong, and the comment that stood here
    // said why while the code did the opposite: a request saying
    // `max_tokens: 5` wants a five-token answer and must get one, and
    // refusing it for being under MIN_REPLY reads a deliberate choice as a
    // context that does not fit.  A prompt that nearly fills the context --
    // a file pasted into a harness -- was refused with twelve tokens free to
    // a caller that wanted one (#253).
    //
    // MIN_REPLY still decides every case it was written for (#169), because a
    // caller that asks for more than is there is still refused: at
    // `max_tokens: 16` with twelve free this is false, as it was before.
    //
    // What is **not** fixed here is the other end of the same line: `want` is
    // the caller's ceiling, so a generous `max_tokens` makes the trimmer drop
    // history to reserve room the reply will never use (#256).
    out.fits = room >= std::min(want, MIN_REPLY);

    out.budget = room;

    // A cap the caller asked for is a cap, not a target.
    if(req_cap && out.budget > req_cap) out.budget = req_cap;

    return out;
}

/**
 * The system turn merged into the first user turn, or nothing.
 *
 * For a template that refuses a system role.  Returns an empty list when
 * there is nothing to fold -- no system turn, or no user turn to fold it
 * into -- so a caller can tell "already tried" from "worth retrying".
 *
 * The two are joined by a blank line, which is what a model reads as a
 * paragraph break and is what the servers that do this use.
 */
inline std::vector<ai::message> fold_system(const std::vector<ai::message>& in) {
    std::string system;

    for(const ai::message& m : in)
        if(m.role == "system") system += (system.empty() ? "" : "\n\n")
                                       + m.content;

    if(system.empty()) return std::vector<ai::message>();

    std::vector<ai::message> out;
    bool placed = false;

    for(const ai::message& m : in) {
        if(m.role == "system") continue;

        ai::message t = m;

        if(!placed && t.role == "user") {
            t.content = system + "\n\n" + t.content;
            placed = true;
        }

        out.push_back(t);
    }

    // Nowhere to put it: a conversation of nothing but a system turn is not
    // something to guess about.
    if(!placed) return std::vector<ai::message>();

    return out;
}

/**
 * The thread that calls `engine::sweep()`, and nothing else.
 *
 * **A thread of its own rather than the pool.** A sweep frees gigabytes with a
 * model's lock held, and the pool's two threads are what answer buffered
 * requests and perform loads -- borrowing one for seconds would do to
 * `/v1/models` what a one-thread pool already did once, measured at 6.96s
 * against 0.000768s. And it may not be the reactor's thread for the same
 * reason `acquire()` refuses to run there.
 *
 * It joins in its own destructor, which is why this is a class and not a bare
 * thread in `endpoint`: a member with a destructor does the joining without
 * `endpoint` needing one, and so without costing `endpoint` its implicit move
 * operations.
 */
template<typename Engine>
class sweeper {
public:
    sweeper(Engine& e, unsigned int keep_alive)
        : m_e(e),
          // A quarter of the idle time, so a model goes no more than 25% late,
          // and at least a second, so a one-second keep-alive does not spin.
          m_every(std::max(1u, keep_alive / 4)),
          m_t([this] { run(); })
    {}

    ~sweeper() {
        {
            std::lock_guard<std::mutex> guard(m_lock);

            m_stop = true;
        }

        // Woken rather than waited out: a shutdown should not sit through a
        // whole interval, and with a five-minute keep-alive that interval is
        // over a minute long.
        m_wake.notify_one();

        m_t.join();
    }

    sweeper(const sweeper&) = delete;
    sweeper& operator=(const sweeper&) = delete;

private:
    void run() {
        std::unique_lock<std::mutex> lock(m_lock);

        while(!m_stop) {
            m_wake.wait_for(lock, std::chrono::seconds(m_every),
                            [this] { return m_stop; });

            if(m_stop) break;

            // **Not under this lock.** The sweep takes model locks and frees
            // gigabytes; holding the sweeper's own lock through it would make
            // the destructor wait for a free rather than interrupt a wait.
            lock.unlock();

            m_e.sweep();

            lock.lock();
        }
    }

    Engine& m_e;
    unsigned int m_every;

    std::mutex m_lock;
    std::condition_variable m_wake;
    bool m_stop = false;

    // Last, so it is constructed after everything run() touches and destroyed
    // before them.
    std::thread m_t;
};

template<typename T, typename Engine = ai::engine<T> >
class endpoint {
public:
    endpoint(ai::backend<T>& b, const options& o)
        : m_backend(b), m_engine(b), m_o(o)
    {
        for(const std::pair<std::string, std::string>& m : o.models)
            m_engine.add(m.first, m.second);

        // **Read every model's context now, so the model list never has to.**
        // Ten milliseconds a file, here, before anything is served -- rather
        // than file I/O on the path that answers `/v1/models`, which the
        // header above already records must not wait. A file that cannot be
        // read answers 0 and does not stop the server; see engine::context.
        for(const std::pair<std::string, std::string>& m : o.models)
            m_engine.context(m.first);

        m_default = o.models.front().first;

        if(o.keep_alive) {
            m_engine.keep_alive(o.keep_alive);

            m_sweeper.reset(new sweeper<Engine>(m_engine, o.keep_alive));
        }
    }

    void wire(http::server& s) {
        s.route("GET", "/v1/models", [this](const http::server::Request& q,
                                            http::server::response& r) {
            const std::string page = from_a_page(q, m_o);

            if(!page.empty()) {
                r.status(403).type("application/json")
                    .body(oa::error(page, "invalid_request_error"));

                return;
            }

            // With each model's context, which a client sizing a request
            // could otherwise only be told on its command line (#450).
            std::vector<oa::listing> offered;

            for(const std::string& n : m_engine.names()) {
                oa::listing l;

                l.id = n;
                l.context = m_engine.context(n);

                offered.push_back(l);
            }

            r.status(200).type("application/json").body(oa::models(offered, 0));
        });

        s.route("POST", "/v1/chat/completions",
                [this](const http::server::Request& q,
                       http::server::async_responder& out)
                    -> sys::task<void> { co_await complete(q, out); });
    }

private:
    sys::task<void> refuse(http::server::async_responder& out, int code,
                           const std::string& why, const std::string& type)
    {
        http::server::response r;

        r.status(code).type("application/json").body(oa::error(why, type));

        co_await out.send(r);
    }

    sys::task<void> complete(const http::server::Request& q,
                             http::server::async_responder& out)
    {
        const std::string page = from_a_page(q, m_o);

        if(!page.empty())
            co_return co_await refuse(out, 403, page, "invalid_request_error");

        // A page can send text or a form to another site without asking first,
        // and not this.
        const std::string type = q.fields().get("Content-Type");

        if(!util::content_type::valid(type) ||
           !util::content_type::parse(type).is("application", "json"))
            co_return co_await refuse(out, 415,
                          "the Content-Type must be application/json",
                          "invalid_request_error");

        oa::request req;

        // Every refusal happens here, before anything is sent -- which is the
        // only window a streaming response has for one.  See responder.
        //
        // **co_await cannot appear in a catch handler**, which is a language
        // rule and shapes every refusal below that follows a throw: the reason
        // is recorded, the catch ends, and the answer is sent afterwards.
        std::string bad;

        try { req = oa::request::parse(q.body()); }
        catch(std::exception& e) { bad = e.what(); }

        if(!bad.empty())
            co_return co_await refuse(out, 400, bad, "invalid_request_error");

        // **`tool_choice` is read far enough to refuse what cannot be done.**
        //
        // The model decides whether to call; nothing here can force it. A
        // caller that said "required" and is answered with prose sees a model
        // that would not call, which is much harder to diagnose than a 400 --
        // which is the trade openai.hh names for this field specifically.
        //
        // "auto" and "none" are honoured in the only sense available: "none"
        // withholds the tool list, so the model is never told it may call.
        if(req.tool_choice == "required" || req.tool_choice.find('{') == 0)
            co_return co_await refuse(out, 400,
                          "this server cannot force a tool call; "
                          "tool_choice must be \"auto\" or \"none\"",
                          "invalid_request_error");

        const std::string tools =
            req.tool_choice == "none" ? std::string() : req.tools;

        const std::string name = req.model.empty() ? m_default : req.model;

        if(!m_engine.has(name))
            co_return co_await refuse(out, 404, "no model called \"" + name + "\"",
                          "invalid_request_error");

        // **Two blocking things live in one call, and they need different
        // answers.**
        //
        // A model not yet loaded has to be read off disk -- seconds, gigabytes
        // -- and `acquire()` does that *inside* the lock, so that two callers
        // cannot load it twice.  A model that is loaded but busy has to be
        // waited for, or not.
        //
        // The load goes to a pool thread, where blocking is allowed and where
        // the lock it takes is also released -- a session carries a
        // `unique_lock`, and a mutex must be unlocked by the thread that
        // locked it.  The wait does not happen at all: back on the reactor,
        // `try_acquire()` either has the model or says it is busy, because
        // waiting here for a generation that needs this same reactor to report
        // its tokens is a deadlock with no way out (#273).
        co_await sys::on_pool(out.pool());

        try { m_engine.prepare(name); }
        catch(std::exception& e) { bad = e.what(); }

        co_await sys::on_reactor(out.reactor());

        if(!bad.empty())
            co_return co_await refuse(out, 500, bad, "server_error");

        // Never blocks now: prepare() did the loading, so this lock is either
        // free or held by another conversation.
        std::optional<typename Engine::session> held =
            m_engine.try_acquire(name);

        if(!held) {
            http::server::response busy;

            // Retry-After is a **floor, not an estimate**: nobody can know
            // when a generation ends, so this says "not before a second"
            // rather than pretending to say when.  A client that ignores it
            // and hammers meets the rate limiter, which is the layer for
            // clients that will not back off.
            busy.status(503).type("application/json")
                .field("Retry-After", "1")
                .body(oa::error("the model \"" + name + "\" is busy with "
                                "another conversation", "server_busy"));

            co_return co_await out.send(busy);
        }

        typename Engine::session& s = *held;

        laid_out plan;

        // A template that refuses.  Caught here, where a 400 is still
        // possible, rather than escaping into the streaming path where
        // nothing can be said.
        try { plan = lay_out(s, req.messages, req.max_tokens, tools); }
        catch(std::exception& first) {
            // Gemma 2 rejects a system role outright, and every coding
            // harness sends one on every turn -- so a refusal here makes the
            // model unusable rather than merely limited.
            //
            // Folded into the first user turn, which is what the other
            // OpenAI-compatible servers do for Gemma and what its own
            // documentation suggests.  **Only after the template has said
            // no**: a model that accepts a system role gets the turn it was
            // sent, unchanged, and this never runs.
            std::vector<ai::message> folded = fold_system(req.messages);

            if(folded.empty()) {
                bad = first.what();
            }
            else {
                try { plan = lay_out(s, folded, req.max_tokens, tools); }
                catch(std::exception& again) { bad = again.what(); }
            }
        }

        if(!bad.empty())
            co_return co_await refuse(out, 400, bad, "invalid_request_error");

        // The one place this is recorded.  A client that sends its whole
        // conversation every turn cannot tell that jicuna answered a shorter
        // one -- there is no field in a chat completion for "I dropped your
        // history", and inventing one would be worse than the silence.  So it
        // goes where the other thing jicuna gives up already goes (#256).
        if(plan.dropped)
            std::cerr << "jicuna: trimmed " << plan.dropped << " of "
                      << plan.turns << " turns to reserve " << plan.reserved
                      << " tokens for the reply\n";

        if(!plan.fits)
            co_return co_await refuse(out, 400,
                          "the conversation leaves no room for a reply in a "
                          "context of " + std::to_string(s.context()),
                          "context_length_exceeded");

        ai::sampler::config sc = m_o.sampling;

        if(req.has_temperature) sc.temperature = req.temperature;

        ai::sampler sampler(sc);

        ai::stops ends(s.tok().eos());

        const std::string id = oa::new_id();
        const std::int64_t now = std::int64_t(std::time(0));

        if(req.stream)
            co_await stream(out, s, plan, sampler, ends, req, id, now,
                            name, tools);
        else
            co_await whole(out, s, plan, sampler, ends, req, id, now,
                           name, tools);
    }

    /**
     * Start a generation on its own thread.
     *
     * Everything captured is either owned by the caller's coroutine frame --
     * which outlives this, because sys::relay::join() is in its destructor
     * -- or by the engine session the caller holds.
     */
    /**
     * What the generation thread hands the writer: text, or -- during prefill,
     * when there is no text -- how far it has got (#451). One relay for both,
     * because the order is the information: progress, then the reply.
     */
    struct produced {
        std::string text;
        bool prefill = false;
        std::size_t done = 0;
        std::size_t total = 0;

        static produced of(const std::string& t) { produced p; p.text = t; return p; }

        static produced reading(std::size_t d, std::size_t n) {
            produced p;

            p.prefill = true;
            p.done = d;
            p.total = n;

            return p;
        }
    };

    template<typename Session>
    void launch(sys::relay<produced>& ts, Session& s, const laid_out& plan,
                ai::sampler& sampler, const ai::stops& ends,
                unsigned int& made, http::server::async_responder& out)
    {
        ts.start([this, &s, &plan, &sampler, &ends, &made, &out]
                 (sys::relay<produced>& b) {
            // A byte-fallback vocabulary hands over one byte per token, and an
            // SSE event carries its content inside a JSON string -- so a
            // four-byte character emitted a piece at a time became four JSON
            // texts that do not parse (#249).  Held here, at the producer,
            // rather than in the streaming path: the non-streaming reply is
            // built from the same relay, and it ends mid-character too when a
            // generation stops between byte-fallback tokens.
            util::utf8_stream chars;

            s.generate(m_backend, plan.ids, plan.budget,
                       sampler, ends, [&](int token) {
                // Asked between tokens: a client that has gone should not
                // hold the model for the whole length of a reply nobody will
                // read.
                //
                // **Two questions, because one of them cannot answer for a
                // whole reply.**  `wanted()` learns the client left from a
                // *write* that failed -- which is immediate while streaming
                // and never on the non-streaming path, where nothing is
                // written until the generation is over. So a client that
                // hung up mid-request held the model to the end, and the
                // mechanism written to prevent exactly that could not fire.
                //
                // `peer_gone()` asks the socket instead. It is only as fresh
                // as the last time it is asked, which for a token loop is
                // fine and for one long step would not be.
                //
                // Safe from this thread because `sys::relay` joins in its
                // destructor, so the generation cannot outlive the connection
                // that owns the descriptor. **If this callback ever moves
                // somewhere that is not joined before teardown, that stops
                // being true.**
                if(!b.wanted() || out.peer_gone()) return false;

                made++;

                // Empty pieces are real -- some tokens decode to nothing --
                // and emitting one would wake the reader for no text.  Dropped
                // here rather than in the relay, which has no opinion about
                // what an item means.
                const std::string piece = s.tok().piece(token);

                const std::string whole = chars.feed(piece);

                if(!whole.empty()) b.emit(produced::of(whole));

                return true;
            },
                       [&]() {
                // **The same question, at the one boundary prefill has.**
                //
                // The callback above never runs during prefill, because
                // prefill produces no tokens -- so a client that hung up mid
                // request held the model for the whole pass and was noticed at
                // the first token, which for a 15,000-token prompt is minutes
                // later (#283). Chunked prefill (#285) gave that pass a
                // boundary; this is what asks at it.
                //
                // Identical predicate rather than a second mechanism: one
                // condition -- nobody is listening -- asked wherever there is
                // somewhere to ask it.
                //
                // Safe from this thread for the reason above, and the same
                // caveat applies: `sys::relay` joins in its destructor, so the
                // generation cannot outlive the connection.
                return b.wanted() && !out.peer_gone();
            },
                       [&](std::size_t done, std::size_t total) {
                // **And how far it has got, at the same boundary** (#451): the
                // only party that knows is this one.
                b.emit(produced::reading(done, total));
            });

            // Whatever is still waiting for continuation bytes is not going to
            // get them.  Dropped, and said: the protocol has no way to spell
            // "this reply stopped mid-character" -- finish_reason is length or
            // stop and neither is this -- so the log is the only place it can
            // be recorded.
            if(const std::size_t partial = chars.end())
                std::cerr << "jicuna: dropped " << partial
                          << " byte(s) of an unfinished character at the end "
                          << "of a reply\n";
        });
    }

    template<typename Session>
    sys::task<void> stream(http::server::async_responder& out, Session& s,
                           const laid_out& plan, ai::sampler& sampler,
                           const ai::stops& ends, const oa::request& req,
                           const std::string& id, std::int64_t now,
                           const std::string& name,
                           const std::string& tools)
    {
        http::server::response head;

        // No caching and no proxy buffering: a stream that a proxy holds
        // until it completes is a stream that does not stream.
        head.status(200).type("text/event-stream")
            .field("Cache-Control", "no-cache")
            .field("X-Accel-Buffering", "no");

        co_await out.begin(head);

        {
            oa::delta d;

            d.role = true;

            co_await out.write(oa::event(oa::chunk(id, name, now, d)));
        }

        unsigned int made = 0;

        sys::relay<produced> ts;

        launch(ts, s, plan, sampler, ends, made, out);

        // **The splitter, when tools are on the table.**
        //
        // `<tool_call>` arrives a token at a time, so each piece has to be
        // sorted into content-to-send and marker-to-hold before it can be
        // framed. See openai::call_stream: it releases everything but the
        // ambiguous tail, so a reply with no markers streams with nothing
        // held at all.
        oa::call_stream split;

        // A write that throws is the client having gone.  There is no live()
        // to ask here and there does not need to be: the answer arrives as a
        // failed write, which is the same thing one layer earlier.
        const bool whole_reply = co_await sys::pump(
            ts, out.reactor(),
            [&](const produced& got) -> sys::task<bool> {
                // **Prefill progress, as a comment** (#451) -- which every SSE
                // client ignores by definition, so only one that reads the
                // shape sees it. A failed write is the client gone, as below.
                if(got.prefill) {
                    try {
                        co_await out.write(oa::prefill(got.done, got.total));
                    }
                    catch(std::exception&) {
                        ts.stop();

                        co_return false;
                    }

                    co_return true;
                }

                const std::string& piece = got.text;

                oa::delta d;

                d.content = tools.empty() ? piece : split.feed(piece);

                // Taken once and carried, not asked twice: take() consumes,
                // so using it as a test would answer the question and throw
                // the answer away.
                if(!tools.empty()) d.calls = split.take();

                // Nothing to send yet: the whole piece was a partial marker.
                // Sending an empty chunk is legal and wasteful, and a client
                // counting chunks would see one per held token.
                if(d.content.empty() && d.calls.empty()) co_return true;

                // Framed outside the try, which exists for a failed *write*.
                // chunk() refuses content that stops mid-character (#249), and
                // inside the try that refusal was indistinguishable from the
                // client hanging up: the stream ended, without its [DONE], and
                // nothing said why.  A caller's bug should not be able to
                // impersonate a disconnect.
                const std::string ev = oa::event(oa::chunk(id, name, now, d));

                try {
                    co_await out.write(ev);
                }
                catch(std::exception&) {
                    // Stops the generation as well, through the bridge -- and
                    // the destructor would anyway, but not until the reply had
                    // been produced in full for nobody.
                    ts.stop();

                    co_return false;
                }

                co_return true;
            });

        ts.join();

        // Nobody to tell.  Returning without the terminating chunk is also
        // right: the response is not finished and should not claim to be.
        if(!whole_reply) co_return;

        const std::string why = ts.why();

        // The generation itself failed.  The 200 left long ago, so the only
        // thing left to say is to stop without terminating -- which is what
        // http::server does with a streaming handler that throws, and this is
        // the same thing said deliberately.
        if(!why.empty()) throw std::runtime_error(why);

        // Whatever the splitter was still holding, which for a reply that
        // ended mid-marker is the marker itself -- as content, because a
        // reply cut short is what a client needs to see to know it was.
        if(!tools.empty()) {
            oa::delta tail;

            tail.content = split.flush();
            tail.calls = split.take();

            if(!tail.content.empty() || !tail.calls.empty())
                co_await out.write(oa::event(oa::chunk(id, name, now, tail)));
        }

        oa::delta last;

        last.done = true;
        last.why = split.saw_a_call() ? oa::finish::tool_calls
                 : made >= plan.budget ? oa::finish::length
                                       : oa::finish::stop;

        co_await out.write(oa::event(oa::chunk(id, name, now, last)));

        // **Only when asked.** The usage chunk's `choices` is empty, which is
        // the shape the protocol gives it and the shape a client that did not
        // ask may not survive -- jlib's own delta::parse refused it until
        // #450. So it goes to a client that said `include_usage` and no other.
        if(req.include_usage)
            co_await out.write(oa::event(oa::usage(id, name, now,
                                                   unsigned(plan.ids.size()),
                                                   made)));

        co_await out.write(oa::done());
    }

    template<typename Session>
    sys::task<void> whole(http::server::async_responder& out, Session& s,
                          const laid_out& plan, ai::sampler& sampler,
                          const ai::stops& ends, const oa::request& req,
                          const std::string& id, std::int64_t now,
                          const std::string& name,
                          const std::string& tools)
    {
        std::string body;

        unsigned int made = 0;

        sys::relay<produced> ts;

        launch(ts, s, plan, sampler, ends, made, out);

        // The same pump, collecting instead of writing.  Nothing has been sent
        // yet, so a failure here can still be answered -- which is the whole
        // difference between this path and the streaming one.
        co_await sys::pump(ts, out.reactor(),
                      [&body](const produced& got) -> sys::task<bool> {
                          // No stream to say it on: progress is for a reader
                          // that is watching, and this one waits for the end.
                          if(!got.prefill) body += got.text;

                          co_return true;
                      });

        ts.join();

        const std::string why = ts.why();

        if(!why.empty()) {
            co_await refuse(out, 500, why, "internal_error");

            co_return;
        }

        // The leading space the marker convention adds belongs to the prompt,
        // not to the reply; decode() strips it and piece() does not.
        if(!body.empty() && body[0] == ' ') body.erase(0, 1);

        // **What the model asked to call, if it asked.**
        //
        // A model does not emit JSON: it emits the markup its template asked
        // for, and `calls_in` reads that back. Text it cannot read comes back
        // as content, so a reply that got the markup wrong is shown rather
        // than silently shortened -- see openai::calls_in.
        std::string left = body;

        const std::vector<oa::call> calls =
            tools.empty() ? std::vector<oa::call>()
                          : oa::calls_in(body, left);

        // A call is why the model stopped, not merely something it did: a
        // client reading `stop` here shows the user an empty turn.
        const oa::finish why_done =
            !calls.empty()          ? oa::finish::tool_calls
          : made >= plan.budget     ? oa::finish::length
                                    : oa::finish::stop;

        http::server::response r;

        r.status(200).type("application/json")
         .body(oa::completion(id, name, now, left, why_done,
                              unsigned(plan.ids.size()), made, calls));

        co_await out.send(r);
    }

    // Declared before the engine, which is handed the same reference.
    ai::backend<T>& m_backend;

    Engine m_engine;

    /**
     * Null unless `keep_alive` was asked for.
     *
     * By pointer because it holds a thread and a mutex, so it is neither
     * movable nor default-constructible into a useful state, and because its
     * absence is how "no sweeping" is spelled.
     *
     * Declared after `m_engine` so it is destroyed **before** it -- the
     * sweeper joins in its destructor, and a thread calling `m_engine.sweep()`
     * must stop before the engine it sweeps goes away.
     */
    std::unique_ptr<sweeper<Engine> > m_sweeper;
    options m_o;
    std::string m_default;
};

}
}

#endif // JLIB_APPS_JICUNA_HH
