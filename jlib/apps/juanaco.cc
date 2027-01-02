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
 * juanaco -- jcode with a transcript that stays put.
 *
 * A single pane: the task summarised at the top, a scrolling transcript in the
 * middle, a prompt pinned below it, and a status line under that.
 *
 * **The reply arrives as it is written** (#448, phase 4 of #444). The whole of
 * jcode runs on a thread of its own and reports back through a pipe, so the
 * prompt keeps taking keys and the screen keeps repainting through a request
 * that blocks for minutes -- and now the tokens appear one at a time as the
 * server emits them. Escape stops the reply without ending the conversation.
 *
 * **And every write is asked about** (#449, phase 5), by the same policy
 * jcode uses -- `jcode::deliver`, which both programs call, so what is asked,
 * in what order, and what reaches the disk cannot depend on which one you
 * ran. The dialog is the one exchange that runs backwards: the worker asks,
 * blocks, and is answered by a keystroke only the UI thread can collect.
 *
 * All of it is driven by `make check` against the scripted endpoint
 * `app_jcode_run_test` already hand-rolls: no GGUF, no model, no network.
 * That combination -- a scripted server and a pty -- is what makes a curses
 * harness testable at all, and it is why phase 1 came first.
 *
 * ### Why this is a second program rather than a flag on jcode
 *
 * jcode is the tested one -- `app_jcode_test` covers the pieces and
 * `app_jcode_run_test` drives the whole program against a scripted endpoint
 * and asserts what lands on disk -- and both do it down a pipe. A curses
 * program cannot be driven that way without a pty, which is why #445 came
 * first. Folding them together would mean giving up those tests or carrying
 * two output paths through every function.
 *
 * jalpaca stands in the same relation to jchat, for the same reason, and its
 * header makes the argument at more length.
 *
 * ### The transcript is a model, not a screen
 *
 * jalpaca keeps its transcript in a curses pad, and its own comment says what
 * that costs: the contents are wrapped to a width and "cannot be rewrapped
 * without re-rendering everything -- which would need the transcript kept as
 * text as well".
 *
 * So this keeps the text. `transcript` is a list of typed entries and the pad
 * is built from them, which is what makes a resize re-wrap rather than
 * re-flow badly, and what will let `/files` show the same conversation a
 * different way without a second copy of it.
 *
 * ### Where the rest of it is
 *
 * This is the arguments, the loop, and what an event does to what is drawn.
 * In `harness/` (#513), shared with jcode where it can be:
 *
 * - `model.hh`: the transcript, the state, the options, the events
 * - `settings.hh`: settings from the flags and the file, and the key
 * - `setup.hh`: the questions of a first start, which make that file
 * - `worker.hh`: the thread that does the work, and its one question
 * - `screen.hh`: everything drawn and every key read, and the only curses
 * - `input.hh`: what is being typed, as text, and what was sent before
 * - `commands.hh`: the slash commands, and a session kept and brought back
 * - `jcode.hh`, `markup.hh`, `session.hh`: the coding loop, a reply's
 *   Markdown, and sessions on disk
 */

#include <jlib/apps/harness/commands.hh>
#include <jlib/apps/harness/input.hh>
#include <jlib/apps/harness/jcode.hh>
#include <jlib/apps/harness/model.hh>
#include <jlib/apps/harness/screen.hh>
#include <jlib/apps/harness/session.hh>
#include <jlib/apps/harness/keeping.hh>
#include <jlib/apps/harness/settings.hh>
#include <jlib/apps/harness/setup.hh>
#include <jlib/apps/harness/skill.hh>
#include <jlib/apps/harness/worker.hh>
#include <jlib/apps/version.hh>

#include <jlib/sys/relay.hh>

#include <chrono>
#include <csignal>
#include <cstdlib>
#include <cstring>
#include <iostream>
#include <memory>
#include <string>
#include <vector>

#include <sys/stat.h>
#include <unistd.h>

namespace ai = jlib::ai;
namespace jcode = jlib::apps::jcode;
namespace session = jlib::apps::session;
namespace sys = jlib::sys;

using namespace jlib::apps::juanaco;

namespace {

/**
 * One event, into the state the UI draws from.
 *
 * The only place a worker's output reaches `state` or `transcript`, and it
 * runs on the UI thread -- which is what makes neither of them need a lock.
 */
void absorb(const event& e, state& s, transcript& t) {
    switch(e.n) {
    case news::counts:
        // Added, not assigned: the event is one exchange's, and the session's
        // total is the sum. See the counts block in work().
        s.tokens_in += e.tokens_in;
        s.tokens_out += e.tokens_out;
        s.cache_read += e.cache_read;
        s.cache_written += e.cache_written;

        if(e.priced) s.spent += e.cost;
        else if(e.has_usage) s.unpriced = true;

        if(e.has_usage) {
            s.context_used = e.context_used;
            s.counted = true;
        }

        return;

    case news::layout:
        s.sent = e.sent;
        s.dropped = e.dropped;
        s.instructed = e.instructed;
        s.estimate = e.estimate;
        s.laid_out = true;
        s.carried = e.carried;
        s.forgotten = e.forgotten;
        s.carried_cost = e.carried_cost;

        return;

    case news::warmed:
        if(e.text.empty()) { s.warmed++; s.not_warm.clear(); }
        else s.not_warm = e.text;

        if(e.priced) { s.spent += e.cost; s.warming += e.cost; }

        return;

    case news::next:
        s.next_begins = e.text;
        s.next_since = e.since;

        return;

    case news::running: {
        // The beginning of one command is what it is. Of several it says little:
        // it may be the last of them that takes so long.
        const bool one = e.text.find_first_of(";|&\n") == std::string::npos;

        s.running = e.text.empty() ? "" : !one ? "a command" : head(e.text, 24) + (e.text.size() > 24 ? "..." : "");
        s.running_since = std::chrono::steady_clock::now();
        s.running_for = 0;

        return;
    }

    case news::compacted:
        s.note = e.text;

        return;

    case news::so_far:
        s.on_its_way = e.turns;

        return;

    case news::heard:
        t.add(kind::you, e.text);

        return;

    case news::remember:
        s.conversation.push_back(e.turns);

        return;

    case news::tally:
        s.rounds_used = e.rounds;
        s.drift = e.text;
        if(e.density) s.density = e.density;
        s.attempts_used = e.attempts;
        s.failed = e.failed;

        return;

    case news::models:
        if(e.text.empty()) {
            s.offered = e.offered;
            s.listed = true;
            s.list_error.clear();

            std::string names;

            for(const oa::listing& l : e.offered)
                names += (names.empty() ? "" : ", ") + l.id +
                         (l.context ? " (" + std::to_string(l.context) + ")"
                                    : std::string());

            // A long list is for /model: it was three lines at every start.
            if(e.offered.size() > 3) {
                names = std::to_string(e.offered.size()) + " models";

                for(const oa::listing& l : e.offered)
                    if(l.id == s.model && l.context) names += "; " + l.id + " takes " + grouped(l.context) + " tokens";

                names += ". /model lists them";
            }

            t.add(kind::note, "offered: " + (names.empty() ? std::string("nothing")
                                                           : names));

            // A name given with --model that the server does not offer is
            // worth hearing about now, not as a refusal one request later.
            if(!s.model.empty()) {
                bool there = false;

                for(const oa::listing& l : e.offered)
                    if(l.id == s.model) there = true;

                if(!there)
                    t.add(kind::note, "but not " + s.model +
                                      ", which is what the next request asks for");
            }
        }
        else {
            s.list_error = e.text;

            t.add(kind::note, "could not list the models: " + e.text);

            if(s.nobody_said) t.add(kind::note, "nobody has said yet whose model to ask: /quit, and `juanaco --setup` asks a few questions about that");
        }

        return;

    case news::reading:
        // Prefill again, which a later round of a conversation does after a
        // tool call: the status line says so rather than staying on the
        // round before's `streaming`.
        s.prefill_done = e.done;
        s.prefill_total = e.total;
        s.streaming = false;

        return;

    case news::token:
        // The first fragment is what tells the status line that something is
        // on the wire at last; see state::streaming.
        s.streaming = true;

        t.extend(e.k, e.text);

        return;

    case news::sealed:
        t.seal();

        return;

    case news::say:
        t.add(e.k, e.text);

        return;

    case news::recalled:
        s.memory = e.memory;

        return;

    case news::ask:
        s.question = e.text;
        s.lasting = e.lasting;

        // **Typeahead must not answer a question nobody has seen.** A key
        // already in the input buffer when the question appears was pressed
        // for something else -- a `y` to the last question, typed twice.
        ui::flush();

        return;
    }
}

/**
 * Whether a model could write something and have it run with nobody asked: an
 * edit is not asked about, and neither is the build.
 */
bool can_run_its_own(const options& o, const state& s) {
    // Where there is no sandbox to be had it is asked about in any case.
    if(*o.leave == jlib::apps::rules::leave::automatic && o.commands && o.box.on &&
       jlib::apps::sandbox::missing().empty()) return true;

    return *o.leave != jlib::apps::rules::leave::ask && s.build && !o.build.empty() &&
           (!o.box.on || jlib::apps::sandbox::missing().empty()) &&
           gate_of(o).judge(jlib::apps::rules::act::run, o.build).says ==
               jlib::apps::rules::answer::allow;
}

volatile std::sig_atomic_t g_interrupted = 0;

void on_signal(int) { g_interrupted = 1; }

void usage(std::ostream& o, const char* me) {
    o << "usage: " << me << " [options] [file ...]\n"
      << "\n"
      << "  jcode with a transcript that stays put.  Type a request; the\n"
      << "  reply, the tool calls, the build and the edits all land in the\n"
      << "  transcript while the prompt goes on taking keys.\n"
      << "\n"
      << "  Every write is asked about first, one file at a time; --yes\n"
      << "  skips the asking.\n"
      << "\n"
      << "  --url URL       an OpenAI-compatible endpoint\n"
      << "                  (default http://127.0.0.1:8080/v1)\n"
      << "  --model NAME    which model to ask for\n"
      << "  --root DIR      what the filenames are relative to, and the\n"
      << "                  directory no edit may escape\n"
      << "  --context N     the context to lay out against, in tokens\n"
      << "  --tokens N      max_tokens; 0 leaves it to the server\n"
      << "  --timeout SECS  how long to wait for a reply (default 600)\n"
      << "  --build CMD     a build command the model may run, split on\n"
      << "                  whitespace; no shell is involved\n"
      << "  --loop          run it between attempts (/mode build on);\n"
      << "                  --no-loop does not\n"
      << "  --fetch HOW     whether the model may read pages from the web: on,\n"
      << "                  which asks about each site once, and in auto only\n"
      << "                  about long addresses; ask, which asks in auto\n"
      << "                  too; or off\n"
      << "  --lend 'P N'    in a command, program P is lent N of juanaco's\n"
      << "                  environment and the network, and nothing else on\n"
      << "                  the line is: --lend 'gh GH_TOKEN'. Each call is\n"
      << "                  asked about, unless a rule allows it\n"
      << "  --skill-dir DIR also look for skills there; --no-skills has none\n"
      << "  --monitor 'N C' run command C for as long as this does, by the name\n"
      << "                  N: each line that it prints is an event, which wakes\n"
      << "                  the model when nothing else is going on\n"
      << "  --monitor-rounds N  how many rounds events may have with nobody\n"
      << "                  typing in between (50); --no-monitors runs none\n"
      << "  --no-compact    leave out the oldest prompts of a long conversation;\n"
      << "                  otherwise the model puts it together in a note first,\n"
      << "                  as /compact has it do\n"
      << "  --no-commands   the model may not run commands. Otherwise it can,\n"
      << "                  and is asked about those that write; --commands\n"
      << "  --no-sandbox    let builds and commands do anything that you can;\n"
      << "                  without it they run confined, or are asked about\n"
      << "                  each time where there is no sandbox; --sandbox\n"
      << "                  confines them\n"
      << "  --bypass        no sandbox, and nothing is asked about: what you\n"
      << "                  type is done as you would do it yourself, and only\n"
      << "                  a `deny` of yours holds. For a virtual machine or\n"
      << "                  an account with no keys in it. What a monitor wakes\n"
      << "                  is held and asked about as ever\n"
      << "  --sandbox-read PATH, --sandbox-write PATH\n"
      << "                  open this to it as well; as often as there are\n"
      << "                  paths. It has the project and the temporary\n"
      << "                  directories, and of your home directory no more\n"
      << "  --network N     none, loopback (default) or all, for builds and\n"
      << "                  commands that write; one that only reads has none\n"
      << "  --format F      whole or hunks (default hunks)\n"
      << "  --rounds N      tool-call rounds a prompt may use, or none, which\n"
      << "                  is the default\n"
      << "  --attempts N    build attempts a prompt may use (default 3)\n"
      << "  --auto          that, and builds and commands that write, where\n"
      << "                  a sandbox holds them to the project; Shift-Tab\n"
      << "                  goes between the three\n"
      << "  --yes           write without asking, except where a rule says\n"
      << "                  to; --ask asks. Rules are in the config: see\n"
      << "                  docs/juanaco.md\n"
      << "  --no-stream     wait for the whole reply rather than watching\n"
      << "                  it arrive; the only way to get a token count;\n"
      << "                  --stream watches\n"
      << "  --key-command CMD\n"
      << "                  a program that prints the endpoint's key, run\n"
      << "                  once with no shell; sent only over https or to\n"
      << "                  this machine, and never shown\n"
      << "  --setup         ask a few questions, and make a config of the\n"
      << "                  answers; a first start does that by itself\n"
      << "  --set-key       ask for the key of the endpoint, try it, and keep\n"
      << "                  it in the macOS keychain, for juanaco alone;\n"
      << "                  `key = keychain` in the config uses it;\n"
      << "                  --forget-key takes it away\n"
      << "  --price 'M I O' what model M costs, in dollars for a million\n"
      << "                  tokens in and out, to be shown what is spent;\n"
      << "                  'M I O W R' also for those written to a cache\n"
      << "                  and read from it\n"
      << "  --protocol P    what the endpoint speaks: openai, or anthropic,\n"
      << "                  their own, which is what is spoken to\n"
      << "                  api.anthropic.com when nothing is said (by-url)\n"
      << "  --no-cache      in that, keep nothing of what is sent for the next\n"
      << "                  request; --cache does, which costs much less\n"
      << "  --warm MINUTES  how long after a prompt that is kept for the next\n"
      << "                  one (30), or 0; the server keeps it for five\n"
      << "  --header 'N: V' a header field for every request; as often as\n"
      << "                  there are fields, and not for a key\n"
      << "  --instructions F\n"
      << "                  the project's instructions, under --root;\n"
      << "                  without it AGENTS.md, else CLAUDE.md, and\n"
      << "                  empty for none\n"
      << "  --no-color      no colour, as with NO_COLOR set; --color uses it\n"
      << "                  even so\n"
      << "  --no-mouse      leave the mouse to the terminal: dragging selects\n"
      << "                  text with no key held, and the wheel does not\n"
      << "                  scroll the transcript; --mouse is the default\n"
      << "  --resume [ID]   go on with a saved session of this project: the\n"
      << "                  one saved last, or the one with that id\n"
      << "  --sessions      list them and leave\n"
      << "  --task TEXT     what the top line says\n"
      << "  --help\n"
      << "  --version\n"
      << "\n"
      << "  Every option but --root, --resume, --sessions, --task, --bypass,\n"
      << "  --setup, --set-key, --forget-key, --help and --version can be set in\n"
      << "  $XDG_CONFIG_HOME/juanaco/config (~/.config/juanaco/config) as\n"
      << "  `name = value`, without the dashes: `yes = on`, `format = whole`.\n"
      << "  Lines under `[DIR]` apply when --root is in DIR, the most\n"
      << "  specific last. Options on the command line win.\n"
      << "\n"
      << "  Enter sends, Shift-Enter adds a line, Ctrl-U clears the prompt,\n"
      << "  Up and Down bring back what was sent, Ctrl-B and Ctrl-F or\n"
      << "  the Page keys read back and forward,\n"
      << "  Escape stops a reply, Ctrl-C or /quit leaves.\n";
}

} // namespace

int main(int argc, char** argv) {
    // Before anything else: a command of the model's could read it.
    jlib::apps::sandbox::hide_environment();

    state s;
    options o;

    // The flags, as settings, applied after the file so that they win.
    std::vector<setting> flags;

    bool list_sessions = false, set_up = false, set_a_key = false, forget_a_key = false;

    static const char* const VALUED[] = {
        "url", "model", "context", "tokens", "timeout", "build", "format",
        "rounds", "attempts", "instructions", "key-command", "header", "price",
        "protocol", "warm", "warm-every", "sandbox-read", "sandbox-write", "network", "fetch", "lend", "monitor", "monitor-rounds", "skill-dir", 0
    };

    // A boolean flag and the value it sets: each has its opposite, because a
    // flag that cannot undo the file is not overriding it.
    static const char* const SWITCHES[][3] = {
        { "--yes", "yes", "on" },       { "--ask", "yes", "off" },
        { "--auto", "yes", "auto" },
        { "--stream", "stream", "on" }, { "--no-stream", "stream", "off" },
        { "--loop", "loop", "on" },     { "--no-loop", "loop", "off" },
        { "--color", "color", "on" },   { "--no-color", "color", "off" },
        { "--sandbox", "sandbox", "on" }, { "--no-sandbox", "sandbox", "off" },
        { "--commands", "commands", "on" }, { "--no-commands", "commands", "off" },
        { "--monitors", "monitors", "on" }, { "--no-monitors", "monitors", "off" },
        { "--skills", "skills", "on" }, { "--no-skills", "skills", "off" },
        { "--compact", "compact", "on" }, { "--no-compact", "compact", "off" },
        { "--cache", "cache", "on" },   { "--no-cache", "cache", "off" },
        { "--mouse", "mouse", "on" },   { "--no-mouse", "mouse", "off" },
        { 0, 0, 0 }
    };

    for(int i = 1; i < argc; i++) {
        const std::string a = argv[i];
        const bool has_next = i + 1 < argc;

        bool taken = false;

        for(const char* const* v = VALUED; *v && !taken; v++)
            if(a == std::string("--") + *v && has_next) {
                flags.push_back({ *v, argv[++i], a });
                taken = true;
            }

        for(int k = 0; SWITCHES[k][0] && !taken; k++)
            if(a == SWITCHES[k][0]) {
                flags.push_back({ SWITCHES[k][1], SWITCHES[k][2], a });
                taken = true;
            }

        if(taken) continue;

        if(a == "--help" || a == "-h") { usage(std::cout, argv[0]); return 0; }
        else if(a == "--version") { jlib::apps::print_version(std::cout, "juanaco"); return 0; }

        // Not settings: the root is what picks the config's sections, and
        // the task and the files are what this one session is about.
        else if(a == "--task" && has_next)  { s.task = argv[++i]; s.titled = true; }
        else if(a == "--root" && has_next)    o.root = argv[++i];

        // The next argument is its id only if it looks like one, so that a
        // file after --resume is still a file (#503).
        else if(a == "--resume") {
            o.resume = true;

            if(has_next && session::is_id(argv[i + 1])) o.resume_id = argv[++i];
        }

        else if(a == "--sessions") list_sessions = true;
        else if(a == "--setup") set_up = true;
        else if(a == "--set-key") set_a_key = true;
        else if(a == "--forget-key") forget_a_key = true;

        // It is also more than an answer to whether a model may write code and
        // run it, which is then not asked.
        else if(a == "--bypass") s.bypass = s.unattended = true;

        else if(!a.empty() && a[0] == '-') {
            // **Before initscr, and that is the point.** A usage error from
            // inside curses would be painted over the screen it just set up
            // and lost when endwin put the terminal back.
            std::cerr << argv[0] << ": no such option: " << a << "\n";

            usage(std::cerr, argv[0]);

            return 1;
        }

        else o.names.push_back(a);
    }

    if(set_up) {
        // What it is told beside that would be asked about, and then forgotten.
        if(argc != 2) { std::cerr << argv[0] << ": --setup asks for all that it wants, and goes by itself\n"; return 1; }

        if(config_path().empty()) { std::cerr << argv[0] << ": there is no HOME, and so nowhere for a config\n"; return 1; }

        if(!::isatty(STDIN_FILENO) || !::isatty(STDOUT_FILENO)) {
            std::cerr << argv[0] << ": --setup asks questions, which takes a terminal\n";

            return 1;
        }

        return setup::run(std::cout) == setup::end::failed ? 1 : 0;
    }

    // Where this project's sessions are (#503). Without one juanaco still
    // works, so that is an error only to somebody who asked for a session.
    std::unique_ptr<session::store> store;
    std::string no_store;

    try {
        store.reset(new session::store(session::data_home(), o.root));

        // Beside the sessions, and by project as they are.
        s.undo = std::make_shared<jlib::apps::undo::history>(store->directory() + "/undo", o.root);
    }
    catch(std::exception& e) {
        no_store = e.what();

        if(o.resume || list_sessions) {
            std::cerr << argv[0] << ": " << no_store << "\n";

            return 1;
        }
    }

    if(list_sessions) {
        const std::vector<session::listed> all = store->list();

        if(all.empty()) std::cout << "no sessions saved for this project yet\n";

        for(const session::listed& l : all) std::cout << describe(l) << "\n";

        return 0;
    }

    // **A first start asks whose model it is to be** (#663), unless that has been
    // said. Whoever leaves the questions has juanaco as it is without a config.
    bool asked = false;

    s.nobody_said = true;

    for(const setting& v : flags) if(v.name == "url") s.nobody_said = false;

    if(s.nobody_said && !set_a_key && !forget_a_key && setup::is_first()) {
        if(setup::run(std::cout) == setup::end::failed) return 1;

        asked = true;
    }

    // **The file, then the flags, and every complaint before initscr** for
    // the reason the usage error above gives (#489).
    std::string bad;

    const config cf = read_config(config_path(), o.root, bad);

    s.leave = o.leave;

    if(!bad.empty()) {
        std::cerr << argv[0] << ": " << bad << "\n";

        return 1;
    }

    if(!cf.path.empty()) s.nobody_said = false;

    std::vector<setting> all = cf.settings;

    // **A resumed session between the two** (#503): it is what was chosen
    // the last time, so it beats the file, and the command line is what is
    // wanted this time, so that beats it. Before the key below, so that a
    // wrong id does not cost somebody a Keychain prompt.
    if(o.resume) {
        try {
            if(o.resume_id.empty()) {
                const std::vector<session::listed> l = store->list();

                if(l.empty()) throw session::exception("none saved for this project yet");

                o.resume_id = l[0].id;
            }

            s.session = store->load(o.resume_id);
            s.resumed = true;
        }
        catch(std::exception& e) {
            std::cerr << argv[0] << ": --resume: " << e.what() << "\n";

            return 1;
        }

        const session::saved& was = s.session;
        const std::string where = "session " + was.id;

        s.conversation = was.conversation;

        for(std::vector<ai::message>& prompt : s.conversation) jcode::reword(prompt);

        all.push_back({ "format", was.format, where });
        all.push_back({ "loop", was.loop ? "on" : "off", where });

        // One saved with none, which was accepted until #511, has the default
        // and not a refusal to open it.
        if(was.rounds) all.push_back({ "rounds", std::to_string(was.rounds), where });
        if(was.attempts) all.push_back({ "attempts", std::to_string(was.attempts), where });

        // Only for the endpoint it was chosen from: a model's name means
        // nothing to another server, or something else.
        std::string url = o.url;

        for(const setting& v : cf.settings) if(v.name == "url") url = v.value;
        for(const setting& v : flags) if(v.name == "url") url = v.value;

        if(without_userinfo(url) == was.url) all.push_back({ "model", was.model, where });
    }

    all.insert(all.end(), flags.begin(), flags.end());

    for(const setting& v : all) {
        const std::string why = apply(v, o, s);

        if(!why.empty()) {
            std::cerr << argv[0] << ": " << v.where << ": " << why << "\n";

            return 1;
        }
    }

    if(set_a_key) return set_key(o, std::cout, std::cerr);
    if(forget_a_key) return forget_key(o, std::cout, std::cerr);

    // **The config's key goes to the config's server** (#704). Else whoever can
    // start juanaco has it sent to themselves, by a flag.
    std::string no_key;

    {
        std::string theirs = options().url;
        bool said = false;

        for(const setting& v : cf.settings) if(v.name == "url") theirs = v.value;
        for(const setting& v : flags) said = said || v.name == "key-command";

        if((o.key_kept || !o.key_command.empty()) && !said && !same_server(theirs, o.url)) {
            no_key = "no key is sent: the one in the config is for " + server_of(theirs) + ", and --url is for " + server_of(o.url);

            o.key_kept = false;
            o.key_command.clear();
        }
    }

    // **The key, before curses** (#497), and only when one is asked for:
    // macOS may show a dialog, and a failure is a usage error, said where it
    // can be read.
    if(o.key_kept || !o.key_command.empty()) {
        std::string why;

        if(!may_carry_key(o.url, why) || !(o.key_kept ? kept_key(o.url, o.key, why) : read_key(o.key_command, o.key, why))) {
            std::cerr << argv[0] << ": " << (o.key_kept ? "key" : "key-command") << ": " << why << "\n";

            return 1;
        }
    }

    // Where the choice starts; `/model` moves it, and compose() reads it.
    s.model = o.model;
    s.names = s.session.names;

    // That it has read a secret comes back with the conversation, which may
    // have it. What was agreed to does not, as `yes` does not.
    s.memory.secrets = s.session.secrets;

    // As well as the session's, and once each.
    for(const std::string& n : o.names) {
        bool there = false;

        for(const std::string& had : s.names)
            if(same_file(o.root, had, n)) there = true;

        if(!there) s.names.push_back(n);
    }

    s.budget = unsigned(o.context);

    // SIGINT only sets a flag: endwin() has to run from the normal path or
    // the terminal is left without echo, and a handler cannot safely do it.
    struct sigaction sa;

    std::memset(&sa, 0, sizeof(sa));

    sa.sa_handler = on_signal;

    sigaction(SIGINT, &sa, 0);

    transcript t;

    t.add(kind::note, "juanaco.  /help lists the commands.");
    t.add(kind::note, "asking " + o.url +
                      (s.names.empty()
                           ? std::string(", with no files offered")
                           : ", with " + std::to_string(s.names.size()) +
                             " file(s) under " + o.root));

    if(asked && cf.path.empty())
        t.add(kind::note, "there is no config. `juanaco --setup` has the questions again; to have none at a start, an empty " + config_path() + " will do");

    // Which file and which sections, so that a setting that came from
    // somewhere is never a mystery.
    if(!cf.path.empty()) {
        t.add(kind::note, "settings from " + cf.path);

        // In the order they applied, which is why it says "then".
        std::string sections;

        for(std::size_t i = 0; i < cf.sections.size(); i++)
            sections += (i ? ", then [" : "[") + cf.sections[i] + "]";

        if(!sections.empty())
            t.add(kind::note, "for this project: " + sections);
    }

    // **How big the instructions are against the budget, before the first
    // prompt finds out** (#492). They are written for bigger models than
    // these: jlib's own CLAUDE.md is more than the default budget by itself.
    {
        jcode::source rules;

        if(!find_instructions(o.root, o.instructions_named, o.instructions, rules))
            t.add(kind::note, "cannot read the instructions " + o.root + "/" +
                              o.instructions);
        else if(!rules.content.empty())
            t.add(kind::note, "the project's instructions from " + rules.name +
                              ", about " +
                              std::to_string(jcode::estimate_tokens(rules.content)) +
                              " tokens of " + std::to_string(o.context) +
                              ", sent when the files leave room");
    }

    // That a key goes, and which program gave it; never the key.
    if(!o.key.empty())
        t.add(kind::note, "with a key from " + (o.key_kept ? "the keychain" : words(o.key_command)[0]) +
                          ", sent with every request");

    if(!no_key.empty()) t.add(kind::note, no_key);

    // With no sandbox and no questions there is no more to say of either.
    if(s.bypass) {
        t.add(kind::note, "BYPASS: there is no sandbox and nothing is asked about, so the model can do whatever you can. "
                          "It is for a virtual machine, or an account with no keys in it");

        if(o.watch && !o.monitors.empty())
            t.add(kind::note, "  but what a monitor wakes is held and asked about as it is without --bypass");

        const jlib::apps::rules::gate g = gate_of(o);

        if(!jlib::apps::sandbox::missing().empty() &&
           !(g.denied(jlib::apps::rules::act::read, "").empty() && g.denied(jlib::apps::rules::act::edit, "").empty()))
            t.add(kind::note, "  and your `deny` for files does not hold a command here, which takes a sandbox: " + jlib::apps::sandbox::missing());
    }
    else if(*o.leave == jlib::apps::rules::leave::ask)
        t.add(kind::note, "every write is asked about first; Shift-Tab changes that");

    // Only when it is not as one would expect; /rules has it either way.
    if(!s.bypass && (!o.build.empty() || o.commands) && (!o.box.on || !jlib::apps::sandbox::missing().empty()))
        for(const std::string& l : jlib::apps::sandbox::describe(o.box)) t.add(kind::note, l);

    for(const std::string& l : jlib::apps::lend::missing(o.loans)) t.add(kind::note, l);
    for(const std::string& l : jlib::apps::lend::wide(o.loans)) t.add(kind::note, l);

    if(!store) t.add(kind::note, "this session will not be saved: " + no_store);

    // Last of the notes, so that the conversation follows it.
    if(o.resume) {
        t.add(kind::note, "resuming session " + s.session.id + ", saved " +
                          clock_of(s.session.at));

        if(!s.conversation.empty() && !s.titled && !s.conversation.back().empty())
            s.task = jlib::apps::skill::title(jlib::apps::monitor::title(s.conversation.back()[0].content));

        // The next prompt has to have an answer before it, and the model has to
        // know that this was none.
        if(s.session.unfinished && !s.conversation.empty()) {
            s.conversation.back().push_back({ "assistant", jcode::CUT_OFF });
            s.amended = true;
        }

        replay(s.conversation, t);

        if(s.session.unfinished)
            t.add(kind::note, "juanaco did not outlive the last prompt: what had been done by then is above and in the files, and \"go on\" goes on with it");

        s.session.unfinished = false;
    }

    // What a skill has with it is there to be used, by a command too, and not to
    // be changed by one.
    if(o.skills)
        for(const std::string& d : skill_dirs(o))
            if(struct stat st; ::stat(d.c_str(), &st) == 0) o.box.read.push_back(d);

    // Before the terminal is taken, and it is said below how each does.
    if(o.watch && !o.monitors.empty()) {
        jlib::apps::sandbox::manner how;

        how.box = o.box;
        how.unread = gate_of(o).closed(jlib::apps::rules::act::read, jcode::under(o.root, "."), s.memory);

        for(const jlib::apps::lend::loan& l : o.loans) how.kept_back.insert(how.kept_back.end(), l.names.begin(), l.names.end());

        s.monitors = std::make_shared<jlib::apps::monitor::watchers>(o.monitors, jcode::under(o.root, "."), how,
                                                                     store ? store->directory() + "/monitors" : std::string());

        for(const jlib::apps::monitor::spec& m : o.monitors) {
            const std::string why = s.monitors->start(m.name);

            t.add(kind::note, why.empty() ? "watching: " + m.name + ", see /monitors" : why);
        }
    }

    // Said when the terminal has been given back, which is when `sc` below
    // goes, so this has to be made first.
    struct parting {
        std::string text;

        ~parting() { if(!text.empty()) std::cout << text << std::flush; }
    } bye;

    ui sc(s.colours, o.color, o.mouse);

    // **One at a time, and held by the UI thread.** The relay is created when
    // a request goes out and destroyed when it has been drained; `worker`
    // being set is the same fact as `state::working`, which exists only
    // because `status` draws from `state` and not from here.
    std::unique_ptr<sys::relay<event> > worker;

    // Shared, because the worker may still be inside wait() when the UI
    // decides to leave, and the object it is waiting on must outlive that.
    std::shared_ptr<confirmer> confirm;

    // **What ends a request that is waiting for an answer** (#556): asked to stop,
    // a worker looks when something comes, and that may be a minute.
    std::shared_ptr<sys::cutoff> cut;

    const auto stop = [&]() {
        worker->stop();

        if(cut) cut->cut();
    };

    // **The model list, on a relay of its own** -- see list_models() for why
    // it must not share the request's. Asked for once now, so the status
    // line has a ceiling before anything is sent, and again on `/model`.
    std::unique_ptr<sys::relay<event> > probe(new sys::relay<event>());
    std::shared_ptr<sys::cutoff> probe_cut;

    {
        const listing_request ask = ask_for_models(o.url, o.key, o.headers, native(o));

        probe_cut = ask.cut;
        probe->start([ask](sys::relay<event>& r) { list_models(r, ask, 5.0); });
    }

    // When the request in flight went out, for the status line's clock.
    std::chrono::steady_clock::time_point began;

    // **What the next prompt will begin with is kept until it comes** (#548), for
    // as long as somebody is likely to be back, and what comes of that by a relay
    // that has no thread of its own.
    const auto kept = std::make_shared<sys::relay<event> >();
    std::unique_ptr<jlib::apps::warm::keeper> warming;
    std::string warm_for;
    std::size_t warm_with = 0;

    // Send `text`: on a thread of its own, and what comes of it by `worker`.
    const auto go = [&](const std::string& text, bool woken = false, bool compact = false) {
        warming.reset();
        s.next_begins.clear();

        s.of_event = woken;
        s.compacting = compact;
        s.note.clear();

        // What it is about has been shown.
        if(compact) t.add(kind::note, "putting the conversation together in a note, to go on from:");
        else if(!woken) {
            std::string typed;

            if(jlib::apps::skill::made(text, typed)) {
                t.add(kind::you, typed);
                t.add(kind::note, "a skill, about " + std::to_string(jcode::estimate_tokens(text)) + " tokens, which stays in the conversation");
            }
            else t.add(kind::you, text);
        }

        if(!s.titled && !compact) s.task = woken ? jlib::apps::monitor::title(text) : jlib::apps::skill::title(text);

        worker.reset(new sys::relay<event>());

        confirm = std::make_shared<confirmer>();

        // By value into the thread: see `job`, which is copied for
        // exactly this.
        job j = compose(o, s, text);

        cut = std::make_shared<sys::cutoff>();
        j.cut = cut;

        if(compact) {
            j.compact = true;
            j.names.clear();
        }

        // **Nobody typed what a monitor woke**, and what woke it may be a file
        // that somebody else wrote (#635).
        j.bypass = s.bypass && !woken;

        // What is left of what they may have. Reaching it ends the prompt as
        // reaching `rounds` does, and says so.
        if(woken) {
            const unsigned int left = o.monitor_rounds - s.by_events;

            j.rounds = j.rounds ? std::min(j.rounds, left) : left;
        }

        // The confirmer by shared pointer, so it outlives a worker
        // that is still inside wait() whatever order teardown runs in.
        std::shared_ptr<confirmer> asks = confirm;

        worker->start([j, asks](sys::relay<event>& r) {
            work(r, j, *asks);
        });

        began = std::chrono::steady_clock::now();

        s.working = true;
        s.failed = false;
        s.streaming = false;
        s.cancelling = false;
        s.elapsed = 0;
        s.running.clear();

        // A new request has said nothing yet: the last one's
        // progress would be a stale number on the status line.
        s.prefill_done = s.prefill_total = 0;
    };

    // **A long conversation is put together first** (#600), where its oldest
    // prompts would be left out for this one.
    const auto send = [&](const std::string& text, bool woken = false) {
        std::size_t forgotten = 0, cost = 0;

        if(o.compact && !s.tried && s.conversation.size() > 2)
            jcode::fit(s.conversation, std::size_t(double(o.context / 2) / s.density), forgotten, cost);

        if(!forgotten) { s.tried = false; go(text, woken); return; }

        s.after = text;
        s.after_event = woken;
        s.tried = true;

        go(jcode::ask_for_note(), woken, true);
    };

    // In front of what is being typed, which is no part of it yet.
    const auto put_back = [](const std::string& text, std::string& prompt, std::size_t& caret) {
        prompt = text + (prompt.empty() ? "" : "\n" + prompt);
        caret = prompt.size();
    };

    // **What waits is given back and not sent** (#679) where the reply that it
    // was about has been stopped, or came to nothing.
    const auto give_back = [&](std::string& prompt, std::size_t& caret) {
        std::string all;

        for(const std::string& l : s.queued->take()) all += (all.empty() ? "" : "\n") + l;

        if(!all.empty()) put_back(all, prompt, caret);
    };

    // What somebody typed, once nothing is in the way of it.
    const auto submit = [&](const std::string& text) {
        // **A model that may write and may build can write a program and run
        // it**, which is more than either says, so the two together are asked
        // about, once, before the first prompt that has them both (#519).
        if(s.unattended || o.unattended || !can_run_its_own(o, s)) { send(text); return; }

        s.held = text;
        s.lasting = false;
        s.question = *o.leave == jlib::apps::rules::leave::automatic
            ? "with auto a model can write code and run it, in the sandbox, without asking you. Go on?"
            : "with --yes and the build on, a model can write code and run it "
              "without asking you. Go on?";

        ui::flush();
    };

    // What came of that: the conversation is the note and the last of it.
    const auto compacted = [&](std::string& prompt, std::size_t& caret) {
        s.compacting = false;

        if(!s.note.empty()) {
            const std::string was = s.session.id;

            std::vector<std::vector<ai::message> > next{ jcode::noted(s.note) };
            std::size_t forgotten = 0, cost = 0;

            // The last two, word for word, if they are not long.
            const std::size_t from = s.conversation.size() > 2 ? s.conversation.size() - 2 : 1;
            const std::vector<std::vector<ai::message> > last(s.conversation.begin() + std::ptrdiff_t(from), s.conversation.end());

            jcode::fit(last, std::size_t(double(o.context / 8) / s.density), forgotten, cost);
            next.insert(next.end(), last.begin() + std::ptrdiff_t(forgotten), last.end());

            t.add(kind::note, "it goes on from that note" +
                              (next.size() > 1 ? " and the last " + std::string(next.size() == 2 ? "prompt" : "two prompts") + ", word for word" : std::string()) +
                              (was.empty() ? std::string() : "; all of it is saved as " + was + ", for --resume"));

            s.conversation = next;

            // A session of its own, so that the one before stays as it was.
            s.session = session::saved();
            s.full_said = false;
        }
        else t.add(kind::note, "the conversation is as it was");

        s.note.clear();

        const std::string text = s.after;
        const bool woken = s.after_event, stopped = s.cancelling;

        s.after.clear();
        s.after_event = false;

        if(text.empty()) { s.tried = false; return; }

        // Escape was for what it was about to do as well, and what somebody
        // typed is theirs.
        if(stopped) {
            s.tried = false;

            if(!woken) put_back(text, prompt, caret);

            return;
        }

        send(text, woken);
    };

    std::string prompt;
    std::size_t caret = 0;

    // What Ctrl-W, Ctrl-K and Ctrl-U took, for Ctrl-Y to put back (#525),
    // and whether the last key was one of them.
    std::string deleted;
    bool deleting = false;

    // What Tab last said there was to choose from for, so that it is not said
    // again.
    std::string offered_for;

    // A resumed session's prompts are what was sent in it.
    input_history history;

    for(const std::vector<ai::message>& asked : s.conversation) {
        if(std::vector<std::string> none; !asked.empty() && !jcode::is_noted(asked[0].content) && !jlib::apps::monitor::made(asked[0].content, none)) history.sent(jlib::apps::skill::title(asked[0].content));

        for(const ai::message& m : asked)
            if(std::string typed; m.role == "user" && jcode::is_meanwhile(m.content, typed)) history.sent(typed);
    }

    // What waited when that one ended is not sent by itself: it was about a reply
    // that nobody has seen the end of.
    if(!s.session.waiting.empty()) {
        for(const std::string& l : s.session.waiting) s.queued->put(l);

        give_back(prompt, caret);
        t.add(kind::note, "what you had sent and the model had not been told is in the prompt again");
    }

    sc.draw(t, s, prompt, caret);

    for(;;) {
        if(g_interrupted) break;

        // The model list: drained like the worker, with pump()'s ordering --
        // take, and once done, take again -- and then gone.
        if(probe) {
            bool moved = false;

            for(const event& e : probe->take()) { absorb(e, s, t); moved = true; }

            if(probe->done()) {
                for(const event& e : probe->take()) absorb(e, s, t);

                probe->join();
                probe.reset();

                moved = true;
            }

            if(moved) sc.draw(t, s, prompt, caret);
        }

        // Another model has none of it, nor has a conversation that is over.
        if(warming && (s.model != warm_for || s.conversation.size() != warm_with)) warming.reset();

        if(!worker && !s.next_begins.empty()) {
            jlib::apps::warm::plan p;

            p.url = o.url + "/messages";
            p.send = sent_with(o.key, o.headers, true);
            p.send.add("Content-Type", "application/json");
            p.body = s.next_begins;
            p.last = s.next_since;
            p.every = std::chrono::seconds(o.warm_every);
            p.most = o.warm * 60 / o.warm_every;
            p.adds = true;

            s.next_begins.clear();
            warm_for = s.model;
            warm_with = s.conversation.size();

            const auto known = o.prices.find(s.model);
            const bool priced = known != o.prices.end();
            const price costs = priced ? known->second : price();

            if(p.most) warming.reset(new jlib::apps::warm::keeper(p, [kept, priced, costs](const jlib::apps::warm::came& c) {
                event e;

                e.n = news::warmed;
                e.text = c.failed;
                e.priced = priced;
                e.cost = costs.of(c.fresh + c.written + c.read, 0, c.written, c.read);

                kept->emit(e);
            }));
        }

        {
            bool moved = false;

            for(const event& e : kept->take()) { absorb(e, s, t); moved = true; }

            if(moved) sc.draw(t, s, prompt, caret);
        }

        // A fresh list, asked for by `/model`; never two at once.
        if(s.want_list && !probe) {
            s.want_list = false;

            probe.reset(new sys::relay<event>());

            const listing_request ask = ask_for_models(o.url, o.key, o.headers, native(o));

            probe_cut = ask.cut;
            probe->start([ask](sys::relay<event>& r) { list_models(r, ask, 5.0); });
        }

        // **Drained before a key is read, not after.** What the worker said
        // has to reach the screen whether or not anybody is typing, and
        // waiting for a key is what gives this loop its pulse -- see
        // ui::key().
        if(worker) {
            bool moved = false;

            for(const event& e : worker->take()) {
                absorb(e, s, t);
                moved = true;

                if(e.n == news::so_far && !worker->done()) keep(store.get(), o, s, t);
            }

            // **The clock is its own reason to repaint.** Everything else
            // here draws because something arrived, and during prefill
            // nothing does -- which is the one stretch where the user most
            // needs to see that the program is alive. A second is the unit
            // shown, so a second is how often this can matter.
            const long now = std::chrono::duration_cast<std::chrono::seconds>(
                std::chrono::steady_clock::now() - began).count();

            if(now != s.elapsed) { s.elapsed = now; moved = true; }

            if(!s.running.empty()) {
                const long one = std::chrono::duration_cast<std::chrono::seconds>(std::chrono::steady_clock::now() - s.running_since).count();

                if(one != s.running_for) { s.running_for = one; moved = true; }
            }

            if(worker->done()) {
                // **take() and done() are two facts about a thread that is
                // still running, and the order they are read in decides what
                // gets lost.** finish() runs after every emit, so one further
                // take after seeing done sees everything; asking done() first
                // and taking once drops whatever was emitted while the loop
                // was busy with the previous batch. That is sys::pump's
                // reasoning, and this loop is the same shape without the
                // reactor.
                for(const event& e : worker->take()) absorb(e, s, t);

                const std::string why = worker->why();

                if(!why.empty()) t.add(kind::note, "it failed: " + why);

                worker->join();
                worker.reset();

                s.working = false;

                // For /stats. Taken from the clock the status line already
                // keeps, so the two cannot disagree about how long it took.
                s.last_elapsed = std::chrono::duration_cast<std::chrono::seconds>(
                    std::chrono::steady_clock::now() - began).count();
                s.total_elapsed += s.last_elapsed;
                s.requests++;

                if(s.compacting) s.rounds_used = 1;
                if(s.of_event) s.by_events += std::max(1u, s.rounds_used);
                s.streaming = false;

                // The last entry is finished whether or not the stream said
                // so: a cancelled reply has no [DONE] and must not have the
                // next one appended to it.
                t.seal();

                // A worker that ended cannot be waiting on an answer, so any
                // question still showing is stale -- and would swallow the
                // next y or n typed.
                s.question.clear();

                confirm.reset();

                // What there is of it is in the conversation by now, or was not
                // worth keeping.
                s.on_its_way.clear();

                keep(store.get(), o, s, t);

                // Well before it is in the way (#600).
                if(s.compacting) {}
                else if(s.context_used >= s.budget - s.budget / 4) {
                    if(!s.full_said)
                        t.add(kind::note, "this conversation has come to " + jlib::apps::juanaco::grouped(s.context_used) + " of the " + jlib::apps::juanaco::grouped(s.budget) +
                                          " tokens that `context` allows. " + (o.compact ? "It is put together in a note when room is needed, or by /compact now"
                                                                                             : "The oldest prompts are left out as room is needed; /compact puts it together in a note") + ", and /new begins afresh");

                    s.full_said = true;
                }
                else s.full_said = false;

                // Stopped is another matter: what waited then was given back at
                // once, and what waits now was sent after it.
                if((s.failed || !why.empty()) && !s.cancelling) give_back(prompt, caret);

                if(s.compacting) {
                    compacted(prompt, caret);
                    keep(store.get(), o, s, t);
                }

                if(!worker) s.cancelling = false;

                moved = true;
            }

            if(moved) sc.draw(t, s, prompt, caret);
        }

        // **What was sent meanwhile, and there was no further round for** (#679):
        // the next prompt, all of it. Before what a monitor says.
        if(!worker && s.question.empty() && s.held.empty())
            if(const std::string text = together(s.queued->take()); !text.empty()) {
                submit(text);
                sc.draw(t, s, prompt, caret);
            }

        // **What the monitors say** (#591): shown when no reply is coming, and a
        // model is woken when nothing at all is going on. That somebody has
        // something in the prompt is going on: a question that came of an event
        // would take the next key that they press.
        if(s.monitors) {
            for(const std::string& l : s.monitors->look()) s.overheard.push_back(l);

            const std::size_t before = s.waiting;

            s.waiting = s.monitors->waiting();

            bool moved = s.waiting != before;

            if(!worker && !s.overheard.empty()) {
                for(const std::string& l : s.overheard) t.add(kind::note, l);

                s.overheard.clear();
                moved = true;
            }

            if(!worker && s.question.empty() && s.held.empty() && s.monitors->ready()) {
                const std::string why = s.by_events >= o.monitor_rounds
                    ? "they have had " + std::to_string(s.by_events) + " rounds since somebody typed"
                    : !s.unattended && !o.unattended && can_run_its_own(o, s)
                        ? "whether a model may do things with nobody asked is asked at the first prompt, and there was none yet"
                        : std::string();

                if(!why.empty()) {
                    // Once, and not each time that this is looked at.
                    if(why != s.held_back) { t.add(kind::note, "what the monitors say waits until you type something: " + why); moved = true; }

                    s.held_back = why;
                }
                else if(prompt.empty()) {
                    const std::string text = s.monitors->take();

                    s.waiting = 0;
                    send(text, true);
                    moved = true;
                }
            }

            if(moved) sc.draw(t, s, prompt, caret);
        }

        const int c = sc.key();

        if(c == ui::RESIZE) { sc.layout(); sc.draw(t, s, prompt, caret); continue; }

        if(c == ui::NONE) continue;

        // **How much is done without asking** (#570), and at once: the worker
        // has the same one, and looks at it before each question. One that is
        // up already is still to be answered.
        if(c == ui::BACK_TAB) {
            using jlib::apps::rules::leave;

            const leave next = *o.leave == leave::ask ? leave::edits
                             : *o.leave == leave::edits ? leave::automatic : leave::ask;

            *o.leave = next;

            // By hand is an answer to whether it may write code and run it.
            if(next == leave::automatic) {
                s.unattended = true;

                if(!s.bypass && (!o.box.on || !jlib::apps::sandbox::missing().empty()))
                    t.add(kind::note, "auto is for edits here: with no sandbox, commands are asked about all the same");
            }

            sc.draw(t, s, prompt, caret);

            continue;
        }

        // **All of a paste goes into the prompt, and none of it is a key**
        // (#569): its line breaks were taken for Enter, and a `y` in one would
        // have been the answer to a question. While there is one it goes into
        // the prompt that is waiting behind it.
        if(c == ui::PASTE) {
            prompt.insert(caret, sc.pasted());
            caret += sc.pasted().size();
            deleting = false;

            if(s.question.empty()) sc.follow();

            sc.draw(t, s, prompt, caret);

            continue;
        }

        // Deleting twice running is one deletion to Ctrl-Y, and any other key
        // comes between.
        const bool again = deleting;

        deleting = false;

        // **Reading back** (#512), and before the question below, which may
        // be about something a page up. Ctrl-B and Ctrl-F are less's, and
        // there because a Page key may not be: a laptop has it under fn, and
        // a terminal may keep it, or its shifted one, for itself.
        if(c == ui::PAGE_BACK || c == 2) {
            sc.page(t, -1);
            sc.draw(t, s, prompt, caret);
            continue;
        }

        if(c == ui::PAGE_ON || c == 6) {
            sc.page(t, 1);
            sc.draw(t, s, prompt, caret);
            continue;
        }

        if(c == ui::WHEEL_UP || c == ui::WHEEL_DOWN) {
            sc.scroll_by(t, sc.turned(c));
            sc.draw(t, s, prompt, caret);
            continue;
        }

        if(c == ui::END) {
            sc.follow();
            sc.draw(t, s, prompt, caret);
            continue;
        }

        // **While a question is up it owns the keyboard.** A `y` meant for
        // the dialog must not land in the prompt, and a letter meant for the
        // prompt must not answer the dialog -- so nothing else is read until
        // it is answered. Resize was handled above, and Ctrl-C arrives as a
        // signal rather than a key, so neither is trapped here.
        if(!s.question.empty() && (confirm || !s.held.empty() || s.undoing)) {
            jcode::consent said;
            const char* word = 0;

            if(c == 'y' || c == 'Y')      { said = jcode::consent::yes;  word = "yes"; }
            else if((c == 'a' || c == 'A') && s.lasting)
                                          { said = jcode::consent::always; word = "yes, all session"; }
            else if(c == 'n' || c == 'N') { said = jcode::consent::no;   word = "no"; }
            else if(c == 27)              { said = jcode::consent::stop; word = "stop"; }
            else continue;

            // On the record, because the transcript is the only account of
            // what was agreed to -- "written" says what happened, not that
            // somebody said yes to it.
            t.add(kind::edit, "asked: " + s.question + " " + word);

            s.question.clear();

            if(s.undoing) {
                if(said == jcode::consent::yes) go_back(s, t, s.undoing);

                s.undoing = 0;

                keep(store.get(), o, s, t);

                ui::flush();
                sc.draw(t, s, prompt, caret);

                continue;
            }

            // **The question before a prompt goes** (#519), which no worker
            // is waiting for: the prompt is.
            if(!s.held.empty()) {
                const std::string text = s.held;

                s.held.clear();

                // Not sent, and back where it was typed.
                if(said == jcode::consent::stop) put_back(text, prompt, caret);
                else {
                    s.unattended = true;

                    if(said == jcode::consent::no) {
                        *o.leave = jlib::apps::rules::leave::ask;

                        t.add(kind::note, "every write is asked about first, then");
                    }

                    send(text);
                }

                ui::flush();

                sc.draw(t, s, prompt, caret);

                continue;
            }

            if(said == jcode::consent::stop) {
                // Stop, and stop the work too: a person who has seen enough
                // of the edits has seen enough of the attempt. Without this,
                // an edit agreed to before the Escape would be built and the
                // loop would go round again on its own.
                confirm->abandon();

                if(worker) stop();

                s.cancelling = true;
                give_back(prompt, caret);
            }
            else confirm->answer(said);

            // **Discard what was typed ahead**, so a `y` pressed twice is not
            // the answer to a question the second press never saw. Paired
            // with the flushinp() when a question appears; see absorb().
            ui::flush();

            sc.draw(t, s, prompt, caret);

            continue;
        }

        // Ctrl-D on an empty prompt leaves, which is what a shell does.
        if(c == 4 && prompt.empty()) break;

        // **Tab** (#541): as much of a command as is certain, and then what there
        // is to choose from, once. In anything else it is no key.
        if(c == '\t') {
            if(prompt.empty() || !is_command(prompt)) continue;

            const completion made = complete(prompt, caret, choices(o, s));

            if(made.text != prompt || made.caret != caret) {
                prompt = made.text;
                caret = made.caret;
            }
            else if(prompt + '\n' + std::to_string(caret) != offered_for) {
                std::string all;

                for(std::size_t i = 0; i < made.choices.size() && i < 60; i++) all += (i ? "  " : "") + made.choices[i];

                if(made.choices.size() > 60) all += "  and " + std::to_string(made.choices.size() - 60) + " more";

                if(all.empty() && prompt.compare(0, 7, "/model ") == 0 && !s.listed) all = "the list of models has not come yet";

                if(!all.empty()) {
                    t.add(kind::note, all);
                    sc.follow();
                }

                offered_for = prompt + '\n' + std::to_string(caret);
            }

            sc.draw(t, s, prompt, caret);

            continue;
        }

        // Return only. '\n' is Ctrl-J and is handled below; see nonl() above
        // for why they are now different keys.
        if(c == '\r' || c == ui::ENTER) {
            if(prompt.empty()) { sc.draw(t, s, prompt, caret); continue; }

            // Whatever this is, what comes of it is at the end.
            sc.follow();

            const std::string line = prompt;

            // Somebody is there.
            s.by_events = 0;
            s.held_back.clear();

            history.sent(line);

            prompt.clear();
            caret = 0;

            // **While a request is in flight it waits** (#679), for the model's
            // next round, or for the end if there is none. Sent at once, it would
            // be a second conversation beside one that has not finished. Slash
            // commands still work: they are local, and the job was copied when it
            // went out, so a `/mode` now takes effect on the next request rather
            // than halfway through this one.
            if(worker && !is_command(line)) {
                s.queued->put(line);

                keep(store.get(), o, s, t);
                sc.draw(t, s, prompt, caret);

                continue;
            }

            if(is_command(line)) {
                if(!command(line, s, t, o, store.get())) break;
            }

            // What a skill was loaded with is a prompt like any other.
            if(!is_command(line) || !s.sending.empty()) {
                // `//x` was a prompt whose first character is a slash.
                const std::string text = !s.sending.empty() ? s.sending : together({ line });

                s.sending.clear();

                submit(text);
            }

            if(s.compact) {
                s.compact = false;
                go(jcode::ask_for_note(), false, true);
            }

            sc.draw(t, s, prompt, caret);

            continue;
        }

        // Shift-Enter, or Ctrl-J: a newline in the prompt rather than a submission. Enter is
        // taken, and a coding request is a paragraph.
        if(c == 10 || c == ui::NEW_LINE) {
            prompt.insert(caret, 1, '\n');
            caret++;
            sc.draw(t, s, prompt, caret);
            continue;
        }

        // **Ctrl-U clears the prompt, and here that is load-bearing rather
        // than a convenience.** A prompt can have something in it that nobody
        // has just typed: what Escape gives back, or what Up brought. With no way
        // to clear it `/quit` is appended to it, which is not a command, and
        // Ctrl-C was the only way out of the program.
        const auto take = [&](std::size_t from, std::size_t to) {
            const std::string piece = prompt.substr(from, to - from);

            // In the order it was in, whichever way it was taken.
            deleted = !again ? piece : from < caret ? piece + deleted : deleted + piece;
            deleting = true;

            prompt.erase(from, to - from);
            caret = from;

            sc.draw(t, s, prompt, caret);
        };

        if(c == 21) {
            if(!prompt.empty()) take(0, prompt.size());

            continue;
        }

        // Ctrl-W. A terminal that says Option was held with Backspace gets it
        // too; Apple's sends a plain Backspace.
        if(c == 23 || c == ui::WORD_RUBOUT) {
            if(caret) take(rubout_left(prompt, caret), caret);

            continue;
        }

        // Ctrl-K, which at the end of a line takes the end of the line.
        if(c == 11) {
            const std::size_t end = line_end(prompt, caret);

            if(caret < prompt.size()) take(caret, end == caret ? end + 1 : end);

            continue;
        }

        // Ctrl-Y.
        if(c == 25) {
            prompt.insert(caret, deleted);
            caret += deleted.size();

            sc.draw(t, s, prompt, caret);

            continue;
        }

        // Delete, and Ctrl-D with something typed: the character at the caret,
        // all the bytes of it.
        if(c == ui::DELETE || c == 4) {
            if(caret < prompt.size())
                prompt.erase(caret, head(prompt.substr(caret), 1).size());

            sc.draw(t, s, prompt, caret);

            continue;
        }

        if(c == ui::WORD_LEFT || c == ui::WORD_RIGHT || c == 1 || c == ui::HOME || c == 5) {
            caret = c == ui::WORD_LEFT  ? word_left(prompt, caret)
                  : c == ui::WORD_RIGHT ? word_right(prompt, caret)
                  : c == 5              ? line_end(prompt, caret)
                                        : line_start(prompt, caret);

            sc.draw(t, s, prompt, caret);

            continue;
        }

        if(c == ui::BACKSPACE || c == 127 || c == 8) {
            if(caret) {
                // Back over a whole character, not a byte: a continuation
                // byte is 10xxxxxx, so step until the lead byte.
                std::size_t at = caret - 1;

                while(at > 0 && (prompt[at] & 0xc0) == 0x80) at--;

                prompt.erase(at, caret - at);
                caret = at;
            }

            sc.draw(t, s, prompt, caret);

            continue;
        }

        // **Up and Down move within a prompt of several rows first** (#514),
        // and go to what was sent before only from its first row or past its
        // last, or a paragraph could not be edited without losing the place.
        if(c == ui::UP || c == ui::DOWN) {
            const bool up = c == ui::UP;

            // The last that waits, to be changed or not sent (#679). It is the
            // last of what was sent too, and the next Up is for the one before.
            if(std::string line; up && prompt.empty() && s.queued->take_back(line)) {
                if(!history.back(prompt) || prompt != line) prompt = line;

                caret = prompt.size();

                keep(store.get(), o, s, t);
                sc.draw(t, s, prompt, caret);

                continue;
            }

            if(!sc.move_row(prompt, caret, up) &&
               (up ? history.back(prompt) : history.forward(prompt)))
                caret = prompt.size();

            sc.draw(t, s, prompt, caret);

            continue;
        }

        if(c == ui::LEFT)  { if(caret) { std::size_t at = caret - 1; while(at > 0 && (prompt[at] & 0xc0) == 0x80) at--; caret = at; } sc.draw(t, s, prompt, caret); continue; }
        if(c == ui::RIGHT) { if(caret < prompt.size()) { std::size_t at = caret + 1; while(at < prompt.size() && (prompt[at] & 0xc0) == 0x80) at++; caret = at; } sc.draw(t, s, prompt, caret); continue; }

        // **Escape stops the reply without ending the conversation**, which
        // is jalpaca's rule and the right one: the turns so far are still
        // the context for the next prompt, and a key that threw them away
        // would make a mis-hit expensive.
        //
        // It lands wherever the request has got to (#556), the silence before the
        // first token as well: the connection is ended from here.
        if(c == 27) {
            if(worker && !s.cancelling) {
                stop();

                s.cancelling = true;

                // **No note here**: a reply may be in the middle of a line, and one
                // would cut it in two. The status line says `cancelling`, and the
                // worker says `cancelled` when it has stopped, which is at once.

                // What was sent to be told to it may not be meant any more.
                give_back(prompt, caret);

                sc.draw(t, s, prompt, caret);
            }

            continue;
        }

        if(c >= 32 && c < 256) {
            prompt.insert(caret, 1, char(c));
            caret++;
            sc.draw(t, s, prompt, caret);
        }
    }

    // Before anything below can decide not to wait: the prompt in flight is
    // lost, and what was chosen since the last one is not.
    keep(store.get(), o, s, t);

    if(!s.session.id.empty() && !s.unsaved)
        bye.text = "juanaco: --resume " + s.session.id + " goes on from here\n";

    // **Leaving with a request still in flight.**
    //
    // Asked to stop, and with its connection ended (#556), a worker comes back
    // in a moment: one that was writing a file or running a build as well. What
    // may not is the looking up of a name, which nothing ends. So it is waited
    // for, for two seconds, and then no more: relay's destructor joins, and
    // would hold the shell with nothing on the screen to say why.
    //
    // **What this does not promise.** jcode::apply truncates and writes
    // directly rather than renaming a temporary over the target, so a worker
    // killed in the middle of one leaves a short file. The window is a single
    // ofstream wide, and two seconds is a great deal longer than it -- but it
    // is a window, and closing it means atomic replacement inside apply(),
    // which is the library's to do and not this exit path's.
    //
    // The model list goes first, in the same way.
    if(probe) { probe->stop(); probe_cut->cut(); }

    warming.reset();

    if(worker) {
        // **Abandon first.** A worker blocked on a write question would
        // otherwise sit out the whole grace below and be `_Exit`ed past --
        // the wrong way to leave something that was only waiting for an
        // answer it could be given. Abandoned, it writes nothing more,
        // finishes, and is joined.
        if(confirm) confirm->abandon();

        stop();

        for(int i = 0; i < 20 && !worker->done(); i++) ::usleep(100 * 1000);

        if(!worker->done()) {
            // The terminal first, so the message lands on one that can show
            // it, and because _Exit runs no destructor to give it back.
            sc.leave();

            // No destructor will.
            s.monitors.reset();

            std::cerr << "juanaco: left with a request still in flight; "
                      << "not waiting for it\n";

            std::cout << bye.text << std::flush;

            std::_Exit(0);
        }
    }

    return 0;
}
