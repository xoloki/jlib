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
 */

#include <jlib/apps/jcode.hh>
#include <jlib/apps/markup.hh>
#include <jlib/apps/session.hh>

#include <jlib/ai/openai.hh>
#include <jlib/net/http.hh>
#include <jlib/sys/relay.hh>
#include <jlib/sys/sys.hh>
#include <jlib/util/URL.hh>
#include <jlib/util/utf8.hh>

// **Last, and that is not tidiness.** <ncurses.h> defines `timeout`, `erase`,
// `move`, `refresh` and a dozen more as macros, so a jlib header included
// after it gets its own identifiers rewritten.
#include <ncurses.h>

#include <algorithm>
#include <cctype>
#include <cerrno>
#include <chrono>
#include <clocale>
#include <condition_variable>
#include <deque>
#include <csignal>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <iostream>
#include <memory>
#include <mutex>
#include <sstream>
#include <string>
#include <vector>

#include <sys/stat.h>
#include <termios.h>
#include <unistd.h>

namespace ai = jlib::ai;
namespace oa = jlib::ai::openai;
namespace http = jlib::net::http;
namespace jcode = jlib::apps::jcode;
namespace markup = jlib::apps::markup;
namespace session = jlib::apps::session;
namespace sys = jlib::sys;
namespace util = jlib::util;

namespace {

/**
 * The first `chars` characters of a UTF-8 string, not the first bytes.
 *
 * `util/utf8.hh` validates and decodes incrementally but does not truncate,
 * and truncating is what a fixed-width pane needs. A byte starts a character
 * unless it is a continuation, which is `10xxxxxx` -- so counting lead bytes
 * counts characters, and cutting on one cannot split a character in half.
 *
 * Characters, not columns: a CJK character occupies two cells and this counts
 * it as one, so a line of them wraps late. Correcting that needs `wcwidth`
 * and a decode per character, and the narrow version is enough until
 * something in the transcript is wide enough to care.
 */
static std::string head(const std::string& s, std::size_t chars) {
    std::size_t i = 0;
    std::size_t n = 0;

    while(i < s.size() && n < chars) {
        i++;

        while(i < s.size() && (s[i] & 0xc0) == 0x80) i++;

        n++;
    }

    return s.substr(0, i);
}

/** How many characters, for the caret. */
static std::size_t chars_in(const std::string& s, std::size_t upto) {
    std::size_t n = 0;

    for(std::size_t i = 0; i < upto && i < s.size(); i++)
        if((s[i] & 0xc0) != 0x80) n++;

    return n;
}

/** What a transcript entry is, which decides how it is drawn. */
enum class kind {
    you,        ///< what was typed
    model,      ///< what came back
    tool,       ///< a tool call the model asked for
    build,      ///< output from the build
    edit,       ///< an edit applied, refused or left alone
    note        ///< juanaco talking about itself
};

struct entry {
    kind k = kind::note;
    std::string text;
};

/**
 * The conversation, as text rather than as pixels.
 *
 * Rendering happens in `screen`, from this. Keeping both would be two places
 * to be wrong about what was said.
 */
class transcript {
public:
    /** A finished line.  Closes whatever extend() had open. */
    void add(kind k, const std::string& text) {
        entry e;

        e.k = k;
        e.text = text;

        m_entries.push_back(e);

        m_open = false;
    }

    /**
     * Append to the entry being streamed, starting one if there is none.
     *
     * **Why a reply is one entry and not one per token.** The transcript is
     * re-wrapped from text on every draw, so a reply arriving in fragments
     * has to accumulate into a single string or the wrapping is wrong --
     * sixty entries of four characters each wrap to sixty rows. Appending
     * also means a resize mid-reply re-flows what has arrived so far, which
     * is the whole reason the transcript is text (#446).
     */
    void extend(kind k, const std::string& text) {
        if(m_open && !m_entries.empty() && m_entries.back().k == k) {
            m_entries.back().text += text;

            return;
        }

        add(k, text);

        m_open = true;
    }

    /**
     * Nothing more will be appended to the last entry.
     *
     * Needed because two replies in a row -- two rounds of a tool loop --
     * would otherwise run together into one entry, there being no other
     * event between them.
     */
    void seal() { m_open = false; }

    const std::vector<entry>& entries() const { return m_entries; }

private:
    std::vector<entry> m_entries;

    /** Whether the last entry is still being written to. */
    bool m_open = false;
};

/** What the top line says, and what `/mode` changes. */
struct state {
    /**
     * What the top line says: the prompt being worked on, or the last one
     * that was. `--task` puts something else there and it stays (`titled`).
     */
    std::string task = "(no task yet)";
    bool titled = false;

    /**
     * The model chosen, or empty for whatever the server picks.
     *
     * **This is what the next request asks for**, which it was not until
     * #450: `/model NAME` set a field the header drew from, and every
     * request was built from the command line's `--model` -- so choosing a
     * model changed the top line and nothing else, since phase 2. compose()
     * reads this now.
     */
    std::string model;

    /** What the server lists, and the most context each takes (#450). */
    std::vector<oa::listing> offered;

    /** Whether `offered` came back from the server at all. */
    bool listed = false;

    /** Why it did not, when it did not. */
    std::string list_error;

    /** Set by `/model` to ask main() for a fresh list; see list_models(). */
    bool want_list = false;

    std::string model_name() const {
        return model.empty() ? std::string("(server's default)") : model;
    }

    /**
     * The most context the model in use takes; 0 when that is not known.
     *
     * **Not guessed for the server's default when several are offered.**
     * jserve uses the first it was given, but nothing in the protocol says
     * so, and a ceiling taken from the wrong model is worse than "?" -- it is
     * the number #437's warning would be read against.
     */
    unsigned int ceiling() const {
        if(model.empty())
            return offered.size() == 1 ? offered[0].context : 0;

        for(const oa::listing& l : offered)
            if(l.id == model) return l.context;

        return 0;
    }

    /**
     * Which shape to ask the model to answer in.
     *
     * **`hunks`, measured** (#480), and back to where it started. With the
     * build loop on, tools/edit-formats found hunks 9 of 10 correct in under
     * two minutes a case and whole files six to ten minutes a case, which
     * `/mode build on` multiplies by its retries. It matches jcode's default,
     * which changed in the same branch. `/mode whole` is a command away.
     *
     * **In between it was `whole`, as a workaround.** #447 pointed juanaco at
     * a real jserve, and the `hunks` default failed on the first trivial
     * edit: Qwen2.5-Coder-7B answered with `path/to/hello.cc` -- the prompt's
     * own example prefix pasted back -- and the edit was refused, because
     * `hunks_in` took the line before the marker raw and cleaned nothing.
     * #457 ran those names through `clean()`, and #465 made the prompt show
     * the real file, which left the choice to be measured rather than made
     * on the way past; #348 is why both formats exist.
     */
    jcode::format edits = jcode::format::hunks;

    bool build = false;
    unsigned int rounds = 8;
    unsigned int attempts = 3;

    // Counters for /stats and the status line, totalled across every
    // exchange of the session. Zero until something has been sent, which is
    // a different fact from zero because nothing was counted -- see /stats,
    // which says which it is.
    unsigned long long tokens_in = 0;
    unsigned long long tokens_out = 0;

    /** What the last exchange occupied: its prompt and its reply. */
    unsigned int context_used = 0;

    /** Whether any exchange has reported its usage. */
    bool counted = false;

    /** The budget lay_out() fits files into; `--context`, not the ceiling. */
    unsigned int budget = 8192;

    /**
     * The files offered now: the command line's, then whatever `/add` and
     * `/drop` made of them (#494). A request is laid out from this as it was
     * when the request was sent.
     */
    std::vector<std::string> names;

    // The last request's layout, for /files: what went in, what was left out
    // and why, and what the estimator made of it.
    std::vector<std::string> sent;
    std::vector<std::string> dropped;
    std::string instructed;   ///< the instructions' name, if they went (#492)
    std::size_t estimate = 0;
    bool laid_out = false;

    /**
     * Every earlier prompt of this conversation, oldest first, each as
     * jcode::remember() left it (#461). Owned by the UI thread, like the rest
     * of `state`; a job takes a copy, and the turns it adds come back as
     * news::remember. `/new` empties it.
     */
    std::vector<std::vector<ai::message> > conversation;

    /**
     * This session as it was last saved or loaded (#503), and with no id
     * until it has been. `/new` empties it, so that what comes next is saved
     * as a session of its own and this one stays as it was.
     */
    session::saved session;

    /** Whether the last save failed, so that it is said once and not after
     *  every prompt. */
    bool unsaved = false;

    // What the last request carried of it, for /files.
    std::size_t carried = 0;
    std::size_t forgotten = 0;
    std::size_t carried_cost = 0;

    // The last request's consumption, for /stats, against `rounds` and
    // `attempts` above, which are the bounds.
    unsigned int rounds_used = 0;
    unsigned int attempts_used = 0;

    // Seconds, for /stats: the last request, and every request together.
    long last_elapsed = 0;
    long total_elapsed = 0;
    unsigned int requests = 0;

    /** Whether a request is in flight.  Owned by the UI thread. */
    bool working = false;

    /**
     * Whether anything has come back yet for the request in flight.
     *
     * **Not "whether the server is prefilling", which this side cannot
     * guess.** #451 measured 30.13 seconds between a 4096-token request and
     * its first token, about 93% of the whole wait, and from here that is
     * indistinguishable from a server that has died. So the status line says
     * `waiting` unless the server says how far it has got -- jserve does,
     * since #451, and then it is `reading N of M`; see prefill_done. Never a
     * guess dressed as a fact.
     */
    bool streaming = false;

    /**
     * How far the server says prefill has got (#451), when it says: jserve
     * sends `: prefill DONE TOTAL` between chunks, and that turns `waiting`
     * into something true -- `reading 2048 of 4096`. Zero `total` when
     * nothing has been said, which is every server but jserve and every
     * prompt too short to be chunked.
     */
    std::size_t prefill_done = 0;
    std::size_t prefill_total = 0;

    /** Seconds the request in flight has taken, for the status line. */
    long elapsed = 0;

    /** Set when Escape has been pressed and the worker has not stopped yet. */
    bool cancelling = false;

    /**
     * The write question on screen, or empty when there is none.
     *
     * **Held here, in what draw() draws from, and that is the resize
     * guarantee.** A dialog painted once and then left to the terminal would
     * be erased by the first KEY_RESIZE, which repaints from state; the
     * worker would still be blocked waiting for an answer to a question
     * nobody can see any more. Kept in state, it is redrawn with everything
     * else.
     */
    std::string question;

    std::string mode_name() const {
        return edits == jcode::format::whole ? "whole" : "hunks";
    }
};

// ------------------------------------------------------------- the worker

/**
 * What the program was started with, as opposed to what was typed into it.
 *
 * The split from `state` is the split between a flag and a command: a URL is
 * decided once, and the edit format is something `/mode` changes between one
 * request and the next.
 */
struct options {
    std::string url = "http://127.0.0.1:8080/v1";
    std::string model;
    std::string root = ".";

    /**
     * The context to lay out against, in tokens.
     *
     * **Told, not asked**, for the reason jcode's own options record: nothing
     * in the OpenAI protocol says how big a model's context is, and
     * `/v1/models` answers names.
     */
    std::size_t context = 8192;

    unsigned int tokens = 0;        ///< max_tokens; 0 leaves it to the server

    /**
     * Seconds to wait for a reply.  Ten minutes, not thirty seconds.
     *
     * jcode measured this: the first request against a freshly loaded 7B
     * model failed at 30.050 seconds -- `net::http`'s default, to the
     * millisecond -- because a cold model compiles its kernels before it
     * answers. **An inference server is quiet precisely while it is
     * working**, so the usual HTTP reasoning is inverted here.
     *
     * It is also why the worker exists at all. A UI that blocked for this
     * long would be indistinguishable from one that had crashed.
     */
    double timeout = 600;

    /** The build command, split on whitespace.  Empty means none at all. */
    std::string build;

    /**
     * Whether to ask for the reply as it is written.
     *
     * On, because the whole of phase 4 is that a coding reply is long enough
     * that watching it arrive is the difference between a harness and a
     * wait. `--no-stream` keeps the other path reachable, which matters
     * because it is the only one the protocol gives a usage block to -- see
     * the drift line, which is blank without it.
     */
    bool stream = true;

    bool yes = false;

    /**
     * Whether to use colour, where the terminal has it (#507). `NO_COLOR` is
     * the default's to obey and a setting's to overrule, which is how
     * no-color.org asks for it.
     */
    bool color = !std::getenv("NO_COLOR") || !*std::getenv("NO_COLOR");

    /** Whether the wheel scrolls the transcript; see ui::key() for what that
     *  costs. */
    bool mouse = true;

    /** The files put in front of the model, named on the command line. */
    std::vector<std::string> names;

    /**
     * The project's instructions (#492): with none named, `AGENTS.md` and
     * then `CLAUDE.md` under the root; named, exactly that file, and named
     * empty, none at all. See find_instructions().
     */
    std::string instructions;
    bool instructions_named = false;

    /**
     * The program that prints the key (#497), split on whitespace and run
     * with no shell, once, before curses -- and the key it printed, which is
     * held here and nowhere else. See read_key() for why a command and not a
     * variable.
     */
    std::string key_command;
    std::string key;

    /** `--resume` (#503), and the id after it if there was one; without, it
     *  is the session saved last. */
    bool resume = false;
    std::string resume_id;
};

/**
 * One `name = value`, from the config file or from a flag (#489).
 *
 * **One shape for both, so there is one table and one parser.** A flag is
 * the setting of the same name with `--` in front, and a boolean flag is the
 * setting with `on` or `off`. So `--context 16k` and `context = 16k` are
 * refused by the same words, which before #489 they were not: the flag went
 * through `atoll` and became 16.
 */
struct setting {
    std::string name;
    std::string value;
    std::string where;   ///< `FILE:LINE`, or the flag, for the complaint
};

/** A whole number with nothing after it, or false. */
bool whole_number(const std::string& v, unsigned long long& n) {
    if(v.empty() || v.find_first_not_of("0123456789") != std::string::npos)
        return false;

    errno = 0;
    n = std::strtoull(v.c_str(), 0, 10);

    return errno == 0;
}

/**
 * Apply one setting, or say why not.
 *
 * Into `options` for what is decided once, and into `state` for what `/mode`
 * changes later -- the split `options` describes -- so the defaults stay
 * where they are documented rather than being copied here.
 */
std::string apply(const setting& v, options& o, state& s) {
    const std::string& n = v.name;

    unsigned long long u = 0;

    const auto number = [&](unsigned long long most) -> bool {
        return whole_number(v.value, u) && u <= most;
    };

    const auto onoff = [&](bool& b) -> std::string {
        if(v.value == "on" || v.value == "true") { b = true; return ""; }
        if(v.value == "off" || v.value == "false") { b = false; return ""; }

        return n + " is on or off, not '" + v.value + "'";
    };

    if(n == "url") { o.url = v.value; return ""; }
    if(n == "model") { o.model = v.value; return ""; }
    if(n == "build") { o.build = v.value; return ""; }

    if(n == "key-command") { o.key_command = v.value; return ""; }

    if(n == "instructions") {
        o.instructions = v.value;
        o.instructions_named = true;

        return "";
    }

    if(n == "context") {
        if(!number(0xffffffffu) || u == 0)
            return "context is a number of tokens, not '" + v.value + "'";

        o.context = std::size_t(u);

        return "";
    }

    if(n == "tokens" || n == "rounds" || n == "attempts") {
        if(!number(0xffffffffu))
            return n + " is a whole number, not '" + v.value + "'";

        (n == "tokens" ? o.tokens : n == "rounds" ? s.rounds : s.attempts) =
            unsigned(u);

        return "";
    }

    if(n == "timeout") {
        char* end = 0;

        errno = 0;

        const double d = v.value.empty() ? 0 : std::strtod(v.value.c_str(), &end);

        if(v.value.empty() || *end || errno || !(d > 0) || d > 1e9)
            return "timeout is a number of seconds, not '" + v.value + "'";

        o.timeout = d;

        return "";
    }

    if(n == "format") {
        if(v.value == "whole") { s.edits = jcode::format::whole; return ""; }
        if(v.value == "hunks") { s.edits = jcode::format::hunks; return ""; }

        return "format is whole or hunks, not '" + v.value + "'";
    }

    // `loop` is /mode build: `build` names the command, and this says
    // whether it runs between attempts.
    if(n == "loop") return onoff(s.build);
    if(n == "yes") return onoff(o.yes);
    if(n == "stream") return onoff(o.stream);
    if(n == "color") return onoff(o.color);
    if(n == "mouse") return onoff(o.mouse);

    return "no such setting: " + n;
}

/**
 * Where the config file is: `$XDG_CONFIG_HOME/juanaco/config`, or under
 * `~/.config` when that is unset, as #484 decided.
 *
 * A relative `XDG_CONFIG_HOME` is ignored, because the basedir spec says to:
 * it would mean a different file in every directory juanaco is started from.
 * Empty when there is neither that nor a `HOME`.
 */
std::string config_path() {
    const char* x = std::getenv("XDG_CONFIG_HOME");

    if(x && x[0] == '/') return std::string(x) + "/juanaco/config";

    const char* h = std::getenv("HOME");

    if(h && *h) return std::string(h) + "/.config/juanaco/config";

    return "";
}

/** A directory as the filesystem names it, or empty if there is none. */
std::string real_directory(const std::string& path) {
    char* r = ::realpath(path.c_str(), 0);

    if(!r) return "";

    const std::string out = r;

    std::free(r);

    return out;
}

/** What the file said, and which of its sections were for this project. */
struct config {
    std::string path;                      ///< empty if no file was read
    std::vector<setting> settings;         ///< in the order they apply
    std::vector<std::string> sections;     ///< as written, the ones applied
};

/**
 * Read the config file for a project rooted at `root`: the lines before the
 * first section, then each section `root` is in, least specific first, so
 * the most specific is applied last and wins.
 *
 * **A missing file is not an error**, because most people never write one.
 * A file that is there and cannot be read is, and so is a line that is not
 * `name = value`, `[directory]`, a comment or blank: the error is said with
 * its line before curses starts, which is the same reason usage errors are.
 *
 * **A section naming a directory that does not exist matches nothing.** A
 * project that moved should not stop juanaco starting anywhere else.
 *
 * Only a whole line is a comment. A `#` after a value is part of it,
 * because a build command can contain one.
 */
config read_config(const std::string& path, const std::string& root,
                   std::string& error) {
    config c;

    if(path.empty()) return c;

    // Asked of stat() rather than the stream, which promises nothing about
    // errno: missing is fine, anything else that is not a readable file is
    // not.
    struct stat st;

    if(::stat(path.c_str(), &st) != 0) {
        if(errno == ENOENT) return c;

        error = path + ": " + std::strerror(errno);

        return c;
    }

    std::ifstream in(path.c_str());

    if(S_ISDIR(st.st_mode) || !in) {
        error = path + ": " + (S_ISDIR(st.st_mode) ? "a directory, not a file"
                                                    : "cannot be read");

        return c;
    }

    c.path = path;

    const std::string here = real_directory(root.empty() ? "." : root);

    struct section {
        std::string written;
        std::size_t depth = 0;
        std::vector<setting> settings;
    };

    std::vector<setting> top;

    // A deque, so `into` survives the next section being added.
    std::deque<section> matched;

    // Where the lines being read go: the top, a matching section, or nowhere.
    std::vector<setting>* into = &top;
    std::vector<setting> ignored;

    std::string line;

    for(unsigned int number = 1; std::getline(in, line); number++) {
        const std::string where = path + ":" + std::to_string(number);

        const std::size_t first = line.find_first_not_of(" \t\r");

        if(first == std::string::npos || line[first] == '#') continue;

        const std::size_t last = line.find_last_not_of(" \t\r");

        const std::string text = line.substr(first, last - first + 1);

        if(text[0] == '[') {
            if(text.size() < 3 || text.back() != ']') {
                error = where + ": a section is [directory]";

                return c;
            }

            std::string dir = text.substr(1, text.size() - 2);

            const char* h = std::getenv("HOME");

            if(dir[0] == '~' && (dir.size() == 1 || dir[1] == '/') && h)
                dir = h + dir.substr(1);

            const std::string real = real_directory(dir);

            const bool in_it =
                !real.empty() && !here.empty() &&
                (here == real || real == "/" ||
                 here.compare(0, real.size() + 1, real + "/") == 0);

            if(in_it) {
                section sec;

                sec.written = text.substr(1, text.size() - 2);
                sec.depth = real == "/" ? 0 : real.size();

                matched.push_back(sec);

                into = &matched.back().settings;
            }
            else {
                ignored.clear();

                into = &ignored;
            }

            continue;
        }

        const std::size_t eq = text.find('=');

        if(eq == std::string::npos || eq == 0) {
            error = where + ": not name = value";

            return c;
        }

        setting v;

        v.name = text.substr(0, text.find_last_not_of(" \t", eq - 1) + 1);

        const std::size_t value = text.find_first_not_of(" \t", eq + 1);

        v.value = value == std::string::npos ? "" : text.substr(value);
        v.where = where;

        into->push_back(v);
    }

    // The order they apply in: the top, then the sections from the least
    // specific to the most. Stable, so two sections for one directory apply
    // in the order they were written.
    std::stable_sort(matched.begin(), matched.end(),
                     [](const section& a, const section& b) {
                         return a.depth < b.depth;
                     });

    c.settings = top;

    for(const section& sec : matched) {
        c.sections.push_back(sec.written);
        c.settings.insert(c.settings.end(), sec.settings.begin(),
                          sec.settings.end());
    }

    return c;
}

/**
 * One thing the worker has to say.
 *
 * ## One stream rather than a channel per sort of news
 *
 * The order *is* the information: the reply, then what it cost, then what was
 * written, is a different story from any other arrangement of those three
 * facts. Two relays would have no order between them and reconstructing one
 * at the far end means timestamps nobody wants.
 *
 * So `news` discriminates a payload rather than selecting a pipe. `say` is
 * prose and `k` decides which row it becomes; `counts` is the one event that
 * is not a line of text.
 */
enum class news {
    say,       ///< a finished line, tagged by `k`
    token,     ///< a fragment, appended to the entry being streamed
    sealed,    ///< nothing more belongs to that entry
    counts,    ///< the numbers, for the status line and /stats
    ask,       ///< a write question; the worker is now blocked on the answer
    layout,    ///< what lay_out() decided, for /files
    tally,     ///< rounds and attempts consumed, at the end of a request
    models,    ///< what the server lists, or why it would not
    remember,  ///< this prompt's turns, for the next one (#461)
    reading    ///< how far the server says prefill has got (#451)
};

struct event {
    news n = news::say;

    kind k = kind::note;
    std::string text;

    // news::counts
    unsigned long long tokens_in = 0;
    unsigned long long tokens_out = 0;
    unsigned int context_used = 0;
    bool has_usage = false;

    // news::layout
    std::vector<std::string> sent;
    std::vector<std::string> dropped;
    std::string instructed;
    std::size_t estimate = 0;
    std::size_t carried = 0;
    std::size_t forgotten = 0;
    std::size_t carried_cost = 0;

    // news::remember
    std::vector<ai::message> turns;

    // news::reading
    std::size_t done = 0;
    std::size_t total = 0;

    // news::tally
    unsigned int rounds = 0;
    unsigned int attempts = 0;

    // news::models -- `text` carries the error when there is one
    std::vector<oa::listing> offered;
};

/**
 * The one exchange that runs backwards: the worker asks, blocks, and is
 * answered by a keystroke only the UI thread can collect.
 *
 * ## Why not a second relay
 *
 * `sys::relay` carries items one way with a stop flag the other, and its own
 * header says so -- "nothing else" crosses. A relay pointing the other way
 * would work, but it would be a descriptor and a queue to carry a single
 * value that is only ever outstanding once, because the worker is blocked
 * until it arrives. A mutex, a condition variable and one slot say exactly
 * that and nothing more.
 *
 * ## The three ways this could hang a program, and what stops each
 *
 * **Escape at the dialog.** Not "no" to this file but an abandonment of the
 * rest -- so it is `abandon()`, which answers `stop` to this question and to
 * every later one without waiting, rather than an answer the worker then has
 * to be asked again for.
 *
 * **The window resizing mid-dialog.** Nothing to do with this class: the
 * question lives in `state`, and draw() repaints from state. See
 * state::question.
 *
 * **The program leaving while the worker is blocked.** The relay joins in its
 * destructor, so a worker waiting for ever on an answer nobody will give is a
 * hang on exit -- and the exit path's two-second grace would expire and
 * `_Exit` past it, which is the wrong way to leave a worker that is merely
 * waiting for a reply it can be given. So the exit path abandons first: the
 * worker wakes, writes nothing more, and finishes inside the grace, and is
 * joined properly.
 *
 * **What it relies on.** Exactly one question is ever outstanding, because
 * the worker is blocked on it; so one slot is enough and `wait()` consumes
 * it, which is what stops an answer to one question being read as the answer
 * to the next.
 */
class confirmer {
public:
    /** Worker side: block until the question just posted is answered. */
    jcode::consent wait() {
        std::unique_lock<std::mutex> lock(m_mutex);

        m_cv.wait(lock, [this] { return m_answered || m_abandoned; });

        if(m_abandoned) return jcode::consent::stop;

        m_answered = false;

        return m_answer;
    }

    /** UI side: the answer to the question that is on screen. */
    void answer(jcode::consent c) {
        {
            std::lock_guard<std::mutex> guard(m_mutex);

            m_answer = c;
            m_answered = true;
        }

        m_cv.notify_one();
    }

    /** UI side: stop, to this question and to every one after it. */
    void abandon() {
        {
            std::lock_guard<std::mutex> guard(m_mutex);

            m_abandoned = true;
        }

        m_cv.notify_one();
    }

    /** Whether abandon() was called, for the worker's last word. */
    bool abandoned() {
        std::lock_guard<std::mutex> guard(m_mutex);

        return m_abandoned;
    }

private:
    std::mutex m_mutex;
    std::condition_variable m_cv;

    jcode::consent m_answer = jcode::consent::no;

    bool m_answered = false;
    bool m_abandoned = false;
};

/**
 * Everything the worker reads, **copied rather than referred to**.
 *
 * That copy is the whole of the thread discipline here. The UI thread owns
 * `state` and goes on editing it -- typing `/mode whole` while a request is
 * in flight is an ordinary thing to do -- so a worker holding a reference
 * would be reading a field as it changed. Fixing the job at the moment the
 * request is sent is also what a user means by having set the mode first.
 */
struct job {
    std::string url;
    std::string model;
    std::string root;
    std::string build;      ///< empty when /mode build is off, or none given

    std::string instructions;       ///< see options::instructions
    bool instructions_named = false;

    std::string key;                ///< see options::key; empty for none

    std::size_t context = 8192;
    unsigned int tokens = 0;
    double timeout = 600;

    unsigned int rounds = 8;
    unsigned int attempts = 3;

    bool yes = false;
    bool stream = true;

    jcode::format shape = jcode::format::whole;

    std::string request;
    std::vector<std::string> names;

    /** The conversation so far, as of the moment this was sent (#461). */
    std::vector<std::vector<ai::message> > earlier;
};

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

    // **`/mode build on` with no --build has nothing to turn on.** The build
    // tool is registered only when a command was named (see jcode::toolbox),
    // so the two have to agree here rather than in the builder.
    j.build = s.build ? o.build : std::string();

    j.context = o.context;
    j.tokens = o.tokens;
    j.timeout = o.timeout;

    j.rounds = s.rounds;
    j.attempts = s.attempts;

    j.yes = o.yes;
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

/**
 * The project's instructions (#492), into `into`; false only when a file was
 * named and cannot be read.
 *
 * **`AGENTS.md`, then `CLAUDE.md`**, when none is named: the first is the
 * name several harnesses have converged on, and the second is what this
 * repository has, so juanaco pointed at jlib finds its rules without a copy.
 * Neither being there is not an error, and leaves `into` empty. **The root
 * only**, not every directory above it: walking up and merging is a policy
 * about monorepos, and nothing here needs it yet.
 */
bool find_instructions(const std::string& root, bool named,
                       const std::string& name, jcode::source& into)
{
    if(named) return name.empty() || read_file(root, name, into);

    for(const char* n : { "AGENTS.md", "CLAUDE.md" })
        if(read_file(root, n, into)) return true;

    return true;
}

/** The first `most` lines of something, for output that has no business
 *  filling a transcript. */
std::vector<std::string> first_lines(const std::string& text, std::size_t most) {
    std::vector<std::string> out;

    std::istringstream in(text);
    std::string line;

    while(out.size() < most && std::getline(in, line)) out.push_back(line);

    return out;
}

/**
 * The whole of jcode, on a thread of its own.
 *
 * ## Why a thread rather than the reactor
 *
 * `net::http` is deliberately synchronous, and CLAUDE.md is explicit that
 * jlib's async machinery exists for things that are *not* a single connection
 * in their own thread. This is a single connection in its own thread. So is
 * the build, and so is the write.
 *
 * `sys::relay` is the established shape for exactly that -- jserve uses it
 * for the same purpose -- and what it gives that a bare `std::thread` does
 * not is a **descriptor**: output arrives with a byte down a pipe, so the
 * curses loop can drain it between keystrokes without a condition variable
 * or a lock it has to remember to take.
 *
 * ## What crosses the boundary, and the one thing that runs the other way
 *
 * Items one way, a stop flag the other. **The confirm is the exception**:
 * asking before a write means the worker blocking on a keystroke the UI
 * thread owns, which is the one direction `relay` has no answer for. That is
 * `confirmer`, a single slot rather than a second relay, and its own header
 * says why and what it does about the three ways a blocked worker can hang a
 * program.
 *
 * `stop()` is also weaker than it looks. `wanted()` is read between items,
 * and a worker sitting in a ten-minute HTTP read is not between items. The
 * exchange checks it before each round, which bounds cancellation at a round
 * boundary rather than at a packet -- see the end of main() for what that
 * costs on the way out.
 */
void work(sys::relay<event>& r, const job& j, confirmer& confirm) {
    const auto say = [&r](kind k, const std::string& text) {
        event e;

        e.k = k;
        e.text = text;

        r.emit(e);
    };

    std::vector<jcode::source> files;

    for(const std::string& n : j.names) {
        jcode::source src;

        if(read_file(j.root, n, src)) files.push_back(src);
        else say(kind::note, "cannot read " + j.root + "/" + n);
    }

    const std::vector<jcode::tool> tools = jcode::toolbox(j.root, j.build);

    // Read again for every request, as the files are, so an edit to them
    // applies to the next prompt (#492).
    jcode::source rules;

    if(!find_instructions(j.root, j.instructions_named, j.instructions, rules))
        say(kind::note, "cannot read the instructions " + j.root + "/" +
                        j.instructions);

    const jcode::plan plan =
        jcode::lay_out(j.request, files, j.context, tools, j.shape, rules);

    for(const std::string& d : plan.dropped) say(kind::note, "left out " + d);

    // **The conversation so far, in what the files left of the budget**
    // (#461). Files first: a model answering from a stale memory of a file
    // is worse than one that has forgotten what it was told before. See
    // jcode::fit() for why a prompt goes whole or not at all.
    std::size_t forgotten = 0, carried_cost = 0;

    const std::vector<ai::message> earlier =
        jcode::fit(j.earlier,
                   j.context > plan.estimate ? j.context - plan.estimate : 0,
                   forgotten, carried_cost);

    if(forgotten)
        say(kind::note, "left out the " + std::to_string(forgotten) +
                        " oldest earlier prompt(s): no room for them after "
                        "the files");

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
    const util::URL target(j.url + "/chat/completions");

    http::options net;

    net.timeout = j.timeout;

    // A whole file of source, and the protocol's envelope round it.  The
    // 1 MiB default is sized for a token endpoint's reply.
    net.max_body = 32 << 20;

    // **Made once, outside the lambda.** A harness that opens a connection
    // per call is #221, and this one would do it once a round.
    std::unique_ptr<http::connection> conn;

    std::size_t prompt_tokens = 0;
    bool first = true;

    const jcode::exchange once =
        [&](const std::vector<ai::message>& turns,
            const std::string& declared) -> oa::answer
    {
        // The one place cancellation can land, which is between rounds and
        // not inside one; see the class note above.
        if(!r.wanted()) throw std::runtime_error("nobody is listening");

        oa::request req;

        req.model = j.model;
        req.stream = j.stream;

        // The protocol's own answer to a stream having no usage block (#450),
        // and the only way the context number below is ever non-zero on the
        // default path. jserve sends it only because this asks.
        req.include_usage = j.stream;

        rounds++;
        req.max_tokens = j.tokens;
        req.tools = declared;
        req.messages = turns;

        if(!conn) conn.reset(new http::connection(base, net));

        util::http::fields send;

        send.add("Content-Type", "application/json");

        if(!j.key.empty()) send.add("Authorization", "Bearer " + j.key);

        oa::answer a;

        if(j.stream) {
            // **The signature never changes, and that is the point.**
            // `jcode::exchange` returns a complete `answer`, which reads like
            // a prohibition on token-by-token rendering and is not one: the
            // chunks are pushed to the UI as a side effect on the way past
            // and the assembled answer is still what comes back. So
            // `converse` and every test of it are untouched.
            oa::event_reader events;

            std::string got;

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
                "POST", target, send, req.str(),
                [&](std::string_view piece) {
                    if(raw.size() < 8192) raw.append(piece);

                    // **Where Escape lands.** Returning false abandons the
                    // body, which closes the socket -- and a closed socket is
                    // what jserve notices, in `peer_gone()` between tokens
                    // and since #402 during prefill as well. So this frees
                    // the server's model rather than merely stopping the
                    // listening.
                    if(!r.wanted()) { gave_up = true; return false; }

                    for(const std::string& one : events.feed(std::string(piece)))
                    {
                        try {
                            const oa::delta d = oa::delta::parse(one);

                            got += d.content;

                            // The usage chunk, which carries nothing else.
                            if(d.has_usage) {
                                a.prompt_tokens = d.prompt_tokens;
                                a.completion_tokens = d.completion_tokens;
                            }

                            if(!d.content.empty()) {
                                event e;

                                e.n = news::token;
                                e.k = kind::model;
                                e.text = d.content;

                                r.emit(e);
                            }

                            // Pieces, put back together by index: whole
                            // from jserve, in fragments from a server that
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

            // **A stream that ended without [DONE] may be short**, which is
            // #256's hazard arriving from the other side: a whole-file reply
            // cut off mid-fence is a corrupted file, and parse() refuses an
            // unclosed block for exactly that reason. Said rather than
            // guessed at.
            if(!events.done())
                say(kind::note, "the stream ended without [DONE], so the "
                                "reply may be short");

            a.content = got;
        }
        else {
            const util::http::Response res =
                conn->request("POST", target, send, req.str());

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

            a = oa::answer::parse(res.body());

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
        e.has_usage = a.prompt_tokens || a.completion_tokens;

        // What this exchange occupied, not the session's total: the context
        // is a window the next request has to fit in, and a running sum of
        // every turn ever sent is not a thing that can overflow it.
        e.context_used = a.prompt_tokens + a.completion_tokens;

        r.emit(e);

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

    jcode::asker ask;

    if(!j.yes)
        ask = [&](const jcode::result& d) {
            event e;

            e.n = news::ask;
            // With what it touches (#464): `write openai.cc? lines 964-989
            // of 1074` says which part of the file is about to change, where
            // `write openai.cc?` alone was answered yes in front of a reply
            // about to turn 1074 lines into 22.
            e.text = std::string(d.what == jcode::outcome::created ? "create"
                                                                   : "write") +
                     " " + d.name + "? " + jcode::extent(d) +
                     // And which reply it came from, when not the last (#469).
                     (jcode::origin(d).empty() ? std::string()
                                               : ", " + jcode::origin(d));

            r.emit(e);

            return confirm.wait();
        };

    // What reached the disk, across every attempt: remember() says which of
    // the edits in this prompt's replies were written.
    std::vector<std::string> written;

    const jcode::writer put = [&](const jcode::reply& parsed) -> bool {
        return jcode::deliver(parsed, j.root, tell, ask, false, &written);
    };

    // **Without a build command there is nothing to iterate against**, so one
    // attempt is the whole of it: the builder reports success and the loop
    // stops having written once.
    const jcode::builder check = [&]() -> jcode::built {
        jcode::built b;

        if(j.build.empty()) { b.passed = true; return b; }

        for(const jcode::tool& t : tools) {
            if(t.name != "build") continue;

            b.output = t.run("{}");
            b.passed = b.output.compare(0, 7, "exit 0\n") == 0;

            for(const std::string& l : first_lines(b.output, 12))
                say(kind::build, l);
        }

        return b;
    };

    // System, then the conversation so far, then this prompt's files and
    // request -- so the files as they are now sit next to the question about
    // them, and the turns alternate the way every chat template expects.
    std::vector<ai::message> opening;

    opening.push_back({ plan.turns.front().first, plan.turns.front().second });

    opening.insert(opening.end(), earlier.begin(), earlier.end());

    for(std::size_t k = 1; k < plan.turns.size(); k++)
        opening.push_back({ plan.turns[k].first, plan.turns[k].second });

    const jcode::attempts done =
        jcode::until_built(opening, tools, once, put, check, plan.sent,
                           j.attempts, j.rounds);

    // **This prompt, for the next one** (#461): from its own user turn on,
    // the earlier ones being already kept. Only when the model answered at
    // least once -- a question with no reply would sit in front of the next
    // one as a second question, and the transcript already shows it.
    if(done.turns.size() >= opening.size()) {
        const std::vector<ai::message> mine(
            done.turns.begin() + std::ptrdiff_t(opening.size() - 1),
            done.turns.end());

        bool answered = false;

        for(const ai::message& m : mine)
            if(m.role == "assistant") answered = true;

        if(answered) {
            event e;

            e.n = news::remember;
            e.turns = jcode::remember(mine, j.request, written, plan.sent);

            r.emit(e);
        }
    }

    {
        event e;

        e.n = news::tally;
        e.rounds = rounds;
        e.attempts = done.made;

        r.emit(e);
    }

    for(const jcode::ran& c : done.calls)
        say(kind::tool, c.name +
                        (c.arguments.empty() ? std::string()
                                             : " " + c.arguments) +
                        (c.known ? (c.failed.empty() ? "" : " -- failed: ")
                                 : " -- no such tool") +
                        c.failed);

    // What the guess was worth, said out loud -- from the first exchange,
    // which is the one the estimate was made against.
    const std::string drift =
        jcode::estimate_drift(plan.estimate, prompt_tokens);

    if(!drift.empty()) say(kind::note, drift);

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
}

/**
 * The terminal, and everything drawn on it.
 *
 * `endwin()` runs from the destructor so a throw on the way out of main still
 * puts the terminal back -- jalpaca's rule, and the reason it uses curses at
 * all rather than forty lines of tcsetattr.
 *
 * Called `ui` and not `screen` because ncurses declares `struct screen` in the
 * global namespace. jalpaca gets away with the name by being at file scope,
 * where its class hides the struct; this one is in an anonymous namespace, so
 * from `main` both are visible and the reference is ambiguous.
 */
class ui {
public:
    enum tone { plain = 0, you_tone, note_tone, tool_tone, build_tone, code_tone, head_tone,
                ask_tone };

    /**
     * What key() gives for the wheel, up and down. WHEEL is the start of a
     * report, before it has been read.
     *
     * Well past KEY_MAX, because curses numbers the keys terminfo has and it
     * does not name from there on: some eighty of them, from the eighth.
     */
    static const int WHEEL = 0x1000, WHEEL_UP = 0x1001, WHEEL_DOWN = 0x1002;

    /** And for the keys that go by a word (#525). */
    static const int WORD_LEFT = 0x1003, WORD_RIGHT = 0x1004, WORD_RUBOUT = 0x1005;

    /**
     * @param colour whether to use any, where the terminal has it
     * @param mouse  whether to ask for the wheel; see key()
     */
    ui(bool colour, bool mouse) : m_mouse(mouse) {
        // Before initscr, and not optional: without it ncurses runs in the C
        // locale and draws each *byte* as a cell, so one four-byte character
        // becomes four cells of rubbish. jalpaca found that with a model that
        // answers in emoji; a coding harness will meet it in a filename.
        std::setlocale(LC_ALL, "");

        initscr();
        cbreak();
        noecho();

        // **nonl, and it is load-bearing.** curses translates Return to
        // newline on input by default, so Enter and Ctrl-J both arrive as 10
        // and nothing can tell them apart -- which makes "Enter sends, Ctrl-J
        // adds a line" impossible to implement. With nonl() Return stays
        // \r and the two are distinct keys again.
        nonl();

        // **How long an Escape waits to see whether it is the start of another
        // key**, which curses makes a whole second, and Escape is how a reply
        // is stopped (#525). A key that starts with one comes all at once, so
        // this is long enough for it. Somebody who has set ESCDELAY has their
        // reasons.
        if(!std::getenv("ESCDELAY")) set_escdelay(50);

        keypad(stdscr, TRUE);

        // Option, or Alt, or Control, and an arrow: a word at a time. What
        // Apple's Terminal sends for Option is the first of each. The others
        // are xterm's, which most terminals on Linux send, and number the key
        // held down: 3 for Alt and 5 for Control. All of them everywhere,
        // since what sends them is the terminal and not the system.
        for(const char* k : { "\033b", "\033[1;3D", "\033[1;5D" }) define_key(k, WORD_LEFT);
        for(const char* k : { "\033f", "\033[1;3C", "\033[1;5C" }) define_key(k, WORD_RIGHT);
        for(const char* k : { "\033\177", "\033\010" }) define_key(k, WORD_RUBOUT);

#ifdef VDSUSP
        // On macOS Ctrl-Y stops the program, as Ctrl-Z does but later, and
        // cbreak() leaves that alone. def_prog_mode() so that curses knows it
        // was meant; endwin() puts back what was there before either.
        struct termios tty;

        if(::tcgetattr(STDIN_FILENO, &tty) == 0) {
            tty.c_cc[VDSUSP] = _POSIX_VDISABLE;

            if(::tcsetattr(STDIN_FILENO, TCSANOW, &tty) == 0) def_prog_mode();
        }
#endif
        curs_set(1);

        // **A key read that gives up, which is what makes the worker
        // visible.** The relay reports through a descriptor and the loop has
        // to get back to it; a blocking getch() would hold the reply until
        // somebody happened to press something. 50ms is under the ~100ms
        // where a keystroke starts to feel late, and twenty wake-ups a
        // second that redraw only when an event arrived cost nothing.
        //
        // The honest alternative is to wait on the pty and the relay's pipe
        // together, which is what a reactor is for -- and it means giving up
        // getch() for a key decoder of our own, because curses owns the
        // terminal's input. Not worth it at this size; worth revisiting if
        // the poll ever shows up in a profile.
        timeout(PULSE);

        // Asked for by hand rather than through mousemask(), whose older
        // version, which macOS has, knows no button for the wheel turning
        // down. 1000 is presses, which a wheel's turn is reported as, and
        // 1006 is the form of report whose numbers are written out.
        if(m_mouse) {
            define_key("\033[<", WHEEL);
            putp("\033[?1000h\033[?1006h");
            fflush(stdout);
        }

        if(colour && has_colors()) {
            start_color();
            use_default_colors();

            // -1 is the terminal's own colour, so the transcript reads as
            // whatever the user chose rather than as this program's opinion.
            // The bright half of the terminal's own palette where there is one
            // (#517): the dim half is where yellow is brown. A theme still
            // decides what each looks like. A terminal of eight has only the
            // dim, and asking it for bold instead would be the bold that is
            // Markdown's.
            const int bright = COLORS >= 16 ? 8 : 0;

            init_pair(you_tone, short(COLOR_CYAN + bright), -1);
            init_pair(tool_tone, short(COLOR_MAGENTA + bright), -1);
            init_pair(build_tone, short(COLOR_GREEN + bright), -1);
            init_pair(code_tone, short(COLOR_CYAN + bright), -1);
            init_pair(head_tone, short(COLOR_RED + bright), -1);
            init_pair(ask_tone, short(COLOR_YELLOW + bright), -1);

            // Notes are most of the screen and say the least, so grey: one
            // that reads on black and on white, or the palette's own, or
            // yellow where there is no grey at all.
            init_pair(note_tone, COLORS >= 256 ? 245 : bright ? 8 : COLOR_YELLOW, -1);

            m_colour = true;
        }

        layout();
    }

    ~ui() { leave(); }

    /** Give the terminal back, as it was. */
    void leave() {
        if(m_mouse) {
            putp("\033[?1006l\033[?1000l");
            fflush(stdout);
        }

        endwin();
    }

    /**
     * The next key, or ERR when none came in `wait` milliseconds.
     *
     * **The wheel is one, and has to be asked for** (#514). On the alternate
     * screen a terminal turns it into arrow keys, and those are for what was
     * sent before. They cannot be told apart by how fast they come: measured
     * on Apple's Terminal, the end of a scroll sends one at a time as much as
     * 120ms apart, and a held key repeats every 83. What asking costs is
     * selecting text by dragging, which then wants a key held with it.
     *
     * A click is reported too and is nobody's business here, so it is read
     * and dropped, or its numbers would be typed into the prompt.
     */
    int key(int wait = PULSE) {
        timeout(wait);

        const int c = getch();

        if(c != WHEEL) return c;

        // The rest of a report is on its way whatever the caller was willing
        // to wait, and left unread it would be typed into the prompt. Longer
        // than it could need, since it is only ever waited out by a terminal
        // that stopped in the middle of one.
        timeout(500);

        // `button;column;row`, then M, or m for a release.
        std::string report;

        for(int d = getch(); d != 'M'; d = getch()) {
            if(d == ERR || d == 'm' || report.size() > 32) return ERR;

            report += char(d);
        }

        const int button = std::atoi(report.c_str());

        // 64 is a wheel's, and the two lowest bits which way: 2 and 3 are
        // sideways. The rest are the keys held with it.
        if(!(button & 64) || (button & 2)) return ERR;

        return button & 1 ? WHEEL_DOWN : WHEEL_UP;
    }

    /**
     * How many rows the wheel has turned, down being more than 0, from the
     * turn `c` and any more already waiting. One flick is hundreds of them,
     * and each on its own would be a screen drawn.
     */
    int turned(int c) {
        int rows = 0;

        while(c == WHEEL_UP || c == WHEEL_DOWN) {
            rows += c == WHEEL_DOWN ? 1 : -1;
            c = key(0);
        }

        if(c != ERR) ungetch(c);

        return rows;
    }

    ui(const ui&) = delete;
    ui& operator=(const ui&) = delete;

    /**
     * Turn a page of the transcript, back when `pages` is negative (#512).
     *
     * A page is a screen less two rows, so that the last lines read are still
     * there to go on from.
     */
    void page(const transcript& t, int pages) {
        scroll_by(t, pages * int(m_view > 3 ? m_view - 2 : 1));
    }

    /** Move the view by so many rows, back when negative. */
    void scroll_by(const transcript& t, int rows) {
        const std::vector<line> ls = lines(t);

        const std::size_t first = first_row(ls);
        const std::size_t by = std::size_t(rows < 0 ? -rows : rows);

        const std::size_t to = rows > 0 ? first + by : first > by ? first - by : 0;

        // first_row() sees to it if this is the end.
        if(to < ls.size()) {
            m_back = true;
            m_entry = ls[to].entry;
            m_at = ls[to].at;
        }
        else m_back = false;
    }

    /**
     * Move `caret` up a row of the prompt, or down one, to the same column or
     * the end of a shorter row. False when there is no row that way.
     *
     * Rows as they are on the screen, not lines as they were typed, or a
     * paragraph would be one key from top to bottom.
     */
    bool move_row(const std::string& prompt, std::size_t& caret, bool up) const {
        const std::vector<prompt_row> rows = rows_of(prompt);

        const std::size_t r = row_at(rows, caret);

        if(up ? r == 0 : r + 1 == rows.size()) return false;

        const prompt_row& to = rows[up ? r - 1 : r + 1];

        const std::string text = prompt.substr(to.from, to.to - to.from);
        const std::string kept = head(text, column_at(prompt, rows[r], caret));

        caret = to.from + kept.size();

        // The end of a row broken for width is the start of the next, so the
        // last place on it is before the space it was broken at.
        if(row_at(rows, caret) != (up ? r - 1 : r + 1))
            caret = to.from + head(text, chars_in(text, text.size()) - 1).size();

        return true;
    }

    /** Back to the end, and to following what arrives. */
    void follow() { m_back = false; }

    /** Rebuild for the terminal's current size. */
    void layout() {
        getmaxyx(stdscr, m_rows, m_cols);

        if(m_cols < 1) m_cols = 1;

        erase();
        refresh();
    }

    /**
     * Draw everything.
     *
     * One function rather than a set of partial updates, because the
     * transcript is re-wrapped from text on every draw -- which is the whole
     * point of keeping it as text, and cheap enough at these sizes that
     * paying it on each keystroke is simpler than tracking what changed.
     */
    void draw(const transcript& t, const state& s, const std::string& prompt,
              std::size_t caret)
    {
        const int prompt_rows = int(std::min(rows_of(prompt).size(), std::size_t(5)));

        // header, rule, [transcript], rule, prompt, status
        int view = m_rows - 4 - prompt_rows;

        if(view < 1) view = 1;

        erase();

        header(s);

        mvhline(1, 0, ACS_HLINE, m_cols);

        // **Into stdscr, not into a pad.** A pad has to be blitted with
        // prefresh, which writes straight to the physical screen -- and then
        // the refresh() below pushes stdscr over the top, whose copy of those
        // rows is blank because of the erase() above. The transcript was
        // painted and wiped on every draw, which is why nothing but the
        // header, the prompt and the status line was ever visible.
        //
        // Keeping the transcript as text is what makes this the simple fix
        // rather than a refresh-ordering puzzle: the lines are re-wrapped
        // here anyway, so the visible slice can go straight into the window
        // everything else is in. One window, one refresh, nothing overlapping.
        const std::vector<line> ls = lines(t);

        // A question is about what is at the end, so asking one goes there.
        // Once: the pages still turn while it waits, to read what it is about.
        if(s.question != m_question) {
            if(!s.question.empty()) m_back = false;

            m_question = s.question;
        }

        m_view = std::size_t(view);

        const std::size_t first = first_row(ls);
        const std::size_t end = std::min(ls.size(), first + m_view);

        for(std::size_t i = first; i < end; i++)
            show(2 + int(i - first), ls[i]);

        mvhline(2 + view, 0, ACS_HLINE, m_cols);

        // On the rule, which is otherwise empty, because the one thing a
        // reader who has scrolled back must not think is that this is all.
        if(end < ls.size()) {
            const std::string more = " " + std::to_string(ls.size() - end) +
                                     " more below -- Ctrl-F, or End for the end ";

            attrset(A_BOLD);
            mvaddstr(2 + view, 2, head(more, std::size_t(m_cols > 3 ? m_cols - 3 : 1)).c_str());
            attrset(A_NORMAL);
        }

        const int prow = 3 + view;

        int caret_y = prow;
        int caret_x = 0;

        if(!s.question.empty()) {
            // **The question replaces the prompt, and the draft is kept.**
            // Whatever was being typed is still in `prompt` and comes back
            // when the question has been answered -- the dialog borrows the
            // row, it does not clear it.
            caret_x = show_question(s.question, prow, prompt_rows);
        }
        else {
            show_prompt(prompt, caret, prow, prompt_rows, caret_y, caret_x);
        }

        status(s);

        // **Last, after everything is painted.** `mvaddstr` leaves the cursor
        // where it finished writing, so drawing the status line after the
        // prompt parks the hardware cursor at the end of the status line --
        // which is where it sat, one row below the prompt it belongs in.
        // Anything that writes after this moves it again.
        move(caret_y, caret_x);

        refresh();
    }

private:
    void header(const state& s) {
        const std::size_t room = std::size_t(m_cols > 2 ? m_cols - 2 : 1);

        // One line of it, whatever it was typed as.
        std::string task;

        for(const char c : s.task) task += (unsigned char)c < ' ' ? ' ' : c;

        if(chars_in(task, task.size()) > room)
            task = head(task, room > 3 ? room - 3 : room) + (room > 3 ? "..." : "");

        attrset(A_BOLD | (m_colour ? COLOR_PAIR(head_tone) : 0));
        mvaddstr(0, 1, task.c_str());
        attrset(A_NORMAL);
    }

    /**
     * One row of the transcript, what it is a row of, and where it came from:
     * which entry, and how far into that entry's text as it is shown. Rows
     * are made afresh at every width, and that is not, so it is what a
     * reader's place is kept as.
     */
    struct line {
        markup::styled what;
        kind k = kind::note;
        std::size_t entry = 0;
        std::size_t at = 0;
    };

    /**
     * The row at the top of the view (#512): the last screen's worth, or
     * wherever a reader who has scrolled back is reading. Scrolled as far as
     * the end, or with the end in view after a resize, is not scrolled back.
     */
    std::size_t first_row(const std::vector<line>& ls) {
        const std::size_t last = ls.size() > m_view ? ls.size() - m_view : 0;

        if(!m_back) return last;

        std::size_t i = 0;

        while(i + 1 < ls.size() &&
              (ls[i + 1].entry < m_entry ||
               (ls[i + 1].entry == m_entry && ls[i + 1].at <= m_at)))
            i++;

        if(i >= last) { m_back = false; return last; }

        return i;
    }

    /**
     * The transcript as screen lines, wrapped to the current width.
     *
     * A model's reply has its Markdown read (#507), here and not when it
     * arrives: the entry keeps the text as it came, because that is what goes
     * back to the model and what the edits are parsed from. Everything else
     * is as it was written, a prompt with stars in it included.
     */
    std::vector<line> lines(const transcript& t) const {
        std::vector<line> out;

        for(const entry& e : t.entries()) {
            const char* tag = "";

            switch(e.k) {
            case kind::you:   tag = "> ";  break;
            case kind::model: tag = "";    break;
            case kind::tool:  tag = ":: "; break;
            case kind::build: tag = "|  "; break;
            case kind::edit:  tag = "** "; break;
            case kind::note:  tag = "-- "; break;
            }

            markup::styled all;

            if(e.k == kind::model) all = markup::read(e.text, !m_colour);
            else all.add(tag + e.text, markup::PLAIN);

            for(line& l : wrap(all, std::strlen(tag))) {
                l.k = e.k;
                l.entry = std::size_t(&e - &t.entries()[0]);

                out.push_back(l);
            }
        }

        return out;
    }

    /**
     * Draw one of them. The tag is there as well as the colour, so that a
     * terminal with none, or a reader who cannot tell two apart, is not
     * missing anything.
     */
    void show(int row, const line& l) const {
        tone all = plain;

        switch(l.k) {
        case kind::you:   all = you_tone;   break;
        case kind::model: all = plain;      break;
        case kind::tool:  all = tool_tone;  break;
        case kind::build: all = build_tone; break;
        case kind::edit:  all = build_tone; break;
        case kind::note:  all = note_tone;  break;
        }

        move(row, 0);

        const std::string& looks = l.what.looks;

        for(std::size_t at = 0; at < looks.size(); ) {
            const std::size_t end = std::min(looks.find_first_not_of(looks[at], at),
                                             looks.size());

            // An edit is what happened to somebody's files, so it stands out
            // from the build output it shares a colour with.
            attr_t how = (looks[at] & markup::BOLD) || l.k == kind::edit
                             ? A_BOLD : A_NORMAL;

            if(m_colour) how |= COLOR_PAIR(looks[at] & markup::CODE ? code_tone : all);

            attrset(how);
            addnstr(l.what.text.c_str() + at, int(end - at));

            at = end;
        }

        attrset(A_NORMAL);
    }

    /**
     * Break text to the current width: between words where one ends in time,
     * and always on a character boundary.
     *
     * Counted with head() rather than `std::string::size`, because a wrap
     * that counts bytes cuts a multi-byte character in half and curses then
     * draws the halves as two cells of nothing.
     *
     * `lead` is how much of the text is its tag. A break needs a word before
     * it, and neither the tag nor a line's indentation is one: breaking there
     * would leave `--` or nothing at all on a row of its own.
     */
    std::vector<line> wrap(const markup::styled& all, std::size_t lead) const {
        const std::string& text = all.text;

        std::vector<line> out;

        const auto add = [&out](const markup::styled& what, std::size_t at) {
            line l;

            l.what = what;
            l.at = at;

            out.push_back(l);
        };

        const std::size_t width = m_cols > 1 ? std::size_t(m_cols - 1) : 1;

        std::size_t from = 0;

        while(from < text.size()) {
            const std::size_t nl = text.find('\n', from);
            const std::size_t end = nl == std::string::npos ? text.size() : nl;

            markup::styled rest = all.part(from, end - from);

            if(rest.text.empty()) add(rest, from);

            while(!rest.text.empty()) {
                const std::string& line = rest.text;

                std::size_t take = head(line, width).size();
                std::size_t next = take;

                // The last space that fits, or the one just past the edge,
                // which is a word that ends exactly there.
                const std::size_t space =
                    next < line.size() ? line.rfind(' ', next) : std::string::npos;

                const std::size_t first = line.find_first_not_of(' ', lead);

                if(space != std::string::npos && first < space) {
                    const std::size_t word = line.find_first_not_of(' ', space);

                    const std::string following =
                        word == std::string::npos
                            ? std::string()
                            : line.substr(word, line.find(' ', word) - word);

                    // A word no row can hold is cut where it falls: moving it
                    // down would leave this row short and still have to cut
                    // it.
                    if(space == next || head(following, width) == following) {
                        take = line.find_last_not_of(' ', space) + 1;
                        next = word == std::string::npos ? line.size() : word;
                    }
                }

                add(rest.part(0, take), end - line.size());

                rest = rest.part(next);
                lead = 0;
            }

            from = nl == std::string::npos ? text.size() : nl + 1;
        }

        if(out.empty()) add(markup::styled(), 0);

        return out;
    }

    /** A row of the prompt, as where it starts and ends in it. */
    struct prompt_row {
        std::size_t from;
        std::size_t to;
    };

    /** How many characters of the prompt a row holds: less the `> `, and a
     *  column for the caret to be past the last of them in. */
    std::size_t prompt_width() const { return std::size_t(m_cols > 3 ? m_cols - 3 : 1); }

    /**
     * The prompt as rows (#516), broken between words where it can be.
     *
     * Nothing is dropped at a break, as it is in the transcript, because this
     * is being typed and the caret has to have somewhere to be. The spaces
     * stay at the end of the row they follow, past its edge if need be.
     */
    std::vector<prompt_row> rows_of(const std::string& prompt) const {
        const std::size_t width = prompt_width();

        std::vector<prompt_row> out;

        for(std::size_t from = 0;;) {
            const std::size_t nl = prompt.find('\n', from);
            const std::size_t end = nl == std::string::npos ? prompt.size() : nl;

            for(;;) {
                const std::string rest = prompt.substr(from, end - from);
                const std::size_t fits = head(rest, width).size();

                // What is left fits, or is only spaces past the edge.
                if(rest.find_first_not_of(' ', fits) == std::string::npos) break;

                const std::size_t space = rest.rfind(' ', fits);
                const std::size_t first = rest.find_first_not_of(' ');

                const std::size_t take = space != std::string::npos && first < space
                                             ? rest.find_first_not_of(' ', space) : fits;

                out.push_back({ from, from + take });

                from += take;
            }

            out.push_back({ from, end });

            if(nl == std::string::npos) return out;

            from = nl + 1;
        }
    }

    /** Which of them the caret is on: at a break it is on the later. */
    static std::size_t row_at(const std::vector<prompt_row>& rows, std::size_t caret) {
        std::size_t r = 0;

        while(r + 1 < rows.size() && rows[r + 1].from <= caret) r++;

        return r;
    }

    /** The caret's column in its row, in characters rather than bytes. */
    std::size_t column_at(const std::string& prompt, const prompt_row& row,
                          std::size_t caret) const
    {
        return std::min(chars_in(prompt.substr(row.from), caret - row.from), prompt_width());
    }

    /**
     * Draws a write question where the prompt goes; returns the caret column.
     *
     * The keys are on the line because a dialog that has to be learned is a
     * dialog that gets answered wrongly, and because `[y]` is what the pty
     * test looks for -- a question is recognised by its keys, not its wording.
     */
    int show_question(const std::string& q, int row, int rows) {
        for(int i = 0; i < rows; i++) {
            move(row + i, 0);
            clrtoeol();
        }

        const std::string keys = "   [y] yes   [n] no   [Esc] stop asking";
        const std::string line = "? " + q;

        // The one line that waits for somebody.
        attrset(A_BOLD | (m_colour ? COLOR_PAIR(ask_tone) : 0));

        mvaddstr(row, 0, head(line, std::size_t(m_cols > 1 ? m_cols - 1 : 1)).c_str());

        attrset(A_NORMAL);

        const int at = int(chars_in(line, line.size()));

        if(at + int(keys.size()) < m_cols) mvaddstr(row, at, keys.c_str());

        return at < m_cols ? at : m_cols - 1;
    }

    /**
     * Draws the prompt, and puts the row and column the caret belongs at in
     * `y` and `x`.
     */
    void show_prompt(const std::string& prompt, std::size_t caret,
                     int row, int height, int& y, int& x)
    {
        const std::vector<prompt_row> rows = rows_of(prompt);

        const int at = int(row_at(rows, caret));
        const int first = at >= height ? at - height + 1 : 0;

        for(int i = 0; i < height; i++) {
            const std::size_t r = std::size_t(first + i);

            mvaddstr(row + i, 0, (i == 0 ? "> " : "  "));

            if(r < rows.size())
                addstr(head(prompt.substr(rows[r].from, rows[r].to - rows[r].from),
                            prompt_width()).c_str());
        }

        y = row + (at - first);
        x = int(column_at(prompt, rows[std::size_t(at)], caret)) + 2;
    }

    void status(const state& s) {
        char buf[256];

        // **Against the model's ceiling, which is what #437's warning is
        // read against** -- not the budget lay_out() fits files into, which
        // is this program's own choice and says nothing about memory. A
        // ceiling nobody reported is "?", not a number from somewhere else.
        const unsigned int top = s.ceiling();

        std::snprintf(buf, sizeof(buf), " %llu in / %llu out   ctx %u/%s",
                      s.tokens_in, s.tokens_out, s.context_used,
                      top ? std::to_string(top).c_str() : "?");

        const std::string counts = buf;

        const std::string bounds = "   rounds " + std::to_string(s.rounds) +
                                   "   attempts " + std::to_string(s.attempts);

        std::string line;

        // **Whether a request is in flight belongs on screen, and so does
        // how long it has been.** A harness that looks identical while
        // waiting and while idle is the thing the worker was added to avoid
        // -- the user cannot tell "thinking" from "did not take my Return".
        //
        // Elapsed seconds, and during prefill how far the server says it has
        // got -- never an estimate: prefill is superlinear and
        // machine-dependent, so a bar computed here would be invented. A
        // server that says nothing gets an honest clock.
        // **`asking`, while a write question is up**, because then the worker
        // is blocked on the person and not on the stream -- a live run read
        // `streaming 7s` beside a dialog, which says the program is busy
        // when in fact it is waiting for you. Same rule as `waiting` rather
        // than `prefill`: say what is true.
        if(!s.working) line += "   idle";
        else {
            // **`reading N of M`, when the server has said** (#451): the one
            // number juanaco could not have made up, from the one party that
            // knows it. Without it, `waiting` is still what is true.
            line += s.cancelling        ? "   cancelling "
                  : !s.question.empty() ? "   asking "
                  : s.streaming         ? "   streaming "
                  : s.prefill_total     ? "   reading " +
                                              std::to_string(s.prefill_done) +
                                              " of " +
                                              std::to_string(s.prefill_total) + " "
                                        : "   waiting ";

            line += std::to_string(s.elapsed) + "s";
        }

        // **What it is being asked with, on the right** (#517), where there
        // was nothing, so that the top line is the prompt's. When both do not
        // fit, the bounds go first, being what `/mode` says, then how, and
        // then with what.
        const std::string how = "  " + s.mode_name() + (s.build ? "  build" : "");

        const std::string choices[][2] = {
            { counts + bounds + line, s.model_name() + how },
            { counts + line, s.model_name() + how },
            { counts + line, s.model_name() },
            { counts + line, "" }
        };

        const std::size_t width = std::size_t(m_cols > 1 ? m_cols - 1 : 1);

        for(const std::string (&c)[2] : choices) {
            const std::size_t left = chars_in(c[0], c[0].size());
            const std::size_t right = chars_in(c[1], c[1].size());

            line = c[0];

            if(left + 3 + right > width) continue;

            line += std::string(width - left - right, ' ') + c[1];

            break;
        }

        line = head(line, width);

        if(m_colour) attron(COLOR_PAIR(note_tone));

        mvaddstr(m_rows - 1, 0, line.c_str());

        if(m_colour) attroff(COLOR_PAIR(note_tone));
    }

    int m_rows = 0;
    int m_cols = 0;
    bool m_colour = false;
    bool m_mouse = false;

    // How long a key is waited for, in milliseconds; see the constructor.
    static const int PULSE = 50;

    // How many rows of transcript the last draw had room for.
    std::size_t m_view = 1;

    // Whether somebody has scrolled back, and then where they are reading:
    // see `line`. What arrives meanwhile goes on below and does not move it.
    bool m_back = false;
    std::size_t m_entry = 0;
    std::size_t m_at = 0;

    // The question last drawn, to tell a new one.
    std::string m_question;
};

/** Whether a submitted line is a command rather than a prompt. */
bool is_command(const std::string& line) {
    // `//` is how a prompt says its first character is a slash. Borrowed from
    // IRC because it is the convention people already know, and a coding
    // harness will meet a leading slash the first time someone pastes an
    // absolute path.
    return line.size() > 0 && line[0] == '/' &&
           !(line.size() > 1 && line[1] == '/');
}

/** A command's text with the leading slash removed, split on spaces. */
std::vector<std::string> words(const std::string& line) {
    std::vector<std::string> out;

    std::size_t i = 0;

    while(i < line.size()) {
        while(i < line.size() && line[i] == ' ') i++;

        const std::size_t start = i;

        while(i < line.size() && line[i] != ' ') i++;

        if(i > start) out.push_back(line.substr(start, i - start));
    }

    return out;
}

/**
 * A name as its path under the root, so that `./a.cc` and `a.cc` are one
 * file (#494) -- or empty, with `why` said, when it is not a file under it.
 *
 * **jcode's own rule, not a second one.** `under()` is what the read tool
 * asks, and the rule apply() enforces for a write -- there with the parent
 * resolved, because a file being written need not exist yet -- so a file
 * `/add` takes is one an edit can land in, and `..`, an absolute path and a
 * symlink pointing out are all refused by the same resolution.
 */
std::string offerable(const std::string& root, const std::string& name,
                      std::string& why)
{
    const std::string at = jcode::under(root, name);

    struct stat st;

    if(at.empty()) {
        const std::string full = !name.empty() && name[0] == '/'
                                     ? name : root + "/" + name;

        why = ::stat(full.c_str(), &st) != 0 ? "there is no such file"
                                             : "it is not under " + root;

        return "";
    }

    if(::stat(at.c_str(), &st) != 0 || !S_ISREG(st.st_mode)) {
        why = "it is not a file";

        return "";
    }

    return at.substr(jcode::under(root, ".").size() + 1);
}

/**
 * Whether `offered` and `typed` name one file: as written, or after both are
 * taken to their path under the root. As written first, so that a file gone
 * from disk can still be dropped by the name it was offered under.
 */
bool same_file(const std::string& root, const std::string& offered,
               const std::string& typed)
{
    if(offered == typed) return true;

    std::string why;

    const std::string a = offerable(root, offered, why);

    return !a.empty() && a == offerable(root, typed, why);
}

/**
 * What has been sent, for Up and Down to bring back to the prompt (#514).
 *
 * The last line is always the one being typed now, so coming forward past
 * the newest is no special case: it is there, as it was left. A line brought
 * back and changed keeps the change while it is moved away from and back, and
 * loses it when something is sent, since what was sent is what the history is
 * of.
 */
class input_history {
public:
    /** A line was sent. The same one twice running is there once. */
    void sent(const std::string& line) {
        if(m_sent.empty() || m_sent.back() != line) m_sent.push_back(line);

        m_lines = m_sent;
        m_lines.push_back("");
        m_at = m_sent.size();
    }

    /** Swap `prompt` for the line before it, or say there is none. */
    bool back(std::string& prompt) { return m_at > 0 && go(m_at - 1, prompt); }

    /** And for the one after. */
    bool forward(std::string& prompt) {
        return m_at + 1 < m_lines.size() && go(m_at + 1, prompt);
    }

private:
    bool go(std::size_t to, std::string& prompt) {
        m_lines[m_at] = prompt;
        m_at = to;
        prompt = m_lines[m_at];

        return true;
    }

    std::vector<std::string> m_sent;
    std::vector<std::string> m_lines = std::vector<std::string>(1);
    std::size_t m_at = 0;
};

/** Where the line of `text` that `at` is on starts, and where it ends: a line
 *  as it was typed, up to a Ctrl-J, whatever it was wrapped into. */
std::size_t line_start(const std::string& text, std::size_t at) {
    const std::size_t nl = at ? text.rfind('\n', at - 1) : std::string::npos;

    return nl == std::string::npos ? 0 : nl + 1;
}

std::size_t line_end(const std::string& text, std::size_t at) {
    return std::min(text.find('\n', at), text.size());
}

/** What a word is made of, for moving by one. Every byte of a character past
 *  ASCII is, so that one is never stopped in the middle of. */
bool in_word(char c) {
    return std::isalnum((unsigned char)c) || c == '_' || (unsigned char)c >= 0x80;
}

/** The start of the word before `at`, and the end of the one after. */
std::size_t word_left(const std::string& text, std::size_t at) {
    while(at && !in_word(text[at - 1])) at--;
    while(at && in_word(text[at - 1])) at--;

    return at;
}

std::size_t word_right(const std::string& text, std::size_t at) {
    while(at < text.size() && !in_word(text[at])) at++;
    while(at < text.size() && in_word(text[at])) at++;

    return at;
}

/** What Ctrl-W deletes back to: a word there is anything between spaces, as
 *  it is in a shell, so that a path goes in one. */
std::size_t rubout_left(const std::string& text, std::size_t at) {
    const auto space = [](char c) { return c == ' ' || c == '\t' || c == '\n'; };

    while(at && space(text[at - 1])) at--;
    while(at && !space(text[at - 1])) at--;

    return at;
}

/** When, to the minute, as the clock on this machine has it. */
std::string clock_of(std::int64_t microseconds) {
    const std::time_t at = std::time_t(microseconds / 1000000);

    struct tm when;

    ::localtime_r(&at, &when);

    char text[32];

    std::strftime(text, sizeof(text), "%Y-%m-%d %H:%M", &when);

    return text;
}

/**
 * A session as a line of a list (#503).
 *
 * The first prompt is somebody's text and `--sessions` writes it straight to
 * a terminal, so control characters are taken out rather than obeyed.
 */
std::string describe(const session::listed& l) {
    if(!l.error.empty()) return l.id + "  cannot be read: " + l.error;

    std::string first;

    for(const char c : l.first) first += (unsigned char)c < ' ' || c == 0x7f ? ' ' : c;

    const std::string cut = head(first, 60);

    return l.id + "  saved " + clock_of(l.at) + ", " + std::to_string(l.prompts) +
           " prompt(s): " + cut + (cut == first ? "" : "...");
}

/** A URL to keep in a file, which is one with no password in it. */
std::string without_userinfo(const std::string& url) {
    const std::size_t from = url.find("://");

    if(from == std::string::npos) return url;

    const std::size_t host = from + 3;
    const std::size_t at = url.substr(0, url.find_first_of("/?#", host)).rfind('@');

    return at == std::string::npos || at < host
               ? url : url.substr(0, host) + url.substr(at + 1);
}

/**
 * Save the session, if there is something to save that has not been (#503).
 *
 * After every prompt, so that a crash or a closed terminal loses the one in
 * flight and no more, and on the way out for an `/add` or a `/mode` since. A
 * session with no finished prompt is not one yet, so starting juanaco and
 * leaving it leaves nothing behind.
 */
void keep(const session::store* store, const options& o, state& s, transcript& t) {
    if(!store || s.conversation.empty()) return;

    session::saved now;

    now.id = s.session.id;
    now.at = s.session.at;
    now.url = without_userinfo(o.url);
    now.model = s.model;
    now.format = s.mode_name();
    now.loop = s.build;
    now.rounds = s.rounds;
    now.attempts = s.attempts;
    now.names = s.names;
    now.conversation = s.conversation;

    // The conversation only grows until /new, which starts another session,
    // so its length is whether it has changed.
    const session::saved& was = s.session;

    if(!was.id.empty() && now.conversation.size() == was.conversation.size() &&
       now.url == was.url && now.model == was.model && now.format == was.format &&
       now.loop == was.loop && now.rounds == was.rounds &&
       now.attempts == was.attempts && now.names == was.names)
        return;

    try {
        const std::string left = store->save(now);

        if(!left.empty())
            t.add(kind::note, "session " + left + " has been saved by another "
                              "juanaco since, or damaged; this one goes on as " +
                              now.id);

        s.session = now;
        s.unsaved = false;
    }
    catch(std::exception& e) {
        if(!s.unsaved)
            t.add(kind::note, std::string("this session is not being saved: ") + e.what());

        s.unsaved = true;
    }
}

/**
 * What a resumed conversation said, back in the transcript (#503), as the
 * next request will carry it: the edits and the results were not kept, and
 * each says so where it was.
 */
void replay(const std::vector<std::vector<ai::message> >& conversation, transcript& t) {
    for(const std::vector<ai::message>& prompt : conversation) {
        bool first = true;

        for(const ai::message& m : prompt) {
            // After the first, a user's turn is a failed build, sent back.
            if(m.role == "user" && first) t.add(kind::you, m.content);
            else if(m.role == "user")
                for(const std::string& l : first_lines(m.content, 12))
                    t.add(kind::build, l);
            else if(m.role == "assistant" && !m.content.empty())
                t.add(kind::model, m.content);

            if(m.role == "user") first = false;

            for(const ai::tool_call& c : m.tool_calls)
                t.add(kind::tool, c.name + " " + c.arguments);
        }
    }
}

const char* HELP[] = {
    "/help            this",
    "/quit            leave",
    "/mode            edit format, build, rounds, attempts",
    "/mode whole      send whole files",
    "/mode hunks      send search/replace hunks",
    "/mode build on   run the build between attempts",
    "/model           what the server offers, or /model NAME to choose",
    "/stats           tokens, context against the model's ceiling, rounds, attempts",
    "/files           what the last request put in front of the model, and why",
    "/add NAME...     offer these files too, from the next request",
    "/drop NAME...    stop offering these",
    "/new             start a fresh conversation: earlier prompts are not sent",
    "/sessions        this project's saved sessions, for --resume ID",
    "",
    "A prompt that starts with a slash is written //like-this.",
    "Enter sends; Ctrl-J adds a line without sending; Ctrl-U clears it.",
    "Ctrl-W deletes a word, Ctrl-K to the end of the line, and Ctrl-Y puts it back.",
    "Ctrl-A and Ctrl-E go to the ends of the line, Ctrl or Option (Alt) and an arrow by a word.",
    "Up and Down bring back what was sent, to send again or change first.",
    "Ctrl-B and Ctrl-F, Page Up and Page Down, or the wheel read back; End returns.",
    "To select text, hold fn while dragging (or Shift, or Option: it is the terminal's).",
    "Each prompt carries the ones before it; Escape stops a reply and keeps them.",
    "Anything else is sent to the model.",
    "At a write question: y writes it, n leaves it, Escape leaves it and the rest.",
    0
};

/**
 * Returns false when the command was /quit.
 *
 * `options` is read as well as `state` so an answer can name what the program
 * was started with -- "build on" with no `--build` is a thing a user needs
 * told at the moment they type it, not one request later when nothing ran.
 */
bool command(const std::string& line, state& s, transcript& t,
             const options& o, const session::store* store)
{
    const std::vector<std::string> w = words(line.substr(1));

    if(w.empty()) { t.add(kind::note, "a slash on its own does nothing"); return true; }

    const std::string& c = w[0];

    if(c == "quit" || c == "q") return false;

    if(c == "help" || c == "h") {
        for(const char** p = HELP; *p; p++) t.add(kind::note, *p);

        return true;
    }

    if(c == "mode") {
        if(w.size() == 1) {
            t.add(kind::note, "edits " + s.mode_name() +
                              ", build " + (s.build ? "on" : "off") +
                              ", rounds " + std::to_string(s.rounds) +
                              ", attempts " + std::to_string(s.attempts) +
                              (o.stream ? ", streaming" : ", whole replies"));

            return true;
        }

        if(w[1] == "whole") { s.edits = jcode::format::whole; t.add(kind::note, "edits whole"); return true; }
        if(w[1] == "hunks") { s.edits = jcode::format::hunks; t.add(kind::note, "edits hunks"); return true; }

        if(w[1] == "build" && w.size() > 2) {
            s.build = w[2] == "on";

            t.add(kind::note, std::string("build ") + (s.build ? "on" : "off"));

            // The build tool exists only when a command was named, so this
            // switch has nothing to switch.  Said here rather than silently
            // doing nothing a request later.
            if(s.build && o.build.empty())
                t.add(kind::note, "but no --build was given, so there is "
                                  "nothing to run");

            return true;
        }

        if(w[1] == "rounds" && w.size() > 2) {
            s.rounds = unsigned(std::atoi(w[2].c_str()));
            t.add(kind::note, "rounds " + std::to_string(s.rounds));
            return true;
        }

        if(w[1] == "attempts" && w.size() > 2) {
            s.attempts = unsigned(std::atoi(w[2].c_str()));
            t.add(kind::note, "attempts " + std::to_string(s.attempts));
            return true;
        }

        t.add(kind::note, "no such mode: " + w[1]);

        return true;
    }

    if(c == "model") {
        if(w.size() > 1) {
            const std::string& want = w[1];

            // **Checked against the list when there is one, and refused when
            // it is not on it.** A request naming a model the server does not
            // have is a refusal one prompt later -- or, while #278's
            // admission half is unbuilt, a load that pages -- and the moment
            // to say so is now, while the name is still on the screen.
            if(s.listed) {
                bool there = false;

                for(const oa::listing& l : s.offered)
                    if(l.id == want) there = true;

                if(!there) {
                    t.add(kind::note, "no model called " + want + " at " +
                                      o.url + " -- /model lists them");

                    return true;
                }
            }

            s.model = want;

            // What switching means, said once: the next request goes there,
            // and nothing already in the transcript is reinterpreted -- there
            // is no conversation carried between prompts to reinterpret
            // (#461), and the transcript is a record, not a context.
            t.add(kind::note, "the next request goes to " + want +
                              (s.listed ? std::string()
                                        : " -- not checked: the list did not "
                                          "come back"));

            return true;
        }

        // The list as last fetched, now, and a fresh one asked for -- so the
        // answer is immediate and also not stale for long.
        if(s.listed) {
            if(s.offered.empty()) t.add(kind::note, "the server offers no models");

            for(const oa::listing& l : s.offered)
                t.add(kind::note, std::string(l.id == s.model ? "* " : "  ") +
                                  l.id +
                                  (l.context ? "   context " +
                                                   std::to_string(l.context)
                                             : std::string("   context ?")));

            if(s.model.empty())
                t.add(kind::note, "none chosen, so the server picks; "
                                  "/model NAME to choose");
        }
        else if(!s.list_error.empty())
            t.add(kind::note, "the last attempt to list them failed: " +
                              s.list_error);
        else
            t.add(kind::note, "asking " + o.url + " what it offers");

        s.want_list = true;

        return true;
    }

    if(c == "stats") {
        // **Three kinds of nought, and a user staring at one needs told
        // which.** Nothing sent; sent, but nothing came back counted; or
        // counted. An earlier version tested a field the counts event always
        // set, so the second case said nothing and read as the third.
        if(!s.requests && !s.working) {
            t.add(kind::note, "nothing has been sent yet");

            return true;
        }

        t.add(kind::note, std::to_string(s.tokens_in) + " tokens in, " +
                          std::to_string(s.tokens_out) + " out, across " +
                          std::to_string(s.requests) + " request(s) in " +
                          std::to_string(s.total_elapsed) + "s");

        if(!s.counted)
            t.add(kind::note, "  no token count came back -- the server sent "
                              "no usage, so these are not zero, only unknown");

        // **The number #437 is about.** A KV cache grows with the
        // conversation and a load that does not fit succeeds and pages, so
        // "how full" is the early warning rather than decoration -- and it is
        // read against the model's ceiling, not this program's budget.
        const unsigned int top = s.ceiling();

        t.add(kind::note, "  context " + std::to_string(s.context_used) +
                          " of " + (top ? std::to_string(top)
                                        : std::string("? -- the server did not "
                                                      "say")) +
                          (top && s.context_used
                               ? " (" + std::to_string(
                                     (100ull * s.context_used) / top) + "%)"
                               : std::string()));

        t.add(kind::note, "  files laid out against a budget of " +
                          std::to_string(s.budget) + " -- see /files");

        t.add(kind::note, "  last request: " +
                          std::to_string(s.rounds_used) + " of " +
                          std::to_string(s.rounds) + " rounds, " +
                          std::to_string(s.attempts_used) + " of " +
                          std::to_string(s.attempts) + " attempts, " +
                          std::to_string(s.last_elapsed) + "s");

        return true;
    }

    if(c == "add" || c == "drop") {
        // **Between prompts, and said so during one** (#494): the request in
        // flight was laid out when it was sent, from the list as it was then.
        const std::string later = s.working ? "; from the next request" : "";

        if(w.size() == 1) {
            t.add(kind::note, c == "add"
                                  ? "/add names the files to offer, under " + o.root
                                  : "/drop names the files to stop offering; "
                                    "/files lists them");

            return true;
        }

        for(std::size_t i = 1; i < w.size(); i++) {
            const std::string& typed = w[i];

            std::vector<std::string>::iterator there = s.names.begin();

            while(there != s.names.end() && !same_file(o.root, *there, typed))
                ++there;

            if(c == "drop") {
                if(there == s.names.end())
                    t.add(kind::note, "not offered: " + typed);
                else {
                    t.add(kind::note, "dropped " + *there + later);

                    s.names.erase(there);
                }

                continue;
            }

            if(there != s.names.end()) {
                t.add(kind::note, "already offered: " + *there);

                continue;
            }

            std::string why;

            const std::string name = offerable(o.root, typed, why);

            if(name.empty()) {
                t.add(kind::note, "cannot add " + typed + ": " + why);

                continue;
            }

            jcode::source src;

            read_file(o.root, name, src);

            s.names.push_back(name);

            t.add(kind::note, "added " + name + ", about " +
                              std::to_string(jcode::estimate_tokens(src.content)) +
                              " tokens" + later);
        }

        return true;
    }

    if(c == "files") {
        // **What the model actually saw**, which is the question you most
        // want answered when it edits the wrong thing -- and which lay_out()
        // always decided and nothing showed after its one line scrolled away.
        if(!s.laid_out) {
            if(s.names.empty())
                t.add(kind::note, "no files are offered; /add offers one");
            else {
                t.add(kind::note, std::to_string(s.names.size()) +
                                  " file(s) offered under " + o.root +
                                  "; nothing laid out until a request goes out:");

                for(const std::string& n : s.names) t.add(kind::note, "  " + n);
            }

            return true;
        }

        t.add(kind::note, "the last request put " +
                          std::to_string(s.sent.size()) + " file(s) in front "
                          "of the model, about " + std::to_string(s.estimate) +
                          " tokens against a budget of " +
                          std::to_string(s.budget) + ":");

        for(const std::string& n : s.sent) t.add(kind::note, "  sent  " + n);

        if(!s.instructed.empty())
            t.add(kind::note, "  and the project's instructions, from " +
                              s.instructed);

        // Each with its reason, which lay_out() records for exactly this --
        // "the same policy as every other guess".
        for(const std::string& d : s.dropped)
            t.add(kind::note, "  left out  " + d);

        if(s.dropped.empty())
            t.add(kind::note, "  nothing was left out");

        // And the conversation, which competes with the files for the same
        // budget and loses to them by design (#461).
        if(s.carried || s.forgotten)
            t.add(kind::note, "  carried " + std::to_string(s.carried) +
                              " earlier prompt(s), about " +
                              std::to_string(s.carried_cost) + " tokens" +
                              (s.forgotten ? "; the " + std::to_string(s.forgotten) +
                                                 " oldest did not fit"
                                           : std::string()));

        return true;
    }

    if(c == "new") {
        // Not while a reply is coming: its turns would arrive after the
        // conversation was emptied and start the new one off.
        if(s.working) {
            t.add(kind::note, "a reply is still coming -- wait for it, or "
                              "Escape it, and then /new");

            return true;
        }

        const std::size_t had = s.conversation.size();

        s.conversation.clear();

        t.add(kind::note, "a fresh conversation: the " + std::to_string(had) +
                          " earlier prompt(s) will not be sent; the files are "
                          "read afresh either way");

        if(!s.session.id.empty())
            t.add(kind::note, "the one before is saved as " + s.session.id);

        s.session = session::saved();

        return true;
    }

    if(c == "sessions") {
        if(!store) {
            t.add(kind::note, "sessions are not being saved");

            return true;
        }

        const std::vector<session::listed> all = store->list();

        if(all.empty())
            t.add(kind::note, "no sessions saved for this project yet");

        for(const session::listed& l : all)
            t.add(kind::note, describe(l) +
                              (l.id == s.session.id ? "  (this one)" : ""));

        return true;
    }

    t.add(kind::note, "no such command: /" + c + " -- try /help");

    return true;
}

/**
 * Ask the server what it offers, on a thread of its own (#450).
 *
 * **Its own relay, not the request's.** The first version of this took the
 * worker slot at startup, which meant a prompt typed while the list was in
 * flight was refused with "still working" -- for a question the user never
 * asked. A probe and a request are unrelated and run side by side.
 *
 * **A short timeout, deliberately not the request's ten minutes.** A model
 * list is answered from memory; jserve reads every model's context at
 * startup so that this route never touches a disk. Anything slower than a
 * few seconds is a server that is not there, and the user should be told so
 * while they can still do something about the URL.
 */
/**
 * Run `command` and take what it printed as the key (#497), or say why not.
 *
 * **A command, not a variable, and not the file.** The config file is read
 * by anything that can read the home directory, which on this machine is
 * every agent running as the user. And juanaco runs the build command as a
 * child, so a key in `ANTHROPIC_API_KEY` would be handed to `make` and
 * everything it starts. A command lets the key stay in the Keychain until
 * asked for, and then live only in this process.
 *
 * **What it printed is never said**, in an error or anywhere else; the
 * complaint is the program's name, its status and the first line of its
 * stderr. And it must be one token: a key carrying a line break would be a
 * second HTTP header, written by whatever printed it.
 */
bool read_key(const std::string& command, std::string& key, std::string& why) {
    const std::vector<std::string> argv = words(command);

    if(argv.empty()) { why = "names no program"; return false; }

    std::string out, err;
    int status = 0;

    try { status = sys::run(argv, out, err); }
    catch(std::exception& e) {
        why = argv[0] + " could not be run: " + e.what();

        return false;
    }

    if(status != 0) {
        const std::string first = err.substr(0, err.find('\n'));

        why = argv[0] + " exited " + std::to_string(status) +
              (first.empty() ? std::string() : ": " + first);

        return false;
    }

    const std::size_t from = out.find_first_not_of(" \t\r\n");

    if(from == std::string::npos) { why = argv[0] + " printed nothing"; return false; }

    const std::string got =
        out.substr(from, out.find_last_not_of(" \t\r\n") - from + 1);

    for(const char c : got)
        if((unsigned char)c <= ' ' || c == 0x7f) {
            why = argv[0] + " printed more than one word, or a control "
                  "character; a key is one token";

            return false;
        }

    key = got;

    return true;
}

/**
 * Whether a key may be sent to `url` (#497): over https, which jlib checks
 * the certificate and host name of, or to this machine. A bearer key on plain
 * http to anywhere else is readable by anyone on the path.
 */
bool may_carry_key(const std::string& url, std::string& why) {
    try {
        const util::URL u(url);

        const std::string scheme = u.get_protocol();
        const std::string host = u.get_host();

        if(scheme == "https") return true;

        if(scheme == "http" &&
           (host == "localhost" || host == "::1" || host.rfind("127.", 0) == 0))
            return true;

        why = "a key is sent only over https, or to this machine, and " + url +
              " is neither";
    }
    catch(std::exception& e) {
        why = "the url does not parse: " + std::string(e.what());
    }

    return false;
}

void list_models(sys::relay<event>& r, const std::string& url,
                 const std::string& key, double timeout)
{
    event e;

    e.n = news::models;

    try {
        http::options net;

        net.timeout = timeout;

        util::http::fields send;

        if(!key.empty()) send.add("Authorization", "Bearer " + key);

        const util::http::Response res =
            http::get(util::URL(url + "/models"), send, net);

        if(!res.ok())
            e.text = "the server answered " + std::to_string(res.status()) +
                     " " + res.reason();
        else
            e.offered = oa::listing::parse(res.body());
    }
    catch(std::exception& x) { e.text = x.what(); }

    r.emit(e);
}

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

    case news::remember:
        s.conversation.push_back(e.turns);

        return;

    case news::tally:
        s.rounds_used = e.rounds;
        s.attempts_used = e.attempts;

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

    case news::ask:
        s.question = e.text;

        // **Typeahead must not answer a question nobody has seen.** A key
        // already in the input buffer when the question appears was pressed
        // for something else -- a `y` to the last question, typed twice.
        flushinp();

        return;
    }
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
      << "  --format F      whole or hunks (default hunks)\n"
      << "  --rounds N      tool-call rounds a prompt may use (default 8)\n"
      << "  --attempts N    build attempts a prompt may use (default 3)\n"
      << "  --yes           write without asking; --ask asks\n"
      << "  --no-stream     wait for the whole reply rather than watching\n"
      << "                  it arrive; the only way to get a token count;\n"
      << "                  --stream watches\n"
      << "  --key-command CMD\n"
      << "                  a program that prints the endpoint's key, run\n"
      << "                  once with no shell; sent only over https or to\n"
      << "                  this machine, and never shown\n"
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
      << "\n"
      << "  Every option but --root, --resume, --sessions, --task and\n"
      << "  --help can be set in $XDG_CONFIG_HOME/juanaco/config\n"
      << "  (~/.config/juanaco/config) as\n"
      << "  `name = value`, without the dashes: `yes = on`, `format = whole`.\n"
      << "  Lines under `[DIR]` apply when --root is in DIR, the most\n"
      << "  specific last. Options on the command line win.\n"
      << "\n"
      << "  Enter sends, Ctrl-J adds a line, Ctrl-U clears the prompt,\n"
      << "  Up and Down bring back what was sent, Ctrl-B and Ctrl-F or\n"
      << "  the Page keys read back and forward,\n"
      << "  Escape stops a reply, Ctrl-C or /quit leaves.\n";
}

} // namespace

int main(int argc, char** argv) {
    state s;
    options o;

    // The flags, as settings, applied after the file so that they win.
    std::vector<setting> flags;

    bool list_sessions = false;

    static const char* const VALUED[] = {
        "url", "model", "context", "tokens", "timeout", "build", "format",
        "rounds", "attempts", "instructions", "key-command", 0
    };

    // A boolean flag and the value it sets: each has its opposite, because a
    // flag that cannot undo the file is not overriding it.
    static const char* const SWITCHES[][3] = {
        { "--yes", "yes", "on" },       { "--ask", "yes", "off" },
        { "--stream", "stream", "on" }, { "--no-stream", "stream", "off" },
        { "--loop", "loop", "on" },     { "--no-loop", "loop", "off" },
        { "--color", "color", "on" },   { "--no-color", "color", "off" },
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

    // Where this project's sessions are (#503). Without one juanaco still
    // works, so that is an error only to somebody who asked for a session.
    std::unique_ptr<session::store> store;
    std::string no_store;

    try { store.reset(new session::store(session::data_home(), o.root)); }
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

    // **The file, then the flags, and every complaint before initscr** for
    // the reason the usage error above gives (#489).
    std::string bad;

    const config cf = read_config(config_path(), o.root, bad);

    if(!bad.empty()) {
        std::cerr << argv[0] << ": " << bad << "\n";

        return 1;
    }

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
        }
        catch(std::exception& e) {
            std::cerr << argv[0] << ": --resume: " << e.what() << "\n";

            return 1;
        }

        const session::saved& was = s.session;
        const std::string where = "session " + was.id;

        s.conversation = was.conversation;

        all.push_back({ "format", was.format, where });
        all.push_back({ "loop", was.loop ? "on" : "off", where });
        all.push_back({ "rounds", std::to_string(was.rounds), where });
        all.push_back({ "attempts", std::to_string(was.attempts), where });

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

    // **The key, before curses** (#497), and only when one is asked for:
    // the command may show a Keychain dialog, and a failure is a usage
    // error, said where it can be read.
    if(!o.key_command.empty()) {
        std::string why;

        if(!read_key(o.key_command, o.key, why) || !may_carry_key(o.url, why)) {
            std::cerr << argv[0] << ": key-command: " << why << "\n";

            return 1;
        }
    }

    // Where the choice starts; `/model` moves it, and compose() reads it.
    s.model = o.model;
    s.names = s.session.names;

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
        t.add(kind::note, "with a key from " + words(o.key_command)[0] +
                          ", sent with every request");

    if(!o.yes)
        t.add(kind::note, "every write is asked about first; --yes skips the "
                          "asking");

    if(!store) t.add(kind::note, "this session will not be saved: " + no_store);

    // Last of the notes, so that the conversation follows it.
    if(o.resume) {
        t.add(kind::note, "resuming session " + s.session.id + ", saved " +
                          clock_of(s.session.at));

        if(!s.conversation.empty() && !s.titled && !s.conversation.back().empty())
            s.task = s.conversation.back()[0].content;

        replay(s.conversation, t);
    }

    // Said when the terminal has been given back, which is when `sc` below
    // goes, so this has to be made first.
    struct parting {
        std::string text;

        ~parting() { if(!text.empty()) std::cout << text << std::flush; }
    } bye;

    ui sc(o.color, o.mouse);

    // **One at a time, and held by the UI thread.** The relay is created when
    // a request goes out and destroyed when it has been drained; `worker`
    // being set is the same fact as `state::working`, which exists only
    // because `status` draws from `state` and not from here.
    std::unique_ptr<sys::relay<event> > worker;

    // Shared, because the worker may still be inside wait() when the UI
    // decides to leave, and the object it is waiting on must outlive that.
    std::shared_ptr<confirmer> confirm;

    // **The model list, on a relay of its own** -- see list_models() for why
    // it must not share the request's. Asked for once now, so the status
    // line has a ceiling before anything is sent, and again on `/model`.
    std::unique_ptr<sys::relay<event> > probe(new sys::relay<event>());

    {
        const std::string url = o.url, key = o.key;

        probe->start([url, key](sys::relay<event>& r) {
            list_models(r, url, key, 5.0);
        });
    }

    // When the request in flight went out, for the status line's clock.
    std::chrono::steady_clock::time_point began;

    std::string prompt;
    std::size_t caret = 0;

    // What Ctrl-W, Ctrl-K and Ctrl-U took, for Ctrl-Y to put back (#525),
    // and whether the last key was one of them.
    std::string deleted;
    bool deleting = false;

    // A resumed session's prompts are what was sent in it.
    input_history history;

    for(const std::vector<ai::message>& asked : s.conversation)
        if(!asked.empty()) history.sent(asked[0].content);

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

        // A fresh list, asked for by `/model`; never two at once.
        if(s.want_list && !probe) {
            s.want_list = false;

            probe.reset(new sys::relay<event>());

            const std::string url = o.url, key = o.key;

            probe->start([url, key](sys::relay<event>& r) {
                list_models(r, url, key, 5.0);
            });
        }

        // **Drained before a key is read, not after.** What the worker said
        // has to reach the screen whether or not anybody is typing, and
        // getch() is what gives this loop its pulse -- see timeout() in the
        // constructor.
        if(worker) {
            bool moved = false;

            for(const event& e : worker->take()) { absorb(e, s, t); moved = true; }

            // **The clock is its own reason to repaint.** Everything else
            // here draws because something arrived, and during prefill
            // nothing does -- which is the one stretch where the user most
            // needs to see that the program is alive. A second is the unit
            // shown, so a second is how often this can matter.
            const long now = std::chrono::duration_cast<std::chrono::seconds>(
                std::chrono::steady_clock::now() - began).count();

            if(now != s.elapsed) { s.elapsed = now; moved = true; }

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
                s.streaming = false;
                s.cancelling = false;

                // The last entry is finished whether or not the stream said
                // so: a cancelled reply has no [DONE] and must not have the
                // next one appended to it.
                t.seal();

                // A worker that ended cannot be waiting on an answer, so any
                // question still showing is stale -- and would swallow the
                // next y or n typed.
                s.question.clear();

                confirm.reset();

                keep(store.get(), o, s, t);

                moved = true;
            }

            if(moved) sc.draw(t, s, prompt, caret);
        }

        const int c = sc.key();

        if(c == KEY_RESIZE) { sc.layout(); sc.draw(t, s, prompt, caret); continue; }

        if(c == ERR) continue;

        // Deleting twice running is one deletion to Ctrl-Y, and any other key
        // comes between.
        const bool again = deleting;

        deleting = false;

        // **Reading back** (#512), and before the question below, which may
        // be about something a page up. Ctrl-B and Ctrl-F are less's, and
        // there because a Page key may not be: a laptop has it under fn, and
        // a terminal may keep it, or its shifted one, for itself.
        if(c == KEY_PPAGE || c == KEY_SPREVIOUS || c == 2) {
            sc.page(t, -1);
            sc.draw(t, s, prompt, caret);
            continue;
        }

        if(c == KEY_NPAGE || c == KEY_SNEXT || c == 6) {
            sc.page(t, 1);
            sc.draw(t, s, prompt, caret);
            continue;
        }

        if(c == ui::WHEEL_UP || c == ui::WHEEL_DOWN) {
            sc.scroll_by(t, sc.turned(c));
            sc.draw(t, s, prompt, caret);
            continue;
        }

        if(c == KEY_END || c == KEY_SEND) {
            sc.follow();
            sc.draw(t, s, prompt, caret);
            continue;
        }

        // **While a question is up it owns the keyboard.** A `y` meant for
        // the dialog must not land in the prompt, and a letter meant for the
        // prompt must not answer the dialog -- so nothing else is read until
        // it is answered. Resize was handled above, and Ctrl-C arrives as a
        // signal rather than a key, so neither is trapped here.
        if(!s.question.empty() && confirm) {
            jcode::consent said;
            const char* word = 0;

            if(c == 'y' || c == 'Y')      { said = jcode::consent::yes;  word = "yes"; }
            else if(c == 'n' || c == 'N') { said = jcode::consent::no;   word = "no"; }
            else if(c == 27)              { said = jcode::consent::stop; word = "stop"; }
            else continue;

            // On the record, because the transcript is the only account of
            // what was agreed to -- "written" says what happened, not that
            // somebody said yes to it.
            t.add(kind::edit, "asked: " + s.question + " " + word);

            s.question.clear();

            if(said == jcode::consent::stop) {
                // Stop, and stop the work too: a person who has seen enough
                // of the edits has seen enough of the attempt. Without this,
                // an edit agreed to before the Escape would be built and the
                // loop would go round again on its own.
                confirm->abandon();

                if(worker) worker->stop();

                s.cancelling = true;
            }
            else confirm->answer(said);

            // **Discard what was typed ahead**, so a `y` pressed twice is not
            // the answer to a question the second press never saw. Paired
            // with the flushinp() when a question appears; see absorb().
            flushinp();

            sc.draw(t, s, prompt, caret);

            continue;
        }

        // Ctrl-D on an empty prompt leaves, which is what a shell does.
        if(c == 4 && prompt.empty()) break;

        // Return only. '\n' is Ctrl-J and is handled below; see nonl() above
        // for why they are now different keys.
        if(c == '\r' || c == KEY_ENTER) {
            if(prompt.empty()) { sc.draw(t, s, prompt, caret); continue; }

            // Whatever this is, what comes of it is at the end.
            sc.follow();

            // **A request in flight blocks the next one, and the line stays
            // where it was typed.** Clearing it to say "not sent" would make
            // somebody retype a paragraph, and queueing it would open a
            // second conversation against a cache that has not finished the
            // first. Slash commands still work: they are local, and the job
            // was copied when it went out, so a `/mode` now takes effect on
            // the next request rather than halfway through this one.
            if(worker && !is_command(prompt)) {
                t.add(kind::note, "still working -- your line is kept; "
                                  "Escape stops the reply");

                sc.draw(t, s, prompt, caret);

                continue;
            }

            const std::string line = prompt;

            history.sent(line);

            prompt.clear();
            caret = 0;

            if(is_command(line)) {
                if(!command(line, s, t, o, store.get())) break;
            }
            else {
                // `//x` was a prompt whose first character is a slash.
                const std::string text =
                    line.size() > 1 && line[0] == '/' && line[1] == '/'
                        ? line.substr(1) : line;

                t.add(kind::you, text);

                if(!s.titled) s.task = text;

                worker.reset(new sys::relay<event>());

                confirm = std::make_shared<confirmer>();

                // By value into the thread: see `job`, which is copied for
                // exactly this.
                const job j = compose(o, s, text);

                // The confirmer by shared pointer, so it outlives a worker
                // that is still inside wait() whatever order teardown runs in.
                std::shared_ptr<confirmer> asks = confirm;

                worker->start([j, asks](sys::relay<event>& r) {
                    work(r, j, *asks);
                });

                began = std::chrono::steady_clock::now();

                s.working = true;
                s.streaming = false;
                s.cancelling = false;
                s.elapsed = 0;

                // A new request has said nothing yet: the last one's
                // progress would be a stale number on the status line.
                s.prefill_done = s.prefill_total = 0;
            }

            sc.draw(t, s, prompt, caret);

            continue;
        }

        // Ctrl-J: a newline in the prompt rather than a submission. Enter is
        // taken, and a coding request is a paragraph.
        if(c == 10) {
            prompt.insert(caret, 1, '\n');
            caret++;
            sc.draw(t, s, prompt, caret);
            continue;
        }

        // **Ctrl-U clears the prompt, and here that is load-bearing rather
        // than a convenience.** A line refused because a request is in
        // flight stays in the prompt, which is the kind thing to do with a
        // paragraph -- and with no way to clear it the next thing typed is
        // appended to it. `/quit` after a refusal became
        // "and so is this/quit", which is not a command, so it was refused
        // in turn and Ctrl-C was the only way out of the program. The pty
        // test found that, and it is why the refusal and the clear had to
        // arrive together.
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
        if(c == KEY_DC || c == 4) {
            if(caret < prompt.size())
                prompt.erase(caret, head(prompt.substr(caret), 1).size());

            sc.draw(t, s, prompt, caret);

            continue;
        }

        if(c == ui::WORD_LEFT || c == ui::WORD_RIGHT || c == 1 || c == KEY_HOME || c == 5) {
            caret = c == ui::WORD_LEFT  ? word_left(prompt, caret)
                  : c == ui::WORD_RIGHT ? word_right(prompt, caret)
                  : c == 5              ? line_end(prompt, caret)
                                        : line_start(prompt, caret);

            sc.draw(t, s, prompt, caret);

            continue;
        }

        if(c == KEY_BACKSPACE || c == 127 || c == 8) {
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
        if(c == KEY_UP || c == KEY_DOWN) {
            const bool up = c == KEY_UP;

            if(!sc.move_row(prompt, caret, up) &&
               (up ? history.back(prompt) : history.forward(prompt)))
                caret = prompt.size();

            sc.draw(t, s, prompt, caret);

            continue;
        }

        if(c == KEY_LEFT)  { if(caret) { std::size_t at = caret - 1; while(at > 0 && (prompt[at] & 0xc0) == 0x80) at--; caret = at; } sc.draw(t, s, prompt, caret); continue; }
        if(c == KEY_RIGHT) { if(caret < prompt.size()) { std::size_t at = caret + 1; while(at < prompt.size() && (prompt[at] & 0xc0) == 0x80) at++; caret = at; } sc.draw(t, s, prompt, caret); continue; }

        // **Escape stops the reply without ending the conversation**, which
        // is jalpaca's rule and the right one: the turns so far are still
        // the context for the next prompt, and a key that threw them away
        // would make a mis-hit expensive.
        //
        // What it cannot do is land instantly during prefill. The sink is
        // where cancellation is noticed and the sink is not called until
        // something arrives, so an Escape in the silent stretch is
        // *recorded* and honoured at the next thing the server sends: a
        // progress report from a server that makes them (#451), every 256
        // tokens, and otherwise the first token.
        if(c == 27) {
            if(worker && !s.cancelling) {
                worker->stop();

                s.cancelling = true;

                // **No note here while a reply is arriving, and a live run
                // is what taught that.** The sink refuses at the *next*
                // chunk, so tokens keep landing for a moment after the key
                // -- and a note added now closes the streaming entry, so the
                // rest of the reply started a second one *below* the note.
                // Against a real model it read:
                //
                //     To
                //     -- cancelled -- the reply so far is kept
                //      rewrite `hello.cc` as a long heavily commented ...
                //
                // The status line says `cancelling` immediately, which is
                // the feedback that the key was seen; the worker says
                // `cancelled` when it has actually stopped, in order.
                //
                // During prefill there is no open entry to split, so there
                // the note is the only way to know the key registered -- and
                // it has to say that it is recorded rather than done, and
                // when it will be. A server that reports progress (#451) is
                // heard from every 256 tokens, and the cancel lands at the
                // next report; one that does not is silent until the first
                // token. Before anything has arrived juanaco cannot tell
                // which it is talking to, so it says only what is true of
                // both.
                if(!s.streaming)
                    t.add(kind::note,
                          s.prefill_total
                              ? "cancelling; the server is still reading the "
                                "prompt, so it takes effect at its next "
                                "progress report"
                              : "cancelling; nothing has arrived yet, so it "
                                "takes effect when something does");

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
    // relay's destructor joins, and a worker inside a ten-minute HTTP read
    // does not come back when it is asked to: wanted() is read between items
    // and a blocking read is not between items. So `/quit` at the wrong
    // moment would restore the terminal and then hold the shell for ten
    // minutes with nothing on screen to say why.
    //
    // Ask, wait two seconds, and then stop waiting. A worker that was
    // writing a file or running a build finishes well inside that and gets
    // joined properly; one in a read never will, and the process has nothing
    // left to do -- the socket is the kernel's to close.
    //
    // **What this does not promise.** jcode::apply truncates and writes
    // directly rather than renaming a temporary over the target, so a worker
    // killed in the middle of one leaves a short file. The window is a single
    // ofstream wide, and two seconds is a great deal longer than it -- but it
    // is a window, and closing it means atomic replacement inside apply(),
    // which is the library's to do and not this exit path's.
    //
    // The model list goes first and is simply asked to stop: its timeout is
    // five seconds rather than ten minutes, and a relay that is still inside
    // a connect is joined by its destructor within that.
    if(probe) probe->stop();

    if(worker) {
        // **Abandon first.** A worker blocked on a write question would
        // otherwise sit out the whole grace below and be `_Exit`ed past --
        // the wrong way to leave something that was only waiting for an
        // answer it could be given. Abandoned, it writes nothing more,
        // finishes, and is joined.
        if(confirm) confirm->abandon();

        worker->stop();

        for(int i = 0; i < 20 && !worker->done(); i++) ::usleep(100 * 1000);

        if(!worker->done()) {
            // The terminal first, so the message lands on one that can show
            // it, and because _Exit runs no destructor to give it back.
            sc.leave();

            std::cerr << "juanaco: left with a request still in flight; "
                      << "not waiting for it\n";

            std::cout << bye.text << std::flush;

            std::_Exit(0);
        }
    }

    return 0;
}
