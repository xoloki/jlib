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

#ifndef JLIB_APPS_HARNESS_MODEL_HH
#define JLIB_APPS_HARNESS_MODEL_HH

/**
 * What juanaco is made of, apart from what it does: the transcript, the state
 * of the session, what it was started with, and what the worker has to say.
 */

#include <jlib/apps/harness/colours.hh>
#include <jlib/apps/harness/fetch.hh>
#include <jlib/apps/harness/jcode.hh>
#include <jlib/apps/harness/monitor.hh>
#include <jlib/apps/harness/outbox.hh>
#include <jlib/apps/harness/warm.hh>
#include <algorithm>
#include <jlib/apps/harness/rules.hh>
#include <jlib/apps/harness/session.hh>
#include <jlib/apps/harness/undo.hh>

#include <jlib/ai/openai.hh>

#include <cstdlib>
#include <chrono>
#include <map>
#include <string>
#include <utility>
#include <vector>

namespace jlib {
namespace apps {
namespace juanaco {

namespace oa = ai::openai;

/** Dollars for a million tokens. */
struct price {
    double in = 0;
    double out = 0;

    /** For a million that were written to a cache, and that were read from it. */
    double keep = 0;
    double kept = 0;

    /** @param read all that was sent, what the cache had with it */
    double of(unsigned long long read, unsigned long long wrote, unsigned long long cache_written = 0, unsigned long long cache_read = 0) const {
        const unsigned long long cached = std::min(read, cache_written + cache_read);

        return (in * double(read - cached) + out * double(wrote) + keep * double(cache_written) + kept * double(cache_read)) / 1e6;
    }
};

/** `322,919`: a number that is read at a glance. */
std::string grouped(unsigned long long n);

/** `$0.77`, and `$0.043` where a cent is a lot of it. */
std::string dollars(double d);

/** Header fields, by name and value. */
typedef std::vector<std::pair<std::string, std::string> > header_fields;

/** What a transcript entry is, which decides how it is drawn. */
enum class kind {
    you,        ///< what was typed
    model,      ///< what came back
    tool,       ///< a tool call the model asked for
    build,      ///< output from the build
    edit,       ///< an edit applied, refused or left alone
    note,       ///< juanaco talking about itself
    sample      ///< what something is drawn in, for /colors (#531)
};

struct entry {
    kind k = kind::note;
    std::string text;
    colours::part as = colours::part::note;     ///< of a sample: what it is of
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

    void sample(colours::part as, const std::string& text) {
        add(kind::sample, text);

        m_entries.back().as = as;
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
    /** What the screen is drawn in (#531): the config's, until /colors. */
    colours::choice colours;

    /** Whether the conversation is one that was saved and opened again (#573). */
    bool resumed = false;

    /** What is done without asking; the same one as in the options, and what
     *  the line at the bottom says. Not kept with a session. */
    rules::standing leave = std::make_shared<std::atomic<rules::leave> >(rules::leave::ask);

    /**
     * What the top line says: the prompt being worked on, or the last one
     * that was. `--task` puts something else there and it stays (`titled`).
     */
    std::string task = "(no task yet)";

    /** Whether nobody has said whom to ask, in a config or otherwise (#663). */
    bool nobody_said = false;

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
     * jicuna uses the first it was given, but nothing in the protocol says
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
     * a real jicuna, and the `hunks` default failed on the first trivial
     * edit: Qwen2.5-Coder-7B answered with `path/to/hello.cc` -- the prompt's
     * own example prefix pasted back -- and the edit was refused, because
     * `hunks_in` took the line before the marker raw and cleaned nothing.
     * #457 ran those names through `clean()`, and #465 made the prompt show
     * the real file, which left the choice to be measured rather than made
     * on the way past; #348 is why both formats exist.
     */
    jcode::format edits = jcode::format::hunks;

    bool build = false;
    /** How many times a prompt may ask for tools, and 0 for no limit, which
     *  is what there is unless one was set (#552): whoever is watching has
     *  Escape. */
    unsigned int rounds = 0;
    unsigned int attempts = 3;

    // Counters for /stats and the status line, totalled across every
    // exchange of the session. Zero until something has been sent, which is
    // a different fact from zero because nothing was counted -- see /stats,
    // which says which it is.
    unsigned long long tokens_in = 0;
    unsigned long long tokens_out = 0;

    /** Of `tokens_in`, what a cache had and what was written to it (#548). */
    unsigned long long cache_read = 0;
    unsigned long long cache_written = 0;

    /** How often it was read only to be kept, what that cost, which is in `spent`
     *  as well, and why it came to an end if it failed. */
    unsigned int warmed = 0;
    double warming = 0;
    std::string not_warm;

    /** What the next prompt will begin with, to be kept until then, and when the
     *  request that last had it was begun. */
    std::string next_begins;
    warm::clock::time_point next_since;

    /** What that came to, by the prices in the config, and whether some of it
     *  was by a model with none there. */
    double spent = 0;
    bool unpriced = false;

    /** What the estimate of the last prompt was worth, for /stats. */
    std::string drift;

    /** Tokens that the server counted for each that was estimated, and at least
     *  1: what earlier prompts are fitted by (#600). */
    double density = 1;

    /**
     * The conversation is to be put together in a note, or is being (#600); the
     * note, once it has come; and what is to be sent then, with whether it was
     * an event. Not tried twice for the same.
     */
    bool compact = false, compacting = false;

    /** What a command has made for the model, to be sent as if typed (#532). */
    std::string sending;
    std::string note, after;
    bool after_event = false, tried = false;

    /** Whether it has been said that the conversation is nearly full. */
    bool full_said = false;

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

    /** The prompt in flight as far as it has come, a round at a time (#566), to
     *  be saved with the rest and no part of it. */
    std::vector<ai::message> on_its_way;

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
     * `waiting` unless the server says how far it has got -- jicuna does,
     * since #451, and then it is `reading N of M`; see prefill_done. Never a
     * guess dressed as a fact.
     */
    bool streaming = false;

    /**
     * How far the server says prefill has got (#451), when it says: jicuna
     * sends `: prefill DONE TOTAL` between chunks, and that turns `waiting`
     * into something true -- `reading 2048 of 4096`. Zero `total` when
     * nothing has been said, which is every server but jicuna and every
     * prompt too short to be chunked.
     */
    std::size_t prefill_done = 0;
    std::size_t prefill_total = 0;

    /** Seconds the request in flight has taken, for the status line. */
    long elapsed = 0;

    /** What is being run for it, as the status line has it, or nothing (#624);
     *  since when, and for how many seconds. */
    std::string running;
    std::chrono::steady_clock::time_point running_since;
    long running_for = 0;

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

    /** Whether it can be answered for the rest of the session (#519). */
    bool lasting = false;

    /** What has been agreed to and read; see rules::memory. `/new` empties
     *  it. */
    rules::memory memory;

    /**
     * A prompt that waits to go until it has been said whether a model may
     * write and build with nobody asked (#519), and whether it has been.
     */
    std::string held;

    /** The snapshots of this project (#577), or none where nothing is saved. */
    std::shared_ptr<undo::history> undo;

    /** What was sent while the model was at work, and waits (#679). The worker has
     *  the same one. */
    std::shared_ptr<outbox> queued = std::make_shared<outbox>();

    /** Whether the last request came to nothing: the server refused it, or could
     *  not be reached. */
    bool failed = false;

    /** What is watched while this runs (#591), or none. */
    std::shared_ptr<monitor::watchers> monitors;

    /** What came of it that is still to be shown, once no reply is coming: a
     *  line in the middle of one would cut it in two. */
    std::vector<std::string> overheard;

    /** How many events wait for a model, for the status line. */
    std::size_t waiting = 0;

    /**
     * Rounds that events have had since somebody last typed, whether the prompt
     * in flight is one of theirs, and what was last said of why they wait.
     */
    unsigned int by_events = 0;
    bool of_event = false;
    std::string held_back;

    /** What the question is about, when it is that: so many prompts to undo, or
     *  -1 for the last undo itself. */
    int undoing = 0;

    /**
     * Whether what somebody types is done with no sandbox and no questions
     * (#635). **Not a setting**, and not kept with a session: it is said each
     * time, on the command line, or it is not so. And it is about what somebody
     * typed: a prompt that a monitor woke is held as if this were off.
     */
    bool bypass = false;

    /** A prompt that was saved has had something added to it. */
    bool amended = false;
    bool unattended = false;

    std::string mode_name() const {
        return edits == jcode::format::whole ? "whole" : "hunks";
    }
};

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

    /**
     * Which protocol the server speaks (#548): with nothing said, Anthropic's
     * own where `url` is theirs, and OpenAI's anywhere else. See native().
     */
    enum class speech { by_url, openai, anthropic } protocol = speech::by_url;

    /** Whether what is sent is to be kept for the next request, where the
     *  protocol has that. */
    bool cache = true;

    /** For how many minutes after a prompt it is kept for the next one, and how
     *  often in seconds it is read for that; see warm.hh. */
    unsigned int warm = 30;
    unsigned int warm_every = 270;

    /** The build command, split on whitespace.  Empty means none at all. */
    std::string build;

    /** Where it runs, and what is open to it there (#520). */
    sandbox::settings box;

    /** Whether the model may run commands (#543). */
    bool commands = true;

    /** Whether it may read pages from the web (#518). */
    fetch::when fetch = fetch::when::on;

    /** What programs are lent of the environment (#580). */
    std::vector<lend::loan> loans;

    /** Whether a long conversation is put together in a note by itself, before
     *  its oldest prompts would be left out (#600). */
    bool compact = true;

    /** Whether there are skills (#532), and where besides the user's own and
     *  the project's. See skill_dirs(). */
    bool skills = true;
    std::vector<std::string> skill_dirs;

    /** What is run to watch, for as long as this does (#591). */
    std::vector<monitor::spec> monitors;
    bool watch = true;

    /**
     * How many rounds events may have with nobody typing in between.
     *
     * Each is paid for, and nobody may be there to see it: a monitor that says
     * something every minute would be a bill in the morning.
     */
    unsigned int monitor_rounds = 50;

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

    /** Edits are not asked about, except where a rule says so. */
    rules::standing leave = std::make_shared<std::atomic<rules::leave> >(rules::leave::ask);

    /** That `yes` and a build together are meant, and need not be asked about:
     *  from a project's section of the config and nowhere else (#519). */
    bool unattended = false;

    /** `allow`, `ask` and `deny`, from every section that applies (#519). */
    std::vector<rules::rule> rules;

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

    /** Whether it is in the keychain, by juanaco's own hand (#704), and not a
     *  program's to print. */
    bool key_kept = false;

    /**
     * What a model costs, in dollars for a million tokens, by its name (#501).
     * From the config and nowhere else: a table of ours would be wrong before
     * long, and nobody would know.
     */
    std::map<std::string, price> prices;

    /** What `header` added to every request (#521), once for each name. */
    header_fields headers;

    /** `--resume` (#503), and the id after it if there was one; without, it
     *  is the session saved last. */
    bool resume = false;
    std::string resume_id;
};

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
    ask,       ///< a question; the worker is now blocked on the answer
    warmed,    ///< what was kept has been read, so that it is kept for longer (#548)
    next,      ///< what the next prompt will begin with
    running,   ///< a command or the build is being run, or with no text has ended (#624)
    recalled,  ///< what was agreed to and read, for the next prompt (#519)
    layout,    ///< what lay_out() decided, for /files
    tally,     ///< rounds and attempts consumed, at the end of a request
    models,    ///< what the server lists, or why it would not
    compacted, ///< the note that a conversation was put together in (#600)
    so_far,    ///< the same after each round, and not the last word (#566)
    heard,     ///< what was sent meanwhile goes with the next round (#679)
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
    unsigned long long cache_read = 0;
    unsigned long long cache_written = 0;
    unsigned int context_used = 0;
    bool has_usage = false;
    bool priced = false;
    double cost = 0;

    // news::layout
    std::vector<std::string> sent;
    std::vector<std::string> dropped;
    std::string instructed;
    std::size_t estimate = 0;
    std::size_t carried = 0;
    std::size_t forgotten = 0;
    std::size_t carried_cost = 0;

    double density = 0;             ///< news::tally: see state::density, or 0

    // news::remember
    std::vector<ai::message> turns;

    // news::ask: whether yes for the session is an answer
    bool lasting = false;

    // news::next: when the request that last had it was begun
    warm::clock::time_point since;

    // news::recalled
    rules::memory memory;

    // news::reading
    std::size_t done = 0;
    std::size_t total = 0;

    // news::tally
    bool failed = false;
    unsigned int rounds = 0;
    unsigned int attempts = 0;

    // news::models -- `text` carries the error when there is one
    std::vector<oa::listing> offered;
};

}
}
}

#endif // JLIB_APPS_HARNESS_MODEL_HH
