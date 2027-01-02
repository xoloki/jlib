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

/**
 * jcode -- a coding harness over jicuna.
 *
 * The loop #242 was about: read the files, lay out a request that fits, send
 * it down a connection that stays open, stream the reply, read the edits out
 * of it, and put them on disk after saying what will happen.
 *
 * Every part of that was built and tested separately -- the wire format both
 * ways (#260), a body that arrives as it is read (#261), a connection that
 * carries several requests (#264), the edit format and containment (#266),
 * the layout and its two guesses (#271). **This is the first time any of them
 * have met each other, and the first time any of them have met a model.**
 *
 * ## What it asks before it writes
 *
 * Every edit, unless --yes. A harness that writes without asking is fine when
 * a version control system is watching and reckless when one is not, and
 * jcode cannot tell which it is in. --dry-run decides everything and writes
 * nothing.
 *
 * ## Loopback, and why the URL is a flag rather than a default to reach past
 *
 * It talks to jicuna, which says in its own header that it is for loopback.
 * Nothing here authenticates, and an OpenAI-compatible endpoint on the far
 * side of a network is somebody's paid API with a key this does not carry.
 */

#include <jlib/apps/harness/jcode.hh>
#include <jlib/apps/version.hh>

#include <jlib/ai/openai.hh>

#include <memory>
#include <jlib/net/http.hh>
#include <jlib/util/URL.hh>
#include <jlib/util/util.hh>

#include <cstdlib>
#include <fstream>
#include <iostream>
#include <sstream>
#include <string>
#include <vector>

namespace ai = jlib::ai;
namespace oa = jlib::ai::openai;
namespace http = jlib::net::http;
namespace jcode = jlib::apps::jcode;
namespace rules = jlib::apps::rules;
namespace sandbox = jlib::apps::sandbox;
namespace util = jlib::util;

namespace {

struct options {
    std::string url = "http://127.0.0.1:8080/v1";
    std::string model;
    std::string root = ".";

    /**
     * The context to lay out against, in tokens.
     *
     * **Told, not asked.** Nothing in the OpenAI protocol says how big a
     * model's context is -- jicuna knows, because it is in the GGUF, and
     * `/v1/models` answers names and nothing else. Extending it is worth
     * doing and is not this program's to do.
     */
    std::size_t context = 8192;

    unsigned int tokens = 0;        ///< max_tokens; 0 leaves it to the server
    bool has_temp = false;
    float temp = 0;

    /**
     * Seconds to wait for a reply, which is not thirty.
     *
     * `net::http::options` defaults to 30 because "a mail client is supposed
     * to sit on a quiet IMAP connection and an HTTP client is not". That is
     * right for a token exchange and wrong here: **an inference server is
     * quiet precisely while it is working**, and jicuna's own header says a
     * generation takes as long as it takes and deliberately bounds nothing.
     *
     * Measured: the first request against a freshly loaded 7B model failed at
     * **30.050 seconds** -- the default, to the millisecond -- because a cold
     * model compiles its kernels before it answers anything. The second
     * request took 8.4 seconds and worked.
     *
     * Ten minutes, and a flag. Not zero, which waits forever: a wedged server
     * would hang jcode with nothing to say, and there is no user watching a
     * pipe.
     */
    double timeout = 600;

    bool stream = true;
    /**
     * How many times round the tool loop before stopping.
     *
     * A model that calls the same tool forever is the ordinary failure of a
     * loop like this rather than an exotic one, so there is a bound and
     * reaching it is said out loud. Nothing can be called yet, so today every
     * run takes exactly one round.
     */
    unsigned int rounds = 8;

    /**
     * How many times to write, build, and try again on what the build said.
     *
     * Separate from `rounds`, which bounds tool calls inside one exchange: a
     * model calling read_file forever and a model rewriting a file forever
     * are different loops and one number cannot serve both.
     *
     * Small by default. Each attempt writes to the tree, and the tree is left
     * at the last one -- see jcode::until_built, which does not revert.
     */
    unsigned int attempts = 3;

    /**
     * The build command the model may run, split on whitespace.
     *
     * **Empty by default, and that is the point.** A jcode given no --build
     * has no way to run anything at all; naming one is how a user says which
     * command, rather than jcode inferring it from what it finds lying around.
     * No shell is involved -- see jcode::toolbox.
     */
    std::string build;

    /**
     * Which shape to ask the model to answer in.
     *
     * **`hunks`, measured** (#480). `whole` was the default because it was
     * what jicuna was verified against end to end; #348 kept both because
     * the two fail differently and the choice should be measured. It was,
     * in tools/edit-formats: with the build loop on, hunks were 9 of 10
     * correct in under two minutes a case, and a whole-file attempt took
     * six to ten -- which a build loop multiplies by its retries. A hunk
     * that is wrong is refused and writes nothing. `whole` is a flag away.
     */
    jcode::format shape = jcode::format::hunks;

    bool dry_run = false;
    bool yes = false;

    /** Where the build runs, and what is open to it there (#520). */
    sandbox::settings box;
};

void usage(std::ostream& o, const char* me) {
    o << "usage: " << me << " [options] <request> [file ...]\n"
      << "\n"
      << "  Asks a model to change the files, and applies what comes back.\n"
      << "  Every edit is confirmed unless --yes.\n"
      << "\n"
      << "  --url URL       an OpenAI-compatible endpoint\n"
      << "                  (default http://127.0.0.1:8080/v1)\n"
      << "  --model NAME    which model, when the endpoint serves several\n"
      << "  --root DIR      what the filenames are relative to, and the\n"
      << "                  furthest anything will be written (default .)\n"
      << "  --context N     tokens to lay the request out against\n"
      << "                  (default 8192; the protocol cannot say)\n"
      << "  --tokens N      most tokens in the reply\n"
      << "  --temp F        0 is greedy\n"
      << "  --timeout S     seconds to wait for a reply (default 600; a\n"
      << "                  cold model can take a minute to say anything)\n"
      << "  --no-stream     wait for the whole reply rather than watching it\n"
      << "  --format F      hunks (default, also spelt diff) or whole:\n"
      << "                  whether the model returns search/replace\n"
      << "                  blocks or entire files\n"
      << "  --build CMD     a command the model may run, split on\n"
      << "                  spaces and run without a shell; also run\n"
      << "                  after writing, to say whether it still\n"
      << "                  builds; without this it cannot run anything\n"
      << "  --no-sandbox    let the build do anything that you can; without\n"
      << "                  it the build runs confined, or is asked about\n"
      << "                  each time where there is no sandbox\n"
      << "  --sandbox-read PATH, --sandbox-write PATH\n"
      << "                  open this to it as well as the project\n"
      << "  --network N     none, loopback (default) or all, for the build\n"
      << "  --attempts N    how many times to write, build and try\n"
      << "                  again on what the build said (default 3;\n"
      << "                  needs --build, and never reverts)\n"
      << "  --rounds N      most times round the tool loop\n"
      << "                  (default 8; nothing calls tools yet)\n"
      << "  --dry-run       decide everything, write nothing\n"
      << "  --yes           do not ask before writing\n"
      << "  --help\n"
      << "  --version\n";
}

bool parse_args(int argc, char** argv, options& o, std::string& request,
                std::vector<std::string>& files)
{
    for(int i = 1; i < argc; i++) {
        const std::string a = argv[i];

        const bool has_next = i + 1 < argc;

        if(a == "--help") { usage(std::cout, argv[0]); std::exit(0); }
        else if(a == "--version") { jlib::apps::print_version(std::cout, "jcode"); std::exit(0); }
        else if(a == "--url" && has_next) o.url = argv[++i];
        else if(a == "--model" && has_next) o.model = argv[++i];
        else if(a == "--root" && has_next) o.root = argv[++i];
        else if(a == "--context" && has_next)
            o.context = std::size_t(std::atol(argv[++i]));
        else if(a == "--tokens" && has_next)
            o.tokens = unsigned(std::atoi(argv[++i]));
        else if(a == "--temp" && has_next) {
            o.has_temp = true;
            o.temp = float(std::atof(argv[++i]));
        }
        else if(a == "--timeout" && has_next) o.timeout = std::atof(argv[++i]);
        else if(a == "--no-stream") o.stream = false;
        else if(a == "--format" && has_next) {
            const std::string f = argv[++i];

            if(f == "diff" || f == "hunks")
                o.shape = jcode::format::hunks;
            else if(f == "whole") o.shape = jcode::format::whole;
            else {
                std::cerr << "jcode: unknown --format \"" << f
                          << "\"; hunks or whole\n";

                return false;
            }
        }
        else if(a == "--build" && has_next) o.build = argv[++i];
        else if(a == "--sandbox") o.box.on = true;
        else if(a == "--no-sandbox") o.box.on = false;
        else if((a == "--sandbox-read" || a == "--sandbox-write" || a == "--network") && has_next) {
            std::string path;

            const std::string value = argv[++i];
            const std::string why = a == "--network" ? sandbox::parse_network(value, o.box.reach)
                                                     : sandbox::parse_path(value, path);

            if(!why.empty()) {
                std::cerr << "jcode: " << a << " " << why << "\n";

                return false;
            }

            if(a != "--network") (a == "--sandbox-read" ? o.box.read : o.box.write).push_back(path);
        }
        else if(a == "--attempts" && has_next) {
            o.attempts = unsigned(std::atoi(argv[++i]));

            if(!o.attempts) o.attempts = 1;   // zero attempts asks nothing
        }
        else if(a == "--rounds" && has_next) {
            o.rounds = unsigned(std::atoi(argv[++i]));

            // Zero rounds would ask nothing at all, which is not a thing
            // anyone means by it.
            if(!o.rounds) o.rounds = 1;
        }
        else if(a == "--dry-run") o.dry_run = true;
        else if(a == "--yes") o.yes = true;
        else if(!a.empty() && a[0] == '-') {
            std::cerr << "jcode: no such option: " << a << "\n";

            usage(std::cerr, argv[0]);

            return false;
        }
        else if(request.empty()) request = a;
        else files.push_back(a);
    }

    if(request.empty()) {
        usage(std::cerr, argv[0]);

        return false;
    }

    return true;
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

/** Ask, unless told not to.  An answer that is not yes is no. */
bool confirm(const std::string& what) {
    std::cerr << what << " [y/N] " << std::flush;

    std::string line;

    if(!std::getline(std::cin, line)) return false;

    const std::string said = util::trim(line);

    return said == "y" || said == "Y" || said == "yes";
}

}

int main(int argc, char** argv) {
    // Before anything else: a command of the model's could read it.
    sandbox::hide_environment();

    options o;

    std::string request;
    std::vector<std::string> names;

    if(!parse_args(argc, argv, o, request, names)) return 1;

    std::vector<jcode::source> files;

    for(const std::string& n : names) {
        jcode::source s;

        if(!read_file(o.root, n, s)) {
            std::cerr << "jcode: cannot read " << o.root << "/" << n << "\n";

            return 1;
        }

        files.push_back(s);
    }

    // The rules that are always there (#519). jcode has no config to write
    // others in; juanaco has.
    jcode::guard may;

    may.gate.allow_edits(o.yes);
    may.gate.name_build(o.build);

    // In the session of its terminal, for Ctrl-C to end the both of them.
    may.how.box = o.box;
    may.how.apart = false;

    may.ask = [](rules::act what, const std::string& target, const std::string& why, bool) {
        return confirm(std::string("jcode: ") + rules::in_question(what) + " " + target + "?" +
                       (why.empty() ? std::string() : " " + why))
                   ? jcode::consent::yes : jcode::consent::no;
    };

    may.say = [](const std::string& line) { std::cerr << "jcode: " << line << "\n"; };

    for(const std::string& n : names) jcode::has_seen(may, o.root, n);

    const std::vector<jcode::tool> tools =
        jcode::toolbox(o.root, o.build, 64 * 1024, may);

    std::cerr << "jcode: the model may";

    for(std::size_t i = 0; i < tools.size(); i++)
        std::cerr << (i ? ", " : " ") << tools[i].name;

    std::cerr << "\n";

    const jcode::plan plan = jcode::lay_out(request, files, o.context, tools, o.shape);

    for(const std::string& d : plan.dropped)
        std::cerr << "jcode: left out " << d << "\n";

    std::cerr << "jcode: " << plan.sent.size() << " of " << files.size()
              << " file(s), about " << plan.estimate << " tokens of "
              << o.context << "\n";

    // **One exchange, whichever transport the options ask for.**
    //
    // Handed to jcode::converse rather than called directly, so the loop that
    // drives it can be tested with no server at all (#328). The connection is
    // made once, outside: a harness that opens one per call is #221, and a
    // loop would do it once a round.
    std::size_t prompt_tokens = 0;

    bool first = true;

    std::string text;

    const util::URL base(o.url);

    http::options net;

    net.timeout = o.timeout;

    // A whole file of source, and the protocol's envelope around it.  The
    // 1 MiB default is for a token endpoint's reply.
    net.max_body = 32 << 20;

    const util::URL target(o.url + "/chat/completions");

    std::unique_ptr<http::connection> conn;

    const jcode::exchange once =
        [&](const std::vector<ai::message>& turns,
            const std::string& tools) -> oa::answer
    {
        oa::request req;

        req.model = o.model;
        req.stream = o.stream;
        req.max_tokens = o.tokens;
        req.has_temperature = o.has_temp;
        req.temperature = o.temp;
        req.tools = tools;
        req.messages = turns;

        if(!conn) conn.reset(new http::connection(base, net));

        util::http::fields send;

        send.add("Content-Type", "application/json");

        oa::answer a;

        if(o.stream) {
            // The whole chain, first time in one place: the connection reads
            // the body as it arrives, the reader unframes the events, and the
            // deltas concatenate to the reply.
            oa::event_reader events;

            std::string got;

            const util::http::Response r = conn->request(
                "POST", target, send, req.str(),
                [&](std::string_view piece) {
                    for(const std::string& one :
                            events.feed(std::string(piece)))
                    {
                        try {
                            const oa::delta d = oa::delta::parse(one);

                            got += d.content;

                            // Pieces, put back together by index: whole
                            // from jicuna, in fragments from a server that
                            // streams as OpenAI does (#499).
                            oa::gather(a.calls, d.calls);

                            std::cout << d.content << std::flush;
                        }
                        catch(std::exception& e) {
                            std::cerr << "\njcode: a chunk that did not parse: "
                                      << e.what() << "\n";
                        }
                    }

                    return true;
                });

            std::cout << "\n";

            // Thrown rather than returned: converse turns it into an ending
            // that says the far end refused, which is a different outcome
            // from the model having nothing to say.
            if(!r.ok()) {
                oa::failure f;

                throw std::runtime_error(
                    "the server refused: " +
                    (oa::failure::parse(r.body(), f) ? f.message : r.reason()));
            }

            if(!events.done())
                std::cerr << "jcode: the stream ended without [DONE], so the "
                          << "reply may be short\n";

            a.content = got;
        }
        else {
            const util::http::Response r =
                conn->request("POST", target, send, req.str());

            if(!r.ok()) {
                oa::failure f;

                throw std::runtime_error(
                    "the server refused: " +
                    (oa::failure::parse(r.body(), f) ? f.message : r.reason()));
            }

            a = oa::answer::parse(r.body());

            std::cout << a.content << "\n";
        }

        // The first reply is the one the estimate was made against.
        if(first) { prompt_tokens = a.prompt_tokens; first = false; }

        return a;
    };

    std::vector<ai::message> opening;

    for(const std::pair<std::string, std::string>& t : plan.turns)
        opening.push_back({ t.first, t.second });

    // Bounded by the same root the edits are written under, and carrying a
    // build tool only if one was named.  See jcode::toolbox for what each one
    // may do and what stops it.

    // **Everything the loop needs that cannot live in a library.**
    //
    // The write is out here rather than being a tool the model calls, which
    // is #242's constraint and the reason until_built takes it as a functor:
    // every write is announced and confirmed, and a `write_file` would move
    // that decision inside the loop where nobody sees it.
    const jcode::writer put = [&](const jcode::reply& parsed) -> jcode::delivered {
        // **The policy is jcode::deliver's, and only the voice is here.**
        // juanaco calls the same function with a dialog where this has a
        // [y/N] on stderr, so the two cannot disagree about what gets asked,
        // in what order, or what reaches the disk.
        const jcode::teller say = [](const std::string& line) {
            std::cerr << "jcode: " << line << "\n";
        };

        // Asked, or not, by the rules: `--yes` is one of them.
        const jcode::asker ask = [](const jcode::result& r) {
            // With what it touches, so the question is a check rather
            // than a formality: `write jlib/ai/openai.cc? lines 964-989
            // of 1074` (#464).
            return confirm(std::string("jcode: ") +
                           (r.what == jcode::outcome::created ? "create"
                                                              : "write") +
                           " " + r.name + "? " + jcode::extent(r) +
                           (jcode::origin(r).empty()
                                ? std::string()
                                : ", " + jcode::origin(r)) +
                           (r.rule.empty() ? std::string() : " -- " + r.rule))
                ? jcode::consent::yes : jcode::consent::no;
        };

        return jcode::deliver(parsed, o.root, say, ask, o.dry_run, 0, may);
    };

    // **Without a build command there is nothing to iterate against**, so one
    // attempt is the whole of it: the builder reports success and the loop
    // stops having written once, which is what jcode did before this existed.
    const jcode::builder check = jcode::build_with(tools, o.build);

    const jcode::attempts done =
        jcode::until_built(opening, tools, once, put, check, plan.sent,
                           o.attempts, jcode::bounds(o.rounds, o.context),
                           [](const jcode::ran& c) { std::cerr << "jcode: calls " << jcode::say_call(c) << "\n"; });

    if(!done.cut.empty() && done.why != jcode::settled::failed)
        std::cerr << "jcode: " << done.cut << ", so it was told to answer with what it had\n";

    // What the guess was worth, said out loud -- from the first exchange,
    // which is the one the estimate was made against.
    const std::string drift =
        jcode::estimate_drift(plan.estimate, prompt_tokens);

    if(!drift.empty()) std::cerr << "jcode: " << drift << "\n";

    if(done.why == jcode::settled::built) {
        if(!o.build.empty())
            std::cerr << "jcode: and `" << o.build << "` passes\n";

        return 0;
    }

    std::cerr << "jcode: " << jcode::spell(done.why)
              << (done.detail.empty() ? std::string() : " -- " + done.detail)
              << "\n";

    // The build's last word, when there was one: it is what a person needs in
    // order to decide what to do next, and it is why the attempts stopped.
    if(!done.last.empty() && done.why != jcode::settled::nothing) {
        std::istringstream lines(done.last);
        std::string line;

        for(int i = 0; i < 12 && std::getline(lines, line); i++)
            std::cerr << "  " << line << "\n";
    }

    // Nothing written is not a failure: a model saying "this needs no change"
    // is an answer, and a dry run writes nothing by design.
    return done.why == jcode::settled::nothing ? 0 : 1;
}
