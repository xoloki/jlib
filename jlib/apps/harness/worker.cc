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

#include <jlib/apps/harness/worker.hh>

#include <jlib/apps/harness/commands.hh>
#include <jlib/apps/harness/settings.hh>
#include <jlib/apps/harness/skill.hh>
#include <jlib/ai/anthropic.hh>
#include <jlib/net/http.hh>
#include <jlib/util/URL.hh>

#include <algorithm>
#include <fstream>
#include <memory>
#include <sstream>
#include <stdexcept>

namespace jlib {
namespace apps {
namespace juanaco {

namespace http = net::http;

rules::gate gate_of(const options& o) {
    rules::gate g;

    for(const rules::rule& r : o.rules) g.add(r);

    g.follow(o.leave);
    g.name_build(o.build);

    // Named, they are not one of the two that the gate knows about. By where
    // the file is, since `./rules.md` and `docs/../rules.md` are names for it
    // too; one outside the project no edit can reach.
    const std::string top = jcode::under(o.root, ".");
    const std::string at = o.instructions.empty() ? "" : jcode::under(o.root, o.instructions);

    if(at.size() > top.size() + 1)
        g.hold(rules::act::edit, "./" + at.substr(top.size() + 1),
               "it is instructions to every later session");

    return g;
}

job compose(const options& o, const state& s, const std::string& request) {
    job j;

    j.url = o.url;
    // The model chosen *now*, which `/model` changes -- not `o.model`, which
    // is only where the choice starts. Reading `o` here is how `/model NAME`
    // was cosmetic from phase 2 until #450.
    j.model = s.model;
    j.root = o.root;

    j.instructions = o.instructions;
    j.instructions_named = o.instructions_named;
    j.key = o.key;
    j.headers = o.headers;

    // **`/mode build on` with no --build has nothing to turn on.** The build
    // tool is registered only when a command was named (see jcode::toolbox),
    // so the two have to agree here rather than in the builder.
    j.build = s.build ? o.build : std::string();
    j.box = o.box;
    j.commands = o.commands;
    j.skills = o.skills;
    j.skill_dirs = skill_dirs(o);
    j.fetch = o.fetch;
    j.loans = o.loans;
    j.resumed = s.resumed;
    j.undo = s.undo;
    j.queued = s.queued;

    j.context = o.context;
    j.density = s.density;
    j.tokens = most_tokens(o, s);
    j.native = native(o);
    j.cache = o.cache;
    j.warm_every = o.warm_every;
    j.timeout = o.timeout;

    j.rounds = s.rounds;

    const auto known = o.prices.find(s.model);

    j.priced = known != o.prices.end();

    if(j.priced) j.costs = known->second;

    j.attempts = s.attempts;

    j.gate = gate_of(o);
    j.memory = s.memory;
    j.stream = o.stream;
    j.shape = s.edits;

    j.request = request;
    j.names = s.names;
    j.earlier = s.conversation;

    return j;
}

bool read_file(const std::string& root, const std::string& name,
               jcode::source& into)
{
    std::ifstream in(root + "/" + name, std::ios::binary);

    if(!in) return false;

    std::ostringstream all;

    all << in.rdbuf();

    into.name = name;
    into.content = all.str();

    return true;
}

bool find_instructions(const std::string& root, bool named,
                       const std::string& name, jcode::source& into)
{
    if(named) return name.empty() || read_file(root, name, into);

    for(const char* n : { "AGENTS.md", "CLAUDE.md" })
        if(read_file(root, n, into)) return true;

    return true;
}

std::vector<std::string> first_lines(const std::string& text, std::size_t most) {
    std::vector<std::string> out;

    std::istringstream in(text);
    std::string line;

    while(out.size() < most && std::getline(in, line)) out.push_back(line);

    return out;
}

void work(sys::relay<event>& r, const job& j, confirmer& confirm) {
    const auto say = [&r](kind k, const std::string& text) {
        event e;

        e.k = k;
        e.text = text;

        r.emit(e);
    };

    // **A question from inside a tool is asked the same way as one about an
    // edit** (#519): this thread waits, and the answer is a key.
    jcode::guard may;

    may.gate = j.gate;
    may.how.box = j.box;
    may.commands = j.commands;

    // **For this prompt**, the one after it being perhaps nobody's (#635).
    if(j.bypass) {
        may.bypass = true;
        may.how.box.on = false;
    }

    may.loans = j.loans;

    // Which nothing else is to have, the build with it.
    for(const lend::loan& l : j.loans) may.how.kept_back.insert(may.how.kept_back.end(), l.names.begin(), l.names.end());
    may.show = [&](const std::string& line) { say(kind::build, line); };

    // Before the first change, and the end of it however this ends.
    may.changing = [&j]() { return j.undo && j.undo->begin().empty(); };

    struct ending {
        undo::history* of;
        ~ending() { if(of) of->end(); }
    } const over{ j.undo.get() };

    // Escape ends a build, and all that it started, and does not wait for it.
    may.how.wanted = [&r]() { return r.wanted(); };

    *may.memory = j.memory;

    // Told at once and not at the end, which a cancelled prompt has none of.
    may.remembered = [&]() {
        event e;

        e.n = news::recalled;
        e.memory = *may.memory;

        r.emit(e);
    };

    may.ask = [&](rules::act what, const std::string& target, const std::string& why, bool lasting) {
        event e;

        e.n = news::ask;
        e.lasting = lasting;
        e.text = std::string(rules::in_question(what)) + " " + target + "?" +
                 (why.empty() ? std::string() : " " + why);

        r.emit(e);

        return confirm.wait();
    };

    may.say = [&](const std::string& line) { say(kind::note, line); };

    may.running = [&](const std::string& what) {
        event e;

        e.n = news::running;
        e.text = what;

        r.emit(e);
    };

    std::vector<jcode::source> files;

    for(const std::string& n : j.names) {
        jcode::source src;

        if(read_file(j.root, n, src)) {
            files.push_back(src);
            jcode::has_seen(may, j.root, n);
        }
        else say(kind::note, "cannot read " + j.root + "/" + n);
    }

    std::vector<jcode::tool> tools = jcode::toolbox(j.root, j.build, 64 * 1024, may);

    if(j.fetch != fetch::when::off) {
        fetch::settings pages;

        pages.how = j.fetch;
        tools.push_back(fetch::make(may, pages));
    }

    // Looked for again for each prompt, as the instructions are read again.
    if(j.skills) {
        const std::vector<skill::skill> all = skill::find(j.root, j.skill_dirs);

        if(skill::any_offered(all)) tools.push_back(skill::make(all, may, j.context));
    }

    // It is to write, and to do nothing. **But what the server has kept begins
    // with the tools** (#548), and without them all of a long conversation would
    // be written again: so they are there, and do nothing.
    if(j.compact && !(j.native && j.cache)) tools.clear();
    else if(j.compact)
        for(jcode::tool& t : tools) t.run = [](const std::string&) -> std::string { return "error: no tools are run for this request"; };

    // Read again for every request, as the files are, so an edit to them
    // applies to the next prompt (#492).
    jcode::source instructions;

    if(!find_instructions(j.root, j.instructions_named, j.instructions, instructions))
        say(kind::note, "cannot read the instructions " + j.root + "/" +
                        j.instructions);

    const jcode::plan plan =
        jcode::lay_out(j.request, files, j.context, tools, j.shape, instructions, !j.native);

    for(const std::string& d : plan.dropped) say(kind::note, "left out " + d);

    // **The conversation so far, in what the files left of the budget**
    // (#461). Files first: a model answering from a stale memory of a file
    // is worse than one that has forgotten what it was told before. See
    // jcode::fit() for why a prompt goes whole or not at all.
    std::size_t forgotten = 0, carried_cost = 0;

    // What the system turn then says of it comes out of the same budget.
    const std::string aside = j.earlier.empty() ? std::string() : jcode::about_earlier(j.resumed);
    const std::size_t spent = plan.estimate + jcode::estimate_tokens(aside);

    const std::vector<ai::message> earlier =
        jcode::fit(j.earlier, std::size_t(double(std::min(j.context > spent ? j.context - spent : 0,
                                                          j.compact ? j.context - j.context / 8 : j.context / 2)) / j.density),
                   forgotten, carried_cost);

    if(forgotten)
        say(kind::note, "left out the " + std::to_string(forgotten) +
                        " oldest earlier prompt(s): " +
                        (j.compact ? "the rest is as much as the model can be sent"
                                   : "together they have at most half of the context, and what the files leave"));

    // **What the model will actually see, for /files.** lay_out() decides it
    // and records why, and none of that was visible after the one line
    // above scrolled away -- which is the question you most want answered
    // when a model edits the wrong thing.
    {
        event e;

        e.n = news::layout;
        e.sent = plan.sent;
        e.dropped = plan.dropped;
        e.instructed = plan.instructed;
        e.estimate = plan.estimate;
        e.carried = j.earlier.size() - forgotten;
        e.forgotten = forgotten;
        e.carried_cost = carried_cost;

        r.emit(e);
    }

    unsigned int rounds = 0;

    // This prompt's, over all of its rounds.
    unsigned long long read = 0, wrote = 0, kept = 0, keeps = 0;

    // What that comes to, for a person. **The share that was not sent for its
    // full price is said each time** (#548), since a cache that has stopped
    // working says nothing by itself.
    const auto came_to = [&]() {
        return grouped(read) + " in" +
               (kept || keeps ? " (" + std::to_string(read ? (100 * kept + read / 2) / read : 0) + "% from the cache)" : std::string()) +
               ", " + grouped(wrote) + " out" + (j.priced ? ", " + dollars(j.costs.of(read, wrote, keeps, kept)) : std::string());
    };

    say(kind::note, std::to_string(plan.sent.size()) + " of " +
                    std::to_string(files.size()) + " file(s), about " +
                    std::to_string(plan.estimate) + " tokens of " +
                    std::to_string(j.context) +
                    (j.earlier.size() > forgotten
                         ? ", and " + std::to_string(j.earlier.size() - forgotten) +
                               " earlier prompt(s), about " +
                               std::to_string(carried_cost) + " more"
                         : std::string()));

    const util::URL base(j.url);
    const util::URL target(j.url + (j.native ? "/messages" : "/chat/completions"));

    http::options net;

    net.timeout = j.timeout;
    net.cut = j.cut;

    // A whole file of source, and the protocol's envelope round it.  The
    // 1 MiB default is sized for a token endpoint's reply.
    net.max_body = 32 << 20;

    // **Made once, outside the lambda.** A harness that opens a connection
    // per call is #221, and this one would do it once a round.
    std::unique_ptr<http::connection> conn;

    std::size_t prompt_tokens = 0;
    bool first = true;

    // How this prompt's own turn begins in what is sent, once that is known, and
    // what has been written for it.
    std::string own;

    // The same for what is only to be written down, of which nothing is said.
    std::string here;
    std::vector<std::string> written;

    // **What the server has is kept while something takes its time** (#548): a
    // command, or whoever is asked about it. Up to where it has cost what it
    // would to write it again.
    std::unique_ptr<warm::keeper> warming;
    warm::clock::time_point since;

    const auto warmed = [&](const warm::came& c) {
        event e;

        e.n = news::warmed;
        e.text = c.failed;
        e.priced = j.priced;
        e.cost = j.costs.of(c.fresh + c.written + c.read, 0, c.written, c.read);

        r.emit(e);
    };

    const jcode::exchange once =
        [&](const std::vector<ai::message>& turns,
            const std::string& declared) -> oa::answer
    {
        // The one place cancellation can land, which is between rounds and
        // not inside one; see worker.hh.
        if(!r.wanted()) throw std::runtime_error("nobody is listening");

        // **All that has been done so far, before the next thing is** (#566).
        // Earlier prompts may have been let go of since, so by what it says.
        if(!own.empty()) {
            std::size_t from = turns.size();

            while(from > 0 && !(turns[from - 1].role == "user" && turns[from - 1].content == own)) from--;

            if(from) {
                event e;

                e.n = news::so_far;
                e.turns = jcode::remember(std::vector<ai::message>(turns.begin() + std::ptrdiff_t(from - 1), turns.end()),
                                          j.request, written, plan.sent);

                r.emit(e);
            }
        }

        rounds++;

        if(warming) { since = warming->last(); warming.reset(); }

        // What is sent, by either protocol; or by theirs, only for it to be kept.
        const auto body = [&](bool only_kept = false) -> std::string {
            if(j.native) {
                ai::anthropic::request req;

                req.model = j.model;
                req.stream = j.stream && !only_kept;
                req.max_tokens = only_kept ? 0 : j.tokens;
                req.tools = declared;
                req.messages = turns;
                req.cache = j.cache;

                // The first prompt has no word about earlier ones, and the second
                // is to find all the rest where that left it.
                req.lasting = plan.turns.front().second.size();

                // **Where the next prompt will be the same as this one**: at the
                // end of the earlier ones, since this one is put in other words
                // when it is over. And where the one before this had that end,
                // which is where it is to be found now.
                std::size_t mine = here.empty() ? 0 : turns.size();

                while(mine > 0 && !(turns[mine - 1].role == "user" && turns[mine - 1].content == here)) mine--;

                const std::size_t last = j.earlier.empty() ? 0 : j.earlier.back().size();

                if(mine > last + 2) req.marks.push_back(mine - 2 - last);
                if(mine > 2) req.marks.push_back(mine - 2);

                return req.str();
            }

            oa::request req;

            req.model = j.model;
            req.stream = j.stream;

            // The protocol's own answer to a stream having no usage block (#450),
            // and the only way the context number below is ever non-zero on the
            // default path. jicuna sends it only because this asks.
            req.include_usage = j.stream;

            req.max_tokens = j.tokens;
            req.tools = declared;
            req.messages = turns;

            return req.str();
        };

        if(!conn) conn.reset(new http::connection(base, net));

        util::http::fields send = sent_with(j.key, j.headers, j.native);

        send.add("Content-Type", "application/json");

        const warm::clock::time_point begun = warm::clock::now();

        oa::answer a;

        if(j.stream) {
            // **The signature never changes, and that is the point.**
            // `jcode::exchange` returns a complete `answer`, which reads like
            // a prohibition on token-by-token rendering and is not one: the
            // chunks are pushed to the UI as a side effect on the way past
            // and the assembled answer is still what comes back. So
            // `converse` and every test of it are untouched.
            oa::event_reader events;

            // The other protocol's, which has the reply together at its end.
            ai::anthropic::reader reply;

            std::string got;

            const auto show = [&r](const std::string& text) {
                if(text.empty()) return;

                event e;

                e.n = news::token;
                e.k = kind::model;
                e.text = text;

                r.emit(e);
            };

            // The last progress passed on, so only a change is.
            std::size_t said_done = 0, said_total = 0;

            // Kept for the failure path only. With a sink the Response comes
            // back with **no body in it** -- deliberately, says net::http, a
            // caller that said it would not hold the whole thing -- so a
            // refusal's `error.message` would otherwise be lost and the user
            // would get a bare status line. Bounded, because it exists to be
            // read by a person.
            std::string raw;

            bool gave_up = false;

            const util::http::Response res = conn->request(
                "POST", target, send, body(),
                [&](std::string_view piece) {
                    if(raw.size() < 8192) raw.append(piece);

                    // **Where Escape lands.** Returning false abandons the
                    // body, which closes the socket -- and a closed socket is
                    // what jicuna notices, in `peer_gone()` between tokens
                    // and since #402 during prefill as well. So this frees
                    // the server's model rather than merely stopping the
                    // listening.
                    if(!r.wanted()) { gave_up = true; return false; }

                    for(const std::string& one : events.feed(std::string(piece)))
                    {
                        try {
                            if(j.native) { show(reply.take(one)); continue; }

                            const oa::delta d = oa::delta::parse(one);

                            got += d.content;

                            // The usage chunk, which carries nothing else.
                            if(d.has_usage) {
                                a.prompt_tokens = d.prompt_tokens;
                                a.completion_tokens = d.completion_tokens;
                            }

                            show(d.content);

                            // Pieces, put back together by index: whole
                            // from jicuna, in fragments from a server that
                            // streams as OpenAI does (#499).
                            oa::gather(a.calls, d.calls);
                        }
                        catch(std::exception& e) {
                            say(kind::note, std::string("a chunk that did not "
                                                        "parse: ") + e.what());
                        }
                    }

                    // **And how far prefill has got, when the server says**
                    // (#451) -- only when it moved, so a stream of tokens is
                    // not also a stream of identical progress events.
                    std::size_t done = 0, total = 0;

                    if(events.prefill(done, total) &&
                       (done != said_done || total != said_total)) {
                        said_done = done;
                        said_total = total;

                        event e;

                        e.n = news::reading;
                        e.done = done;
                        e.total = total;

                        r.emit(e);
                    }

                    return true;
                });

            {
                event e;

                e.n = news::sealed;

                r.emit(e);
            }

            if(gave_up) throw std::runtime_error("cancelled");

            if(!res.ok()) {
                oa::failure f;

                throw std::runtime_error(
                    "the server refused: " +
                    (oa::failure::parse(raw, f) ? f.message : res.reason()));
            }

            if(j.native) {
                a = reply.answer();

                if(a.why == oa::finish::length)
                    say(kind::note, "the reply was cut off: it had come to the " + std::to_string(j.tokens) + " tokens that it may be, or to all that the model can hold");
            }

            // **A stream that ended without [DONE] may be short**, which is
            // #256's hazard arriving from the other side: a whole-file reply
            // cut off mid-fence is a corrupted file, and parse() refuses an
            // unclosed block for exactly that reason. Said rather than
            // guessed at.
            else if(!events.done())
                say(kind::note, "the stream ended without [DONE], so the "
                                "reply may be short");

            if(!j.native) a.content = got;
        }
        else {
            const util::http::Response res =
                conn->request("POST", target, send, body());

            if(!res.ok()) {
                oa::failure f;

                // Thrown rather than returned: converse turns it into an
                // ending that says the far end refused, which is a different
                // outcome from the model having had nothing to say.
                throw std::runtime_error(
                    "the server refused: " +
                    (oa::failure::parse(res.body(), f) ? f.message
                                                       : res.reason()));
            }

            a = j.native ? ai::anthropic::parse(res.body()) : oa::answer::parse(res.body());

            if(!a.content.empty()) say(kind::model, a.content);
        }

        // The first reply is the one the estimate was made against.
        if(first) { prompt_tokens = a.prompt_tokens; first = false; }

        // **This exchange's numbers, which absorb() adds**, rather than a
        // running total it would overwrite. The running total was what this
        // sent until #450, and absorb() assigned it -- so a session's tokens
        // went back to this request's at every new prompt.
        event e;

        e.n = news::counts;
        e.tokens_in = a.prompt_tokens;
        e.tokens_out = a.completion_tokens;
        e.priced = j.priced;
        e.cost = j.costs.of(a.prompt_tokens, a.completion_tokens, a.cache_written, a.cache_read);
        e.cache_read = a.cache_read;
        e.cache_written = a.cache_written;

        read += a.prompt_tokens;
        wrote += a.completion_tokens;
        kept += a.cache_read;
        keeps += a.cache_written;
        e.has_usage = a.prompt_tokens || a.completion_tokens;

        // What this exchange occupied, not the session's total: the context
        // is a window the next request has to fit in, and a running sum of
        // every turn ever sent is not a thing that can overflow it.
        e.context_used = a.prompt_tokens + a.completion_tokens;

        r.emit(e);

        since = begun;

        if(j.native && j.cache) {
            warm::plan p;

            p.url = j.url + "/messages";
            p.send = send;
            p.body = body(true);
            p.last = begun;
            p.every = std::chrono::seconds(j.warm_every);
            p.most = warm::worth(j.costs.keep, j.costs.kept);

            warming.reset(new warm::keeper(p, warmed));
        }

        return a;
    };

    // **The policy is jcode::deliver's, and only the voice is here** -- the
    // same function jcode calls, so the two cannot disagree about which edits
    // are asked about, in what order, or what reaches the disk. #449 asked
    // for jcode_main's flow to be copied exactly; the copy this file took in
    // #447 had already drifted from it, which is the argument for sharing
    // rather than copying.
    const jcode::teller tell = [&](const std::string& line) {
        say(kind::edit, line);
    };

    // Asked, or not, by the rules: `--yes` is one of them.
    const jcode::asker ask = [&](const jcode::result& d) {
        event e;

        e.n = news::ask;
        e.lasting = true;
        // With what it touches (#464): `write openai.cc? lines 964-989
        // of 1074` says which part of the file is about to change, where
        // `write openai.cc?` alone was answered yes in front of a reply
        // about to turn 1074 lines into 22.
        e.text = std::string(d.what == jcode::outcome::created ? "create"
                                                               : "write") +
                 " " + d.name + "? " + jcode::extent(d) +
                 // And which reply it came from, when not the last (#469).
                 (jcode::origin(d).empty() ? std::string()
                                           : ", " + jcode::origin(d)) +
                 (d.rule.empty() ? std::string() : " -- " + d.rule);

        r.emit(e);

        return confirm.wait();
    };

    // What reached the disk, across every attempt: remember() says which of
    // the edits in this prompt's replies were written.

    const jcode::writer put = [&](const jcode::reply& parsed) -> jcode::delivered {
        return jcode::deliver(parsed, j.root, tell, ask, false, &written, may);
    };

    // **Without a build command there is nothing to iterate against**, so one
    // attempt is the whole of it: the builder reports success and the loop
    // stops having written once.
    //
    // Its output is shown when it has ended, below, and not as it comes.
    jcode::guard quiet = may;

    quiet.show = nullptr;

    const jcode::builder run = jcode::build_with({ jcode::build_tool(j.root, j.build, quiet) }, j.build);

    const jcode::builder check = [&]() -> jcode::built {
        const jcode::built b = run();

        if(b.ran && !j.build.empty())
            for(const std::string& l : first_lines(b.output, 12)) say(kind::build, l);

        return b;
    };

    // System, then the conversation so far, then this prompt's files and
    // request -- so the files as they are now sit next to the question about
    // them, and the turns alternate the way every chat template expects.
    std::vector<ai::message> opening;

    opening.push_back({ plan.turns.front().first,
                        plan.turns.front().second + (earlier.empty() ? std::string() : aside) });

    opening.insert(opening.end(), earlier.begin(), earlier.end());

    for(std::size_t k = 1; k < plan.turns.size(); k++)
        opening.push_back({ plan.turns[k].first, plan.turns[k].second });

    here = opening.back().content;

    // **Nothing that the note says is done** (#600): a block of code in it is no
    // file to be written, so it does not go the way of a reply.
    if(j.compact) {
        const jcode::conversation talk = jcode::converse(opening, tools, once, jcode::bounds(1));

        event e;

        e.n = news::compacted;

        if(talk.why == jcode::ending::answered && r.wanted()) e.text = talk.text;
        else if(r.wanted()) say(kind::note, std::string("no note came of it: ") + jcode::spell(talk.why) + (talk.detail.empty() ? "" : ": " + talk.detail));

        r.emit(e);

        if(read || wrote)
            say(kind::note, came_to());

        return;
    }

    own = here;

    jcode::bounds within(j.rounds, j.context);

    for(std::size_t k = forgotten; k < j.earlier.size(); k++) within.earlier.push_back(j.earlier[k].size());

    // **What was sent meanwhile goes with the results** (#679): what was sent so
    // far stays as it is, so nothing of it is read again. Not after an Escape,
    // which gives it back.
    if(j.queued)
        within.heard = [&](std::size_t room) -> std::string {
            if(!r.wanted()) return std::string();

            const std::string typed = together(j.queued->take_if([room](const outbox::lines& l) {
                return jcode::estimate_tokens(jcode::meanwhile(together(l))) + 4 <= room;
            }));

            if(typed.empty()) return std::string();

            event e;

            e.n = news::heard;
            e.text = typed;

            r.emit(e);

            return jcode::meanwhile(typed);
        };

    const jcode::attempts done =
        jcode::until_built(opening, tools, once, put, check, plan.sent,
                           j.attempts, within,
                           [&](const jcode::ran& c) { say(kind::tool, jcode::say_call(c)); });

    // **This prompt, for the next one** (#461): from its own user turn on,
    // the earlier ones being already kept. Only when the model answered at
    // least once -- a question with no reply would sit in front of the next
    // one as a second question, and the transcript already shows it.
    const std::size_t before = opening.size() - done.turns_gone;

    if(done.let_go)
        say(kind::note, "left out the " + std::to_string(done.let_go) + " oldest earlier prompt(s) on the way, to make room for this one");

    if(done.turns.size() >= before) {
        const std::vector<ai::message> mine(
            done.turns.begin() + std::ptrdiff_t(before - 1),
            done.turns.end());

        bool answered = false;

        for(const ai::message& m : mine)
            if(m.role == "assistant") answered = true;

        if(answered) {
            event e;

            e.n = news::remember;
            e.turns = jcode::remember(mine, j.request, written, plan.sent);

            r.emit(e);

            // **And what that one will begin with**, to be kept until it comes.
            // Not where some of the oldest will be left out of it: which, is
            // known when it is asked for.
            if(j.native && j.cache && !forgotten && !done.let_go) {
                ai::anthropic::request req;

                req.model = j.model;
                req.max_tokens = 0;
                req.tools = jcode::declare(tools);
                req.lasting = plan.turns.front().second.size();
                req.messages.push_back({ "system", plan.turns.front().second + jcode::about_earlier(j.resumed) });
                req.messages.insert(req.messages.end(), earlier.begin(), earlier.end());

                if(!earlier.empty()) req.marks.push_back(req.messages.size() - 1);

                req.messages.insert(req.messages.end(), e.turns.begin(), e.turns.end());
                req.marks.push_back(req.messages.size() - 1);

                // It has to end with something of the user's, which is no part
                // of what is kept.
                req.messages.push_back({ "user", "." });
                req.ends_same = false;

                event n;

                n.n = news::next;
                n.text = req.str();
                n.since = warming ? warming->last() : since;

                r.emit(n);
            }
        }
    }

    {
        event e;

        e.n = news::tally;
        e.rounds = rounds;

        // Against all that was sent and not only what was laid out: it left
        // the conversation out of the estimate and had it in the count, so
        // that it was wrong by the more, the longer one went on.
        const std::size_t guess = plan.estimate + (earlier.empty() ? 0 : jcode::estimate_tokens(aside)) + carried_cost;

        e.text = jcode::estimate_drift(guess, prompt_tokens);

        // Of a short one it says little, and a count that is far off is of
        // something else.
        if(prompt_tokens && guess > 1000) e.density = std::min(2.0, std::max(1.0, double(prompt_tokens) / double(guess)));
        e.attempts = done.made;

        // Not where it only was told to stop asking.
        e.failed = done.why == jcode::settled::failed && done.cut.empty();

        r.emit(e);
    }

    // It answered, with less than it had asked for.
    if(!done.cut.empty() && done.why != jcode::settled::failed)
        say(kind::note, done.cut + ", so it was told to answer with what it had");

    // **A cancel the user asked for is not a failure, and must not be
    // spelled like one.** `converse` turns the sink's refusal into
    // `ending::failed` and `until_built` wraps that again, so the honest
    // machinery produces "the conversation failed -- failed: cancelled" --
    // which says the harness broke when in fact it did as it was told, and
    // says "failed" twice while doing it.
    if(confirm.abandoned()) {
        say(kind::note, "stopped at the confirm -- every edit not yet agreed "
                        "to was left alone");
    }
    else if(!r.wanted()) {
        // **What is kept, exactly** (#461): the transcript keeps everything
        // that arrived; the conversation keeps every round the model
        // finished, and not the one cut off.
        say(kind::note, "cancelled -- the reply so far is kept here, and the "
                        "next prompt carries every round that finished");
    }
    else if(done.why == jcode::settled::built) {
        if(!j.build.empty()) say(kind::note, "and `" + j.build + "` passes");
    }
    // A question was asked and answered. That nothing was written is news only
    // where something was to be.
    else if(done.why == jcode::settled::nothing && !done.tried) {}
    else {
        say(kind::note, std::string(jcode::spell(done.why)) +
                        (done.detail.empty() ? std::string()
                                             : " -- " + done.detail));

        // The build's last word, which is why the attempts stopped and what
        // a person needs in order to decide what to do next.
        if(!done.last.empty() && done.why != jcode::settled::nothing)
            for(const std::string& l : first_lines(done.last, 12))
                say(kind::build, l);
    }

    // **What it came to, over every round** (#501), and last, being about all
    // of it. This compared an estimate with the first round alone, so that a
    // prompt of nine rounds looked like one of one.
    if(read || wrote)
        say(kind::note, std::to_string(rounds) + (rounds == 1 ? " round, " : " rounds, ") +
                        came_to());
}

namespace {

/**
 * What a server said was wrong, as one line of no more than `most` bytes: it
 * is a stranger's text, on a line of its own in the transcript.
 */
std::string one_line(const std::string& said, std::size_t most) {
    std::string out;

    for(const unsigned char c : said) {
        if(c >= ' ' && c != 0x7f) out += char(c);
        else if(!out.empty() && out.back() != ' ') out += ' ';
    }

    if(out.size() <= most) return out;

    while(most && ((unsigned char)out[most] & 0xc0) == 0x80) most--;

    return out.substr(0, most) + "...";
}

}

void list_models(sys::relay<event>& r, const listing_request& ask, double timeout) {
    event e;

    e.n = news::models;

    try {
        http::options net;

        net.timeout = timeout;
        net.cut = ask.cut;

        const util::http::Response res = http::get(util::URL(ask.url), ask.send, net);

        if(!res.ok()) {
            oa::failure f;

            e.text = "the server answered " + std::to_string(res.status()) +
                     " " + res.reason();

            // The status alone is what this said until #521, and the reason
            // was in the body all along.
            if(oa::failure::parse(res.body(), f) && !f.message.empty())
                e.text += ": " + one_line(f.message, 300);
        }
        else
            e.offered = oa::listing::parse(res.body());
    }
    catch(std::exception& x) { e.text = x.what(); }

    r.emit(e);
}

}
}
}
