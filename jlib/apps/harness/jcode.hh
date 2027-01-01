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

#ifndef JLIB_APPS_HARNESS_JCODE_HH
#define JLIB_APPS_HARNESS_JCODE_HH

/**
 * @file
 *
 * What a model said, turned into files on disk (#265).
 *
 * The format is aider's (Apache License 2.0, see NOTICE), its `whole`: a filename on its own line, a fence, the
 * entire file, a closing fence. It needs no tool calling, which is why #242
 * starts here.
 *
 *     path/to/filename.js
 *     ```
 *     // entire file content
 *     ```
 *
 * ## Lenient, and every guess on the record
 *
 * Models get the envelope wrong constantly -- they bold the filename, end it
 * with a colon, make it a heading, wrap it in backticks, or paste the
 * `path/to` prefix out of the prompt's own example. A harness that refuses a
 * reply over any of that is useless, so each of those is absorbed.
 *
 * **Each one is a guess, and each is recorded against the edit it produced.**
 * A guess nobody can see is how the wrong file gets written and nobody learns
 * why. `edit::guesses` carries them; a caller is expected to print them.
 *
 * Anything not on that list is refused rather than guessed at, so the list is
 * the contract and grows only with a failure to point at.
 */

#include <jlib/apps/harness/lend.hh>
#include <jlib/apps/harness/rules.hh>
#include <jlib/apps/harness/sandbox.hh>

#include <jlib/ai/openai.hh>

#include <functional>
#include <memory>
#include <string>
#include <utility>
#include <vector>

namespace jlib {
namespace apps {
namespace jcode {

/** One file the model asked for, and what was assumed to get it. */
/**
 * One search-and-replace, as a model wrote it.
 *
 * `search` is the text as it is now, exactly -- not a pattern and not a
 * paraphrase. See apply(), which refuses a hunk it cannot find and one it
 * finds twice, rather than guessing which was meant.
 */
struct hunk {
    std::string search;
    std::string replace;
};

struct edit {
    /** The name after cleaning.  Relative; see contain(). */
    std::string name;

    /**
     * The whole file, as the model gave it -- empty when `hunks` is not.
     *
     * The two formats are alternatives, not layers: a reply is in one or the
     * other and an edit carries whichever arrived. #348 has why both exist,
     * which is that they fail differently -- whole-file by omission, into the
     * file, and hunks by not matching, into a refusal.
     */
    std::string content;

    /**
     * The changes to make, when the reply came in search/replace form.
     *
     * Resolved by apply() rather than by parse(), because resolving needs the
     * file and parse() promises not to touch one.
     */
    std::vector<hunk> hunks;

    /**
     * What was absorbed to arrive at that name, in the order it happened.
     *
     * Empty is the good case and the common one.  Anything here means the
     * reply was not in the format asked for and jcode decided what it meant.
     */
    std::vector<std::string> guesses;

    /**
     * Which of a conversation's replies this came from, from one, and how
     * many there were (#469); both 0 for an edit that did not come through
     * gather(). Any reply but the last was one that also asked for a tool.
     */
    unsigned int in_reply = 0;
    unsigned int of_replies = 0;
};

/** A block that was not taken, and why not. */
struct refusal {
    std::string name;      ///< empty when that was the problem
    std::string why;
};

/** What a reply turned out to contain. */
struct reply {
    std::vector<edit> edits;
    std::vector<refusal> refusals;

    /**
     * Calls the model asked for, which jcode cannot make yet (#316).
     *
     * **Recorded rather than ignored.** The markup is prose to the edit
     * parser, so a reply that is entirely a tool call reads as a reply with
     * no edits in it -- and "the model produced nothing usable" is what a
     * model too weak to follow the format looks like. These are different
     * problems and a user has no way to tell them apart from silence.
     *
     * Acting on one is the agent loop, which is #310's second piece.
     */
    std::vector<ai::openai::call> calls;

    /** Every guess across every edit, for a caller that just wants to print. */
    std::vector<std::string> guesses() const;
};

/**
 * Read a model's reply.
 *
 * @param text  the whole reply
 * @param known the files that were sent, which is what makes the basename
 *              rescue and "is this a new file" answerable.  May be empty.
 *
 * Never throws and never writes anything: a reply is data, and the decision to
 * put it on disk is apply()'s.
 *
 * **A block whose fence never closes is refused, always.** jicuna stops at the
 * context wall and a whole-file reply cut short is a corrupted file -- the
 * same hazard #256 is about, arriving from the other side. That refusal is the
 * load-bearing one here.
 *
 * A file containing a fence line cannot survive this format at all: the block
 * ends early and what follows reads as prose. aider chooses a fence that does
 * not collide with the files it sends and records that longer fences do not
 * help, because models revert to three backticks anyway. That is a property of
 * the format rather than a defect here, and the response is to notice rather
 * than to write half a file.
 */
reply parse(const std::string& text, const std::vector<std::string>& known);

/**
 * The edits a whole conversation sent, rather than its last reply's (#469).
 *
 * A reply that asks for a tool is not the last one, and its text used to be
 * kept in the turns and never read for edits -- so a model that sent a hunk
 * and a `search` call in one reply, measured, had a correct edit dropped when
 * its next and final reply was one line of prose. Every reply is parsed now,
 * in order, under the rule parse() keeps inside one: **one block per file
 * wins, and it is the last.** A later block for the same file supersedes an
 * earlier one, and the earlier one is a refusal saying so.
 *
 * **Prose revokes nothing.** A last reply saying no change is needed after
 * all leaves the earlier block standing; it is the person deciding, with the
 * question saying which reply the edit came from (see origin()), not a
 * sentence that may be the model repeating a tool's answer back.
 *
 * **One exception, on the side of writing less**: in a reply that went on to
 * ask for a tool, a block whose filename had to be guessed because it had
 * none is refused. A model about to look something up quotes the code it is
 * asking about, and with one file sent that quote would be given the file's
 * name. A block that names its file is an edit wherever it arrives.
 *
 * One reply is exactly parse().
 */
reply gather(const std::vector<std::string>& replies,
             const std::vector<std::string>& known);

// ---------------------------------------------------------------- the prompt

/**
 * Something the model may ask for, and what happens when it does.
 *
 * `parameters` is a JSON Schema as text, for the same reason
 * `openai::request::tools` is: the shape belongs to whoever wrote the tool and
 * there is no struct that holds one without losing something.
 *
 * `run` is given the call's arguments as JSON text and returns what the model
 * is shown. It may throw: the loop turns that into a result saying so, because
 * a model waiting for an answer it will never get is worse than a model told
 * the tool failed.
 */
struct tool {
    std::string name;
    std::string description;
    std::string parameters;

    std::function<std::string(const std::string& arguments)> run;
};

/**
 * What to tell a model so that parse() can read what comes back.
 *
 * **Beside the parser on purpose.** The prompt and the parser are two halves
 * of one contract -- this says "filename, fence, whole file, fence" and
 * parse() is what happens when the model does something else. Put them in
 * different files and they drift, and the drift shows up as a harness that
 * quietly stops applying edits.
 */
/** Which shape a reply should come back in. */
enum class format {
    whole,   ///< filename, fence, the entire file, fence
    hunks    ///< filename, then search/replace blocks
};

/**
 * `example` is the file to show in the format's example -- lay_out() passes
 * the file being sent when there is exactly one -- and empty shows
 * `path/to/filename.cc`, a name no file has (#465).
 *
 * `markup` is whether to say how a tool is asked for in text (#499), which a
 * server that has the tools in its own protocol needs none of (#548).
 */
std::string system_prompt(const std::vector<tool>& tools =
                              std::vector<tool>(),
                          format want = format::whole,
                          const std::string& example = std::string(),
                          bool markup = true);

/**
 * How many tokens a string is likely to be, erring high.
 *
 * jcode has no tokenizer -- the vocabulary is behind the server -- so this is
 * a guess, and the direction of the error is chosen rather than accidental.
 *
 * Measured over eight files of jlib source and prose, bytes per token:
 *
 *     Qwen2.5-Coder   3.84 overall, 3.52 worst
 *     Llama 3.2       3.87 overall, 3.53 worst
 *     TinyLlama       3.12 overall, 2.80 worst
 *
 * The folk rule of four is wrong in the direction that costs: it undercounts
 * by 4% on the coder vocabularies and 28% on TinyLlama's older 32k one, and
 * undercounting means overflowing a context you believed you fitted -- which
 * is #256's silent trim, arriving at the client that cannot see it.
 *
 * So the divisor is the **worst** ratio seen, not the mean. Sending fewer
 * files than strictly necessary costs a little context; sending more than fits
 * costs the head of the conversation without saying so.
 */
std::size_t estimate_tokens(const std::string& text);

/** The divisor above, exposed so a caller can say what it used. */
double bytes_per_token();

/** One file to put in front of the model. */
struct source {
    std::string name;
    std::string content;
};

/** A request laid out, and everything decided on the way. */
struct plan {
    /** The turns to send, system first. */
    std::vector<std::pair<std::string, std::string> > turns;

    /** The files that made it in, in the order they appear. */
    std::vector<std::string> sent;

    /** The instructions' name if they made it in, and empty if not (#492). */
    std::string instructed;

    /** What was left out, and why -- the same policy as every other guess. */
    std::vector<std::string> dropped;

    /** What estimate_tokens() made of the whole prompt. */
    std::size_t estimate = 0;
};

/**
 * Lay out a request that fits `budget` tokens.
 *
 * Files are dropped **whole**, never truncated: half a file in a prompt is
 * worse than no file, because the model will complete it rather than notice.
 * They go in the order given and the ones that do not fit are the ones at the
 * end, which is a rule a caller can see rather than a relevance judgement
 * nothing here is qualified to make.
 *
 * The newest thing -- the request itself -- is never dropped. A request whose
 * own question does not fit is laid out anyway and left to the server to
 * refuse, because refusing it here would be this code deciding what the model
 * can read.
 *
 * **`instructions` are the project's own** (#492) -- an `AGENTS.md` -- and go
 * in the system turn after jcode's, so the reply format still comes first.
 * They are costed **after the files** and dropped whole when they do not
 * fit, with a reason, like a file: a model without the file cannot edit it
 * at all, and one without the instructions edits it without the house style.
 * An empty `content` is none. `markup` is system_prompt()'s.
 */
plan lay_out(const std::string& request, const std::vector<source>& files,
             std::size_t budget,
             const std::vector<tool>& tools = std::vector<tool>(),
             format want = format::whole,
             const source& instructions = source(), bool markup = true);

/**
 * How far the estimate was out, once a reply says what it really cost.
 *
 * @param estimated what plan::estimate said
 * @param actual    usage.prompt_tokens from the reply
 *
 * An estimate that reports its own error is a different thing from a
 * constant, and this is the only place the true ratio for a given model is
 * ever visible: the vocabulary is on the other side of the wire.
 */
std::string estimate_drift(std::size_t estimated, std::size_t actual);

/** The tool list as the protocol wants it, for `openai::request::tools`. */
std::string declare(const std::vector<tool>& tools);

/**
 * Why a conversation stopped.
 *
 * Four outcomes rather than a bool, because a harness that exits the same way
 * for all of them is telling the user nothing -- which is the failure this
 * whole arc keeps finding in different clothes.
 */
enum class ending {
    answered,    ///< the model replied without asking for anything
    bounded,     ///< told to answer with what it had, it asked for more
    refused,     ///< the far end refused; see detail
    failed       ///< the exchange threw; see detail
};

const char* spell(ending e);

/** One call the loop dispatched, for announcing and for tests. */
struct ran {
    std::string name;
    std::string arguments;
    bool known = false;    ///< false when no tool by that name is registered
    std::string failed;    ///< set when the handler threw
};

/** How a conversation ended, and everything it did on the way. */
struct conversation {
    std::vector<ai::message> turns;   ///< the whole exchange, as it ended
    std::string text;                 ///< the final reply's prose

    /**
     * Every reply's text, in order, the last of them `text` (#469). An edit
     * can arrive in any of them -- see gather().
     */
    std::vector<std::string> replies;

    ending why = ending::answered;
    std::string detail;

    unsigned int rounds = 0;
    std::vector<ran> calls;

    /** Why it was told to answer with what it had, when it was (#552). */
    std::string cut;

    /** How many earlier prompts were let go of to make room (#600), and how many
     *  turns those were. */
    std::size_t let_go = 0, turns_gone = 0;
};

/**
 * Told of each call as it is about to run, and again, with `failed` set, if it
 * threw. As it happens: told of them all at the end, somebody watches a screen
 * that says nothing for as long as a model reads.
 */
typedef std::function<void(const ran&)> watcher;

/** How far one conversation may go. */
struct bounds {
    bounds() = default;
    bounds(unsigned int r, std::size_t c = 0) : rounds(r), context(c) {}

    /** How many times it may ask for tools; 0 for as often as it likes. */
    unsigned int rounds = 8;

    /** How many tokens it may come to, all that is sent and the answer; 0 for
     *  as many as there are (#501). */
    std::size_t context = 0;

    /**
     * The earlier prompts in it, how many turns each is, oldest first, after
     * the system's (#600). **They go before a call is refused**, the oldest
     * first: what is being worked on is worth more than what was.
     */
    std::vector<std::size_t> earlier;

    /**
     * What somebody has said since, for the next round, as meanwhile() puts it
     * (#679); or nothing, which is also the answer where it is more than so
     * many tokens. Asked after the results of a round, but not where the model is
     * to answer now with what it has: then it is for a prompt of its own.
     */
    std::function<std::string(std::size_t room)> heard;
};

/**
 * One exchange with the far end: the turns and the tool list in, a reply out.
 *
 * Injected rather than called directly so the loop can be tested with no
 * model, no server and no disk -- which is most of why it is here rather than
 * in jcode_main.
 */
typedef std::function<ai::openai::answer(const std::vector<ai::message>&,
                                         const std::string& tools)> exchange;

/**
 * Drive a conversation until the model stops asking for tools.
 *
 * Each round: send, and if the reply carries calls, run them and go round with
 * the results appended. **The assistant turn carries the calls themselves**,
 * not only the results -- `ai::chat` renders them into the model's own markup
 * (#311), and without them the model is shown a result for a call it cannot
 * see itself having made, and asks again.
 *
 * A call naming a tool that is not registered is refused, and the refusal is
 * sent back as that call's result. A model that asked for something which does
 * not exist should be told so rather than left waiting -- and the refusal is
 * recorded in `conversation::calls` rather than hidden, which is jcode's rule
 * from #265 applied to a new kind of guess.
 *
 * ## Where it stops, and that it ends with an answer (#552)
 *
 * - **At `within.rounds`**, if there is such a limit.
 * - **When it goes round in a circle**: the same calls with the same results,
 *   for the third time. Nothing that it asks for changes what it is told, so
 *   the fourth will not either. A small model does this, and it is the reason
 *   that there was ever a limit.
 * - **When the conversation is full**: `within.context`, by the server's own
 *   count of it where there is one. A result that does not fit is not sent;
 *   what is sent says how long it was and how much room there is.
 *
 * It used to end there with nothing, and everything it had read was read for
 * nothing. Now the last results go to it with a line that says so, and it
 * answers with what it has. `cut` says why. If it asks for a tool all the same,
 * that is `ending::bounded`.
 *
 * Never writes anything. Applying the edits in the final reply is still
 * apply()'s, and still the caller's decision.
 */
conversation converse(std::vector<ai::message> turns,
                      const std::vector<tool>& tools,
                      const exchange& send,
                      const bounds& within = bounds(),
                      const watcher& seen = watcher());

/** What a person said when asked. */
enum class consent {
    yes,    ///< do it
    always, ///< and do not ask again about this one, for the session (#519)
    no,     ///< leave this one alone, and go on asking about the rest
    stop    ///< leave this one alone, and every one after it, unasked
};

/**
 * What stands between a model and what its tools do (#519).
 *
 * One of these made with nothing said has the rules that are always there and
 * nobody to ask, and no is the answer to a question that nobody is asked.
 */
struct guard {
    rules::gate gate;

    /**
     * Asks a person whether `what` may be done to `target`; `why` is the rule
     * that has it asked, or empty, and `lasting` whether consent::always is
     * an answer to it.
     */
    std::function<consent(rules::act what, const std::string& target,
                          const std::string& why, bool lasting)> ask;

    /** Tells a person what a model is not told. */
    std::function<void(const std::string&)> say;

    /** What has been agreed to and read, for as long as the session is. */
    std::shared_ptr<rules::memory> memory = std::make_shared<rules::memory>();

    /** Called when `memory` has changed. */
    std::function<void()> remembered;

    /**
     * How a build is run (#520). **Where it was to be confined and cannot be,
     * it is asked about every time**, whatever allows it: what was allowed is
     * a build that can do no harm.
     */
    sandbox::manner how;

    /** Whether a model may run commands (#543), and not only the build. */
    bool commands = false;

    /**
     * Nobody is asked about anything (#635), for somebody to whom the machine
     * itself is the wall. **What is denied is denied here as well.** It says
     * nothing of the sandbox, which is `how`.
     */
    bool bypass = false;

    /** What programs in them are lent (#580). */
    std::vector<lend::loan> loans;

    /**
     * Called before anything is changed: by an edit, a build or a command that
     * writes (#577).
     *
     * @return whether there is a snapshot to go back to, with which nothing in
     *         the project can be lost
     */
    std::function<bool()> changing;

    /** Told what is being run, a command or the build, and when that has ended
     *  with nothing (#624). */
    std::function<void(const std::string&)> running;

    /** Shows a person what a command writes, a line at a time. */
    std::function<void(const std::string&)> show;
};

/**
 * Whether something may be done, somebody being asked if need be.
 *
 * @param target what it is known by, for an answer that is for the session
 * @param brief  what they are asked about, if that is not the same
 * @return what to tell the model if not, or empty
 */
std::string permitted(const guard& may, rules::act what, const std::string& target,
                      const rules::ruling& r, const std::string& brief = std::string());

/**
 * The files of a project, from its root: those that git has or would take, and
 * where there is no git all that there are. Some of them may be gone.
 */
std::vector<std::string> files_of(const std::string& root);

/**
 * That the model has been shown `name`: by a tool, or by being offered it. One
 * that may hold a secret is remembered, and a build is then asked about.
 */
void has_seen(const guard& may, const std::string& root, const std::string& name);

/**
 * The tools jcode offers, bounded by `root`.
 *
 * ## What each one may do
 *
 * - **`read_file`** returns a file's contents. #269 answered which files fit;
 *   this answers which are *relevant*, which it could not ask before -- a
 *   model needing a header it was not handed had no way to say so. With
 *   `first` and `last`, only those lines, which is how a file longer than
 *   `cap` is read to its end (#510).
 * - **`search`** finds a string in the tree, and answers the same question one
 *   step earlier: which files are worth reading at all. In a git work tree
 *   that is what git does not ignore, and elsewhere everything but `.git`.
 * - **`list_files`** says what there is (#544), which a model given a project
 *   it has not been told about wants first. A big one is an outline of it.
 * - **`build`** runs the command named in `build`, in a sandbox where there is
 *   one (#520), and **is not registered at all when that is empty**. A jcode given no `--build` cannot run anything.
 *   Nor is it where there is `run`, which does that and more, and says what the
 *   build is.
 *
 * - **`run`** runs a command in a shell (#543), and is there when `may.commands`
 *   is. **Nobody is asked about one that only reads**, where there is a sandbox
 *   to hold it to that: it changes nothing, reaches nobody, and does not see
 *   what the rules keep from a model. One that writes is asked about, as an edit
 *   is, unless a rule allows it. A model says which of the two it is, and if it
 *   says the wrong one the command fails and nothing has happened.
 *
 * ## What bounds them
 *
 * **Containment is by resolution, not inspection.** Every path is resolved
 * with `realpath` and compared against the resolved root, which is the same
 * mechanism apply() uses for writes -- so `..`, an absolute path and a symlink
 * pointing out are one refusal rather than three checks that happen to agree.
 *
 * **No shell, for the build.** `build` is split on whitespace and run through
 * `sandbox::run(argv, ...)`, which starts a program with no `/bin/sh` involved.
 * So `&&`, `|` and `>` do not work, deliberately: `sys.hh` records that jlib
 * had five `shell()` callers interpolating strings they did not choose, two of
 * them `rm` and `mv` on a folder name from a mail server. A build that needs a
 * shell needs a script, and the script is what gets named.
 *
 * **Every result is capped**, and says so when it was cut. A tool result goes
 * into the next prompt, so an unbounded one is a context wall reached by
 * accident -- and a silently shortened file is worse than a refusal, because
 * the model believes it read the whole thing.
 *
 * ## What is deliberately absent
 *
 * **Nothing here writes.** Editing stays where it is: the model answers with
 * whole files and apply() puts them on disk, announced and confirmed. A
 * `write_file` tool would move that decision inside the loop where nobody
 * sees it, which is exactly the erosion #242 names and this arc is under
 * instruction not to perform quietly.
 *
 * @param root  what every path is relative to, and cannot escape
 * @param build the build command, split on whitespace; empty for none
 * @param cap   the most bytes any one result may carry
 * @param may   the rules (#519), which every one of them is held to. A build
 *              that they deny is not registered, as one not named is not
 */
std::vector<tool> toolbox(const std::string& root,
                          const std::string& build = std::string(),
                          std::size_t cap = 64 * 1024);
std::vector<tool> toolbox(const std::string& root, const std::string& build,
                          std::size_t cap, const guard& may);

/**
 * A path under `root`, resolved -- or empty if it is not under `root`, or
 * does not exist.
 *
 * The same rule apply() enforces for writes, asked for reads: the read tool
 * uses it, and so does juanaco's `/add` (#494). Resolution rather than
 * inspection: `..`, an absolute path and a symlink pointing out are one
 * question with one answer, where three string checks would be three chances
 * to disagree.
 */
std::string under(const std::string& root, const std::string& name);

/** One run of the project's build: what it said, and whether it passed. */
struct built {
    bool passed = false;
    std::string output;

    /** Whether there was one. A model told that a build it cannot have did
     *  not pass would go on trying to make it. */
    bool ran = true;
};

/**
 * Runs the build.  Injected for the same reason `exchange` is: so the loop
 * below can be tested with no compiler, no model and no disk.
 */
typedef std::function<built()> builder;

/** One call, for a line of output: `read_file {"path":"a.cc"}`, and what is
 *  wrong with it if something is. */
std::string say_call(const ran& c);

/**
 * The tool that runs the build that the user named, with no shell, or one with no
 * name where the rules do not let it. **By the same way as a command is run**, and
 * so in the project's root, with the same `$TMPDIR`, and closed to the same things.
 */
tool build_tool(const std::string& root, const std::string& build, const guard& may);

/** The builder that runs the build in `tools`, held to the same rules as when
 *  a model asks for it; `build` empty is one that has nothing to do. */
builder build_with(const std::vector<tool>& tools, const std::string& build);

/** What came of putting a reply's edits on disk. */
struct delivered {
    /** Whether anything reached it: not when every edit was refused, left alone
     *  by the user, or already what the file held. */
    bool wrote = false;

    /** What could not be written, and why, which is for the model to put right
     *  (#572). Not what a person or a rule said no to, which is an answer. */
    std::vector<std::string> refused;

    /** What was, by name. */
    std::vector<std::string> written;

    delivered() {}
    delivered(bool w) : wrote(w) {}

    operator bool() const { return wrote; }
};

/**
 * Puts a reply's edits on disk.
 *
 * Injected because this is where the user is asked, and asking is the half of
 * "every write announced" that cannot live in a library.
 */
typedef std::function<delivered(const reply&)> writer;

/** Why the attempts stopped. */
enum class settled {
    built,      ///< the build passed
    bounded,    ///< the attempts ran out with it still failing
    stalled,    ///< an attempt changed nothing, so the next would not either
    nothing,    ///< the model offered no edits, or none were taken
    unbuilt,    ///< written, and the build was not allowed or could not start
    failed      ///< the conversation itself ended badly; see detail
};

const char* spell(settled s);

struct attempts {
    unsigned int made = 0;

    settled why = settled::nothing;
    std::string detail;

    /** What the build said last, for a caller that wants to show it. */
    std::string last;

    /**
     * Every call made, across every attempt.
     *
     * Carried because this drives `converse` itself, so a caller has no other
     * way to see them -- and a harness that ran tools without saying so is
     * the thing #242 is about.
     */
    std::vector<ran> calls;

    /**
     * The conversation as it ended, system turn first (#461): what a caller
     * that carries one prompt's exchange into the next keeps -- see
     * remember(). jcode's own CLI is one prompt and never needed it.
     */
    std::vector<ai::message> turns;

    /** Whether the model tried to change anything, a block that could not be
     *  read being a try. */
    bool tried = false;

    /** conversation::cut, of the last of them. */
    std::string cut;

    /** conversation::let_go and turns_gone, of all of them. */
    std::size_t let_go = 0, turns_gone = 0;
};

/**
 * Write, build, and if it failed tell the model what the compiler said.
 *
 * **This is the difference between generating a patch and making the tests
 * pass.** The model can already run the build as a tool, but only before it
 * writes, so what it sees is the build of the tree it has not changed yet;
 * nobody ever tells it what its own edit did. Measured, jcode would write a
 * file that called three functions it had not defined, report the compiler
 * error, and exit -- with the answer sitting in the output it had just
 * printed.
 *
 * **The write is not a tool, deliberately.** Putting it inside `converse` as
 * one would make this a great deal simpler and is the thing #242 forbids:
 * every write is announced and confirmed, and a `write_file` the model calls
 * moves that decision inside the loop where nobody sees it. So the write stays
 * out here and what goes back to the model is its *result*.
 *
 * ## What stops it
 *
 * `max_attempts`, because a model that rewrites a file forever is the ordinary
 * failure. Separate from `converse`'s round bound: a model calling read_file
 * forever and a model rewriting forever are different loops and one number
 * cannot serve both.
 *
 * An attempt that changes nothing stops it early -- a model returning what it
 * was given has nothing more to offer, and spending the remaining attempts on
 * it only writes the same bytes again.
 *
 * ## What it does not do
 *
 * **It does not revert.** After three attempts the tree is left at the third,
 * which may be worse than the first. Undoing a write the user confirmed is a
 * larger decision than this, and a caller who wants the original back has the
 * version control they already had. Keeping the *best* attempt is a different
 * feature with a harder question in it -- what "best" means when a build fails
 * differently each time -- and is not smuggled in here.
 */
attempts until_built(std::vector<ai::message> turns,
                     const std::vector<tool>& tools,
                     const exchange& send,
                     const writer& write,
                     const builder& build,
                     const std::vector<std::string>& known,
                     unsigned int max_attempts = 3,
                     const bounds& within = bounds(),
                     const watcher& seen = watcher());

/** What became of one edit. */
enum class outcome {
    written,     ///< the file on disk now holds what the model said, where it goes
    unchanged,   ///< it already did, byte for byte -- nothing was done
    created,     ///< it did not exist before
    refused      ///< see the reason
};

const char* spell(outcome o);

struct result {
    std::string name;
    outcome what = outcome::refused;
    std::string why;              ///< set when refused
    std::vector<std::string> guesses;

    /**
     * How many lines the file had, and would have; 0 before a file that does
     * not exist yet.
     */
    std::size_t before = 0;
    std::size_t after = 0;

    /**
     * The lines of the file the edit replaces, from one (#464).
     *
     * The whole file for a hunk edit and for a block that is the whole file;
     * a smaller span for a block that apply() placed as a part of it. Carried
     * so a person asked about a write sees what it touches: a question that
     * said only `write jlib/ai/openai.cc?` was answered yes in front of a
     * reply about to turn 1074 lines into 22.
     */
    std::size_t from = 0;
    std::size_t to = 0;

    /** The edit's in_reply and of_replies; see origin(). */
    unsigned int in_reply = 0;
    unsigned int of_replies = 0;

    /**
     * The file that is written, as the filesystem has it (#537): what the
     * name comes to when it is a symlink, and what the rules are asked about.
     */
    std::string full;

    /** The rule that has this one asked about, when it is not merely that
     *  every edit is (#519). */
    std::string rule;
};

/**
 * Where an edit came from, when that is worth saying (#469): `from reply 1
 * of 2, which also asked for a tool`, for an edit that arrived before the
 * conversation's last reply, and empty for one that did not.
 */
std::string origin(const result& r);

/**
 * What a result touches, for a question or a line of output:
 * `lines 964-989 of 1074` for a block placed as a part of the file,
 * `203 to 190 lines` for one that replaced all of it, and `12 lines` for a
 * file that does not exist yet.
 */
std::string extent(const result& r);

/**
 * Put the edits on disk under `root`.
 *
 * @param dry_run decide everything and write nothing
 *
 * **`unchanged` is not `written`.** A model that returns the file it was given
 * has changed nothing, and reporting "applied" for it is the harness lie this
 * arc keeps finding -- so it is its own outcome and the caller can tell.
 * `created` is separate for the same reason: a name matching nothing that was
 * sent is either a new file or a hallucination, and only the caller knows
 * which.
 *
 * **A whole-file block replaces the part of the file it covers** (#464), not
 * necessarily the whole of it. A well-formed whole file covers everything and
 * replaces it as before; a block a model sent instead of the whole file --
 * one function, or the file without its licence header -- replaces only what
 * it covers, and one that cannot be placed with certainty is refused. The
 * rule, and what it costs, is at place() in jcode.cc.
 *
 * **Containment is by resolution, not inspection.** The name came from a
 * model, which makes it untrusted by construction. The parent directory is
 * resolved with realpath and compared against the resolved root, so `..`,
 * a symlink out, and an absolute path are all the same refusal -- and a
 * case-insensitive filesystem cannot be talked into disagreeing with the check
 * the way #262's bypass did, because the check is the resolution.
 */
std::vector<result> apply(const reply& r, const std::string& root,
                          bool dry_run = false);

// ------------------------------------------------------------ the one policy

/** Asks about one edit that is already known to apply. */
typedef std::function<consent(const result&)> asker;

/** Says one line of what is happening. */
typedef std::function<void(const std::string&)> teller;

/**
 * Put a reply on disk the way every front end must: decided first, asked
 * second, written third.
 *
 * ## Why this is here and not in each program
 *
 * jcode asked down a pipe and juanaco asks in a dialog, and **what is asked
 * about must not depend on which one you ran.** If a front end decides for
 * itself which edits are worth a question, the two can drift in what they
 * will write to your disk -- and only one of them is covered by
 * `app_jcode_run_test`. #449 was written to say "copy jcode_main's control
 * flow exactly", and the copy juanaco took in #447 had **already drifted**
 * by the time it was read again: it named an unnamed refusal differently and
 * had no dry-run branch at all. A copy is a second policy waiting to happen.
 * So there is one, and the front ends inject only the saying and the asking.
 *
 * ## The order, which is the whole of it
 *
 * Guesses first, before any question, so a person deciding about a file
 * knows what was assumed to arrive at its name.
 *
 * Then `apply(dry_run)` classifies every edit **before anything is asked**.
 * A `refused` edit is a line with its reason and never a question; an
 * `unchanged` one is a line and never a question; only `created` and
 * `written` are asked about. Asking first and refusing afterwards also
 * "works" -- it writes the same bytes -- which is what makes it the easy
 * mistake: the person is asked to approve a write that was never going to
 * happen, and learns so only after saying yes.
 *
 * Then the edits that were agreed to are written together, and each outcome
 * said.
 *
 * **What the rules deny is refused with the rest, before any question**
 * (#519), and what they allow is not asked about. They are asked about the
 * file that would be written and about the name it was given, and the stricter
 * answer is the one: either may be a symlink's.
 *
 * @param ask     empty means that nobody is there: what the rules would have
 *                asked about is left alone
 * @param dry_run decide and say, ask nothing, write nothing
 * @return        whether anything reached the disk -- `writer`'s contract
 *
 * The lines `say` is given carry no prefix; jcode puts `jcode: ` in front of
 * each and juanaco puts them in the transcript.
 */
delivered deliver(const reply& r, const std::string& root, const teller& say,
             const asker& ask = asker(), bool dry_run = false,
             std::vector<std::string>* written = 0,
             const guard& may = guard());

/**
 * One prompt's conversation, as the next prompt should see it (#461).
 *
 * `ended` is until_built()'s `turns`; `request` what the user typed; and
 * `written` the files deliver() wrote. What comes back has no system turn,
 * and three things are not repeated, each because it would be a stale copy:
 *
 * - **the files laid out in front of the request.** The first user turn
 *   becomes the request alone; the next prompt lays the files out again, as
 *   they are by then.
 * - **the edits.** Each block in a reply becomes a line saying an edit to
 *   that file was here, and whether it was written. A written file has
 *   changed since; a refused or declined one would be read as if it had
 *   not -- and on a whole-file reply the block is the whole file, again.
 * - **tool results.** A file read two prompts ago is not the file now, and
 *   reading it again is a call away. The call stays, so the model sees what
 *   it asked for; its result becomes a line saying how long it was.
 *
 * What is kept is everything the model said in prose, and every turn, in
 * order, so the next reply knows what was asked and what it answered.
 */
std::vector<ai::message> remember(const std::vector<ai::message>& ended,
                                  const std::string& request,
                                  const std::vector<std::string>& written,
                                  const std::vector<std::string>& known);

/**
 * What the system turn adds when there is an earlier conversation (#550): what
 * the lines that remember() leaves mean. Once, so that each can be short.
 *
 * @param resumed whether the session was saved and opened again (#573): what a
 *                model said then of what it cannot do may be so no longer
 */
std::string about_earlier(bool resumed = false);

/** The end of a prompt that juanaco did not outlive (#566), in the model's place:
 *  what came before is no answer, and the next prompt is to have one before it. */
extern const char* const CUT_OFF;

/** How a result begins that is not taken out when its prompt has ended: a skill
 *  (#532), which is to be gone by from there on. */
inline const std::string STAYS = "[loaded, and to go by from here on: ";

/**
 * What a model is asked for when a conversation is put together in a note
 * (#600), which it then goes on from: see noted().
 */
std::string ask_for_note();

/** A conversation that is one note, as a prompt of its own in the next. */
std::vector<ai::message> noted(const std::string& note);

/** How such a prompt begins, which is nobody's words. */
inline const char* const NOTED = "[Asked by juanaco, to save room, and not by the user] Put this conversation together in a note to go on from.";

inline bool is_noted(const std::string& text) { return text == NOTED; }

/**
 * What somebody sent while the model was at work (#679), as a turn of its own
 * after the results of a round. **The user's turn and not a line in a result**,
 * where it could as well be from a file. It says when it was said, or a model
 * takes it for a new request and leaves the one that it was on.
 */
std::string meanwhile(const std::string& typed);

/** Whether that made `text`, and what was typed. */
bool is_meanwhile(const std::string& text, std::string& typed);

/**
 * Give a prompt from a session saved before #550 the lines that remember()
 * would leave now. The old ones read as if nothing had ever been there.
 */
void reword(std::vector<ai::message>& turns);

/**
 * The earlier prompts that fit `budget` tokens, newest kept first (#461).
 *
 * Each element of `earlier` is one prompt's remember(), oldest first; what
 * comes back is those that fit, flattened, still oldest first. **A prompt
 * goes whole or not at all**: half an exchange is a question with no answer,
 * or a tool result for a call the model cannot see itself making (#336).
 * What asks for this keeps a half for the prompt itself (#600): given all that
 * there was, a long session began each one with no room to read a file.
 * The files come first and get the budget first -- lay_out() has spent its
 * share before this is asked -- because a model answering from a stale
 * memory of a file is worse than one that has forgotten the conversation.
 *
 * `forgotten` is how many were left out, oldest first, for saying so.
 */
std::vector<ai::message> fit(const std::vector<std::vector<ai::message> >& earlier,
                             std::size_t budget, std::size_t& forgotten,
                             std::size_t& cost);

}
}
}

#endif // JLIB_APPS_HARNESS_JCODE_HH
