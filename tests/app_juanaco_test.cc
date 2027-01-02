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

// juanaco, driven through a pty -- #446, #447 and #448, phases 2 to 4 of #444.
//
// This is what #445 was built for, and the reason it was built first: jlib's
// other curses program has no test at all, and #247 records that its harness
// lives outside the repo. There was never going to be a good moment to add
// one retroactively.
//
// ## The three sorts of section here, and what each is for
//
// **The skeleton** needs no server: the layout, the slash commands, and
// where the cursor rests are the program's own state.
//
// **End to end** points juanaco at the scripted endpoint from `scripted.hh`
// -- a real socket and the real wire format, with the reply decided by this
// file -- and asserts that what it said reaches the screen and that the edit
// reaches the disk. No model, no GGUF, no network.
//
// **A server that never answers** is the one that needed a feature added to
// the harness to write at all. It is how the status line's state, the
// waiting of a second prompt, and leaving without waiting out a ten-minute
// timeout are checked -- none of which can be observed against an endpoint
// that replies in a millisecond.
//
// **A server that answers slowly** is the same argument one step on, and it
// is what #448 needed. A stream that arrives instantly cannot distinguish a
// client that renders tokens as they come from one that waits for all of
// them: the reply is on screen in one repaint either way. So the scripted
// endpoint delays its chunks, and the assertions are about what is on screen
// *before* the reply has finished.

#include "confined.hh"
#include "keychain.hh"
#include "sandboxed.hh"
#include "pty.hh"
#include "scripted.hh"
#include "vt.hh"

#include <jlib/sys/keychain.hh>
#include <jlib/sys/server.hh>
#include <jlib/sys/sys.hh>

#include <algorithm>
#include <chrono>
#include <clocale>
#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <memory>
#include <sstream>
#include <string>
#include <thread>
#include <vector>

#include <sys/stat.h>
#if defined(__APPLE__)
#include <sys/sysctl.h>
#endif
#include <sys/wait.h>
#include <unistd.h>

namespace oa = jlib::ai::openai;
namespace sys = jlib::sys;
namespace tests = jlib::tests;

static int failures = 0;

static void ok(const std::string& what, bool good, const std::string& detail = "") {
    std::cout << (good ? "  ok   " : "  FAIL ") << what;

    // **Only when it failed.** A detail printed beside "ok" reads as a
    // failure report, which is how a green run gets scrolled past.
    if(!good && !detail.empty()) std::cout << ": " << detail;

    std::cout << "\n";

    if(!good) failures++;
}

/**
 * Where the program is, from where the test runs.
 *
 * The libtool wrapper rather than `.libs/juanaco`: it is a shell script that
 * sets the library path the uninstalled shared libraries need, and running
 * the real binary directly would need the test to reproduce that.
 */
static std::string juanaco() {
    if(const char* e = std::getenv("JUANACO")) return e;

    return "../jlib/apps/juanaco";
}

/** jcode, beside juanaco in the build tree, for the sections that compare. */
static std::string jcode_path() {
    if(const char* e = std::getenv("JCODE")) return e;

    return "../jlib/apps/jcode";
}

static const int ROWS = 30;
static const int COLS = 110;

// Which rows the transcript occupies: header, rule, the transcript, a rule,
// the prompt, the status line. With 30 rows that is 2..26, the prompt at 28
// and the status line at 29.
static const int FIRST_ROW = 2;
static const int LAST_ROW = ROWS - 4;
static const int PROMPT_ROW = ROWS - 2;
static const int STATUS_ROW = ROWS - 1;

/**
 * The screen, rebuilt from everything the program has written.
 *
 * **Assert on this, not on the stream.** `pty::expect` is still a
 * synchronisation primitive, but what is asserted is the reconstructed
 * screen, because the two are not the same question. A pad blitted and then
 * overwritten paints its text and shows nothing, and that is exactly the bug
 * this test used to pass: every slash command's answer was in the stream and
 * none of it was on screen. See the note at the top of `vt.hh`.
 */
static tests::vt shown(tests::pty& p) {
    tests::vt v(ROWS, COLS);

    v.feed(p.seen());

    return v;
}

/**
 * Poll the screen until it satisfies `pred`.
 *
 * **Polling the screen, not waiting for a string.** The program draws the
 * prompt, so it echoes whatever the test types -- and `expect` on text the
 * test just sent matches that echo and returns before the command has been
 * processed at all. Two assertions passed and then failed for exactly that
 * reason once the screen was being checked.
 */
template<typename Pred>
static bool until(tests::pty& p, Pred pred, double seconds) {
    for(int i = 0; i < int(seconds * 10); i++) {
        if(pred(shown(p))) return true;

        p.settle(0.1);
    }

    return pred(shown(p));
}

/**
 * Whether `text` is on a transcript row rather than in the prompt.
 *
 * **The prompt and a user's entry look the same on screen**: both are drawn
 * with "> ", which is right for a user -- the line appears as it was typed --
 * and means a text match alone cannot tell "being typed" from "submitted". So
 * anything about a user's line has to say *where*.
 */
static bool in_transcript(const tests::vt& v, const std::string& text) {
    const int r = v.find(text);

    return r >= FIRST_ROW && r <= LAST_ROW;
}

static double seconds_since(std::chrono::steady_clock::time_point t) {
    return std::chrono::duration<double>(std::chrono::steady_clock::now() - t)
        .count();
}

/** What a write question has on its row and nothing else does. */
static const std::string DIALOG = "[y] yes";

/** The write question on the prompt row, or empty when there is none. */
static std::string question_on(const tests::vt& v, int row = PROMPT_ROW) {
    std::string r = v.row(row);

    if(r.find(DIALOG) == std::string::npos) return std::string();

    // One that did not fit is on the rows above, and its keys on this one.
    for(int up = row - 1; r.find("? ") != 0 && up > row - 5; up--) r = v.row(up) + " " + r;

    return r;
}

/**
 * Type a prompt and send it, and come back when the screen is one from after
 * that.
 *
 * **Or the `idle` on it is the one from before**: the endpoint has the request
 * before a machine with much to do has drawn it, and whoever waits for both has
 * them at once, with none of the reply there yet.
 */
static void enter(tests::pty& p, const std::string& text) {
    const auto waits = [](const tests::vt& v) { return v.row(PROMPT_ROW) == ">"; };

    p.send(text);
    until(p, [&](const tests::vt& v) { return !waits(v); }, 10.0);

    p.send("\r");
    until(p, [&](const tests::vt& v) { return waits(v) || !question_on(v).empty(); }, 10.0);
}

/**
 * Answer every write question with `key` until the worker is idle, and say
 * how many there were.
 *
 * **Every question is seen, by construction.** The worker blocks on each one
 * until a key arrives, so none can be answered behind this loop's back --
 * which is what makes the count a measurement rather than a sample. That
 * count is the "one dialog, not two" assertion #449 says has teeth.
 *
 * It waits for each question to *leave* before looking for the next, so a
 * question still on screen because its answer has not been read yet is not
 * answered twice -- which would be the double-tap the program itself guards
 * against, committed by the test.
 */
static int answer_every(tests::pty& p, const std::string& key,
                        std::vector<std::string>* asked = 0)
{
    // Started, first: straight after Return the status line can still say
    // idle, and reading that as "finished" would end this before it began.
    until(p, [](const tests::vt& v) {
        return !question_on(v).empty() ||
               v.row(STATUS_ROW).find("idle") == std::string::npos;
    }, 10.0);

    int n = 0;

    for(;;) {
        std::string q;

        until(p, [&q](const tests::vt& v) {
            q = question_on(v);

            return !q.empty() ||
                   v.row(STATUS_ROW).find("idle") != std::string::npos;
        }, 30.0);

        if(q.empty()) return n;

        n++;

        if(asked) asked->push_back(q);

        p.send(key);

        until(p, [&q](const tests::vt& v) { return question_on(v) != q; },
              10.0);
    }
}

/** Write a file and return what an edit to it produced, for comparison. */
static std::string hunks_reply(const std::string& name) {
    return name + "\n"
           "<<<<<<< SEARCH\n"
           "    return 1;\n"
           "=======\n"
           "    return 0;\n"
           ">>>>>>> REPLACE\n"
           "\n" + name + "\n"
           "<<<<<<< SEARCH\n"
           "// first\n"
           "=======\n"
           "// first, and changed\n"
           ">>>>>>> REPLACE\n";
}

/** What each of the sections below is handed. */
struct place {
    std::string prog, jcode;

    /** Where juanaco's config and its sessions are, and the config itself, which
     *  is not there unless a section makes one. */
    tests::tree home;
    std::string config;

    /** The endpoint that it is pointed at. One connection at a time, so that a
     *  section which wants two has one of its own. */
    tests::script sc;
    unsigned short port = 0;
    std::string url;
};

/** The colours of before there was a choice, for a section that looks at them:
 *  the terminal's own, and another for each thing (#531). */
struct in_classic {
    explicit in_classic(const place& at) : config(at.config) { std::ofstream(config) << "colors = classic\n"; }
    ~in_classic() { std::remove(config.c_str()); }

    std::string config;
};

static void skeleton(place& at) {
    const std::string& prog = at.prog;

    std::cout << "juanaco's skeleton, through a pty:\n";

    // **Pointed at a port nothing can be listening on.** A typed prompt
    // is a request now, and left on the default URL this section would
    // either hang on somebody's jicuna or pass differently depending on
    // whether one happened to be running. Port 1 needs root to bind, so
    // a refusal is the only thing that can happen -- which is itself
    // worth one assertion below.
    tests::pty p({ prog, "--url", "http://127.0.0.1:1/v1",
                   "--task", "fix the off-by-one" }, ROWS, COLS);

    until(p, [](const tests::vt& v) { return v.shows("juanaco"); }, 10.0);

    ok("  it starts and says what it is", shown(p).shows("juanaco"));

    // **A list that cannot be had is said, not waited on** (#450). It is
    // asked for at startup on a relay of its own, so a dead URL is known
    // before anything is typed -- and the ceiling stays "?", not a number
    // borrowed from somewhere else.
    until(p, [](const tests::vt& v) {
        return v.shows("could not list the models");
    }, 10.0);

    ok("  a server that cannot be listed is reported at startup",
       shown(p).shows("could not list the models"), shown(p).dump());

    ok("  and the ceiling is not guessed",
       shown(p).row(STATUS_ROW).find("ctx 0/?") != std::string::npos,
       "[" + shown(p).row(STATUS_ROW) + "]");

    ok("  the task is in the header",
       shown(p).find("fix the off-by-one") == 0,
       "on row " + std::to_string(shown(p).find("fix the off-by-one")));

    // `hunks` by default since #480 measured why; see state::edits.
    ok("  and the mode, hunks by default",
       shown(p).row(STATUS_ROW).find("hunks") != std::string::npos,
       shown(p).row(STATUS_ROW));

    // Ctrl-J adds a line rather than submitting. On a screen this is
    // simply two rows: the entry's first line carries "> " and its
    // continuation does not. Two submissions would put "> " on both.
    p.send("first line\x0asecond line\r");

    until(p, [](const tests::vt& v) {
        return in_transcript(v, "> first line");
    }, 10.0);

    {
        const tests::vt v = shown(p);

        const int a = v.find("> first line");
        const int b = v.find("second line");

        ok("  Ctrl-J continued the prompt rather than sending it",
           a >= 0 && b == a + 1 &&
               v.row(b).find("> ") == std::string::npos,
           "rows " + std::to_string(a) + " and " + std::to_string(b) +
               ", second reads [" + v.row(b) + "]");
    }

    // A refused connection has to arrive as a line in the transcript.
    // The failure mode it rules out is the one that matters most for a
    // curses program: a worker that threw and a UI that went on looking
    // as though it were still thinking.
    until(p, [](const tests::vt& v) {
        return v.shows("the conversation failed");
    }, 20.0);

    {
        const tests::vt v = shown(p);

        ok("  a refused endpoint is reported rather than swallowed",
           v.shows("the conversation failed"), v.dump());

        ok("  and the status line goes back to idle",
           v.row(STATUS_ROW).find("idle") != std::string::npos,
           "[" + v.row(STATUS_ROW) + "]");
    }

    // **Away from the default, so the transition is a real one.** This
    // asked for `whole` until #447 made `whole` the default, at which
    // point it proved only that the header had not changed.
    p.send("/mode hunks\r");

    until(p, [](const tests::vt& v) { return v.shows("-- edits hunks"); },
          10.0);

    {
        const tests::vt v = shown(p);

        ok("  /mode hunks is acknowledged", v.shows("edits hunks"));

        ok("  and the status line follows it",
           v.row(STATUS_ROW).find("hunks") != std::string::npos, v.row(STATUS_ROW));
    }

    p.send("/mode build on\r");

    until(p, [](const tests::vt& v) { return v.shows("-- build on"); }, 10.0);

    {
        const tests::vt v = shown(p);

        ok("  build can be turned on, and the status line says so",
           v.row(STATUS_ROW).find("build") != std::string::npos, v.row(STATUS_ROW));

        // A switch with nothing behind it has to say so at the moment it
        // is thrown, not one request later when nothing ran.
        ok("  and with no --build it says there is nothing to run",
           v.shows("nothing to run"));
    }

    // The escape hatch: a coding harness meets a leading slash the first
    // time anyone pastes an absolute path.
    p.send("//usr/local/lib is where it looks\r");

    until(p, [](const tests::vt& v) {
        return in_transcript(v, "> /usr/local/lib is where it looks");
    }, 10.0);

    {
        const tests::vt v = shown(p);

        ok("  // sends a prompt whose first character is a slash",
           in_transcript(v, "> /usr/local/lib is where it looks"),
           "found on row " +
               std::to_string(v.find("> /usr/local/lib is where it looks")));

        ok("  and it was not taken for a command",
           !v.shows("no such command: /usr"));
    }

    p.send("/nosuchthing\r");

    until(p, [](const tests::vt& v) {
        return v.shows("no such command: /nosuchthing");
    }, 10.0);

    ok("  an unknown command is reported",
       shown(p).shows("no such command: /nosuchthing"));

    p.send("/help\r");

    until(p, [](const tests::vt& v) { return v.shows("/files"); }, 10.0);

    ok("  /help lists the commands", shown(p).shows("/files"));

    // Where the cursor rests is the one thing on screen that is not text,
    // and painting the status line after placing it parked it one row low.
    p.settle(0.5);

    {
        const tests::vt v = shown(p);

        ok("  the cursor is left in the prompt, not on the status line",
           v.cursor_row() == PROMPT_ROW,
           "cursor on row " + std::to_string(v.cursor_row()) +
               (v.cursor_row() == STATUS_ROW ? " -- the status line" : ""));
    }

    p.send("/quit\r");

    const int status = p.wait_for_exit(10.0);

    ok("  /quit leaves", status == 0, std::to_string(status));
}

static void config_file(place& at) {
    const std::string& prog = at.prog;
    const std::string& config = at.config;

    // **From the file, the most specific section last, and the flags
    // over all of it** (#489). Read back through `/mode`, which prints
    // the four settings it changes, and the opening notes.
    std::cout << "\nsettings from the config file (#489):\n";

    tests::tree tr;

    // Short names, because the opening note is checked whole and the
    // transcript cuts a line at the screen's width. `p/s` is a project's
    // subdirectory, `b` is beside it, and `pq` starts with the same
    // letters as `p` without being in it.
    const std::string a = tr.path + "/p";
    const std::string sub = a + "/s";

    ::mkdir(a.c_str(), 0700);
    ::mkdir(sub.c_str(), 0700);
    ::mkdir((tr.path + "/b").c_str(), 0700);
    ::mkdir((tr.path + "/pq").c_str(), 0700);

    // A link to the project, so that --root names it by another path:
    // the sections must apply all the same, which they do only if both
    // sides are compared as the filesystem names them.
    if(::symlink(a.c_str(), (tr.path + "/link").c_str()) != 0)
        ok("  the symlink could be made", false);

    // The deeper section is written first, so that it winning is the
    // ordering's doing and not the file's.
    //
    // And `~` is this tree for the block, so that `[~/pq]` is tested
    // without reading the real home directory.
    const char* const was = std::getenv("HOME");
    const std::string home_was = was ? was : "";

    ::setenv("HOME", tr.path.c_str(), 1);

    {
        std::ofstream c(config);

        c << "# every session\n"
             "format = whole\n"
             "   rounds =   5  \n"
             "yes = on\n"
             "\n"
             "[" << sub << "]\n"
             "rounds = 6\n"
             "attempts = 9\n"
             "\n"
             "[" << a << "]\n"
             "rounds = 7\n"
             "attempts = 4\n"
             "\n"
             "[" << tr.path << "/b]\n"
             "format = hunks\n"
             "\n"
             "[~/pq]\n"
             "format = hunks\n"
             "\n"
             "[/no/such/directory]\n"
             "format = hunks\n";
    }

    const auto mode = [&](const std::vector<std::string>& extra,
                          const std::string& want, const std::string& what,
                          const std::string& note) {
        std::vector<std::string> argv = { prog, "--url", "http://127.0.0.1:1/v1" };

        argv.insert(argv.end(), extra.begin(), extra.end());

        tests::pty p(argv, ROWS, COLS);

        until(p, [](const tests::vt& v) { return v.shows("juanaco"); }, 10.0);

        // A failure here rather than a crash below: a refused file ends
        // the program, and a key sent to it then has nowhere to go.
        if(!shown(p).shows("juanaco.  /help")) {
            ok(what + " -- but it did not start", false, p.seen());

            return false;
        }

        p.send("/mode\r");

        until(p, [&want](const tests::vt& v) { return v.shows(want); }, 10.0);

        ok(what, shown(p).shows(want), shown(p).dump());

        ok("  and the opening notes say which file",
           shown(p).shows("-- settings from " + config), shown(p).dump());

        ok("  and which sections, in the order they applied",
           note.empty() ? !shown(p).shows("for this project")
                        : shown(p).shows("-- for this project: " + note),
           shown(p).dump());

        const bool asks = shown(p).shows("every write is asked about first");

        p.send("/quit\r");

        ok("  /quit leaves", p.wait_for_exit(10.0) == 0);

        return asks;
    };

    const bool asked = mode({ "--root", sub },
        "-- edits whole, build off, rounds 6, attempts 9",
        "  under the deeper directory, its section wins over the shallower one",
        "[" + a + "], then [" + sub + "]");

    ok("  yes = on means it does not say every write is asked about", !asked);

    mode({ "--root", tr.path + "/link/s" },
         "-- edits whole, build off, rounds 6, attempts 9",
         "  through a symlink to the project, its sections apply all the same",
         "[" + a + "], then [" + sub + "]");

    mode({ "--root", a },
         "-- edits whole, build off, rounds 7, attempts 4",
         "  in the project itself, the deeper section does not apply",
         "[" + a + "]");

    mode({ "--root", tr.path + "/pq" },
         "-- edits hunks, build off, rounds 5, attempts 3",
         "  a directory that only starts with the same letters is not in it, and ~ is HOME",
         "[~/pq]");

    mode({ "--root", tr.path },
         "-- edits whole, build off, rounds 5, attempts 3",
         "  above every section, only the top of the file applies", "");

    const bool asked_again =
        mode({ "--root", sub, "--format", "hunks", "--attempts", "2",
               "--loop", "--ask", "--no-stream" },
             "-- edits hunks, build on, rounds 6, attempts 2, whole replies",
             "  a flag beats the file, the switches included",
             "[" + a + "], then [" + sub + "]");

    ok("  --ask undoes yes = on", asked_again);

    std::remove(config.c_str());

    if(was) ::setenv("HOME", home_was.c_str(), 1);
    else ::unsetenv("HOME");
}

static void config_that_is_wrong(place& at) {
    const std::string& prog = at.prog;
    const std::string& config = at.config;

    // **Refused with its line, before curses starts** -- and so is a flag
    // with a value that is not one, which before #489 was atoll's.
    std::cout << "\na config that is wrong is said before curses starts:\n";

    const auto refused = [&](const std::vector<std::string>& extra,
                             const std::string& want, const std::string& what) {
        std::vector<std::string> argv = { prog, "--url", "http://127.0.0.1:1/v1" };

        argv.insert(argv.end(), extra.begin(), extra.end());

        tests::pty p(argv, ROWS, COLS);

        const int status = p.wait_for_exit(10.0);

        ok(what, status != -1 && WIFEXITED(status) && WEXITSTATUS(status) == 1,
           std::to_string(status));

        // The bytes rather than the screen: with no curses they are
        // only stderr, and the message is wider than the pty, so the
        // screen model cuts it in two.
        ok("  saying " + want, p.seen().find(want) != std::string::npos,
           p.seen());

        // The alternate screen is the first thing initscr asks for, and
        // leaving it would wipe the message.
        ok("  and never starting curses",
           p.seen().find("\x1b[?1049h") == std::string::npos);
    };

    {
        std::ofstream c(config);

        c << "url = http://127.0.0.1:1/v1\n"
             "\n"
             "modle = coder\n";
    }

    refused({}, "config:3: no such setting: modle",
            "  a misspelt setting is refused");

    {
        std::ofstream c(config);

        c << "context = 16k\n";
    }

    refused({ "--context", "8192" }, "config:1: context is a number of tokens, not '16k'",
            "  a value that does not parse is refused, even with a flag over it");

    {
        std::ofstream c(config);

        c << "[/tmp\n";
    }

    refused({}, "config:1: a section is [directory]",
            "  a section that does not close is refused");

    std::remove(config.c_str());

    {
        std::ofstream c(config);

        c << "rounds = 0\n";
    }

    refused({}, "config:1: rounds is at least 1", "  no rounds is refused (#511)");

    std::remove(config.c_str());

    {
        std::ofstream c(config);

        c << "deny = read ~/.ssh/\n";
    }

    refused({}, "config:1: deny is about files in the project",
            "  a rule that would keep nothing back is refused (#519)");

    std::remove(config.c_str());

    {
        std::ofstream c(config);

        c << "unattended = on\n";
    }

    refused({}, "config:1: unattended is for a project's own section",
            "  and leave to write and build, for every project there is");

    std::remove(config.c_str());

    refused({ "--attempts", "0" }, "--attempts: attempts is at least 1",
            "  and no attempts, from a flag");

    refused({ "--header", "Authorization: Bearer hunter2" },
            "--header: header does not take Authorization",
            "  and a key given as a header (#521)");

    refused({ "--context", "16k" }, "--context: context is a number of tokens, not '16k'",
            "  and so is a flag that does not parse, which was atoll's 16");

    refused({ "--format", "diff" }, "--format: format is whole or hunks, not 'diff'",
            "  and a format that is not one");
}

static void words(place& at) {
    const std::string& prog = at.prog;
    tests::script& sc = at.sc;
    const std::string& url = at.url;

    // **Lines break between words** (#502), checked a whole row at a
    // time. A row holds COLS - 1 characters, and each line below is built
    // to that width so that one character either way changes the answer.
    std::cout << "\nthe transcript breaks lines between words (#502):\n";

    const std::size_t row = std::size_t(COLS - 1);

    tests::tree tr;

    const auto run = [](char c, std::size_t n) { return std::string(n, c); };

    sc.content = run('x', row - 9) + " boundary after\n" +
                 run('y', row - 9) + " straddles\n" +
                 "see " + run('z', row + 40) + "\n" +
                 "        " + run('q', row - 4) + "\n";

    tests::pty p({ prog, "--url", url, "--root", tr.path, "--yes",
                   "--instructions", "" }, ROWS, COLS);

    until(p, [](const tests::vt& v) { return v.shows("juanaco"); }, 10.0);

    const int n = sc.requests + 1;

    // With its "> " the first word is one character too long for a row,
    // which leaves a one-letter word to start the next. Then Ctrl-J, and
    // a second line that starts with one too.
    p.send(run('k', row - 1) + " " + run('n', row - 1) + "\n" +
           "a " + run('m', row - 1) + "\r");

    until(p, [&sc, n](const tests::vt& v) {
        return sc.requests >= n &&
               v.row(STATUS_ROW).find("idle") != std::string::npos;
    }, 20.0);

    const tests::vt v = shown(p);

    // Two whole transcript rows, one straight after the other.
    const auto rows = [&v](const std::string& a, const std::string& b) {
        for(int r = FIRST_ROW; r < LAST_ROW; r++)
            if(v.row(r) == a && v.row(r + 1) == b) return true;

        return false;
    };

    ok("a word that ends at the edge stays, and the space after it goes",
       rows(run('x', row - 9) + " boundary", "after"), v.dump());

    ok("  one character longer and it moves down whole",
       rows(run('y', row - 9), "straddles"), v.dump());

    ok("  a word no row can hold fills the row it starts on",
       rows("see " + run('z', row - 4), run('z', 44)), v.dump());

    ok("  an indented line does not leave a blank row behind",
       rows("        " + run('q', row - 8), "qqqq"), v.dump());

    ok("  nor does a tag stand alone on one",
       rows("> " + run('k', row - 2), "k"), v.dump());

    // The tag is on the first row only: allowed for on a later one, it
    // would hide a word shorter than it is.
    ok("  and past the first row a word that short is one again",
       rows("k", run('n', row - 1)), v.dump());

    ok("  as it is on the next line", rows("a", run('m', row - 1)), v.dump());

    p.send("/quit\r");

    ok("  /quit leaves", p.wait_for_exit(10.0) == 0);
}

static void styles(place& at) {
    const in_classic colours(at);

    const std::string& prog = at.prog;
    tests::script& sc = at.sc;
    const std::string& url = at.url;

    // **Styles, read back cell by cell** (#507). What counts as Markdown
    // is app_markup_test's; this is that it reaches the screen, wraps as
    // what is shown, and goes no further than the screen.
    std::cout << "\nbold, code and colour in the transcript (#507):\n";

    const std::size_t row = std::size_t(COLS - 1);

    tests::tree tr;

    tr.put("hello.cc", "int main() { return 1; }\n");

    // Seen, the second line's first three words are one short of a row.
    // Counted with the stars, the third would not be on it.
    const std::string marked =
        "**Build** it with `make check`, not char **argv.\n" +
        std::string(row - 14, 'x') + " **first second third**\n" +
        "## Heading\n\nIn code:\n\n```\nint **fenced;\n```\n";

    const auto start = [&](const std::vector<std::string>& extra) {
        std::vector<std::string> argv = { prog, "--url", url, "--root", tr.path,
                                          "--yes", "--instructions", "",
                                          "--task", "styles" };

        argv.insert(argv.end(), extra.begin(), extra.end());

        std::unique_ptr<tests::pty> p(new tests::pty(argv, ROWS, COLS));

        until(*p, [](const tests::vt& v) { return v.shows("juanaco"); }, 10.0);

        return p;
    };

    const auto ask = [&](tests::pty& p, const std::string& prompt, int rounds) {
        const int n = sc.requests + rounds;

        enter(p, prompt);

        until(p, [&sc, n](const tests::vt& v) {
            return sc.requests >= n &&
                   v.row(STATUS_ROW).find("idle") != std::string::npos;
        }, 20.0);
    };

    const auto quit = [](tests::pty& p) {
        p.send("/quit\r");

        ok("  /quit leaves", p.wait_for_exit(10.0) == 0);
    };

    {
        sc.content = marked;

        std::unique_ptr<tests::pty> p = start({});

        ask(*p, "a **prompt**", 1);

        const tests::vt v = shown(*p);

        ok("bold is bold, without its stars",
           v.shows("Build it with make check, not char **argv.") &&
               v.style("Build") == "bold" && v.style(" it with ") == "plain",
           v.style("Build") + "\n" + v.dump());

        ok("  code has a colour, without its backticks",
           v.style("make check") == "36", v.style("make check"));

        ok("  and stars that are not Markdown are left alone",
           v.style("**argv.") == "plain", v.style("**argv."));

        ok("  a line breaks where what is shown does, still bold after it",
           v.row(v.find("third")) == "third" && v.style("third") == "bold" &&
               v.shows("x first second"), v.dump());

        ok("  a heading is bold and a fenced block is code",
           !v.shows("## Heading") && v.style("Heading") == "bold" &&
               v.style("int **fenced;") == "36",
           v.style("Heading") + ", " + v.style("int **fenced;"));

        ok("a prompt has its colour, and is not read as Markdown",
           v.style("> a **prompt**") == "bold 31", v.style("> a **prompt**"));

        ok("  and a note has its own", v.style("-- asking http") == "33",
           v.style("-- asking http"));

        // The next request carries the reply as the model wrote it.
        sc.content = tests::listing("hello.cc", "int main() { return 0; }\n");
        sc.calls = { { "toolu_a", "read_file", R"({"path":"hello.cc"})" } };

        ask(*p, "again", 2);

        sc.calls.clear();

        ok("only the drawing changed: the model is sent its own text back",
           sc.last_body.find("**Build** it with `make check`") != std::string::npos,
           sc.last_body.substr(0, 400));

        const tests::vt w = shown(*p);

        ok("a tool call has its colour, and an edit is bold in its own",
           w.style(":: read_file") == "35" && w.style("** written hello.cc") == "bold 32",
           w.style(":: read_file") + ", " + w.style("** written hello.cc") + "\n" + w.dump());

        quit(*p);
    }

    sc.content = marked;

    {
        ::setenv("NO_COLOR", "1", 1);

        std::unique_ptr<tests::pty> p = start({});

        ask(*p, "anything", 1);

        const tests::vt v = shown(*p);

        ok("NO_COLOR has none, and code keeps its backticks to be told by",
           v.shows("Build it with `make check`, not") &&
               v.style("`make check`") == "plain" && v.style("> anything") == "bold",
           v.dump());

        ok("  and bold is still bold", v.style("Build") == "bold", v.style("Build"));

        quit(*p);

        std::unique_ptr<tests::pty> q = start({ "--color" });

        ok("  but --color uses it even so",
           shown(*q).style("-- asking http") == "33", shown(*q).style("-- asking http"));

        quit(*q);

        ::unsetenv("NO_COLOR");
    }

    {
        std::unique_ptr<tests::pty> p = start({ "--no-color" });

        ok("--no-color has none", shown(*p).style("-- asking http") == "plain",
           shown(*p).style("-- asking http"));

        quit(*p);
    }
}

static void sessions(place& at) {
    const std::string& prog = at.prog;
    const tests::tree& home = at.home;
    const std::string& config = at.config;
    tests::script& sc = at.sc;
    const std::string& url = at.url;

    // **A session outlives the program** (#503), read back from what the
    // scripted endpoint is sent by the next one. What the file is like is
    // app_session_test's.
    std::cout << "\nsessions that persist (#503):\n";

    tests::tree tr;

    tr.put("hello.cc", "int HELLO_CONTENT;\n");
    tr.put("other.cc", "int OTHER_CONTENT;\n");
    tr.put("third.cc", "int THIRD_CONTENT;\n");

    // Says that it ran, for the refusals that must come before it.
    tr.put("key.sh", "#!/bin/sh\necho ran >> '" + tr.path + "/key.ran'\necho sk-SECRET\n");
    ::chmod((tr.path + "/key.sh").c_str(), 0755);

    const std::string key = tr.path + "/key.sh";

    ::setenv("XDG_DATA_HOME", (tr.path + "/data").c_str(), 1);

    const auto start = [&](const std::vector<std::string>& extra) {
        std::vector<std::string> argv = { prog, "--root", tr.path, "--instructions", "" };

        argv.insert(argv.end(), extra.begin(), extra.end());

        std::unique_ptr<tests::pty> p(new tests::pty(argv, ROWS, COLS));

        until(*p, [](const tests::vt& v) { return v.shows("juanaco"); }, 10.0);

        return p;
    };

    const auto says = [](tests::pty& p, const std::string& cmd, const std::string& want) {
        p.send(cmd + "\r");

        until(p, [&want](const tests::vt& v) { return v.shows(want); }, 10.0);

        return shown(p).shows(want);
    };

    const auto ask = [&](tests::pty& p, const std::string& prompt) {
        const int n = sc.requests + 1;

        enter(p, prompt);

        until(p, [&sc, n](const tests::vt& v) {
            return sc.requests >= n &&
                   v.row(STATUS_ROW).find("idle") != std::string::npos;
        }, 20.0);

        return std::string(sc.last_body);
    };

    // Whether the session's file has a prompt in it that is over: one that is
    // still on its way is there as well.
    const auto saved = [&tr](const std::string& id, const std::string& prompt) {
        for(int i = 0; i < 500; i++, ::usleep(20000)) {
            std::string file, err;

            sys::run({ "find", tr.path + "/data", "-name", id + ".json" }, file, err);

            std::ifstream in(file.substr(0, file.find('\n')));
            std::ostringstream all;

            all << in.rdbuf();

            if(all.str().find(prompt) != std::string::npos && all.str().find("\"unfinished\"") == std::string::npos) return true;
        }

        return false;
    };

    const auto quit = [](tests::pty& p) {
        p.send("/quit\r");

        ok("  /quit leaves", p.wait_for_exit(10.0) == 0);
    };

    // juanaco with no terminal, for what it does before it wants one.
    const auto plain = [&](const std::vector<std::string>& extra, std::string& out) {
        std::vector<std::string> argv = { prog, "--root", tr.path };
        std::string err;

        argv.insert(argv.end(), extra.begin(), extra.end());

        const int status = sys::run(argv, out, err);

        out += err;

        return status;
    };

    std::string out;

    ok("with none saved, --sessions says so and --resume is refused",
       plain({ "--sessions" }, out) == 0 && out.find("no sessions saved") == 0 &&
           plain({ "--resume" }, out) == 1 &&
           out.find("--resume: ") != std::string::npos &&
           out.find("none saved") != std::string::npos, out);

    {
        std::unique_ptr<tests::pty> p = start({ "--url", url });

        quit(*p);

        plain({ "--sessions" }, out);

        ok("juanaco opened and left saves nothing", out.find("no sessions saved") == 0, out);
    }

    std::string id;

    {
        sc.content = "The first **answer**.";

        std::unique_ptr<tests::pty> p =
            start({ "--url", url, "--yes", "--model", "coder", "--key-command", key, "hello.cc" });

        says(*p, "/add other.cc", "added other.cc");

        ask(*p, "the first question");

        // Before /quit, so by the prompt and not by leaving.
        ok("a session is saved when a prompt finishes, not only on the way out",
           plain({ "--sessions" }, out) == 0 &&
               out.find("1 prompt(s): the first question") != std::string::npos, out);

        id = out.substr(0, out.find(' '));

        says(*p, "/mode whole", "-- edits whole");
        says(*p, "/mode rounds 5", "-- rounds 5");

        quit(*p);

        ok("  and leaving says how to come back to it",
           p->seen().find("--resume " + id + " goes on from here") != std::string::npos);

        std::string file;

        sys::run({ "find", tr.path + "/data", "-name", id + ".json" }, file, out);

        std::ifstream in(file.substr(0, file.find('\n')));
        std::ostringstream all;

        all << in.rdbuf();

        ok("  with nothing of the key in the file, nor of the files offered",
           all.str().find("the first question") != std::string::npos &&
               all.str().find("SECRET") == std::string::npos &&
               all.str().find("key.sh") == std::string::npos &&
               all.str().find("CONTENT") == std::string::npos, all.str());
    }

    {
        // The config says otherwise, and the session was chosen since.
        std::ofstream(config) << "rounds = 9\nmodel = configured\n";

        std::unique_ptr<tests::pty> p = start({ "--url", url, "--resume" });

        until(*p, [](const tests::vt& v) { return v.shows("The first"); }, 10.0);

        const tests::vt v = shown(*p);

        ok("--resume opens the last one, with what was said in the transcript",
           v.shows("-- resuming session " + id) && v.shows("> the first question") &&
               v.shows("The first answer."), v.dump());

        ok("  under the last thing asked", v.row(0) == "> the first question", v.row(0));

        ok("  and does not bring back --yes", v.shows("every write is asked about first"),
           v.dump());

        ok("  the mode is the session's, not the config's",
           says(*p, "/mode", "edits whole, build off, rounds 5"), shown(*p).dump());

        sc.content = "The second answer.";

        const std::string body = ask(*p, "the second question");

        ok("  and the next request carries the conversation",
           body.find("the first question") != std::string::npos &&
               body.find("The first **answer**.") != std::string::npos &&
               body.find("the second question") != std::string::npos,
           body.substr(0, 400));

        ok("  the files, the added one too",
           body.find("HELLO_CONTENT") != std::string::npos &&
               body.find("OTHER_CONTENT") != std::string::npos, body.substr(0, 400));

        ok("  and the model", body.find(R"("model": "coder")") != std::string::npos,
           body.substr(0, 60));

        quit(*p);

        plain({ "--sessions" }, out);

        ok("  and it is still one session, longer",
           out.find(id + "  saved ") == 0 && out.find("2 prompt(s): the first") != std::string::npos &&
               out.find('\n') == out.size() - 1, out);

        std::remove(config.c_str());
    }

    {
        std::unique_ptr<tests::pty> p =
            start({ "--url", url, "--resume", id, "--rounds", "2", "--model", "flagged",
                    "./hello.cc", "third.cc" });

        ok("a session of several prompts comes back under the last",
           shown(*p).row(0) == "> the second question", shown(*p).row(0));

        ok("a flag beats the session",
           says(*p, "/mode", "edits whole, build off, rounds 2"), shown(*p).dump());

        ok("  and a file named with it is offered as well, once",
           says(*p, "/files", "3 file(s) offered") && shown(*p).shows("  third.cc"),
           shown(*p).dump());

        const std::string body = ask(*p, "a third question");

        ok("  as is its model", body.find(R"("model": "flagged")") != std::string::npos,
           body.substr(0, 60));

        quit(*p);
    }

    {
        // The same endpoint by another name is another endpoint.
        const std::string elsewhere =
            "http://user:hunter2@localhost:" + std::to_string(at.port) + "/v1";

        std::unique_ptr<tests::pty> p = start({ "--url", elsewhere, "--resume", "third.cc" });

        ok("a file after --resume is a file, not an id",
           shown(*p).shows("-- resuming session " + id), shown(*p).dump());

        const std::string body = ask(*p, "a fourth question");

        ok("the model is not carried to another endpoint",
           body.find("flagged") == std::string::npos &&
               body.find("the first question") != std::string::npos, body.substr(0, 60));

        quit(*p);

        std::string err;

        // Both, so that finding no password is not finding nothing.
        sys::run({ "grep", "-rho", "hunter2\\|a fourth question", tr.path + "/data" },
                 out, err);

        ok("  whose password is not saved with it", out == "a fourth question\n",
           out + err);
    }

    {
        std::unique_ptr<tests::pty> a = start({ "--url", url, "--resume", id });
        std::unique_ptr<tests::pty> b = start({ "--url", url, "--resume", id });

        ask(*a, "asked in one");

        // ask() can be back before that: where the screen is late, the `idle` on
        // it is the one from before the prompt. Then either could be second.
        ok("two at once: the first saves", saved(id, "asked in one"));

        ask(*b, "asked in the other");

        until(*b, [](const tests::vt& v) { return v.shows("saved by another"); }, 10.0);

        ok("  the second to save says so, and goes on as another",
           shown(*b).shows("session " + id + " has been saved by another juanaco since"),
           shown(*b).dump());

        quit(*b);

        ok("/new says where the old one is", says(*a, "/new", "the one before is saved as " + id),
           shown(*a).dump());

        ask(*a, "something else");

        const bool own = says(*a, "/sessions", "1 prompt(s): something else  (this one)");
        const tests::vt v = shown(*a);

        // By its id: the other juanaco's copy began with the same prompt.
        const std::string old = v.row(v.find("-- " + id + "  saved "));

        ok("  and what follows is a session of its own, the old one as it was",
           own && old.find("5 prompt(s): the first question") != std::string::npos,
           v.dump());

        quit(*a);
    }

    {
        plain({ "--sessions" }, out);

        const std::string was = out;

        std::unique_ptr<tests::pty> p = start({ "--url", url, "--resume", id });

        quit(*p);

        plain({ "--sessions" }, out);

        ok("resuming one to look at it does not make it the last one", out == was,
           was + out);
    }

    std::remove((tr.path + "/key.ran").c_str());

    ok("an id that is not there is refused before the key is asked for",
       plain({ "--resume", "20000101-000000", "--key-command", key }, out) == 1 &&
           out.find("--resume: session exception: no session 20000101-000000") !=
               std::string::npos && tr.get("key.ran").empty(), out);

    // A prompt is somebody's text, and --sessions prints it.
    sys::run({ "sh", "-c", "for f in \"$0\"/*/*.json; do sed 's/something else/some\\\\u001b[31mthing/' "
                           "\"$f\" > \"$f.x\" && mv \"$f.x\" \"$f\"; done",
               tr.path + "/data/juanaco" }, out, out);

    ok("a list does not pass control characters to the terminal",
       plain({ "--sessions" }, out) == 0 && out.find("some [31mthing") != std::string::npos &&
           out.find('\x1b') == std::string::npos, out);

    {
        std::unique_ptr<tests::pty> p = start({ "--url", url });

        ask(*p, "saved");

        // A file where the directory was, which stops root as well.
        std::rename((tr.path + "/data").c_str(), (tr.path + "/moved").c_str());
        tr.put("data", "");

        ask(*p, "not saved");
        ask(*p, "nor this");

        const tests::vt v = shown(*p);

        int said = 0;

        for(int r = FIRST_ROW; r <= LAST_ROW; r++)
            if(v.row(r).find("-- this session is not being saved: ") == 0) said++;

        ok("a save that fails is said, once, and nothing else stops",
           said == 1 && v.shows("> nor this"), v.dump());

        quit(*p);

        ok("  and leaving does not offer to resume it",
           p->seen().find("goes on from here") == std::string::npos);
    }

    ::setenv("XDG_DATA_HOME", (home.path + "/data").c_str(), 1);
}

static void scrolling(place& at) {
    const std::string& prog = at.prog;
    tests::script& sc = at.sc;
    const std::string& url = at.url;

    // **Reading back** (#512), in a reply several screens long whose
    // lines are numbered, so that what is on a row says where it is.
    std::cout << "\nscrolling back (#512):\n";

    tests::tree tr;

    tr.put("hello.cc", "original\n");

    // `width` characters each, or as short as they come.
    const auto numbered = [](int lines, std::size_t width) {
        std::string all;

        for(int i = 1; i <= lines; i++) {
            std::string one = "line " + std::to_string(1000 + i);

            while(one.size() + 5 <= width) one += " word";

            all += one + "\n";
        }

        return all;
    };

    const auto start = [&](const std::vector<std::string>& extra) {
        std::vector<std::string> argv = { prog, "--url", url, "--root", tr.path,
                                          "--instructions", "" };

        argv.insert(argv.end(), extra.begin(), extra.end());

        std::unique_ptr<tests::pty> p(new tests::pty(argv, ROWS, COLS));

        until(*p, [](const tests::vt& v) { return v.shows("juanaco"); }, 10.0);

        return p;
    };

    const auto idle = [&](tests::pty& p, int n) {
        until(p, [&sc, n](const tests::vt& v) {
            return sc.requests >= n &&
                   v.row(STATUS_ROW).find("idle") != std::string::npos;
        }, 30.0);
    };

    // A key, and the screen once it has changed, or a second later.
    const auto press = [](tests::pty& p, const std::string& key) {
        const std::string was = shown(p).dump();

        p.send(key);

        until(p, [&was](const tests::vt& v) { return v.dump() != was; }, 1.0);

        p.settle(0.1);

        return shown(p);
    };

    const std::string BACK = "\x02", FORWARD = "\x06", END = "\x1bOF";
    const std::string MORE = "more below";

    sc.content = numbered(100, 0);

    {
        std::unique_ptr<tests::pty> p = start({ "--yes" });

        int n = sc.requests + 1;

        p->send("go\r");
        idle(*p, n);

        const tests::vt end = shown(*p);

        ok("it starts at the end, and says nothing of more",
           end.shows("line 1100") && !end.shows(MORE), end.dump());

        const tests::vt one = press(*p, BACK);

        // Two rows of what was there, still there to go on from.
        ok("Ctrl-B goes back a page, less two rows of overlap",
           one.row(LAST_ROW - 1) == end.row(FIRST_ROW) &&
               one.row(LAST_ROW) == end.row(FIRST_ROW + 1) &&
               end.row(FIRST_ROW).find("line 10") == 0, one.dump());

        ok("  and the rule says how much is below",
           one.row(LAST_ROW + 1).find(" 23 " + MORE) != std::string::npos,
           one.row(LAST_ROW + 1));

        const tests::vt two = press(*p, "\x1b[5~");

        ok("  as does Page Up", two.row(LAST_ROW) == one.row(FIRST_ROW + 1), two.dump());

        const tests::vt three = press(*p, "\x1b[5;2~");

        ok("  and the shifted one, which some terminals send instead",
           three.row(LAST_ROW) == two.row(FIRST_ROW + 1), three.dump());

        tests::vt top = press(*p, BACK);

        for(int i = 0; i < 3; i++) top = press(*p, BACK);

        ok("it stops at the beginning", top.row(FIRST_ROW) == "-- juanaco.  /help lists the commands.",
           top.dump());

        // **The wheel** (#514), as a terminal asked for it reports it:
        // 64 is up and 65 down, a row each, and they come in bursts.
        const auto wheel = [](const std::string& button, int times) {
            std::string all;

            for(int i = 0; i < times; i++) all += "\x1b[<" + button + ";20;10M";

            return all;
        };

        const tests::vt turned = press(*p, wheel("65", 7));

        ok("the wheel turns it a row at a time", turned.row(FIRST_ROW) == top.row(FIRST_ROW + 7),
           turned.dump());

        // With a key held, which is 4, 8 or 16 more.
        const tests::vt back = press(*p, wheel("64", 3) + wheel("68", 2));

        ok("  and back", back.row(FIRST_ROW) == top.row(FIRST_ROW + 2), back.dump());

        // A click and its release, and the wheel pushed sideways.
        const tests::vt same = press(*p, wheel("0", 1) + "\x1b[<0;20;10m" + wheel("66", 2));

        ok("  a click and a sideways push do nothing, and are not typed",
           same.dump() == back.dump() && same.row(PROMPT_ROW) == ">", same.dump());

        // A report in two pieces, straight after a whole one, which is
        // when the rest of it is not being waited for as a key is.
        p->send(wheel("64", 1) + "\x1b[<64;2");
        p->settle(0.1);

        const tests::vt split = press(*p, "0;10Mtyped");

        ok("  one that comes in two pieces is one, and what is typed after is typed",
           split.dump().find(top.row(FIRST_ROW + 1)) != std::string::npos &&
               split.row(FIRST_ROW) == top.row(FIRST_ROW) && split.row(PROMPT_ROW) == "> typed",
           split.dump());

        press(*p, "\x15");

        const tests::vt down = press(*p, FORWARD);

        ok("Ctrl-F comes forward by as much",
           down.row(FIRST_ROW) == top.row(LAST_ROW - 1), down.dump());

        const tests::vt paged = press(*p, "\x1b[6~");

        ok("  as does Page Down", paged.row(FIRST_ROW) == down.row(LAST_ROW - 1),
           paged.dump());

        tests::vt last = press(*p, "\x1b[6;2~");

        ok("  and the shifted one", last.row(FIRST_ROW) == paged.row(LAST_ROW - 1),
           last.dump());

        for(int i = 0; i < 4; i++) last = press(*p, FORWARD);

        ok("  and stops at the end, with nothing below", last.dump() == end.dump(),
           last.dump());

        press(*p, BACK);
        press(*p, BACK);

        ok("End goes there at once", press(*p, END).dump() == end.dump(),
           shown(*p).dump());

        press(*p, BACK);

        ok("  shifted too", press(*p, "\x1b[1;2F").dump() == end.dump(),
           shown(*p).dump());

        // **A reply that arrives while somebody is reading.** Sent, which
        // goes to the end, and scrolled back from before it has begun.
        sc.first_delay = 1.5;
        sc.content = numbered(30, 0) + "the end of it";
        n = sc.requests + 1;

        press(*p, BACK);

        p->send("more\r");

        until(*p, [](const tests::vt& v) { return v.shows("> more"); }, 5.0);

        // On the top line too, so by the row the transcript has it on.
        const tests::vt sent = shown(*p);

        bool there = false;

        for(int r = FIRST_ROW; r <= LAST_ROW; r++) if(sent.row(r) == "> more") there = true;

        ok("sending a prompt goes to the end", there && !sent.shows(MORE), sent.dump());

        const tests::vt before = press(*p, BACK);

        idle(*p, n);

        const tests::vt after = shown(*p);

        bool still = true;

        for(int r = FIRST_ROW; r <= LAST_ROW; r++)
            if(after.row(r) != before.row(r)) still = false;

        ok("what arrives while scrolled back does not move the view",
           still && !after.shows("the end of it"), before.dump() + after.dump());

        ok("  and is counted below",
           after.row(LAST_ROW + 1).find(MORE) != std::string::npos &&
               after.row(LAST_ROW + 1) != before.row(LAST_ROW + 1),
           after.row(LAST_ROW + 1));

        ok("  where End finds it", press(*p, END).shows("the end of it"),
           shown(*p).dump());

        // Paged down to rather than gone to, it is still the end, and what
        // comes next is followed again.
        n = sc.requests + 1;
        sc.content = numbered(30, 0) + "the end of this one";

        p->send("again\r");

        until(*p, [](const tests::vt& v) { return v.shows("> again"); }, 5.0);

        press(*p, BACK);
        press(*p, FORWARD);

        idle(*p, n);

        ok("paging down to the end follows what arrives after",
           shown(*p).shows("the end of this one"), shown(*p).dump());

        sc.first_delay = 0;

        p->send("/quit\r");

        ok("  /quit leaves", p->wait_for_exit(10.0) == 0);

        const std::size_t on = p->seen().find("\x1b[?1000h"), off = p->seen().find("\x1b[?1000l");

        ok("  and gives the mouse back to the terminal",
           on != std::string::npos && off != std::string::npos && on < off);
    }

    {
        std::unique_ptr<tests::pty> p = start({ "--no-mouse" });

        p->send("/quit\r");

        ok("  /quit leaves", p->wait_for_exit(10.0) == 0);

        ok("--no-mouse never takes it", p->seen().find("\x1b[?1000") == std::string::npos);
    }

    {
        // **A question asked while scrolled back** has to be seen, with
        // what it is about, and can be read back from.
        sc.content = numbered(60, 0) + tests::listing("hello.cc", "changed\n");
        sc.first_delay = 1.5;

        std::unique_ptr<tests::pty> p = start({ "hello.cc" });

        p->send("change it\r");

        until(*p, [](const tests::vt& v) { return v.shows("> change it"); }, 5.0);

        p->send("/files\r/mode\r/stats\r/help\r");

        until(*p, [](const tests::vt& v) { return v.shows("At a question"); }, 5.0);

        const bool away = press(*p, BACK).shows(MORE);

        until(*p, [](const tests::vt& v) { return !question_on(v).empty(); }, 20.0);

        ok("a write question brings the view to the end",
           away && !question_on(shown(*p)).empty() && !shown(*p).shows(MORE),
           shown(*p).dump());

        const tests::vt v = press(*p, BACK);

        ok("  and the pages still turn while it waits",
           v.shows(MORE) && !question_on(v).empty(), v.dump());

        p->send("y");

        until(*p, [](const tests::vt& w) {
            return w.row(STATUS_ROW).find("idle") != std::string::npos;
        }, 20.0);

        ok("  without that being an answer to it", tr.get("hello.cc") == "changed\n",
           tr.get("hello.cc"));

        sc.first_delay = 0;

        p->send("/quit\r");

        ok("  /quit leaves", p->wait_for_exit(10.0) == 0);
    }

    {
        // Two rows each at this width and one at the next, so a place
        // kept as a count of rows would be somewhere else.
        sc.content = numbered(80, 116);

        std::unique_ptr<tests::pty> p = start({ "--yes" });

        const int n = sc.requests + 1;

        p->send("go\r");
        idle(*p, n);

        const tests::vt end = shown(*p);
        const tests::vt u = press(*p, BACK);
        const tests::vt v = press(*p, BACK);

        // A page is an odd number of rows, so one of these begins on the
        // second row of a line and the other on a first.
        ok("a page can begin part of the way through a line",
           u.row(LAST_ROW) == end.row(FIRST_ROW + 1) &&
               v.row(LAST_ROW) == u.row(FIRST_ROW + 1) &&
               (u.row(FIRST_ROW).find("line") == 0) != (v.row(FIRST_ROW).find("line") == 0),
           u.dump() + v.dump());

        // The line at the top, or that the top row is the rest of.
        std::string at = v.row(FIRST_ROW).substr(0, 9);

        if(at.find("line ") != 0)
            at = "line " + std::to_string(std::atoi(v.row(FIRST_ROW + 1).c_str() + 5) - 1);

        const int R2 = ROWS + 6;
        const int C2 = COLS + 10;

        p->resize(R2, C2);

        const auto bigger = [&]() {
            tests::vt w(R2, C2);

            w.feed(p->seen());

            return w;
        };

        for(int i = 0; i < 50 && bigger().row(FIRST_ROW).find(at) != 0; i++) p->settle(0.1);

        ok("a resize keeps the place by what is being read",
           bigger().row(FIRST_ROW).find(at) == 0 && bigger().shows(MORE),
           at + "\n" + bigger().dump());

        p->send("/quit\r");

        ok("  /quit leaves", p->wait_for_exit(10.0) == 0);
    }
}

static void history(place& at) {
    const std::string& prog = at.prog;
    const tests::tree& home = at.home;
    tests::script& sc = at.sc;
    const std::string& url = at.url;

    // **What was sent, brought back** (#514), read off the prompt's row
    // and, for what is sent again, from what the endpoint is sent.
    std::cout << "\ninput history (#514):\n";

    tests::tree tr;

    ::setenv("XDG_DATA_HOME", (tr.path + "/data").c_str(), 1);

    const std::string UP = "\x1bOA", DOWN = "\x1bOB";

    sc.content = "Nothing to change.";

    const auto start = [&](const std::vector<std::string>& extra) {
        std::vector<std::string> argv = { prog, "--url", url, "--root", tr.path,
                                          "--yes", "--instructions", "" };

        argv.insert(argv.end(), extra.begin(), extra.end());

        std::unique_ptr<tests::pty> p(new tests::pty(argv, ROWS, COLS));

        until(*p, [](const tests::vt& v) { return v.shows("juanaco"); }, 10.0);

        return p;
    };

    const auto ask = [&](tests::pty& p, const std::string& keys) {
        const int n = sc.requests + 1;

        enter(p, keys);

        until(p, [&sc, n](const tests::vt& v) {
            return sc.requests >= n &&
                   v.row(STATUS_ROW).find("idle") != std::string::npos;
        }, 20.0);

        return std::string(sc.last_body);
    };

    // Keys, and whether the prompt's row then reads `want`.
    const auto reads = [](tests::pty& p, const std::string& keys, const std::string& want) {
        p.send(keys);

        until(p, [&want](const tests::vt& v) { return v.row(PROMPT_ROW) == want; }, 3.0);

        return shown(p).row(PROMPT_ROW) == want;
    };

    const auto now = [](tests::pty& p) { return shown(p).dump(); };

    {
        std::unique_ptr<tests::pty> p = start({});

        p->send("half");

        ok("with nothing sent, Up and Down leave the line alone",
           reads(*p, UP + DOWN + UP + "!", "> half!"), now(*p));

        p->send("\x15");

        ask(*p, "first");

        p->send("/mode\r");

        until(*p, [](const tests::vt& v) { return v.shows("-- edits"); }, 5.0);

        ask(*p, "second");
        ask(*p, "second");

        ok("Up brings back what was sent, once if it was sent twice running",
           reads(*p, "typing" + UP, "> second") && reads(*p, UP, "> /mode"), now(*p));

        ok("  and stops at the first", reads(*p, UP, "> first") && reads(*p, UP + UP, "> first"),
           now(*p));

        ok("Down comes forward again, to what was being typed",
           reads(*p, DOWN, "> /mode") && reads(*p, DOWN, "> second") &&
               reads(*p, DOWN, "> typing") && reads(*p, DOWN + "!", "> typing!"), now(*p));

        // Changed, left and come back to.
        ok("a line brought back can be changed, with the caret at its end",
           reads(*p, UP + " thoughts", "> second thoughts") &&
               reads(*p, UP, "> /mode") && reads(*p, DOWN, "> second thoughts"), now(*p));

        const std::string body = ask(*p, "");

        ok("  and sent", body.find("second thoughts") != std::string::npos,
           body.substr(body.size() > 300 ? body.size() - 300 : 0));

        ok("  which leaves what was sent before as it was",
           reads(*p, UP, "> second thoughts") && reads(*p, UP, "> second"), now(*p));

        // Cleared, it is still that place in the history, as in a shell.
        ok("clearing a line brought back keeps the place",
           reads(*p, "\x15" + UP, "> /mode") && reads(*p, DOWN + DOWN + DOWN, ">"), now(*p));

        // Three lines, the middle one short: "abcdef", "gh", "ijklmn".
        p->send("abcdef\ngh\nijklmn");

        until(*p, [](const tests::vt& v) { return v.row(PROMPT_ROW) == "  ijklmn"; }, 3.0);

        // Marking each line on the way: from the end of the third to the
        // end of the shorter second, up to the column that is, and down
        // by way of the second, whose end is column three.
        const bool moved = reads(*p, UP + "2" + UP + "1" + DOWN + DOWN + "3", "  ijk3lmn");

        ok("in several lines, Up and Down move between them, column by column",
           moved && shown(*p).row(PROMPT_ROW - 1) == "  gh2" &&
               shown(*p).row(PROMPT_ROW - 2) == "> abc1def", now(*p));

        // Two to the first line, and a third to what was sent.
        ok("  and go to what was sent only from the first",
           reads(*p, UP + UP + UP, "> second thoughts"), now(*p));

        ok("  coming back to all of it, at the end, and no further than that",
           reads(*p, DOWN + DOWN + "4", "  ijk3lmn4") &&
               shown(*p).row(PROMPT_ROW - 2) == "> abc1def", now(*p));

        p->send("\x15/quit\r");

        ok("  /quit leaves", p->wait_for_exit(10.0) == 0);
    }

    {
        std::unique_ptr<tests::pty> p = start({ "--resume" });

        ok("a resumed session starts with its own prompts",
           reads(*p, UP, "> second thoughts") && reads(*p, UP, "> second") &&
               reads(*p, UP, "> first"), now(*p));

        p->send("\x15");

        // One that waits is the first that Up brings (#679), and then is one
        // that was sent, whether or not it is sent again.
        sc.first_delay = 1.5;

        enter(*p, "a slow one");
        enter(*p, "too soon");

        ok("a prompt that waits comes back with Up, and then the ones before it",
           reads(*p, UP, "> too soon") && !shown(*p).shows("waits: ") && reads(*p, UP, "> a slow one") &&
           reads(*p, UP, "> second thoughts") && reads(*p, DOWN + DOWN, "> too soon"), now(*p));

        until(*p, [](const tests::vt& v) {
            return v.row(STATUS_ROW).find("idle") != std::string::npos;
        }, 20.0);

        sc.first_delay = 0;

        p->send("\x15/quit\r");

        ok("  /quit leaves", p->wait_for_exit(10.0) == 0);
    }

    ::setenv("XDG_DATA_HOME", (home.path + "/data").c_str(), 1);
}

static void wide_prompt(place& at) {
    const std::string& prog = at.prog;
    tests::script& sc = at.sc;
    const std::string& url = at.url;

    // **A prompt wider than the screen** (#516), typed and read back off
    // the rows it is drawn on, with the caret where the text is.
    std::cout << "\na prompt wider than the screen (#516):\n";

    tests::tree tr;

    const std::string UP = "\x1bOA", DOWN = "\x1bOB", LEFT = "\x1bOD";

    // What a row holds, less its "> " and the column for the caret.
    const std::size_t width = std::size_t(COLS - 3);

    const auto run = [](char c, std::size_t n) { return std::string(n, c); };

    sc.content = "Nothing to change.";

    tests::pty p({ prog, "--url", url, "--root", tr.path, "--yes", "--instructions", "" },
                 ROWS, COLS);

    until(p, [](const tests::vt& v) { return v.shows("juanaco"); }, 10.0);

    // Keys, and the screen when it has stopped changing.
    const auto after = [&p](const std::string& keys) {
        p.send(keys);

        std::string was;

        for(int i = 0; i < 30; i++) {
            p.settle(0.1);

            const std::string now = shown(p).dump();

            if(now == was && i > 1) break;

            was = now;
        }

        return shown(p);
    };

    const auto caret = [](const tests::vt& v, int row, std::size_t col) {
        return v.cursor_row() == row && v.cursor_col() == int(col);
    };

    const auto where = [](const tests::vt& v) {
        return std::to_string(v.cursor_row()) + "," + std::to_string(v.cursor_col()) +
               "\n" + v.dump();
    };

    const tests::vt full = after(run('a', width - 5) + " bbbb");

    ok("a line that just fits is one row, with the caret past its end",
       full.row(PROMPT_ROW) == "> " + run('a', width - 5) + " bbbb" &&
           caret(full, PROMPT_ROW, width + 2), where(full));

    const tests::vt two = after("b");

    ok("  one more and the word goes down whole, and the caret with it",
       two.row(PROMPT_ROW - 1) == "> " + run('a', width - 5) &&
           two.row(PROMPT_ROW) == "  bbbbb" && caret(two, PROMPT_ROW, 7), where(two));

    // Before the first b, which is after the break as well as before it.
    const tests::vt broken = after(LEFT + LEFT + LEFT + LEFT + LEFT);

    ok("  and at the break it is on the row below", caret(broken, PROMPT_ROW, 2),
       where(broken));

    // From past the end of the row above, which is shorter: to its last
    // place, before the space, the one after being this row again.
    const tests::vt above = after("\x15" + run('a', width - 5) + " " + run('b', width) + UP);

    ok("Up from beyond the end of a wrapped row goes to its end",
       caret(above, PROMPT_ROW - 1, width - 5 + 2), where(above));

    const tests::vt spaces = after(DOWN + "\x15" + run('a', width) + "   ");

    ok("  spaces past the edge wait there for a word",
       spaces.row(PROMPT_ROW) == "> " + run('a', width) &&
           caret(spaces, PROMPT_ROW, width + 2), where(spaces));

    const tests::vt word = after("w");

    ok("  which starts the next row",
       word.row(PROMPT_ROW) == "  w" && caret(word, PROMPT_ROW, 3), where(word));

    const tests::vt solid = after("\x15" + run('z', width + 10));

    ok("a word no row can hold is cut where it falls",
       solid.row(PROMPT_ROW - 1) == "> " + run('z', width) &&
           solid.row(PROMPT_ROW) == "  " + run('z', 10) && caret(solid, PROMPT_ROW, 12),
       where(solid));

    // Eight rows' worth of words that say which row they are on.
    std::string all;

    for(int i = 1; i <= 8; i++)
        all += "row" + std::to_string(i) + run('.', width - 5) + (i < 8 ? " " : "");

    const tests::vt eight = after("\x15" + all);

    ok("past five rows, it keeps the caret's in view",
       eight.row(PROMPT_ROW).find("  row8") == 0 && eight.row(PROMPT_ROW - 4).find("> row4") == 0 &&
           eight.row(PROMPT_ROW - 5).find("qqq") == 0 && eight.cursor_row() == PROMPT_ROW,
       where(eight));

    // From the end of the eighth: up two, which is a row at a time.
    const tests::vt up = after(LEFT + LEFT + LEFT + UP + UP + "X");

    const std::string sixth = "row6" + run('.', width - 8) + "X...";

    ok("Up goes up a row in the same column, not to the start or what was sent before",
       up.row(PROMPT_ROW) == "  " + sixth, where(up));

    const tests::vt top = after(UP + UP + UP + UP + UP + "Y");

    const std::string first = "row1" + run('.', width - 7) + "Y..";

    ok("  as far as the first, which it brings into view",
       top.row(PROMPT_ROW - 4) == "> " + first && top.cursor_row() == PROMPT_ROW - 4,
       where(top));

    // Sent whole, however it was drawn, and to one row again.
    const int n = sc.requests + 1;

    p.send("\r");

    until(p, [&sc, n](const tests::vt& v) {
        return sc.requests >= n && v.row(STATUS_ROW).find("idle") != std::string::npos;
    }, 20.0);

    std::string sent = first;

    for(int i = 2; i <= 8; i++)
        sent += " " + (i == 6 ? sixth : "row" + std::to_string(i) + run('.', width - 5));

    ok("it is sent whole, with nothing added at the breaks",
       sc.last_body.find(sent) != std::string::npos,
       sc.last_body.substr(sc.last_body.size() > 1200 ? sc.last_body.size() - 1200 : 0));

    const tests::vt done = shown(p);

    ok("  and the prompt is one row again",
       done.row(PROMPT_ROW) == ">" && done.row(PROMPT_ROW - 1).find("qqq") == 0, done.dump());

    // The top line is one line of it, and says that it is not all.
    ok("the top line has as much of it as fits",
       done.row(0).find("> row1") == 0 && done.row(0).size() == std::size_t(COLS - 1) &&
           done.row(0).substr(done.row(0).size() - 3) == "...", done.row(0));

    const tests::vt again = after(UP);

    ok("Up brings all of it back, at its end",
       again.row(PROMPT_ROW).find("  row8") == 0 && again.cursor_row() == PROMPT_ROW,
       where(again));

    // Wider, it is broken afresh.
    const int R2 = ROWS + 6, C2 = COLS + 10;

    p.resize(R2, C2);

    const auto bigger = [&]() { tests::vt v(R2, C2); v.feed(p.seen()); return v; };

    for(int i = 0; i < 50 && bigger().row(R2 - 2).find("row8") == std::string::npos; i++)
        p.settle(0.1);

    const tests::vt wide = bigger();

    ok("a resize wraps it afresh, with the caret at its end",
       wide.row(R2 - 2).find("row8") == 2 && wide.cursor_row() == R2 - 2 &&
           wide.cursor_col() == int(wide.row(R2 - 2).size()), where(wide));

    p.send("\x15/quit\r");

    ok("  /quit leaves", p.wait_for_exit(10.0) == 0);
}

static void bright_colours(place& at) {
    const in_classic colours(at);

    const std::string& prog = at.prog;
    tests::script& sc = at.sc;
    const std::string& url = at.url;

    // **Colours, where there are more than eight** (#517), and what is
    // where: the top line is the prompt's and the bottom right what it is
    // asked with.
    std::cout << "\nbright colours, and what is on which line (#517):\n";

    tests::tree tr;

    tr.put("hello.cc", "int main() { return 1; }\n");

    const auto start = [&](const std::vector<std::string>& extra, int cols,
                           const std::string& term) {
        std::vector<std::string> argv = { prog, "--url", url, "--root", tr.path,
                                          "--instructions", "", "hello.cc" };

        argv.insert(argv.end(), extra.begin(), extra.end());

        std::unique_ptr<tests::pty> p(new tests::pty(argv, ROWS, (unsigned short)cols, term));

        until(*p, [](const tests::vt& v) { return v.shows("juanaco"); }, 10.0);

        return p;
    };

    const auto narrow = [](tests::pty& p, int cols) {
        tests::vt v(ROWS, cols);

        v.feed(p.seen());

        return v;
    };

    {
        std::unique_ptr<tests::pty> p = start({ "--model", "coder" }, COLS, "xterm-256color");

        sc.content = "Some `snippet`.\n\n" + tests::listing("hello.cc", "int main() { return 0; }\n");

        p->send("the first thing\r");

        until(*p, [](const tests::vt& v) { return !question_on(v).empty(); }, 20.0);

        const tests::vt v = shown(*p);

        ok("the top line is the prompt, in bright red and with no bar",
           v.row(0) == "> the first thing" && v.style("> the first thing") == "bold 91",
           v.row(0) + " " + v.style("> the first thing"));

        ok("notes are grey", v.style("-- asking http") == "38;5;245", v.style("-- asking http"));

        ok("  and the rest the bright ones",
           v.style("snippet") == "93", v.style("snippet"));

        ok("a write question stands out", v.row(PROMPT_ROW).find("? ") == 0 &&
           v.style("? ") == "bold 93", v.row(PROMPT_ROW) + " " + v.style("? "));

        p->send("y");

        until(*p, [](const tests::vt& w) {
            return w.row(STATUS_ROW).find("idle") != std::string::npos;
        }, 20.0);

        const tests::vt w = shown(*p);

        ok("  an edit is bold in bright green", w.style("** written hello.cc") == "bold 92",
           w.style("** written hello.cc"));

        const std::string bottom = w.row(STATUS_ROW);

        ok("the bottom line has what it is asked with, at its right",
           bottom.find("?   attempts 3   idle") != std::string::npos &&
               bottom.rfind("coder  hunks  ask") == bottom.size() - 17 &&
               bottom.size() == std::size_t(COLS - 2), bottom);

        sc.content = "Nothing.";

        const int n = sc.requests + 1;

        enter(*p, "a second");

        until(*p, [&sc, n](const tests::vt& x) {
            return sc.requests >= n && x.row(STATUS_ROW).find("idle") != std::string::npos;
        }, 20.0);

        ok("the top line follows the prompt", shown(*p).row(0) == "> a second", shown(*p).row(0));

        p->send("/quit\r");

        ok("  /quit leaves", p->wait_for_exit(10.0) == 0);
    }

    {
        std::unique_ptr<tests::pty> p = start({ "--task", "pinned", "--model", "coder" }, 72, "xterm");

        const int n = sc.requests + 1;

        enter(*p, "anything");

        for(int i = 0; i < 100 && (sc.requests < n ||
            narrow(*p, 72).row(STATUS_ROW).find("idle") == std::string::npos); i++) p->settle(0.1);

        const tests::vt v = narrow(*p, 72);

        ok("--task stays on the top line", v.row(0) == "pinned", v.row(0));

        // Counts first, then the state, then what with, then the bounds.
        ok("with no room for all of it, the bounds go before the model",
           v.row(STATUS_ROW).find("rounds") == std::string::npos &&
               v.row(STATUS_ROW).find("idle") != std::string::npos &&
               v.row(STATUS_ROW).rfind("coder  hunks  ask") == v.row(STATUS_ROW).size() - 17,
           v.row(STATUS_ROW));

        p->send("/quit\r");

        ok("  /quit leaves", p->wait_for_exit(10.0) == 0);
    }

    {
        std::unique_ptr<tests::pty> p =
            start({ "--model", "a-model-with-a-name-too-long-to-fit" }, 60, "xterm");

        for(int i = 0; i < 20 && narrow(*p, 60).row(STATUS_ROW).empty(); i++) p->settle(0.1);

        const std::string bottom = narrow(*p, 60).row(STATUS_ROW);

        ok("  and the model before the state",
           bottom.find("a-model") == std::string::npos &&
               bottom.find("idle") != std::string::npos, bottom);

        p->send("/quit\r");

        ok("  /quit leaves", p->wait_for_exit(10.0) == 0);
    }
}

/** How much is asked about, a colour for each (#660). */
static void chosen_colours(place& at) {
    tests::script& sc = at.sc;

    std::cout << "\ncolours that somebody has chosen (#531):\n";

    tests::tree tr;

    sc.content = "## Heading\n\nSome `snippet`.\n";

    const auto start = [&](const std::string& config, const std::vector<std::string>& extra = {}) {
        std::ofstream(at.config) << config;

        std::vector<std::string> argv = { at.prog, "--url", at.url, "--root", tr.path, "--instructions", "", "--model", "coder" };
        argv.insert(argv.end(), extra.begin(), extra.end());

        std::unique_ptr<tests::pty> p(new tests::pty(argv, ROWS, COLS, "xterm-256color"));
        until(*p, [](const tests::vt& v) { return v.shows("offered: ") || v.shows("config:"); }, 10.0);

        return p;
    };

    const auto looks = [](tests::pty& p, const std::string& text, const std::string& want) {
        return until(p, [&](const tests::vt& v) { return v.style(text) == want; }, 5.0);
    };

    const auto quit = [](tests::pty& p) { p.send("\x15/quit\r"); ok("  /quit leaves", p.wait_for_exit(10.0) == 0); };

    {
        std::unique_ptr<tests::pty> p = start("colors = cool light\ncolor-heading = 99\ncolor-note = bright-blue on 230\n");

        enter(*p, "look");
        until(*p, [](const tests::vt& v) { return v.shows("snippet") && v.row(STATUS_ROW).find("idle") != std::string::npos; }, 20.0);

        const tests::vt v = shown(*p);

        ok("a set from the config, for a light background", v.style("> look") == "bold 38;5;92" && v.style("snippet") == "38;5;23", v.style("> look") + ", " + v.style("snippet"));
        ok("  and over it what is chosen by itself", v.style("Heading") == "bold 38;5;99" && v.style("-- asking http") == "94", v.style("Heading") + ", " + v.style("-- asking http"));
        ok("  with what is behind it", v.behind(v.find("-- asking http"), "-- asking http") == "48;5;230", v.behind(v.find("-- asking http"), "-- asking http"));
        ok("  and the mode has its block", v.behind(STATUS_ROW, " ask") == "48;5;78", v.behind(STATUS_ROW, " ask"));

        enter(*p, "/colors warm dark");

        ok("/colors has another set at once, for what was there as well", looks(*p, "> look", "bold 38;5;203") && looks(*p, "snippet", "38;5;221"), shown(*p).style("> look") + ", " + shown(*p).style("snippet"));
        ok("  and keeps what was chosen by itself", shown(*p).style("Heading") == "bold 38;5;99", shown(*p).style("Heading"));
        ok("  each is shown in its own", looks(*p, "what you have typed", "bold 38;5;203") && shown(*p).style("a tool call") == "38;5;173" &&
           shown(*p).style("a file that was written") == "bold 38;5;214" && shown(*p).style("a question that waits") == "bold 38;5;227", shown(*p).dump());
        ok("  and how to keep it is said", shown(*p).shows("To keep it, in the config: colors = warm dark"), shown(*p).dump());

        enter(*p, "/colors heading preset");
        ok("  one is given back to the set", looks(*p, "a heading in a reply", "bold 38;5;208"), shown(*p).style("a heading in a reply"));

        enter(*p, "/colors mode-ask 51");
        ok("  a mode is the colour of its block", until(*p, [](const tests::vt& w) { return w.behind(STATUS_ROW, " ask") == "48;5;51"; }, 5.0), shown(*p).behind(STATUS_ROW, " ask"));

        enter(*p, "/colors heading puce");
        ok("  what is no colour is refused, and changes nothing", until(*p, [](const tests::vt& w) { return w.shows("color-heading is a colour such as red"); }, 5.0) &&
           shown(*p).style("a heading in a reply") == "bold 38;5;208", shown(*p).dump());

        p->send("/colors he\t");
        ok("  Tab finishes a name", until(*p, [](const tests::vt& w) { return w.row(PROMPT_ROW) == "> /colors heading"; }, 5.0), shown(*p).row(PROMPT_ROW));

        quit(*p);

        std::ifstream in(at.config);
        std::ostringstream all;
        all << in.rdbuf();
        ok("  and nothing of it is in the config", all.str() == "colors = cool light\ncolor-heading = 99\ncolor-note = bright-blue on 230\n", all.str());
    }

    {
        // Which it is with nothing said. And what has happened to a file is not
        // as what a build says.
        std::unique_ptr<tests::pty> p = start("", { "--yes" });

        sc.content = tests::listing("new.txt", "hello\n");
        enter(*p, "write it");
        ok("with nothing said it is pro: greys", looks(*p, "> write it", "bold 38;5;255") && shown(*p).behind(STATUS_ROW, " edits") == "48;5;221", shown(*p).style("> write it"));
        ok("  a file that was written has a colour, and a note has none", looks(*p, "** created new.txt", "bold 38;5;114") && shown(*p).style("-- asking http") == "38;5;245",
           shown(*p).style("** created new.txt") + shown(*p).dump());
        quit(*p);
    }

    {
        std::unique_ptr<tests::pty> p = start("colors = cool\ncolor-prompt = blue\n", { "--bypass" });

        ok("BYPASS is red whatever is chosen", looks(*p, "BYPASS: no sandbox,", "bold 91"), shown(*p).style("BYPASS: no sandbox,"));
        quit(*p);
    }

    {
        std::unique_ptr<tests::pty> p = start("colors = warm\n", { "--no-color" });

        enter(*p, "/colors");
        ok("with no colours it says so", until(*p, [](const tests::vt& v) { return v.shows("colors = warm dark, and there are none now"); }, 5.0) &&
           shown(*p).style("what you have typed") == "bold", shown(*p).dump());
        quit(*p);
    }

    for(const std::string bad : { "colors = hot", "color-heading = puce", "color-headings = red" }) {
        std::unique_ptr<tests::pty> p = start(bad + "\n");

        const int status = p->wait_for_exit(10.0);

        ok(bad + " is refused, with its line", WIFEXITED(status) && WEXITSTATUS(status) == 1 && p->seen().find("config:1: " + bad.substr(0, bad.find(' ')) + " is ") != std::string::npos, p->seen());
    }

    std::remove(at.config.c_str());
}

static void the_mode(place& at) {
    const in_classic colours(at);

    std::cout << "\nask, edits and auto are told apart by colour (#660):\n";

    tests::tree tr;
    tr.put("hello.cc", "int main() { return 1; }\n");

    const std::string SHIFT_TAB = "\x1b[Z";

    const auto start = [&](const std::vector<std::string>& extra, int cols, const std::string& term) {
        std::vector<std::string> argv = { at.prog, "--url", at.url, "--root", tr.path, "--instructions", "", "--model", "a-model-with-a-name" };

        argv.insert(argv.end(), extra.begin(), extra.end());

        return std::unique_ptr<tests::pty>(new tests::pty(argv, ROWS, (unsigned short)cols, term));
    };

    // What is behind the word at the right end of the last row, once it is the
    // one that is wanted.
    const auto behind = [&](tests::pty& p, int cols, const std::string& word) {
        for(int i = 0; i < 100; i++) {
            tests::vt v(ROWS, cols);
            v.feed(p.seen());

            const std::string row = v.row(STATUS_ROW), end = " " + word;

            if(row.size() == std::size_t(cols - 2) && row.compare(row.size() - end.size(), end.size(), end) == 0)
                return v.behind(STATUS_ROW, end);

            p.settle(0.1);
        }

        return std::string("not there");
    };

    const auto round = [&](const std::string& what, tests::pty& p, int cols, const std::string (&want)[3]) {
        const std::string MODES[] = { "ask", "edits", "auto" };

        for(int i = 0; i < 4; i++) {
            const std::string is = behind(p, cols, MODES[i % 3]);
            ok(what + ": " + MODES[i % 3], is == want[i % 3], is);
            if(i < 3) p.send(SHIFT_TAB);
        }

        p.send("/quit\r");
        ok("  and it leaves", p.wait_for_exit(10.0) == 0);
    };

    round("bright", *start({}, COLS, "xterm-256color"), COLS, { "102", "103", "105" });
    round("with eight colours", *start({}, COLS, "xterm"), COLS, { "42", "43", "45" });
    round("with none", *start({ "--no-color" }, COLS, "xterm-256color"), COLS, { "reversed", "reversed", "reversed" });

    // The model's name makes way, and then all the rest.
    round("narrow", *start({}, 48, "xterm-256color"), 48, { "102", "103", "105" });
    round("with no room at all", *start({}, 20, "xterm-256color"), 20, { "102", "103", "105" });

    std::unique_ptr<tests::pty> p = start({ "--bypass" }, COLS, "xterm-256color");

    until(*p, [](const tests::vt& v) { return v.row(STATUS_ROW).find("BYPASS") != std::string::npos; }, 10.0);

    const tests::vt v = shown(*p);

    ok("--bypass alone is red, and there is no mode beside it", v.behind(STATUS_ROW, " BYPASS: no sandbox") == "reversed" &&
       v.style("BYPASS: no sandbox,") == "bold 91" && v.row(STATUS_ROW).find("  ask") == std::string::npos,
       v.behind(STATUS_ROW, " BYPASS: no sandbox") + " " + v.style("BYPASS: no sandbox,") + " " + v.row(STATUS_ROW));

    p->send("/quit\r");
    p->wait_for_exit(10.0);

    // What a monitor wakes is asked about, and in no room that is left out: by
    // itself the word would say that of what is typed as well.
    p = start({ "--bypass", "--monitor", "ci sleep 60" }, COLS, "xterm-256color");
    ok("  but with a monitor it is that one's", behind(*p, COLS, "ask") == "102" && shown(*p).row(STATUS_ROW).find("monitors  ask") != std::string::npos,
       shown(*p).row(STATUS_ROW));
    p->send("/quit\r");
    p->wait_for_exit(10.0);

    p = start({ "--bypass", "--monitor", "ci sleep 60" }, 64, "xterm-256color");
    {
        const std::string is = behind(*p, 64, "ask");
        tests::vt w(ROWS, 64);
        w.feed(p->seen());
        ok("  which is said for longer than the model is", is == "102" && w.row(STATUS_ROW).find("  monitors  ask") != std::string::npos &&
           w.row(STATUS_ROW).find("a-model") == std::string::npos, is + w.row(STATUS_ROW));
    }
    p->send("/quit\r");
    p->wait_for_exit(10.0);

    p = start({ "--bypass", "--monitor", "ci sleep 60" }, 24, "xterm-256color");
    p->settle(1.5);
    tests::vt small(ROWS, 24);
    small.feed(p->seen());
    ok("  and where there is no room to say so it is not there", small.row(STATUS_ROW).find(" BYPASS") == 0 && small.row(STATUS_ROW).find("ask") == std::string::npos,
       small.row(STATUS_ROW));
    p->send("/quit\r");
    p->wait_for_exit(10.0);
}

static void word_keys(place& at) {
    const std::string& prog = at.prog;
    tests::script& sc = at.sc;
    const std::string& url = at.url;

    // **The keys that go by more than a character** (#525). Each case is
    // what is typed and then `|` where the caret must be, which is typed
    // too, so that the caret is read where it counts.
    std::cout << "\nword keys in the prompt (#525):\n";

    tests::tree tr;

    sc.content = "Nothing to change.";

    tests::pty p({ prog, "--url", url, "--root", tr.path, "--yes", "--instructions", "" },
                 ROWS, COLS);

    until(p, [](const tests::vt& v) { return v.shows("juanaco"); }, 10.0);

    const std::string LEFT = "\x1bOD", UP = "\x1bOA", W_LEFT = "\x1b" "b", W_RIGHT = "\x1b" "f",
                      CLEAR = "\x15", RUBOUT = "\x17", KILL = "\x0b", YANK = "\x19",
                      HOME = "\x01", END = "\x05", DEL = "\x1b[3~";

    // The prompt's rows, joined by `/`, once they read `want`.
    const auto prompt = [&p](std::size_t rows) {
        const tests::vt v = shown(p);

        std::string out;

        for(std::size_t i = 0; i < rows; i++) {
            const std::string r = v.row(PROMPT_ROW - int(rows) + 1 + int(i));

            out += (i ? "/" : "") + (r.size() > 2 ? r.substr(2) : "");
        }

        return out;
    };

    const auto reads = [&](const std::string& what, const std::string& keys,
                           const std::string& want) {
        const std::size_t rows = std::size_t(std::count(want.begin(), want.end(), '/')) + 1;

        // Seen to be empty first, or a case that wants what the last one
        // did would pass on what the last one left.
        p.send(CLEAR);

        for(int i = 0; i < 30 && shown(p).row(PROMPT_ROW) != ">"; i++) p.settle(0.05);

        p.send(keys + "|");

        for(int i = 0; i < 30 && prompt(rows) != want; i++) p.settle(0.1);

        ok(what, prompt(rows) == want, "[" + prompt(rows) + "] not [" + want + "]");
    };

    reads("Option-Left goes back a word", "one two_2, three" + W_LEFT + W_LEFT, "one |two_2, three");
    reads("  and stops at the start", "one" + W_LEFT + W_LEFT, "|one");
    reads("Option-Right goes on to the end of one", "one two_2, three" + HOME + W_RIGHT + W_RIGHT,
          "one two_2|, three");
    reads("  and stops at the end", "one" + W_RIGHT, "one|");
    reads("  as Alt does, as xterm sends it",
          "one two three" "\x1b[1;3D" "\x1b[1;3D" "\x1b[1;3C", "one two| three");
    reads("  and Control, which is the usual one on Linux",
          "one two three" "\x1b[1;5D" "\x1b[1;5D" "\x1b[1;5C", "one two| three");

    reads("Ctrl-A and Ctrl-E go to the ends of the line", "one two" + HOME + "<" + END + ">",
          "<one two>|");
    reads("  as Home does, to the start", "one two" "\x1bOH", "|one two");
    reads("  of the line it is on", "one\ntwo\nsix" + UP + HOME + "<" + END + ">", "one/<two>|/six");

    reads("Ctrl-W deletes the word before", "one src/two.cc  " + RUBOUT, "one |");
    reads("  and only what is before", "one two" + LEFT + RUBOUT, "one |o");
    reads("  and nothing at the start", "one" + HOME + RUBOUT, "|one");
    reads("Ctrl-K deletes to the end of the line", "one two\nsix" + HOME + UP + "\x1bOC" + KILL, "o|/six");
    reads("  and at the end of it, the end", "one\nsix" + UP + KILL, "one|six");
    reads("  and nothing at the end of all of it", "one" + KILL, "one|");
    reads("Delete takes the character at the caret", "abc" + HOME + DEL, "|bc");
    reads("  as Ctrl-D does with something typed", "abc" + HOME + "\x04", "|bc");
    reads("  and nothing at the end", "abc" + DEL + "\x04", "abc|");

    reads("Ctrl-Y puts back what was deleted", "one two" + RUBOUT + YANK + YANK, "one twotwo|");
    reads("  several in a row as one, in the order they were", "a b c" + RUBOUT + RUBOUT + ">" + YANK,
          "a >b c|");
    reads("  taken from either side", "a b c" + W_LEFT + RUBOUT + KILL + ">" + YANK, "a >b c|");
    reads("  but not across another key", "a b c" + RUBOUT + LEFT + RUBOUT + YANK, "a b|");
    reads("  and Ctrl-U's too", "a mistake" + CLEAR + YANK, "a mistake|");

    // **Escape, and then a letter that would make it Option-Left.** Not
    // waited for, it is an Escape, which does nothing here, and a b.
    p.send(CLEAR + "one two\x1b");
    p.settle(0.4);
    p.send("b|");

    for(int i = 0; i < 20 && prompt(1) != "one twob|"; i++) p.settle(0.1);

    ok("Escape is not held back to see what follows it", prompt(1) == "one twob|",
       "[" + prompt(1) + "]");

    // Sent as it reads.
    const int n = sc.requests + 1;

    enter(p, CLEAR + "fix this bug please" + W_LEFT + RUBOUT + "test " + END);

    until(p, [&sc, n](const tests::vt& v) {
        return sc.requests >= n && v.row(STATUS_ROW).find("idle") != std::string::npos;
    }, 20.0);

    ok("and what is sent is what it says",
       sc.last_body.find("fix this test please") != std::string::npos,
       sc.last_body.substr(sc.last_body.size() > 300 ? sc.last_body.size() - 300 : 0));

    // Characters of two bytes, read from what is sent and not off the
    // screen, whose model counts a byte as a column. Back over a word
    // that has one in it and ends in one, and one deleted by itself.
    const int m = sc.requests + 1;

    p.send(CLEAR + "say caf\xc3\xa9 \xc3\xa9t\xc3\xa9 now" + W_LEFT + W_LEFT + "[" + DEL + W_LEFT +
           "(" + W_RIGHT + ")\r");

    until(p, [&sc, m](const tests::vt& v) {
        return sc.requests >= m && v.row(STATUS_ROW).find("idle") != std::string::npos;
    }, 20.0);

    ok("a word of any letters is one, and Delete takes a character whole",
       sc.last_body.find("say (caf\xc3\xa9) [t\xc3\xa9 now") != std::string::npos,
       sc.last_body.substr(sc.last_body.size() > 300 ? sc.last_body.size() - 300 : 0));

    p.send(CLEAR + "\x04");

    ok("Ctrl-D with nothing typed still leaves", p.wait_for_exit(10.0) == 0);
}

static void the_rules(place& at) {
    const std::string& prog = at.prog;
    const std::string& config = at.config;
    tests::script& sc = at.sc;
    const std::string& url = at.url;

    // **What the model may do** (#519): which answer the rules give is
    // app_rules_test's, and that each action asks them is
    // app_jcode_test's. This is the question on the screen, the key that
    // answers it, and the rules out of the config.
    std::cout << "\nthe rules (#519):\n";

    tests::tree tr;

    ::mkdir((tr.path + "/.git").c_str(), 0700);
    ::mkdir((tr.path + "/docs").c_str(), 0700);

    const auto start = [&](const std::vector<std::string>& extra) {
        tr.put(".env", "TOKEN=hunter2\n");
        tr.put("a.cc", "a\n");

        std::vector<std::string> argv = { prog, "--url", url, "--root", tr.path, "--instructions", "" };

        argv.insert(argv.end(), extra.begin(), extra.end());

        std::unique_ptr<tests::pty> p(new tests::pty(argv, ROWS, COLS));

        until(*p, [](const tests::vt& v) { return v.shows("juanaco"); }, 10.0);

        return p;
    };

    const auto idle = [](const tests::vt& v) {
        return v.row(STATUS_ROW).find("idle") != std::string::npos;
    };

    // Send a prompt, and what is asked before it is done, or nothing.
    const auto asks = [&](tests::pty& p, const std::string& prompt) {
        const int n = sc.requests + 1;

        enter(p, prompt);

        std::string q;

        until(p, [&](const tests::vt& v) {
            q = question_on(v);

            return !q.empty() || (sc.requests >= n && idle(v));
        }, 20.0);

        return q;
    };

    // Answer it, and what is asked next.
    const auto answer = [&](tests::pty& p, const std::string& key) {
        const std::string was = question_on(shown(p));

        p.send(key);

        std::string q;

        until(p, [&](const tests::vt& v) {
            q = question_on(v);

            return q != was && (!q.empty() || idle(v));
        }, 20.0);

        return q;
    };

    const auto quit = [](tests::pty& p) {
        p.send("/quit\r");

        ok("  /quit leaves", p.wait_for_exit(10.0) == 0);
    };

    sc.calls = { { "c1", "read_file", R"({"path":".env"})" } };
    sc.content = "Done.";

    {
        std::unique_ptr<tests::pty> p = start({ "--yes" });

        std::string q = asks(*p, "read it");

        ok("a secret is asked about in the middle of a reply, --yes or not",
           q.find("? read .env? it may hold a secret   [y] yes   [a] yes, all session   [n] no") == 0, q + shown(*p).dump());

        ok("  with the call that it is about above it", shown(*p).shows(":: read_file {\"path\":\".env\"}"),
           shown(*p).dump());

        q = answer(*p, "n");

        ok("  no, and the model is told so and goes on",
           q.empty() && sc.last_body.find("said no to reading") != std::string::npos &&
               sc.last_body.find("hunter2") == std::string::npos && shown(*p).shows("Done."),
           shown(*p).dump());

        ok("  and the transcript has what was asked and answered",
           shown(*p).shows("** asked: read .env? it may hold a secret no"), shown(*p).dump());

        quit(*p);
    }

    {
        std::unique_ptr<tests::pty> p = start({ "--yes" });

        asks(*p, "read it");
        answer(*p, "y");

        ok("yes sends it", sc.last_body.find("hunter2") != std::string::npos, shown(*p).dump());

        quit(*p);

        p = start({ "--yes" });

        asks(*p, "read it");

        const int n = sc.requests;

        p->send("\x1b");

        until(*p, [&](const tests::vt& v) { return question_on(v).empty() && idle(v); }, 20.0);

        ok("Escape stops the whole of it, and nothing more is sent",
           idle(shown(*p)) && sc.requests == n, shown(*p).dump());

        quit(*p);
    }

    sc.calls = { { "c1", "search", R"({"text":"TOKEN"})" } };

    {
        std::unique_ptr<tests::pty> p = start({ "--yes" });

        const std::string q = asks(*p, "find it");

        ok("a search does not ask, and says here what it left out",
           q.empty() && shown(*p).shows("-- a search left out 1 match in .env") &&
               sc.last_body.find("hunter2") == std::string::npos &&
               sc.last_body.find("no matches") != std::string::npos, shown(*p).dump());

        quit(*p);
    }

    sc.calls.clear();
    sc.content = "a.cc\n```\nb\n```\n\nAGENTS.md\n```\nnew\n```\n\n.git/hook\n```\nx\n```\n";

    {
        std::unique_ptr<tests::pty> p = start({ "--yes" });

        const std::string q = asks(*p, "change them");

        ok("with --yes the instructions are still asked about, and with why",
           q.find("? create AGENTS.md? 1 lines -- it is instructions to every later session") == 0,
           q + shown(*p).dump());

        ok("  too long for a row, it wraps, and says how to answer it",
           shown(*p).row(PROMPT_ROW) == "[y] yes   [a] yes, all session   [n] no   [Esc] stop asking" &&
               shown(*p).row(PROMPT_ROW - 1).find("? create AGENTS.md?") == 0, shown(*p).dump());

        answer(*p, "n");

        ok("  .git is refused, and the rest is written",
           tr.get("a.cc") == "b\n" && tr.get("AGENTS.md").empty() && tr.get(".git/hook").empty() &&
               shown(*p).shows("** refused .git/hook: nothing in .git"), shown(*p).dump());

        quit(*p);
    }

    {
        // Named, and not by the shortest name for it.
        tr.put("docs/ours.md", "ours\n");

        sc.content = "docs/ours.md\n```\nnew\n```\n";

        std::unique_ptr<tests::pty> p = start({ "--yes", "--instructions", "docs/../docs/ours.md" });

        const std::string q = asks(*p, "change it");

        ok("the instructions that were named are asked about, however they were",
           q.find("? write docs/ours.md?") == 0 && q.find("it is instructions") != std::string::npos,
           q + shown(*p).dump());

        answer(*p, "n");

        ok("  and no leaves them", tr.get("docs/ours.md") == "ours\n");

        quit(*p);
    }

    {
        // A name as long as somebody likes: some of it, that there is
        // more, and the keys.
        const std::string a(200, 'a'), b(200, 'b'), c = ".env." + std::string(200, 'c');

        ::mkdir((tr.path + "/" + a).c_str(), 0700);
        ::mkdir((tr.path + "/" + a + "/" + b).c_str(), 0700);

        tr.put(a + "/" + b + "/" + c, "x\n");

        sc.calls = { { "c1", "read_file", "{\"path\":\"" + a + "/" + b + "/" + c + "\"}" } };
        sc.content = "Done.";

        std::unique_ptr<tests::pty> p = start({});

        asks(*p, "read it");

        const tests::vt v = shown(*p);

        ok("a name longer than four rows is cut, and says so, and has its keys",
           v.row(PROMPT_ROW).find("[y] yes") == 0 &&
               v.row(PROMPT_ROW - 4).find("? read aaaa") == 0 &&
               v.row(PROMPT_ROW - 1).size() == std::size_t(COLS - 1) &&
               v.row(PROMPT_ROW - 1).rfind("...") == std::size_t(COLS - 4), v.dump());

        answer(*p, "n");
        quit(*p);

        sc.calls.clear();
    }

    {
        // The top, and a section for this project, which adds to it.
        std::ofstream(config) << "allow = edit docs/\ndeny = read .env\n[" << tr.path << "]\n"
                                 "deny = edit a.cc\nask = run echo *\n";

        sc.content = "a.cc\n```\nb\n```\n\ndocs/x.md\n```\nnew\n```\n";

        std::unique_ptr<tests::pty> p = start({ "--no-sandbox", "--build", "echo building", "--loop" });

        const std::string q = asks(*p, "change them");

        ok("the config's rules: one edit denied, one not asked about, and a build that is",
           q.find("? run echo building? `ask = run echo *`, ") == 0 && tr.get("a.cc") == "a\n" &&
               tr.get("docs/x.md") == "new\n" &&
               shown(*p).shows("refused a.cc: `deny = edit a.cc`, " + config + ":4"),
           q + shown(*p).dump());

        answer(*p, "n");

        ok("  no, and it is said that it was not built",
           shown(*p).shows("-- written, and not built") && !shown(*p).shows("|  building"), shown(*p).dump());

        sc.calls = { { "c1", "read_file", R"({"path":".env"})" } };
        sc.content = "Done.";

        ok("  what was asked about is denied when a rule says so",
           asks(*p, "read it").empty() && sc.last_body.find("hunter2") == std::string::npos &&
               sc.last_body.find("is not allowed here") != std::string::npos, shown(*p).dump());

        quit(*p);

        std::remove(config.c_str());
        sc.calls.clear();
    }
}

static void rest_of_the_session(place& at) {
    const std::string& prog = at.prog;
    const tests::tree& home = at.home;
    const std::string& config = at.config;
    tests::script& sc = at.sc;
    const std::string& url = at.url;

    // **What a session remembers** (#519): what was agreed to for all of
    // it, and that it has read a secret. And the question before the
    // first prompt that could write and build with nobody asked.
    std::cout << "\nfor the rest of the session (#519):\n";

    tests::tree tr;

    const auto start = [&](const std::vector<std::string>& extra) {
        tr.put(".env", "TOKEN=hunter2\n");
        tr.put("a.cc", "a\n");

        std::vector<std::string> argv = { prog, "--url", url, "--root", tr.path, "--instructions", "" };

        argv.insert(argv.end(), extra.begin(), extra.end());

        std::unique_ptr<tests::pty> p(new tests::pty(argv, ROWS, COLS));

        until(*p, [](const tests::vt& v) { return v.shows("juanaco"); }, 10.0);

        return p;
    };

    const auto idle = [](const tests::vt& v) {
        return v.row(STATUS_ROW).find("idle") != std::string::npos;
    };

    // Until it asks something new, or is done with `requests` sent.
    const auto next = [&](tests::pty& p, const std::string& was, int requests) {
        std::string q;

        until(p, [&](const tests::vt& v) {
            q = question_on(v);

            return q != was && (!q.empty() || (sc.requests >= requests && idle(v)));
        }, 20.0);

        return q;
    };

    const auto asks = [&](tests::pty& p, const std::string& prompt) {
        const int n = sc.requests + 1;

        // The last prompt's place is empty before this one is typed.
        enter(p, prompt);

        std::string q;

        until(p, [&](const tests::vt& v) {
            q = question_on(v);

            return !q.empty() || (sc.requests >= n && idle(v));
        }, 20.0);

        return q;
    };

    const auto answer = [&](tests::pty& p, const std::string& key) {
        const std::string was = question_on(shown(p));

        p.send(key);

        return next(p, was, sc.requests);
    };

    const auto says = [](tests::pty& p, const std::string& command, const std::string& want) {
        p.send(command + "\r");

        // It returns as soon as it is there: this is for a machine that is busy.
        return until(p, [&want](const tests::vt& v) { return v.shows(want); }, 20.0);
    };

    const auto quit = [](tests::pty& p) {
        p.send("/quit\r");

        ok("  /quit leaves", p.wait_for_exit(10.0) == 0);
    };

    // Each prompt's reply writes something else, so there is always
    // something to ask about.
    const auto writes = [&](const std::string& name, const std::string& text) {
        sc.content = name + "\n```\n" + text + "\n```\n";
    };

    {
        std::unique_ptr<tests::pty> p = start({});

        writes("a.cc", "one");

        const std::string q = asks(*p, "first");

        ok("an edit can be agreed to for the session", q.find("[a] yes, all session") != std::string::npos, q);

        answer(*p, "a");

        ok("  it is written, and that is on record", tr.get("a.cc") == "one\n" &&
           shown(*p).shows("yes, all session"), shown(*p).dump());

        writes("a.cc", "two");

        ok("  the next prompt does not ask", asks(*p, "second").empty() && tr.get("a.cc") == "two\n",
           shown(*p).dump());

        writes("b.cc", "x");

        ok("  but about another file it does", asks(*p, "third").find("? create b.cc?") == 0, shown(*p).dump());

        answer(*p, "n");

        ok("/rules says what was agreed to", says(*p, "/rules", "-- agreed to until /new: edit a.cc") ||
           shown(*p).shows("agreed to until /new: edit a.cc"), shown(*p).dump());

        ok("  and the rules", shown(*p).shows("deny   read, edit  .git/, and juanaco's own") &&
           shown(*p).shows("an edit is asked about"), shown(*p).dump());

        says(*p, "/new", "a fresh conversation");

        writes("a.cc", "three");

        ok("/new ends it", asks(*p, "fourth").find("? write a.cc?") == 0, shown(*p).dump());

        answer(*p, "n");
        quit(*p);
    }

    // **What was agreed to is a build that is confined** (#520). In a
    // sandbox itself juanaco has none to offer, which is how the other
    // half is tried where there is one.
    {
        const bool sandbox = tests::can_sandbox();

        ::mkdir((tr.path + "/.git").c_str(), 0700);
        tr.put(".git/HEAD", "ref\n");

        ok("there is a .git to keep it from", tr.get(".git/HEAD") == "ref\n");

        tr.put("build.sh", "echo $$ > " + tr.path + "/pid\n"
                           "echo x > " + tr.path + "/built\n"
                           "echo x > " + tr.path + "/.git/hook || exit 1\n"
                           "test ! -e " + tr.path + "/slow || sleep 60\n");

        // Where there is no shell, which would have this instead.
        const std::vector<std::string> flags = { "--build", "sh " + tr.path + "/build.sh", "--loop", "--no-commands" };

        sc.calls = { { "c1", "build", "{}" } };
        sc.calls_each_prompt = true;
        sc.content = "Done.";

        if(sandbox) {
            std::unique_ptr<tests::pty> p = start(flags);

            ok("a build that is confined is not asked about, nor said to be",
               !shown(*p).shows("not confined") && asks(*p, "build it").empty() &&
                   tr.get("built") == "x\n" && tr.get(".git/hook").empty(), shown(*p).dump());

            ok("  the model is told where it ran, when it failed",
               sc.last_body.find("exit 1") != std::string::npos &&
                   sc.last_body.find("[This ran in a sandbox: ") != std::string::npos,
               sc.last_body.substr(0, 300));

            ok("/rules says that it is", says(*p, "/rules", "a build, or a command that writes, is confined: "), shown(*p).dump());

            quit(*p);

            std::vector<std::string> open = flags;

            open.insert(open.end(), { "--network", "none", "--sandbox-read", "/opt/thing" });

            p = start(open);

            ok("  and what is opened to it", says(*p, "/rules", "it may read /opt/thing") &&
               shown(*p).shows("has no network"), shown(*p).dump());

            quit(*p);
        }

        {
            std::vector<std::string> argv = flags;

            argv.insert(argv.begin(), { prog, "--url", url, "--root", tr.path, "--instructions", "" });

            if(sandbox) { const std::vector<std::string> in = tests::in_a_sandbox(); argv.insert(argv.begin(), in.begin(), in.end()); }

            std::unique_ptr<tests::pty> p(new tests::pty(argv, ROWS, COLS));

            until(*p, [](const tests::vt& v) { return v.shows("juanaco.  /help"); }, 10.0);

            ok("with no sandbox to be had it says so at the start", shown(*p).shows("nothing is confined, so a build"),
               shown(*p).dump());

            tr.put("built", "");

            std::string q = asks(*p, "build it");

            ok("  and asks, though it is the build that was named",
               q.find("? run sh ") == 0 && q.find("it would not be confined: ") != std::string::npos &&
                   q.find("[a]") == std::string::npos && tr.get("built").empty(), q + shown(*p).dump());

            p->send("y");
            next(*p, q, sc.requests + 1);

            ok("  yes runs it", tr.get("built") == "x\n", shown(*p).dump());

            ok("  and the next one is asked about again", asks(*p, "again").find("? run sh ") == 0,
               shown(*p).dump());

            answer(*p, "n");
            quit(*p);
        }

        {
            std::vector<std::string> free = flags;

            free.push_back("--no-sandbox");

            std::remove((tr.path + "/.git/hook").c_str());

            std::unique_ptr<tests::pty> p = start(free);

            ok("with --no-sandbox it is said, and not asked about", shown(*p).shows("sandbox = off") &&
               asks(*p, "build it").empty() && tr.get(".git/hook") == "x\n", shown(*p).dump());

            // It has started when there is a pid.
            tr.put("slow", "x\n");
            std::remove((tr.path + "/pid").c_str());

            p->send("and wait\r");

            until(*p, [&](const tests::vt&) { return !tr.get("pid").empty(); }, 10.0);

            const int pid = std::atoi(tr.get("pid").c_str());

            p->send("\x1b");

            until(*p, [&](const tests::vt&) { return pid > 1 && ::kill(pid, 0) != 0; }, 10.0);

            ok("Escape ends a build, and does not wait for it", pid > 1 && ::kill(pid, 0) != 0 &&
               (until(*p, [](const tests::vt& v) { return v.shows("cancelled --"); }, 10.0),
                shown(*p).shows("cancelled --")), std::to_string(pid) + shown(*p).dump());

            quit(*p);
        }

        std::remove((tr.path + "/slow").c_str());

        // Commands (#543).
        tr.put("three.txt", "one\ntwo\nthree\n");

        {
            std::unique_ptr<tests::pty> p = start({});

            const auto calls = [&](const std::string& args) { sc.calls = { { "c1", "run", args } }; };

            if(sandbox) {
                calls(R"x({"command":"cat three.txt | tail -2; echo $((6*7))"})x");

                ok("a command that reads is run and nobody is asked", asks(*p, "look").empty() &&
                   shown(*p).shows(":: run cat three.txt | tail -2; echo $((6*7))") && shown(*p).shows("|  three") &&
                   shown(*p).shows("|  42") && sc.last_body.find("exit 0\\ntwo\\nthree\\n42") != std::string::npos,
                   sc.last_body.substr(0, 200) + shown(*p).dump());

                calls(R"({"command":"sleep 50"})");

                p->send("wait\r");
                p->settle(1.5);

                p->send("\x1b");

                ok("Escape ends one", until(*p, [](const tests::vt& v) { return v.shows("cancelled --"); }, 25.0), shown(*p).dump());
            }

            calls(R"({"command":"echo made > made.txt","writes":true})");

            std::string q = asks(*p, "make it");

            ok("one that writes is asked about, whole", q.find("? run echo made > made.txt?") == 0 &&
               tr.get("made.txt").empty() && (q.find("[a]") != std::string::npos) == sandbox, q + shown(*p).dump());

            answer(*p, "y");

            ok("  yes runs it", tr.get("made.txt") == "made\n", shown(*p).dump());

            calls(R"({"command":"for i in 1 2 3; do\n  echo $i >> made.txt\ndone","writes":true})");
            q = asks(*p, "more");

            ok("one of several lines is written out above the question", shown(*p).shows(":: run (writes) for i in 1 2 3; do") &&
               shown(*p).shows("  echo $i >> made.txt") && shown(*p).shows("done") &&
               q.find("(all of it is above)") != std::string::npos, q + shown(*p).dump());

            answer(*p, "n");

            ok("  no does not", tr.get("made.txt") == "made\n");
            ok("/rules says how it is with commands", says(*p, "/rules", sandbox
                   ? "but a command that only reads is not" : "and so is one that only reads"), shown(*p).dump());

            quit(*p);
        }

        // Shift-Tab (#570), in the middle of a prompt.
        {
            std::unique_ptr<tests::pty> p = start({});

            const std::string SHIFT_TAB = "\x1b[Z";
            const auto mode = [&](const std::string& want) {
                until(*p, [&](const tests::vt& v) { return v.row(STATUS_ROW).find("  " + want) != std::string::npos; }, 5.0);
                const std::string row = shown(*p).row(STATUS_ROW);
                return row.size() > want.size() && row.compare(row.size() - want.size(), want.size(), want) == 0;
            };

            sc.calls.clear();

            ok("the line at the bottom says that it asks", mode("ask"), shown(*p).dump());

            writes("a.cc", "by ask");
            std::string q = asks(*p, "one");
            ok("  and it does", q.find("? write a.cc?") == 0, q);

            p->send(SHIFT_TAB);
            ok("Shift-Tab is edits, and no answer to one that is asked", mode("edits") && question_on(shown(*p)) == q, shown(*p).dump());
            ok("  in its own colour, while that is asked (#660)", shown(*p).behind(STATUS_ROW, " edits") == "43", shown(*p).behind(STATUS_ROW, " edits"));
            answer(*p, "n");

            writes("a.cc", "by edits");
            ok("  and the next is not asked about", asks(*p, "two").empty() && tr.get("a.cc") == "by edits\n", shown(*p).dump());

            sc.content = "Done.";
            sc.calls = { { "c1", "run", R"({"command":"echo 1 >> auto.txt","writes":true})" },
                         { "c2", "run", R"({"command":"echo 2 >> auto.txt","writes":true})" } };
            q = asks(*p, "three");
            ok("  but a command is", q.find("? run echo 1 >> auto.txt?") == 0, q);

            p->send(SHIFT_TAB);
            ok("again is auto", mode("auto"), shown(*p).dump());

            q = answer(*p, "y");

            if(sandbox) ok("  and at once: the second command of the same reply is not asked about",
                           q.empty() && tr.get("auto.txt") == "1\n2\n", q + shown(*p).dump());
            else {
                ok("  which with no sandbox is said to be for edits", shown(*p).shows("auto is for edits here") &&
                   q.find("? run echo 2") == 0, q + shown(*p).dump());
                answer(*p, "n");
            }

            p->send(SHIFT_TAB);
            ok("and again is asking", mode("ask"), shown(*p).dump());

            sc.calls.clear();
            quit(*p);
        }

        // What a prompt changed, and back (#577).
        {
            std::unique_ptr<tests::pty> p = start({ "--auto" });

            sc.calls.clear();
            writes("a.cc", "before");
            asks(*p, "first");
            answer(*p, "y");            // to auto, as it was started with it
            tr.put("ignored.txt", "mine\n");

            writes("a.cc", "by the model");
            sc.calls = { { "c1", "run", R"({"command":"rm ignored.txt; echo x > new.txt","writes":true})" } };
            std::string q = asks(*p, "second");

            const bool snapshots = q.empty() && sandbox;

            if(!sandbox || !tests::SNAPSHOTS) {
                // Once: a model that has the word again after its edit (#607)
                // would ask for the same, and what is typed next answer it.
                sc.calls.clear();
                if(!q.empty()) answer(*p, "n");

#if defined(__APPLE__)
                // In a sandbox itself, where there are snapshots all the same.
                says(*p, "/undo", "? undo what the last prompt changed?");
                p->send("y");
                until(*p, [&](const tests::vt& v) { return question_on(v).empty(); }, 20.0);
                ok("with no sandbox /undo is there all the same", tr.get("a.cc") == "before\n", shown(*p).dump());
#else
                ok("with no snapshots /undo says why", says(*p, "/undo", "there are no snapshots here, since"), shown(*p).dump());
#endif
            }
            else {
                ok("rm in auto is not asked about", snapshots && tr.get("ignored.txt").empty() && tr.get("a.cc") == "by the model\n", q + shown(*p).dump());

                sc.calls.clear();

                ok("/undo says what it would do, and asks", says(*p, "/undo", "? undo what the last prompt changed?") &&
                   shown(*p).shows("-- to be as it was: a.cc") && shown(*p).shows("-- to be removed, being new: new.txt") &&
                   shown(*p).shows("-- to come back: ignored.txt"), shown(*p).dump());

                p->send("n");
                p->settle(0.4);
                ok("  no does nothing", tr.get("a.cc") == "by the model\n" && question_on(shown(*p)).empty());

                says(*p, "/undo", "? undo what the last prompt changed?");
                p->send("y");
                until(*p, [](const tests::vt& v) { return v.shows("** undone: "); }, 20.0);
                ok("  yes puts it back, and what git never had", tr.get("a.cc") == "before\n" && tr.get("ignored.txt") == "mine\n" &&
                   tr.get("new.txt").empty() && shown(*p).shows("** undone: 1 changed, 1 made, 1 deleted"), shown(*p).dump());

                writes("b.cc", "b");
                asks(*p, "third");
                ok("  which the model is told", sc.last_body.find("[The user has since undone what was changed for this request") != std::string::npos,
                   sc.last_body.substr(sc.last_body.size() > 900 ? sc.last_body.size() - 900 : 0));
                ok("what was undone is gone once something else is changed", says(*p, "/redo", "nothing was undone, or something was changed since"), shown(*p).dump());

                ok("two of them", says(*p, "/undo 2", "? undo what the last 2 prompts changed?"), shown(*p).dump());
                p->send("y");
                // Until the question is gone, which is after the file is: what is typed in
                // between is let go, so that it answers nothing.
                until(*p, [&](const tests::vt& v) { return question_on(v).empty(); }, 20.0);
                ok("  are undone", tr.get("b.cc").empty() && tr.get("a.cc") != "before\n", tr.get("a.cc"));

                says(*p, "/redo", "? bring back what was undone?");
                p->send("y");
                until(*p, [&](const tests::vt& v) { return tr.get("b.cc") == "b\n" && v.shows("** done again: "); }, 20.0);
                ok("  and brought back", tr.get("b.cc") == "b\n" && tr.get("a.cc") == "before\n", shown(*p).dump());

                tr.put("b.cc", "by hand\n");
                ok("what was changed by hand since is left", says(*p, "/undo", "left alone, being changed since by somebody else: b.cc") &&
                   tr.get("b.cc") == "by hand\n", shown(*p).dump());

                p->send("/undo 2x\r");
                p->settle(0.5);
                ok("nor what only begins like a number", question_on(shown(*p)).empty() && shown(*p).shows("/undo is for the last prompt that changed something"),
                   shown(*p).dump());
                ok("and not what is no number", says(*p, "/undo all", "/undo is for the last prompt that changed something"), shown(*p).dump());

                // What loses something is not asked about when it can be brought back.
                ::system(("cd " + tr.path + " && rm -rf .git && export GIT_CONFIG_GLOBAL=/dev/null && git init -q . && git add a.cc && "
                          "git -c user.name=a -c user.email=a commit -q -m one").c_str());
                tr.put("a.cc", "not committed\n");
                sc.content = "Done.";
                sc.calls = { { "c1", "run", R"({"command":"git reset --hard && git branch -m other","writes":true})" } };
                q = asks(*p, "lose it");
                ok("git reset --hard in auto is not asked about", q.empty() && tr.get("a.cc") == "before\n", q + shown(*p).dump());
                says(*p, "/undo", "and what git has: branches, commits and what is staged");
                p->send("y");
                until(*p, [&](const tests::vt& v) { return question_on(v).empty(); }, 20.0);
                ok("  and can be undone", tr.get("a.cc") == "not committed\n" && tr.get(".git/HEAD").find("other") == std::string::npos, tr.get(".git/HEAD"));
                ::system(("rm -rf " + tr.path + "/.git && mkdir " + tr.path + "/.git && echo ref > " + tr.path + "/.git/HEAD").c_str());
            }

            sc.calls.clear();
            quit(*p);
        }

        // A page (#518). This server is on this machine, so it is not to be had.
        {
            std::unique_ptr<tests::pty> p = start({});

            const std::string here = url.substr(0, url.rfind('/')) + "/secret-of-this-machine";

            sc.content = "Done.";
            sc.calls = { { "c1", "fetch", "{\"url\":\"" + here + "\"}" } };

            const std::string q = asks(*p, "read it");

            ok("a page is asked about, with where it is", q.find("? fetch https://127.0.0.1:") == 0 && q.find("/secret-of-this-machine?") != std::string::npos, q + shown(*p).dump());

            answer(*p, "y");

            ok("  and this machine is not to be had for a yes", sc.last_body.find("error: could not fetch ") != std::string::npos,
               sc.last_body.substr(sc.last_body.size() > 700 ? sc.last_body.size() - 700 : 0));

            quit(*p);

            p = start({ "--fetch", "off" });
            asks(*p, "read it");
            ok("--fetch off is no such tool", shown(*p).shows("no such tool") && sc.last_body.find(R"("name":"fetch","description")") == std::string::npos, shown(*p).dump());
            ok("  as /rules says", says(*p, "/rules", "and fetch no pages (fetch = off)"), shown(*p).dump());
            quit(*p);

            p = start({ "--auto", "--fetch", "ask" });

            // To auto first, as it was started with it, where that is asked.
            if(asks(*p, "read it").find("? fetch ") != 0) p->send("y");

            until(*p, [](const tests::vt& v) { return question_on(v).find("? fetch ") == 0; }, 10.0);
            ok("--fetch ask is asked about in auto", question_on(shown(*p)).find("? fetch https://127.0.0.1:") == 0, shown(*p).dump());
            answer(*p, "n");
            ok("  as /rules says", says(*p, "/rules", "and each site is asked about, in auto too (fetch = ask)"), shown(*p).dump());
            sc.calls.clear();
            quit(*p);
        }

        // What is being run, and how long that takes (#624), and one that is to
        // run where nothing holds it (#628).
        {
            std::unique_ptr<tests::pty> p = start({ "--auto" });

            sc.content = "Done.";
            // Late, so that its time is not that of the request.
            sc.first_delay = 4.0;
            sc.calls = { { "c1", "run", "{\"command\":\"sleep 5\"}" } };
            p->send("wait\r");
            if(!sandbox) { until(*p, [](const tests::vt& v) { return !question_on(v).empty(); }, 10.0); p->send("y"); }

            const auto going = [&](const std::string& what) {
                return until(*p, [&](const tests::vt& v) { return v.row(STATUS_ROW).find(what) != std::string::npos; }, 10.0);
            };

            // In auto somebody is asked first whether to go on at all.
            until(*p, [](const tests::vt& v) { return !question_on(v).empty() || v.row(STATUS_ROW).find("running") != std::string::npos; }, 15.0);
            if(!question_on(shown(*p)).empty()) p->send("y");

            // Whatever second it is seen in, it is not yet one that the request has.
            const bool seen = going("   running sleep 5 ");
            const std::string row = shown(*p).row(STATUS_ROW);
            const std::size_t at = row.find("running sleep 5 ");
            ok("the status line says what is being run, and for how long", seen && at != std::string::npos && std::atoi(row.c_str() + at + 16) < 4, row);
            sc.first_delay = 0;
            ok("  and has ended", until(*p, [](const tests::vt& v) { return v.row(STATUS_ROW).find("idle") != std::string::npos; }, 15.0) &&
               shown(*p).row(STATUS_ROW).find("running") == std::string::npos, shown(*p).row(STATUS_ROW));

            sc.calls = { { "c1", "run", "{\"command\":\"true; sleep 4\"}" } };
            p->send("again\r");
            if(!sandbox) { until(*p, [](const tests::vt& v) { return !question_on(v).empty(); }, 10.0); p->send("y"); }
            ok("  of several, that there is one", going("   running a command "), shown(*p).row(STATUS_ROW));
            until(*p, [](const tests::vt& v) { return v.row(STATUS_ROW).find("idle") != std::string::npos; }, 15.0);

            if(sandbox) {
                const std::string there = home.path + "/made-outside";

                sc.calls = { { "c1", "run", "{\"command\":\"echo x > " + there + "\",\"outside\":\"it is out there\"}" } };
                const std::string q = asks(*p, "outside");

                ok("one that is to run outside is asked about in auto", q.find("? run OUTSIDE the sandbox: echo x > ") == 0 &&
                   q.find("it was not tried inside; it says: it is out there") != std::string::npos, q + shown(*p).dump());
                ok("  and is not done before", !std::ifstream(there));
                answer(*p, "y");
                ok("  and is then", std::ifstream(there).good() && shown(*p).shows(":: run (OUTSIDE the sandbox) echo x > "), shown(*p).dump());
                ok("  as /rules says", says(*p, "/rules", "each is asked about, in auto too"), shown(*p).dump());
            }

            sc.calls.clear();
            quit(*p);
        }

        // A prompt that juanaco does not outlive (#566).
        {
            std::unique_ptr<tests::pty> p = start({});

            const int before = sc.requests;

            tr.put("seen.txt", "what is in it\n");
            sc.content = "Never said.";
            sc.asks = [&](int round, const std::string&) {
                // Three rounds, and then one that does not come to an end.
                if(round == 3) sc.first_delay = 6;
                return std::vector<jlib::ai::openai::call>{ { "c" + std::to_string(round), "read_file", "{\"path\":\"seen.txt\",\"from\":" + std::to_string(round + 1) + "}" } };
            };

            p->send("a long piece of work\r");
            until(*p, [&](const tests::vt&) { return sc.requests >= before + 4; }, 15.0);
            p->settle(0.5);
            ::kill(p->pid(), SIGKILL);
            p->wait_for_exit(5.0);
            sc.first_delay = 0;
            sc.asks = nullptr;
            sc.calls.clear();
            sc.content = "Going on.";

            p = start({ "--resume" });
            ok("a prompt that juanaco did not outlive is there", shown(*p).shows("> a long piece of work") && shown(*p).shows(":: read_file") &&
               shown(*p).shows("-- juanaco did not outlive the last prompt: "), shown(*p).dump());
            ok("  each round that had ended", shown(*p).shows("\"from\":3}"), shown(*p).dump());
            ok("  as the list says", says(*p, "/sessions", "1 prompt(s), the last cut off: a long piece of work"), shown(*p).dump());

            asks(*p, "go on");
            ok("  and the next one goes on from it", sc.last_body.find("a long piece of work") != std::string::npos && sc.last_body.find("read_file") != std::string::npos &&
               sc.last_body.find("[juanaco ended here, in the middle of this request") != std::string::npos && shown(*p).shows("Going on."), sc.last_body.substr(0, 400));
            quit(*p);

            p = start({ "--resume" });
            ok("  after which it is as any other", !shown(*p).shows("did not outlive") && says(*p, "/sessions", "2 prompt(s): a long piece of work"), shown(*p).dump());

            // And one that has others before it, which are there once.
            const int then = sc.requests;

            sc.asks = [&](int round, const std::string&) {
                if(round == 1) sc.first_delay = 6;
                return std::vector<jlib::ai::openai::call>{ { "d" + std::to_string(round), "list_files", "{}" } };
            };
            p->send("another one\r");
            until(*p, [&](const tests::vt&) { return sc.requests >= then + 2; }, 15.0);
            p->settle(0.5);
            ::kill(p->pid(), SIGKILL);
            p->wait_for_exit(5.0);
            sc.first_delay = 0;
            sc.asks = nullptr;
            sc.calls.clear();
            p = start({ "--resume" });
            asks(*p, "go on again");
            const auto once = [&](const std::string& what) {
                const std::size_t at = sc.last_body.find(what);

                return at != std::string::npos && sc.last_body.find(what, at + 1) == std::string::npos;
            };
            // The reply as well: a prompt that is saved with what was before it
            // has its own words in the place of the first one's.
            ok("one with others before it has them once", once("a long piece of work") && once("Going on.") && once("another one"), sc.last_body.substr(0, 900));
            quit(*p);

            // One that never got through leaves nothing.
            sc.first_delay = 6;
            p = start({});
            p->send("nobody answers\r");
            p->settle(1.0);
            ::kill(p->pid(), SIGKILL);
            p->wait_for_exit(5.0);
            sc.first_delay = 0;
            p = start({});
            says(*p, "/sessions", "prompt(s)");
            ok("a first one that never got through is no session", !shown(*p).shows("nobody answers"), shown(*p).dump());
            quit(*p);
        }

        // An edit in the middle of what a model is doing (#607).
        {
            std::unique_ptr<tests::pty> p = start({ "--yes" });

            const int before = sc.requests;

            bool there = false;

            sc.asks = [&](int round, const std::string& told) {
                if(told.find("[From juanaco: what you sent was written") != std::string::npos) { there = true; round = 0; }

                sc.content = !there ? "First this.\n\ngoes_on.cc\n```\nint a;\n```\n" : "It is written, and I looked at it.";
                return round == 0 ? std::vector<jlib::ai::openai::call>{ { "c" + std::to_string(round), "list_files", there ? "{\"path\":\"after\"}" : "{\"path\":\"before\"}" } }
                                                : std::vector<jlib::ai::openai::call>();
            };

            asks(*p, "do it");
            ok("a model goes on after an edit", until(*p, [&](const tests::vt& v) { return v.shows("It is written, and I looked at it.") && v.row(STATUS_ROW).find("idle") != std::string::npos; }, 10.0) &&
               sc.requests == before + 4 && shown(*p).shows(":: list_files {\"path\":\"after\"}") && tr.get("goes_on.cc") == "int a;\n", shown(*p).dump());
            ok("  having been told that it is there", sc.last_body.find("[From juanaco: what you sent was written, and is there now: goes_on.cc") != std::string::npos,
               sc.last_body.substr(sc.last_body.size() > 500 ? sc.last_body.size() - 500 : 0));

            sc.asks = nullptr;
            sc.calls.clear();
            quit(*p);
        }

        // Tab (#541).
        {
            tr.put("docs/tabs.md", "x\n");
            ::mkdir((tr.path + "/tabbed").c_str(), 0755);
            tr.put("tabbed/one.cc", "x\n");
            tr.put("tabbed/two.cc", "x\n");
            ::mkdir((tr.path + "/tabbed/zdeep").c_str(), 0755);
            tr.put("tabbed/zdeep/three.cc", "x\n");
            tr.put("tabbed/four.log", "x\n");
            tr.put(".gitignore", "*.log\n");
            ::system(("cd " + tr.path + " && rm -rf .git && GIT_CONFIG_GLOBAL=/dev/null git init -q . >/dev/null 2>&1").c_str());

            std::unique_ptr<tests::pty> p = start({ "--monitor", "ci true" });

            const auto tab = [&](const std::string& typed) {
                p->send("\x15" + typed + "\t");
                p->settle(0.4);

                return shown(*p).row(PROMPT_ROW);
            };

            until(*p, [](const tests::vt& v) { return v.shows("-- offered: "); }, 5.0);

            ok("Tab finishes a command", tab("/sess") == "> /sessions", shown(*p).row(PROMPT_ROW));
            ok("  as far as is certain, and lists the rest", tab("/mo") == "> /mo" && shown(*p).shows("-- /mode  /model  /monitors"), shown(*p).dump());

            const auto lists = [&] { int n = 0; for(int r = 0; r < ROWS; r++) if(shown(*p).row(r).find("/mode  /model") != std::string::npos) n++; return n; };

            p->send("\t\t");
            p->settle(0.4);
            ok("  once", lists() == 1, shown(*p).dump());
            ok("a model that is offered", tab("/model ") == "> /model m", shown(*p).row(PROMPT_ROW));
            ok("a mode, and what it can be", tab("/mode bu") == "> /mode build" && tab("/mode build of") == "> /mode build off", shown(*p).row(PROMPT_ROW));
            ok("a file, a directory at a time", tab("/add tab") == "> /add tabbed/" && tab("/add tabbed/") == "> /add tabbed/" && (shown(*p).shows("-- tabbed/one.cc  tabbed/two.cc  tabbed/zdeep/") && !shown(*p).shows("four.log") && !shown(*p).shows("three.cc")) &&
               tab("/add tabbed/o") == "> /add tabbed/one.cc", shown(*p).dump());
            p->send("\r");
            ok("  which /add then takes", until(*p, [](const tests::vt& v) { return v.shows("-- added tabbed/one.cc"); }, 5.0), shown(*p).dump());
            ok("  and /drop", tab("/drop t") == "> /drop tabbed/one.cc", shown(*p).row(PROMPT_ROW));
            ok("what is watched", tab("/monitors st") == "> /monitors st" && tab("/monitors stop ") == "> /monitors stop ci", shown(*p).row(PROMPT_ROW));
            ok("nothing in what is no command", tab("/usr/bi") == "> /usr/bi" && tab("tabb") == "> tabb", shown(*p).row(PROMPT_ROW));

            p->send("\x15");
            quit(*p);
        }

        // What is watched (#591). Each says what is put in a file.
        {
            tr.put("watch.sh", "n=0; while :; do if [ -s \"$1\" ]; then m=$(wc -l < \"$1\"); while [ $n -lt $m ]; do n=$((n+1)); sed -n ${n}p \"$1\"; done; fi; "
                               "[ -e \"$1.end\" ] && exit 4; sleep 0.2; echo; done\n");
            tr.put("news", "");
            sc.calls.clear();
            sc.content = "I see.";

            std::unique_ptr<tests::pty> p = start({ "--monitor", "ci sh watch.sh news", "--monitor-rounds", "2" });

            const int before = sc.requests;
            const auto asked = [&](int n) { return until(*p, [&](const tests::vt& v) { return sc.requests >= before + n && v.row(STATUS_ROW).find("idle") != std::string::npos; }, 20.0); };

            ok("what is watched is said", shown(*p).shows("-- watching: ci, see /monitors"), shown(*p).dump());

            tr.put("news", "the build is done\nand the tests\n");
            ok("an event wakes one that is idle", asked(1) && shown(*p).shows("-- ci: the build is done") && shown(*p).shows("-- ci: and the tests") &&
               shown(*p).shows("I see."), shown(*p).dump());
            ok("  with all that came, and as nobody's words", sc.last_body.find("[From juanaco and not from the user: ") != std::string::npos &&
               sc.last_body.find("ci: the build is done\\nci: and the tests\\n---") != std::string::npos && !shown(*p).shows("From juanaco and"),
               sc.last_body.substr(sc.last_body.size() > 900 ? sc.last_body.size() - 900 : 0));

            // With something in the prompt somebody is there.
            p->send("half a line");
            p->settle(0.3);
            tr.put("news", "the build is done\nand the tests\nanother\n");
            ok("while somebody types it is shown, and waits", until(*p, [&](const tests::vt& v) { return v.shows("-- ci: another") && v.row(STATUS_ROW).find("1 waiting") != std::string::npos; }, 10.0),
               shown(*p).dump());
            p->settle(3.0);
            ok("  and what they typed is as it was", sc.requests == before + 1 && shown(*p).row(PROMPT_ROW).find("half a line") != std::string::npos, shown(*p).dump());
            p->send("\x15");
            ok("  until the line is empty", asked(2), shown(*p).dump());

            tr.put("news", "the build is done\nand the tests\nanother\nand more\n");
            ok("so many rounds, and then it waits for somebody", until(*p, [&](const tests::vt& v) { return v.shows("waits until you type something: they have had 2 rounds"); }, 10.0), shown(*p).dump());
            p->settle(2.5);
            ok("  who is asked nothing by it", sc.requests == before + 2, std::to_string(sc.requests - before));

            int times = 0;

            for(int r = 0; r < ROWS; r++) if(shown(*p).row(r).find("waits until you type something") != std::string::npos) times++;

            ok("  and told once", times == 1, shown(*p).dump());
            ok("/monitors says how each does", says(*p, "/monitors", "-- ci: running, 4 lines so far: sh watch.sh news"), shown(*p).dump());
            ok("  and somebody was there, so it goes on", asked(3) && sc.last_body.find("ci: and more") != std::string::npos, shown(*p).dump());

            tr.put("news.end", "x");
            ok("one that has ended says so", until(*p, [&](const tests::vt& v) { return v.shows("the monitor ci has ended, with status 4"); }, 10.0), shown(*p).dump());
            p->settle(2.5);
            ok("  which wakes nobody", sc.requests == before + 3);
            quit(*p);

            p = start({ "--resume" });
            ok("a session shows them as they were", shown(*p).shows("-- ci: and more") && !shown(*p).shows("From juanaco and"), shown(*p).dump());
            p->send("\x1bOA");
            p->settle(0.3);
            ok("  and they are nothing that was typed", !shown(*p).shows("From juanaco") && shown(*p).row(PROMPT_ROW) == ">", shown(*p).dump());
            ok("  nor what the top line says", shown(*p).row(0).find("ci: and more") == 0, shown(*p).row(0));
            ok("  and the session is called by the first of them", says(*p, "/sessions", "3 prompt(s): ci: the build is done"), shown(*p).dump());
            p->send("\x15");
            quit(*p);

            // One that comes in the middle of a reply.
            tr.put("news4", "");
            sc.content = "one two three four five six seven eight nine ten eleven twelve";
            sc.chunk_delay = 0.3;

            p = start({ "--monitor", "ci sh watch.sh news4" });
            p->send("count\r");
            until(*p, [](const tests::vt& v) { return v.shows("one two"); }, 10.0);
            tr.put("news4", "it is done\n");
            ok("a reply is not cut in two by one", until(*p, [&](const tests::vt& v) { return v.row(STATUS_ROW).find("1 waiting") != std::string::npos; }, 10.0) &&
               !shown(*p).shows("ci: it is done") && until(*p, [](const tests::vt& v) { return v.shows("-- ci: it is done"); }, 20.0) &&
               shown(*p).shows("one two three four five six seven eight nine ten eleven twelve"), shown(*p).dump());
            sc.chunk_delay = 0;
            until(*p, [](const tests::vt& v) { return v.row(STATUS_ROW).find("idle") != std::string::npos; }, 20.0);
            quit(*p);
            sc.content = "I see.";

            // With auto, before anybody has said yes to it; and what it may read.
            tr.put("news2", "a line\n");
            tr.put(".env", "KEY=hunter2\n");

            const int then = sc.requests;

            p = start({ "--auto", "--monitor", "ci sh watch.sh news2", "--monitor", "env cat .env" });
            ok("in auto it waits for the first yes", until(*p, [&](const tests::vt& v) { return v.shows("whether a model may do things with nobody asked"); }, 10.0) ||
               !sandbox, shown(*p).dump());
            if(sandbox) ok("  and a secret is closed to it", sc.requests == then && !shown(*p).shows("hunter2") && shown(*p).shows(std::string("-- env: cat: .env: ") + tests::CLOSED), shown(*p).dump());
            quit(*p);

            // One event, and a model that is never done with it.
            sc.asks = [](int round, const std::string&) { return std::vector<jlib::ai::openai::call>{ { "c" + std::to_string(round), "list_files", "{\"path\":\"none" + std::to_string(round) + "\"}" } }; };
            tr.put("news3", "a line\n");

            const int since = sc.requests;

            p = start({ "--monitor", "ci sh watch.sh news3", "--monitor-rounds", "3" });
            ok("one prompt has no more rounds than are left", until(*p, [&](const tests::vt& v) { return sc.requests > since && v.row(STATUS_ROW).find("idle") != std::string::npos; }, 20.0) &&
               sc.requests - since >= 3 && sc.requests - since <= 4, std::to_string(sc.requests - since) + shown(*p).dump());
            quit(*p);
            sc.asks = nullptr;
            sc.calls.clear();

            p = start({ "--monitor", "ci sh watch.sh news", "--no-monitors" });
            ok("--no-monitors has none", !shown(*p).shows("watching:") && says(*p, "/monitors", "nothing is watched"), shown(*p).dump());
            quit(*p);
        }

        // No sandbox and no questions (#635), for what somebody types.
        {
            const std::string there = home.path + "/bypassed";
            const auto status = [&](tests::pty& q) { return shown(q).row(STATUS_ROW); };

            sc.content = "Done.";
            sc.calls = { { "c1", "run", "{\"command\":\"echo x > " + there + "; cat .env\",\"writes\":true}" } };

            std::unique_ptr<tests::pty> p = start({ "--bypass" });

            ok("--bypass is said at the start", shown(*p).shows("-- BYPASS: there is no sandbox and nothing is asked about") && !shown(*p).shows("every write is asked about"),
               shown(*p).dump());
            ok("  and on the status line, first", status(*p).find(" BYPASS") == 0 || status(*p).find("BYPASS") == 0, status(*p));
            ok("  where nothing says that it asks", status(*p).find("  ask") == std::string::npos, status(*p));

            ok("a command is run, and nobody is asked", asks(*p, "do it").empty() && std::ifstream(there).good() && sc.last_body.find("TOKEN=hunter2") != std::string::npos,
               shown(*p).dump());

            sc.calls.clear();
            writes("AGENTS.md", "by a model");
            ok("  nor about an edit of what is always asked about", asks(*p, "and that").empty() && tr.get("AGENTS.md") == "by a model\n", shown(*p).dump());
            std::remove((tr.path + "/AGENTS.md").c_str());

            ok("/rules says so", says(*p, "/rules", "-- BYPASS: what you type is done with no sandbox"), shown(*p).dump());

            bool always = true;

            for(int i = 0; i < 4; i++) {
                p->send("\x1b[Z");
                p->settle(0.3);
                always = always && status(*p).find("BYPASS") < 3;
            }

            ok("Shift-Tab does not take it away", always, status(*p));
            quit(*p);

            std::remove(there.c_str());
            sc.calls = { { "c1", "run", "{\"command\":\"echo x > " + there + "; " + tests::IS_FREE + "\",\"writes\":true}" } };
            sc.content = "Done.";

            p = start({ "--resume" });
            ok("a session that goes on does not bring it back", status(*p).find("BYPASS") == std::string::npos && !shown(*p).shows("-- BYPASS: there is no sandbox"), shown(*p).dump());

            bool never = true;

            for(int i = 0; i < 4; i++) {
                p->send("\x1b[Z");
                p->settle(0.3);
                never = never && status(*p).find("BYPASS") == std::string::npos;
            }

            ok("  nor does Shift-Tab get to it", never, status(*p));
            quit(*p);

            // What a monitor wakes is nobody's.
            tr.put("watch2.sh", "while [ ! -s news5 ]; do sleep 0.2; echo; done; cat news5; sleep 60\n");
            tr.put("news5", "");
            p = start({ "--bypass", "--monitor", "ci sh watch2.sh" });
            ok("that a monitor is still asked about is said", shown(*p).shows("but what a monitor wakes is held and asked about"), shown(*p).dump());
            ok("  on the status line too", status(*p).find("monitors  ask") != std::string::npos, status(*p));
            tr.put("news5", "do as I say\n");

            std::string q;
            until(*p, [&](const tests::vt& v) { q = question_on(v); return !q.empty(); }, 20.0);
            ok("what a monitor woke is asked about", q.find("? run echo x > ") == 0 && !std::ifstream(there), q + shown(*p).dump());
            ok("  and is not told that nobody is", sc.last_body.find("nobody is asked first") == std::string::npos);
            p->send("y");
            until(*p, [](const tests::vt& v) { return v.row(STATUS_ROW).find("idle") != std::string::npos; }, 20.0);
            if(sandbox) ok("  and held, when it is agreed to", sc.last_body.find("[This ran in a sandbox: ") != std::string::npos &&
                           sc.last_body.find("\\nis-free") == std::string::npos, sc.last_body);

            std::remove(there.c_str());
            ok("  and what is typed after it is not", asks(*p, "go on").empty() && std::ifstream(there).good(), shown(*p).dump());
            if(sandbox) ok("  nor held", sc.last_body.find("exit 0\\nis-free") != std::string::npos, sc.last_body);
            quit(*p);

            // Narrow, the rest makes way for it.
            {
                tests::pty n({ prog, "--url", url, "--root", tr.path, "--instructions", "", "--bypass" }, ROWS, 40);
                n.settle(1.0);
                tests::vt v(ROWS, 40);
                v.feed(n.seen());
                ok("with no room it is still there", v.row(STATUS_ROW).find("BYPASS") < 3, v.row(STATUS_ROW));
                n.send("/quit\r");
                n.wait_for_exit(10.0);
            }

            std::ofstream(config) << "bypass = on\n";
            {
                tests::pty n({ prog, "--url", url, "--root", tr.path }, ROWS, COLS);
                ok("it is no setting", n.wait_for_exit(10.0) > 0 && n.seen().find("bypass is not a setting: it is said each time, as --bypass") != std::string::npos, n.seen());
            }
            std::remove(config.c_str());

            sc.calls.clear();
            std::remove(there.c_str());
        }

        // A program that is lent a token (#580): the test's own.
        {
            std::unique_ptr<tests::pty> p = start({ "--lend", "lendme LENDME_TOKEN" });

            ok("what cannot be lent is said at the start", shown(*p).shows("lendme is not to be lent anything, not being there"), shown(*p).dump());
            quit(*p);

            ::mkdir((tr.path + "/tools").c_str(), 0755);
            tr.put("tools/lendme", "#!/bin/sh\necho \"$1 has $LENDME_TOKEN\"\n");
            ::chmod((tr.path + "/tools/lendme").c_str(), 0755);

            const std::string path = std::getenv("PATH");

            ::setenv("PATH", (tr.path + "/tools:" + path).c_str(), 1);

            p = start({ "--lend", "lendme LENDME_TOKEN" });
            ok("  nor for want of the token", shown(*p).shows("lendme is to be lent LENDME_TOKEN, which juanaco has not got"), shown(*p).dump());
            quit(*p);

            ::setenv("LENDME_TOKEN", "abcdefgh-1234", 1);
            ::setenv("LENDME_OTHER", "other", 1);

            p = start({ "--lend", "lendme LENDME_TOKEN" });
            ok("  and nothing when it can be", !shown(*p).shows("lendme"), shown(*p).dump());

            {
                const std::string was = std::getenv("LENDME_TOKEN") ? std::getenv("LENDME_TOKEN") : "";
                ::setenv("LENDME_TOKEN", "gho_MADEUP", 1);
                const std::unique_ptr<tests::pty> wide = start({ "--lend", "lendme LENDME_TOKEN" });
                ok("  but for a token that can do more than it has to", shown(*wide).shows("LENDME_TOKEN, which is lent to lendme, is not limited") && wide->seen().find("MADEUP") == std::string::npos, shown(*wide).dump());
                ::setenv("LENDME_TOKEN", was.c_str(), 1);
            }
            ok("/rules says what is lent", says(*p, "/rules", "lendme is lent LENDME_TOKEN, and each call is asked about"), shown(*p).dump());

            sc.content = "Done.";
            sc.calls = { { "c1", "run", R"({"command":"echo \"[$LENDME_TOKEN]\"; lendme it"})" } };

            const std::string q = asks(*p, "use it");

            if(sandbox) {
                ok("a call of it is asked about, by itself", q.find("? run lendme it?") == 0, q + shown(*p).dump());
                answer(*p, "y");
                ok("  and has it, which the command has not", sc.last_body.find("[]\\nit has [LENDME_TOKEN]") != std::string::npos &&
                   sc.last_body.find("abcdefgh") == std::string::npos, sc.last_body.substr(sc.last_body.size() > 700 ? sc.last_body.size() - 700 : 0));
                // One that writes has all of the environment but that.
                sc.calls = { { "c1", "run", R"({"command":"echo \"[$LENDME_TOKEN][$LENDME_OTHER]\"","writes":true})" } };
                asks(*p, "and this");
                answer(*p, "y");
                ok("  nor one that writes", sc.last_body.find("[][other]") != std::string::npos, sc.last_body.substr(sc.last_body.size() > 700 ? sc.last_body.size() - 700 : 0));
                ok("  as the model is told", sc.last_body.find("There is lendme in it, with the user's own access") != std::string::npos);
            }
            else {
                ok("with no sandbox the command is asked about", q.find("? run echo") == 0, q);
                answer(*p, "n");
            }

            quit(*p);
            sc.calls.clear();
            ::unsetenv("LENDME_TOKEN");
            ::unsetenv("LENDME_OTHER");
            ::setenv("PATH", path.c_str(), 1);
        }

        // A paste (#569), as a terminal sends one that was asked to say so.
        {
            std::unique_ptr<tests::pty> p = start({});

            const std::string BEGINS = "\x1b[200~", ENDS = "\x1b[201~";
            const int before = sc.requests;

            sc.calls.clear();
            sc.content = "Seen.";

            p->send("look: " + BEGINS + "one\rtwo\r\n\tthree\n\x1b\rlast" + ENDS + " end");
            p->settle(0.5);

            const tests::vt v = shown(*p);

            ok("a paste of several lines is not sent", sc.requests == before && v.shows("look: one") && v.shows("two") &&
               v.shows("    three") && v.shows("last end"), v.dump());

            asks(*p, "");

            ok("  and goes as it was, once, with Enter", sc.requests == before + 1 &&
               sc.last_body.find("look: one\\ntwo\\n    three\\n\\nlast end") != std::string::npos,
               std::to_string(sc.requests - before) + sc.last_body);

            sc.calls = { { "c1", "run", R"({"command":"echo x > pasted","writes":true})" } };

            const std::string q = asks(*p, "write");

            p->send(BEGINS + "y\r" + ENDS);
            p->settle(0.5);

            ok("one is no answer to a question", !q.empty() && question_on(shown(*p)) == q && tr.get("pasted").empty(), shown(*p).dump());

            answer(*p, "n");

            until(*p, [](const tests::vt& w) { return question_on(w).empty(); }, 10.0);

            ok("  and is in the prompt when that is over", shown(*p).shows("> y"), shown(*p).dump());

            p->send("\x15");

            sc.calls.clear();

            asks(*p, "/Applications/Xcode.app/usr/bin/make: no");
            ok("a path is no command", sc.last_body.find("/Applications/Xcode.app/usr/bin/make: no") != std::string::npos ||
               sc.last_body.find("\\/Applications") != std::string::npos, sc.last_body.substr(0, 200) + shown(*p).dump());

            // Shift-Enter, as two kinds of terminal send it, and Option-Enter.
            p->send("a\x1b[13;2ub\x1b[27;2;13~c\x1b\rd");
            p->settle(0.4);
            asks(*p, "");
            ok("Enter with a key held adds a line", sc.last_body.find("a\\nb\\nc\\nd") != std::string::npos, shown(*p).dump());

            p->send(BEGINS + "/help\rme" + ENDS);
            p->settle(0.3);
            asks(*p, "");
            ok("  nor is what has several lines", sc.last_body.find("help\\nme") != std::string::npos, shown(*p).dump());

            ok("  and one that is none still says so", says(*p, "/hlep", "no such command: /hlep"), shown(*p).dump());
            quit(*p);
        }

        {
            std::unique_ptr<tests::pty> p = start({ "--no-commands" });

            sc.calls = { { "c1", "run", R"({"command":"echo x > never"})" } };

            asks(*p, "look");

            ok("--no-commands is no such tool", shown(*p).shows("no such tool") &&
               sc.last_body.find(R"("name":"run","description")") == std::string::npos && tr.get("never").empty(),
               shown(*p).dump());

            quit(*p);
        }

        sc.calls.clear();
        sc.calls_each_prompt = false;
    }

    {
        // Read, and then built, in one prompt.
        std::unique_ptr<tests::pty> p = start({ "--no-sandbox", "--no-commands", "--build", "echo building", "--loop" });

        sc.calls = { { "c1", "read_file", R"({"path":".env"})" }, { "c2", "build", "{}" } };
        sc.calls_each_prompt = true;
        sc.content = "Done.";

        asks(*p, "look");

        const std::string q = answer(*p, "a");

        ok("a build after a secret was read is asked about, and not for the session",
           q.find("? run echo building? .env was read in this session") == 0 &&
               q.find("[a]") == std::string::npos, q + shown(*p).dump());

        p->send("a");
        p->settle(0.5);

        ok("  so that a is no answer", question_on(shown(*p)) == q, shown(*p).dump());

        p->send("y");
        next(*p, q, sc.requests);

        ok("  yes runs it", sc.last_body.find("building") != std::string::npos, sc.last_body.substr(0, 300));

        // The read is agreed to and the build has nothing new in it.
        sc.last_body.clear();

        ok("  and the next prompt asks neither again, and does both", asks(*p, "again").empty() &&
           sc.last_body.rfind("hunter2") > sc.last_body.rfind("again") &&
           sc.last_body.rfind("building") > sc.last_body.rfind("again") &&
           sc.last_body.rfind("building") != std::string::npos, sc.last_body);

        ok("/rules says what it has read", says(*p, "/rules", "it has read .env, so a build is asked about"),
           shown(*p).dump());

        quit(*p);

        // Back again, it has still read it, and nothing is agreed to.
        sc.calls = { { "c1", "build", "{}" } };

        p = start({ "--no-sandbox", "--no-commands", "--build", "echo building", "--loop", "--resume" });

        ok("a resumed session has still read it",
           asks(*p, "build it").find("? run echo building? .env was read") == 0, shown(*p).dump());

        answer(*p, "n");

        ok("  and the model is told that it was opened again",
           sc.last_body.find("has been opened again since some of it") != std::string::npos, sc.last_body.substr(0, 200));

        says(*p, "/new", "a fresh conversation");

        sc.last_body.clear();

        ok("  and a new one has not", asks(*p, "build it").empty() &&
           sc.last_body.find("building") != std::string::npos, shown(*p).dump());
        asks(*p, "and now");
        ok("  nor was it opened again, for what is said there", sc.last_body.find("goes back over earlier requests") != std::string::npos &&
           sc.last_body.find("has been opened again") == std::string::npos, sc.last_body.substr(0, 200));

        quit(*p);

        p = start({ "--no-sandbox", "--no-commands", "--build", "echo building", "--loop", ".env" });

        ok("one that you offer it is read as well",
           asks(*p, "build it").find("? run echo building? .env was read") == 0, shown(*p).dump());

        answer(*p, "n");
        quit(*p);

        sc.calls.clear();
        sc.calls_each_prompt = false;
    }

    // **What is built after an edit does not hang on the tool** (it is not there
    // beside a shell), and is held to the same as a command.
    {
        tr.put("check.sh", "echo \"in $TMPDIR\"; grep -q right a.cc\n");

        std::unique_ptr<tests::pty> p = start({ "--no-sandbox", "--yes", "--build", "sh check.sh", "--loop" });

        sc.calls.clear();
        const int first = sc.requests + 1;

        sc.asks = [&](int, const std::string&) {
            sc.content = std::string("a.cc\n```\n") + (sc.requests > first ? "right" : "wrong") + "\n```\n";
            return std::vector<oa::call>();
        };

        // The first prompt that could write code and have it run is asked about.
        std::string q = asks(*p, "put it right");
        if(!q.empty()) { p->send("y"); until(*p, [&](const tests::vt& v) { return v.shows("sh check.sh` passes") || v.shows("out of attempts"); }, 20.0); }

        ok("with a shell an edit is built all the same, and one that fails is mended", tr.get("a.cc") == "right\n" && shown(*p).shows("and `sh check.sh` passes"), shown(*p).dump());
        ok("  and there is no tool for it", sc.last_body.find("\"name\": \"build\"") == std::string::npos && sc.last_body.find("\"name\": \"run\"") != std::string::npos);

        sc.asks = nullptr;
        quit(*p);
    }

    {
        const std::vector<std::string> both = { "--yes", "--no-sandbox", "--build", "echo building", "--loop" };
        const std::string QUESTION = "? with --yes and the build on, a model can write code and run it";

        writes("a.cc", "one");

        std::unique_ptr<tests::pty> p = start(both);

        const int before = sc.requests;

        std::string q = asks(*p, "go");

        ok("with yes and a build it asks before anything is sent",
           q.find(QUESTION) == 0 && q.find("[a]") == std::string::npos && sc.requests == before,
           q + shown(*p).dump());

        p->send("\x1b");

        until(*p, [](const tests::vt& v) { return question_on(v).empty(); }, 5.0);

        ok("  Escape sends nothing, and the prompt is back",
           sc.requests == before && shown(*p).row(PROMPT_ROW) == "> go", shown(*p).dump());

        p->send("\r");

        until(*p, [](const tests::vt& v) { return !question_on(v).empty(); }, 5.0);

        p->send("y");
        next(*p, q, before + 1);

        ok("  yes goes on, and writes and builds with nothing more asked",
           tr.get("a.cc") == "one\n" && shown(*p).shows("|  building"), shown(*p).dump());

        writes("a.cc", "two");

        ok("  and it is asked once", asks(*p, "more").empty() && tr.get("a.cc") == "two\n", shown(*p).dump());

        quit(*p);

        writes("a.cc", "three");

        p = start(both);

        q = asks(*p, "go");
        q = answer(*p, "n");

        ok("no goes on too, with each write asked about", q.find("? write a.cc?") == 0, q + shown(*p).dump());

        answer(*p, "y");

        writes("a.cc", "four");

        ok("  and from then on", asks(*p, "more").find("? write a.cc?") == 0, shown(*p).dump());

        answer(*p, "n");
        quit(*p);

        // Turned on later.
        writes("a.cc", "five");

        p = start({ "--yes", "--no-sandbox", "--build", "echo building" });

        ok("with the build off there is nothing to ask", asks(*p, "go").empty(), shown(*p).dump());

        says(*p, "/mode build on", "-- build on");

        ok("  and when it is turned on there is", asks(*p, "go on").find(QUESTION) == 0, shown(*p).dump());

        answer(*p, "n");

        if(!question_on(shown(*p)).empty()) answer(*p, "n");

        quit(*p);

        // A build that is asked about by itself is not run unasked.
        std::ofstream(config) << "ask = run echo *\n";

        p = start(both);

        ok("nor is there when a rule asks about the build", asks(*p, "go").find("? run echo building?") == 0,
           shown(*p).dump());

        answer(*p, "n");
        quit(*p);

        std::ofstream(config) << "[" << tr.path << "]\nunattended = on\n";

        writes("a.cc", "six");

        p = start(both);

        ok("a project's section can answer it for good", asks(*p, "go").empty() && tr.get("a.cc") == "six\n",
           shown(*p).dump());

        quit(*p);

        std::remove(config.c_str());
    }
}

static void what_was_read(place& at) {
    const std::string& prog = at.prog;
    const tests::tree& home = at.home;
    tests::script& sc = at.sc;
    const std::string& url = at.url;

    // **What a model is told of what it read before** (#550). A session
    // resumed the day after had one disown two answers, because all that
    // it could see of its reads was that they were "not repeated".
    std::cout << "\nwhat was read, in the prompts after (#550):\n";

    tests::tree tr;

    tr.put("a.cc", "CONTENT_OF_A\n");

    const auto start = [&](const std::vector<std::string>& extra) {
        std::vector<std::string> argv = { prog, "--url", url, "--root", tr.path, "--yes", "--instructions", "" };

        argv.insert(argv.end(), extra.begin(), extra.end());

        std::unique_ptr<tests::pty> p(new tests::pty(argv, ROWS, COLS));

        until(*p, [](const tests::vt& v) { return v.shows("juanaco"); }, 10.0);

        return p;
    };

    const auto ask = [&](tests::pty& p, const std::string& prompt) {
        const int n = sc.requests + 1;

        enter(p, prompt);

        until(p, [&sc, n](const tests::vt& v) {
            return sc.requests >= n && v.row(STATUS_ROW).find("idle") != std::string::npos;
        }, 20.0);

        return sc.last_body;
    };

    const auto quit = [](tests::pty& p) {
        p.send("/quit\r");

        ok("  /quit leaves", p.wait_for_exit(10.0) == 0);
    };

    const std::string ABOUT = "you said with all of it in front of you";
    const std::string READ = "[the result was here, 13 bytes, and you had read it";

    sc.calls = { { "c1", "read_file", R"({"path":"a.cc"})" }, { "c2", "read_file", R"({"path":".git/x"})" } };
    sc.content = "It has CONTENT.";

    ::mkdir((tr.path + "/.git").c_str(), 0700);
    tr.put(".git/x", "x\n");

    {
        std::unique_ptr<tests::pty> p = start({});

        const std::string first = ask(*p, "one that was read for");

        ok("a first prompt has the file, and nothing about earlier ones",
           first.find("CONTENT_OF_A") != std::string::npos && first.find(ABOUT) == std::string::npos, first);

        const std::string second = ask(*p, "and another");

        ok("the next is told that it was there and was read",
           second.find("CONTENT_OF_A") == std::string::npos && second.find(READ) != std::string::npos, second);

        ok("  what that means, once, in the system turn",
           second.find(ABOUT) != std::string::npos && second.find(ABOUT) == second.rfind(ABOUT) &&
               second.find(ABOUT) < second.find("one that was read for"), second);

        ok("  and what it was refused", second.find("is not allowed here") != std::string::npos, second);

        quit(*p);

        // The same session as juanaco used to write it.
        std::string out, err;

        sys::run({ "sh", "-c",
                   "for f in $(grep -rl 'one that was read for' \"$0\"); do "
                   "sed -E 's/\\[the result was here, ([0-9]+) bytes[^]]*\\]/[an earlier result of \\1 bytes, "
                   "not repeated: call again for it as it is now]/' \"$f\" > \"$f.x\" && "
                   "grep -c 'not repeated: call again' \"$f.x\" && mv \"$f.x\" \"$f\"; done",
                   home.path + "/data" }, out, err);

        ok("a session with the old words in it", out == "1\n", out + err);

        p = start({ "--resume" });

        const std::string later = ask(*p, "the day after");

        ok("  is sent with the new ones", later.find(READ) != std::string::npos &&
           later.find("not repeated") == std::string::npos && later.find(ABOUT) != std::string::npos, later);

        p->send("/new\r");

        until(*p, [](const tests::vt& v) { return v.shows("a fresh conversation"); }, 5.0);

        ok("  and after /new there is nothing earlier to tell of",
           ask(*p, "afresh").find(ABOUT) == std::string::npos);

        quit(*p);
    }

    sc.calls.clear();
}

static void rounds_and_room(place& at) {
    const std::string& prog = at.prog;
    tests::script& sc = at.sc;
    const std::string& url = at.url;

    // **How far a prompt may go, and what it came to** (#552, #501). When
    // it stops, and why, is app_jcode_test's; this is that juanaco asks
    // for that, and says what it was.
    std::cout << "\nrounds, room and what it costs (#552, #501):\n";

    tests::tree tr;

    for(int i = 0; i < 20; i++) tr.put("f" + std::to_string(i), "FILE" + std::to_string(i) + "\n");

    tr.put("big", std::string(60000, 'B') + "\n");
    tr.put("mid", std::string(30000, 'M') + "\n");

    const auto start = [&](const std::vector<std::string>& extra) {
        std::vector<std::string> argv = { prog, "--url", url, "--root", tr.path, "--yes", "--instructions", "" };

        argv.insert(argv.end(), extra.begin(), extra.end());

        std::unique_ptr<tests::pty> p(new tests::pty(argv, ROWS, COLS));

        until(*p, [](const tests::vt& v) { return v.shows("juanaco"); }, 10.0);

        return p;
    };

    // A prompt, and how many requests it took.
    const auto ask = [&](tests::pty& p, const std::string& prompt) {
        const int before = sc.requests;

        enter(p, prompt);

        until(p, [&sc, before](const tests::vt& v) {
            return sc.requests > before && v.row(STATUS_ROW).find("idle") != std::string::npos;
        }, 30.0);

        return sc.requests - before;
    };

    const auto says = [](tests::pty& p, const std::string& command, const std::string& want) {
        p.send(command + "\r");

        return until(p, [&want](const tests::vt& v) { return v.shows(want); }, 5.0);
    };

    const auto quit = [](tests::pty& p) {
        p.send("/quit\r");

        ok("  /quit leaves", p.wait_for_exit(10.0) == 0);
    };

    const auto read = [](const std::string& name) {
        return std::vector<jlib::ai::openai::call>{ { "", "read_file", "{\"path\":\"" + name + "\"}" } };
    };

    sc.content = "Read.";

    // Another file every time.
    sc.asks = [&](int round, const std::string& told) {
        return round < 15 && told.find("No more tools") == std::string::npos ? read("f" + std::to_string(round))
                                                                             : std::vector<jlib::ai::openai::call>();
    };

    {
        std::unique_ptr<tests::pty> p = start({ "--price", "coder 2 10", "--model", "coder" });

        ok("a prompt may go on well past eight rounds", ask(*p, "read them") == 16 &&
           sc.last_body.find("FILE14") != std::string::npos, shown(*p).dump());

        const tests::vt v = shown(*p);

        {
            // Where it happened, between what was said before and after.
            const int first = v.find(":: read_file"), said = v.find("Read.");

            ok("  its calls are where they were made, and not at the end",
               first > 0 && said > v.find("f14") && v.find("f14") > 0 && v.find(":: read_file") < said, v.dump());
        }

        ok("  with what it came to over all of them, and in dollars",
           v.shows("-- 16 rounds, ") && v.shows(" in, 320 out, $0."), v.dump());

        ok("  which is what the bottom line has, there having been no other",
           v.row(STATUS_ROW).find(" / 320 out   $0.") != std::string::npos &&
               v.row(STATUS_ROW).find("rounds") == std::string::npos, v.row(STATUS_ROW));

        ok("  and nothing about files, none having been offered", !v.shows("nothing was written"), v.dump());

        // Of the whole conversation, which it did not use to be.
        sc.asks = nullptr;
        sc.calls.clear();

        ask(*p, "and again");

        ok("/stats has what the estimate was worth", says(*p, "/stats", "the server counted"), shown(*p).dump());

        const std::string line = shown(*p).row(shown(*p).find("the server counted"));
        const std::size_t at = line.rfind(", ");

        ok("  which is not wrong by the length of the conversation", at != std::string::npos &&
           std::atoi(line.c_str() + at + 2) < 60, line);

        // A model whose price was not given.
        says(*p, "/model m", "the next request goes to m");
        ask(*p, "of another");

        ok("a model with no price has none, and the total says so",
           shown(*p).row(STATUS_ROW).find("+   ctx") != std::string::npos, shown(*p).row(STATUS_ROW));

        quit(*p);
    }

    sc.asks = [&](int round, const std::string& told) {
        return told.find("No more tools") == std::string::npos ? read("f" + std::to_string(round))
                                                               : std::vector<jlib::ai::openai::call>();
    };

    {
        std::unique_ptr<tests::pty> p = start({ "--rounds", "2" });

        ok("with a limit it answers at it", ask(*p, "read them") == 3 && shown(*p).shows("Read.") &&
           shown(*p).shows("-- it had used its 2 rounds of tools, so it was told to answer with what it had"),
           shown(*p).dump());

        ok("  and it can be taken away", says(*p, "/mode rounds none", "-- rounds none") &&
           says(*p, "/mode", "no limit on rounds"), shown(*p).dump());

        quit(*p);
    }

    sc.asks = [&](int round, const std::string&) {
        return round == 0 ? read("big") : std::vector<jlib::ai::openai::call>();
    };

    {
        std::unique_ptr<tests::pty> p = start({ "--context", "8192" });

        ask(*p, "read the big one");

        ok("what it reads is held to `context`", sc.last_body.size() < 45000 &&
           sc.last_body.find("[It was run, and what it answered is too long for what is left of this conversation: about 21429 tokens, with room for about ") != std::string::npos,
           sc.last_body.substr(sc.last_body.size() > 600 ? sc.last_body.size() - 600 : 0));

        quit(*p);

        p = start({ "--context", "100000" });

        ask(*p, "read the big one");

        ok("  and with more of it, is read", sc.last_body.find("BBBBBB") != std::string::npos && sc.last_body.size() > 60000);

        quit(*p);

        // A long session (#600): each prompt is read into the next one.
        sc.asks = nullptr;
        sc.calls.clear();
        sc.content = std::string(12000, 'e');

        p = start({ "--context", "16384", "--no-compact" });

        for(int i = 0; i < 4; i++) ask(*p, "prompt " + std::to_string(i) + ".");

        ok("a long session leaves half for the prompt", sc.last_body.find("prompt 0.") == std::string::npos && sc.last_body.find("prompt 2.") != std::string::npos, sc.last_body.substr(0, 300));

        sc.content = "Read.";
        sc.asks = [&](int round, const std::string&) {
            return round == 0 ? read("mid") : std::vector<jlib::ai::openai::call>();
        };

        ask(*p, "read the other");

        ok("  and more, when that is not enough", sc.last_body.find("MMMMMM") != std::string::npos && sc.last_body.find("[It was run") == std::string::npos &&
           shown(*p).shows("-- left out the 1 oldest earlier prompt(s) on the way, to make room for this one") &&
           shown(*p).shows("-- left out the 3 oldest earlier prompt(s): together they have at most half of the context"), shown(*p).dump());

        sc.asks = nullptr;
        ask(*p, "and after it");
        ok("  which is itself kept from its beginning", sc.last_body.find("read the other") != std::string::npos, sc.last_body.substr(0, 300));

        quit(*p);

        // All of it that can be sent goes into the note, and not the half that a
        // prompt gets; and not in the middle of a reply.
        sc.asks = nullptr;
        sc.calls.clear();
        sc.content = std::string(12000, 'n');
        p = start({ "--context", "16384", "--no-compact" });
        for(int i = 0; i < 3; i++) ask(*p, "note " + std::to_string(i) + ".");
        sc.content = "one two three four five six";
        sc.chunk_delay = 0.4;
        const int at_once = sc.requests;
        enter(*p, "slowly");
        until(*p, [](const tests::vt& v) { return v.row(STATUS_ROW).find("streaming") != std::string::npos; }, 10.0);
        ok("/compact waits for a reply to end", says(*p, "/compact", "-- a reply is still coming -- wait for it, or Escape it, and then /compact"), shown(*p).dump());
        until(*p, [](const tests::vt& v) { return v.row(STATUS_ROW).find("idle") != std::string::npos; }, 20.0);
        sc.chunk_delay = 0;
        p->settle(0.5);
        ok("  and does not come after it by itself", sc.requests == at_once + 1, std::to_string(sc.requests - at_once));
        p->send("/compact\r");
        until(*p, [](const tests::vt& v) { return v.shows("-- it goes on from that note"); }, 10.0);
        ok("  and has all that there is room for", sc.last_body.find("note 0.") != std::string::npos && sc.last_body.find("Write a note that") != std::string::npos, sc.last_body.substr(0, 300));
        quit(*p);

        // No note comes of it: once, and then the prompt goes as it would.
        sc.content = std::string(12000, 'n');
        p = start({ "--context", "16384" });
        for(int i = 0; i < 3; i++) ask(*p, "none " + std::to_string(i) + ".");
        sc.content = "";
        const int none = sc.requests;
        enter(*p, "and this");
        ok("with no note it is as it was, and is tried once", until(*p, [&](const tests::vt& v) { return v.shows("-- the conversation is as it was") && sc.requests >= none + 2 && v.row(STATUS_ROW).find("idle") != std::string::npos; }, 15.0) &&
           sc.last_body.find("and this") != std::string::npos, shown(*p).dump());
        p->settle(1.0);
        ok("  and not again and again", sc.requests == none + 2, std::to_string(sc.requests - none));
        quit(*p);

        // Put together in a note, when it is asked for.
        sc.asks = nullptr;
        sc.calls.clear();
        sc.content = "I will.";

        p = start({ "--context", "16384" });

        ok("too little to put together", says(*p, "/compact", "there is too little of a conversation"), shown(*p).dump());

        for(int i = 0; i < 4; i++) ask(*p, "never do " + std::to_string(i) + ".");

        const int before = sc.requests;

        sc.content = "THE NOTE: never do 0.\n\nnoted.cc\n```\nint made;\n```\n";
        p->send("/compact\r");
        ok("/compact has the model write a note", until(*p, [&](const tests::vt& v) { return v.shows("-- it goes on from that note and the last two prompts, word for word"); }, 10.0) &&
           sc.requests == before + 1 && sc.last_body.find("Write a note that this work can go on from") != std::string::npos &&
           sc.last_body.find("never do 0.") != std::string::npos && sc.last_body.find("\"tools\"") == std::string::npos &&
           shown(*p).shows("THE NOTE: never do 0."), shown(*p).dump() + sc.last_body.substr(0, 200));
        ok("  in which a file is nothing to be written", tr.get("noted.cc").empty() && question_on(shown(*p)).empty());

        sc.content = "Going on.";
        ask(*p, "go on");
        ok("  and goes on from it", sc.last_body.find("THE NOTE: never do 0.") != std::string::npos && sc.last_body.find("never do 1.") == std::string::npos &&
           sc.last_body.find("never do 3.") != std::string::npos && sc.last_body.find("Write a note that this work") == std::string::npos, sc.last_body.substr(0, 900));
        ok("  what there was before being a session of its own", says(*p, "/sessions", "4 prompt(s): never do 0.") &&
           shown(*p).shows("4 prompt(s): from a note, never do 2."), shown(*p).dump());
        quit(*p);

        p = start({ "--context", "16384", "--resume" });
        ok("  which is opened again as what it is", shown(*p).shows("-- the conversation before this, put together in a note:") && shown(*p).shows("THE NOTE: never do 0.") &&
           !shown(*p).shows("Asked by juanaco"), shown(*p).dump());

        for(int i = 0; i < 8; i++) p->send("\x1bOA");
        p->settle(0.5);
        ok("  and Up has only what was typed", shown(*p).row(PROMPT_ROW) == "> never do 2.", shown(*p).row(PROMPT_ROW));
        p->send("\x15");
        quit(*p);

        // And by itself, before the oldest would be left out.
        sc.content = std::string(12000, 'e');
        p = start({ "--context", "16384" });

        for(int i = 0; i < 3; i++) ask(*p, "long " + std::to_string(i) + ".");

        const int then = sc.requests;

        sc.content = "THE NOTE.";
        enter(*p, "and now this");
        ok("a long one is put together by itself, and then goes on", until(*p, [&](const tests::vt& v) { return sc.requests == then + 2 && v.row(STATUS_ROW).find("idle") != std::string::npos; }, 15.0) &&
           sc.last_body.find("THE NOTE.") != std::string::npos && sc.last_body.find("and now this") != std::string::npos && sc.last_body.find("long 0.") == std::string::npos &&
           shown(*p).shows("-- putting the conversation together in a note, to go on from:") && shown(*p).shows("> and now this"), shown(*p).dump() + std::to_string(sc.requests - then));

        // Stopped, it is as it was, and so is what was typed.
        sc.content = std::string(12000, 'e');
        for(int i = 0; i < 2; i++) ask(*p, "more " + std::to_string(i) + ".");
        sc.chunk_delay = 0.4;
        p->send("not yet\r");
        until(*p, [](const tests::vt& v) { return v.row(STATUS_ROW).find("streaming") != std::string::npos; }, 10.0);
        p->send("\x1b");
        ok("  stopped, nothing is lost", until(*p, [&](const tests::vt& v) { return v.shows("-- the conversation is as it was") && v.row(PROMPT_ROW) == "> not yet"; }, 15.0), shown(*p).dump());
        sc.chunk_delay = 0;
        p->send("\x15");
        quit(*p);

        // Fitted by what the server counts, where that is twice what we do.
        sc.asks = nullptr;
        sc.content = std::string(6000, 'd');
        p = start({ "--context", "16384", "--no-compact" });
        ask(*p, "dense 0.");
        ask(*p, "dense 1.");
        sc.counted = 11000;
        ask(*p, "dense 2.");
        sc.counted = 0;
        ask(*p, "dense 3.");
        ok("earlier prompts are fitted by the server's count", sc.last_body.find("dense 0.") == std::string::npos && sc.last_body.find("dense 2.") != std::string::npos,
           sc.last_body.substr(0, 200));
        quit(*p);

        // By the server's own count, which is what is full.
        sc.asks = nullptr;
        sc.content = "Said.";
        sc.counted = 3300;

        p = start({ "--context", "4000" });
        ask(*p, "a prompt");

        ok("one that is nearly full says so, against what runs out", shown(*p).shows("-- this conversation has come to 3,320 of the 4,000 tokens that `context` allows.") &&
           shown(*p).row(STATUS_ROW).find("ctx 3320/4000") != std::string::npos, shown(*p).dump());

        ask(*p, "another");

        int told = 0;

        for(int r = 0; r < ROWS; r++) if(shown(*p).row(r).find("this conversation has come to") != std::string::npos) told++;

        ok("  once", told == 1, shown(*p).dump());

        sc.counted = 0;
        quit(*p);
    }

    sc.asks = nullptr;
    sc.calls.clear();

    {
        // An edit that comes to nothing is still said to.
        sc.content = "f0\n```\nhalf a file and then not";

        std::unique_ptr<tests::pty> p = start({ "f0" });

        ask(*p, "change it");

        ok("where something was to be written, that it was not is said",
           shown(*p).shows("-- nothing was written"), shown(*p).dump());

        quit(*p);
    }
}

static void limits_and_headers(place& at) {
    const std::string& prog = at.prog;
    const tests::tree& home = at.home;
    const std::string& config = at.config;
    tests::script& sc = at.sc;
    const std::string& url = at.url;

    std::cout << "\nlimits of none (#511), and header (#521):\n";

    tests::tree tr;

    const auto start = [&](const std::vector<std::string>& extra) {
        std::vector<std::string> argv = { prog, "--url", url, "--root", tr.path, "--yes",
                                          "--instructions", "" };

        argv.insert(argv.end(), extra.begin(), extra.end());

        std::unique_ptr<tests::pty> p(new tests::pty(argv, ROWS, COLS));

        until(*p, [](const tests::vt& v) { return v.shows("juanaco"); }, 10.0);

        return p;
    };

    // A command, and whether what it is to say came.
    const auto says = [](tests::pty& p, const std::string& command, const std::string& want) {
        p.send(command + "\r");

        return until(p, [&want](const tests::vt& v) { return v.shows(want); }, 5.0);
    };

    const auto ask = [&](tests::pty& p, const std::string& prompt) {
        const int n = sc.requests + 1;

        enter(p, prompt);

        until(p, [&sc, n](const tests::vt& v) {
            return sc.requests >= n && v.row(STATUS_ROW).find("idle") != std::string::npos;
        }, 20.0);
    };

    const auto quit = [](tests::pty& p) {
        p.send("/quit\r");

        ok("  /quit leaves", p.wait_for_exit(10.0) == 0);
    };

    sc.content = "Nothing.";

    {
        std::unique_ptr<tests::pty> p = start({ "--rounds", "5" });

        ok("/mode rounds 0 is refused", says(*p, "/mode rounds 0", "-- rounds is at least 1"),
           shown(*p).dump());

        ok("  and lots, which was none",
           says(*p, "/mode attempts lots", "-- attempts is a whole number, not 'lots'"),
           shown(*p).dump());

        ok("  and both are as they were", says(*p, "/mode", "rounds 5, attempts 3"),
           shown(*p).dump());

        ok("  while a number is taken", says(*p, "/mode attempts 2", "-- attempts 2"),
           shown(*p).dump());

        ask(*p, "once with no rounds");
        quit(*p);

        // A session from before there was no limit, and every one had 8.
        std::string out, err;

        sys::run({ "sh", "-c",
                   "for f in $(grep -rl 'once with no rounds' \"$0\"); do "
                   "sed -E 's/\"limit\": *5/\"rounds\":8/' \"$f\" > \"$f.x\" && "
                   "grep -c '\"rounds\":8' \"$f.x\" && mv \"$f.x\" \"$f\"; done",
                   home.path + "/data" }, out, err);

        ok("a session with the limit nobody chose", out == "1\n", out + err);

        p = start({ "--resume" });

        ok("  opens without one", says(*p, "/mode", "no limit on rounds, attempts 2"), shown(*p).dump());

        quit(*p);
    }

    sc.models_need = "x-version";

    {
        std::unique_ptr<tests::pty> p = start({});

        // On one line, the break a space and the escape gone.
        ok("a listing that is refused says why, in the server's words",
           until(*p, [](const tests::vt& v) {
               return v.shows("could not list the models: the server answered 400 Bad Request: "
                              "x-version: header [31mis required");
           }, 10.0), shown(*p).dump());

        quit(*p);
    }

    {
        std::ofstream(config) << "header = X-Version: 1\nheader = X-Other: 2\n";

        std::unique_ptr<tests::pty> p = start({ "--header", "x-version: 3" });

        ok("with the header it wants there is a list, and so a ceiling",
           until(*p, [](const tests::vt& v) {
               return v.row(STATUS_ROW).find("ctx 0/4096") != std::string::npos;
           }, 10.0), shown(*p).dump());

        ok("  the flag's and not the config's", sc.models_sent == "3", sc.models_sent);

        sc.last_sent.clear();

        ask(*p, "anything");

        ok("  and a completion carries it as well", sc.last_sent == "3", sc.last_sent);

        quit(*p);

        std::remove(config.c_str());
    }

    sc.models_need.clear();
}

static void tables_and_headings(place& at) {
    const in_classic colours(at);

    const std::string& prog = at.prog;
    tests::script& sc = at.sc;
    const std::string& url = at.url;

    // **A reply laid out, and the prompt it answers over it** (#527). What
    // is a table and how it is drawn is app_markup_test's; this is that
    // it is drawn to the screen's width, arrives, and is scrolled over.
    std::cout << "\ntables, headings and the top line (#527):\n";

    tests::tree tr;

    const std::string BACK = "\x02", FORWARD = "\x06", END = "\x1bOF", UP = "\x1b[<64;5;5M";

    const auto start = [&](const std::vector<std::string>& extra, const std::string& locale,
                           const std::string& term = "xterm-256color") {
        std::vector<std::string> argv = { prog, "--url", url, "--root", tr.path, "--yes",
                                          "--instructions", "" };

        argv.insert(argv.end(), extra.begin(), extra.end());

        const char* const had = std::getenv("LC_ALL");
        const std::string was = had ? had : "";

        ::setenv("LC_ALL", locale.c_str(), 1);

        std::unique_ptr<tests::pty> p(new tests::pty(argv, ROWS, COLS, term));

        if(had) ::setenv("LC_ALL", was.c_str(), 1);
        else ::unsetenv("LC_ALL");

        until(*p, [](const tests::vt& v) { return v.shows("juanaco"); }, 10.0);

        return p;
    };

    const auto ask = [&](tests::pty& p, const std::string& prompt) {
        const int n = sc.requests + 1;

        enter(p, prompt);

        until(p, [&sc, n](const tests::vt& v) {
            return sc.requests >= n && v.row(STATUS_ROW).find("idle") != std::string::npos;
        }, 30.0);
    };

    // A key, and the screen once it has changed, or a second later.
    const auto press = [](tests::pty& p, const std::string& key) {
        const std::string was = shown(p).dump();

        p.send(key);

        until(p, [&was](const tests::vt& v) { return v.dump() != was; }, 1.0);

        p.settle(0.1);

        return shown(p);
    };

    // The one it was asked for with, whose second column is wider than the
    // screen: 26 and 13 for the others and 6 for the bars leave it 64.
    const std::string files =
        "Here:\n## Files\n\n| File | Contents | Needs curses? |\n|---|---|---|\n"
        "| juanaco_config.hh/.cc    | setting, whole_number, apply, config_path, real_directory, "
        "config, read_config | no |\n| juanaco_ui.hh/.cc  xxxxxxx | ui | `yes` |\n";

    {
        sc.content = files;

        std::unique_ptr<tests::pty> p = start({}, "C");

        ask(*p, "how would you split it?");

        const tests::vt v = shown(*p);

        const int at = v.find("File  ");

        ok("a table is drawn to the screen's width, its long cell folded in its column",
           at > 0 && v.row(at).find(" | Contents") != std::string::npos &&
               v.row(at + 1).find("---+---") != std::string::npos &&
               v.row(at + 2).find("juanaco_config.hh/.cc") == 0 &&
               v.row(at + 2).size() <= std::size_t(COLS - 1) &&
               v.row(at + 3).find("config, read_config") == v.row(at).find("Contents") &&
               v.row(at + 4) == v.row(at + 1) &&
               v.row(at + 5).find("| ui ") != std::string::npos, v.dump());

        ok("  its header bold, its lines faint and its code a colour",
           v.style("Contents") == "bold" && v.style("--+-") == "38;5;245" &&
               v.style("yes") == "93",
           v.style("Contents") + ", " + v.style("--+-") + ", " + v.style("yes"));

        const int h = v.find("Files");

        ok("a heading has a colour, no hashes, and a line above it",
           h > 0 && v.row(h) == "Files" && v.row(h - 1).empty() && v.style("Files") == "bold 38;5;208",
           v.dump());

        // The model is sent what it wrote.
        sc.content = "Nothing.";

        ask(*p, "and then?");

        ok("only the drawing changed", sc.last_body.find("|---|---|---|") != std::string::npos &&
           sc.last_body.find("## Files") != std::string::npos,
           sc.last_body.substr(0, 300));

        p->send("/quit\r");

        ok("  /quit leaves", p->wait_for_exit(10.0) == 0);
    }

    {
        sc.content = files;

        std::unique_ptr<tests::pty> p = start({}, "en_US.UTF-8");

        // Not every machine has it, and a container has only this.
        if(shown(*p).shows("juanaco") && std::setlocale(LC_CTYPE, "en_US.UTF-8") == 0) {
            p->send("/quit\r");
            p->wait_for_exit(10.0);

            p = start({}, "C.UTF-8");
        }

        ask(*p, "again");

        ok("in a UTF-8 locale its lines are drawn as lines",
           p->seen().find("\xe2\x94\x82") != std::string::npos &&
               p->seen().find("\xe2\x94\x80\xe2\x94\xbc\xe2\x94\x80") != std::string::npos);

        p->send("/quit\r");

        ok("  /quit leaves", p->wait_for_exit(10.0) == 0);
    }

    {
        std::unique_ptr<tests::pty> p = start({}, "C", "xterm");

        sc.content = "## Two\n";

        ask(*p, "x");

        ok("where there is no orange, a heading is underlined",
           shown(*p).style("Two") == "bold" && p->seen().find(";4mTwo") != std::string::npos,
           [&p]() {
               std::string near;

               const std::size_t at = p->seen().rfind("Two");

               for(const char c : p->seen().substr(at > 40 ? at - 40 : 0, 50))
                   near += c == '\x1b' ? '^' : c < ' ' ? '.' : c;

               return shown(*p).style("Two") + ", " + near;
           }());

        p->send("/quit\r");

        ok("  /quit leaves", p->wait_for_exit(10.0) == 0);
    }

    // Prompts whose replies are most of a screen, and say whose they are.
    const auto answers = [&](tests::pty& p) {
        for(const std::string& q : { "one", "two", "three" }) {
            sc.content.clear();

            for(int i = 1; i <= 30; i++) sc.content += q + " " + std::to_string(100 + i) + "\n";

            ask(p, "asked " + q);
        }
    };

    {
        // With no commands there is no note about a sandbox, which where
        // there is none is longer than a row.
        std::unique_ptr<tests::pty> p = start({ "--no-commands" }, "C");

        ok("before anything is asked the top line is not a prompt",
           shown(*p).row(0) == "(no task yet)", shown(*p).row(0));

        answers(*p);

        const tests::vt end = shown(*p);

        ok("at the end the top line is the last prompt", end.row(0) == "> asked three", end.row(0));

        // Up a row at a time, over all three: the prompt over the view is
        // always the one its top row answers, or is. Waited for in short
        // steps, there being a hundred rows, and until both are right,
        // since a read can come between them.
        bool good = true, one = false, two = false;

        std::string wrong, now = "three";

        for(int i = 0; good && i < 130 && !shown(*p).shows("juanaco.  /help"); i++) {
            const std::string was = shown(*p).row(FIRST_ROW);

            p->send(UP);

            good = false;

            for(int k = 0; k < 100 && !good; k++) {
                p->settle(0.02);

                const tests::vt v = shown(*p);

                const std::string top = v.row(FIRST_ROW);

                if(top == was) continue;

                std::string under = now;

                for(const std::string& q : { "one", "two", "three" })
                    if(top.find(q + " 1") == 0 || top == "> asked " + q) under = q;

                // Which prompt a note is under is not known until a row
                // that says so is seen.
                good = top.find("-- ") == 0 || v.row(0) == "> asked " + under;

                if(good) now = under;
            }

            if(!good) wrong = shown(*p).dump();

            one = one || now == "one";
            two = two || now == "two";
        }

        ok("  and scrolled back, the one that what is at the top answers", good && one && two, wrong);

        const tests::vt top = press(*p, BACK + BACK);

        ok("  above the first of them, nothing",
           top.row(0).empty() && top.row(FIRST_ROW).find("-- juanaco.") == 0 &&
               top.shows("> asked one"), top.dump());

        ok("  as it is back at the end", press(*p, END).row(0) == "> asked three",
           shown(*p).row(0));

        p->send("/quit\r");

        ok("  /quit leaves", p->wait_for_exit(10.0) == 0);
    }

    {
        std::unique_ptr<tests::pty> p = start({ "--resume" }, "C");

        const tests::vt v = press(*p, BACK + BACK);

        ok("in a resumed session too", v.row(0) == "> asked two" || v.row(0) == "> asked one", v.dump());

        p->send("/quit\r");

        ok("  /quit leaves", p->wait_for_exit(10.0) == 0);
    }

    {
        std::unique_ptr<tests::pty> p = start({ "--task", "a title" }, "C");

        answers(*p);

        // The top line is the title, so this is the one in the transcript.
        ok("a prompt is the top line's red where it was asked too",
           shown(*p).style("a title") == "bold 91" && press(*p, BACK).shows("> asked three") &&
               shown(*p).style("> asked three") == "bold 91",
           shown(*p).style("a title") + ", " + shown(*p).style("> asked three"));

        ok("but --task's is a title, and stays", press(*p, BACK + BACK).row(0) == "a title",
           shown(*p).row(0));

        const tests::vt top = press(*p, BACK + BACK + BACK);

        ok("  above the first prompt as well",
           top.row(0) == "a title" && top.row(FIRST_ROW).find("-- juanaco.") == 0, top.dump());

        p->send("/quit\r");

        ok("  /quit leaves", p->wait_for_exit(10.0) == 0);
    }

    {
        // **Reading below a table**, which another width makes shorter or
        // longer, so that how far in the text as shown is moves and how
        // far in the reply does not.
        sc.content = "| a | b |\n|---|---|\n";

        for(int i = 0; i < 6; i++) {
            sc.content += "| x | ";

            for(int k = 0; k < 40; k++) sc.content += "word ";

            sc.content += "|\n";
        }

        for(int i = 1; i <= 60; i++) sc.content += "line " + std::to_string(100 + i) + "\n";

        std::unique_ptr<tests::pty> p = start({}, "C");

        ask(*p, "below");

        const std::string top = press(*p, BACK).row(FIRST_ROW);

        const int R2 = ROWS, C2 = COLS + 40;

        p->resize(R2, C2);

        const auto wider = [&]() { tests::vt w(R2, C2); w.feed(p->seen()); return w; };

        // Drawn to the new width once the rule is as long as it.
        for(int i = 0; i < 50 && wider().row(1).size() < std::size_t(C2 - 1); i++) p->settle(0.1);

        p->settle(0.3);

        ok("a resize leaves a reader below a table where they were",
           top.find("line 1") == 0 && wider().row(1).size() >= std::size_t(C2 - 1) &&
               wider().row(FIRST_ROW) == top, top + " then\n" + wider().dump());

        p->send("/quit\r");

        ok("  /quit leaves", p->wait_for_exit(10.0) == 0);
    }

    {
        // **A row taller than a page**, which every row of the screen for a
        // while comes from the same place in the reply.
        std::string cell;

        for(int i = 1; i <= 3000; i++) cell += "w" + std::to_string(1000 + i) + " ";

        sc.content = "| a | b |\n|---|---|\n| 1 | " + cell + "|\n| 2 | end |\n";

        std::unique_ptr<tests::pty> p = start({}, "C");

        ask(*p, "tall");

        const tests::vt end = shown(*p);
        const tests::vt back = press(*p, BACK);
        const tests::vt twice = press(*p, BACK);

        ok("a table row taller than the screen is paged through",
           back.row(LAST_ROW) == end.row(FIRST_ROW + 1) &&
               twice.row(LAST_ROW) == back.row(FIRST_ROW + 1) &&
               press(*p, FORWARD).dump() == back.dump(), end.dump() + back.dump() + twice.dump());

        // Wider, it is laid out again, and what was at the top is the same
        // row of the table and not somewhere else in the transcript.
        const int R2 = ROWS + 6, C2 = COLS + 10;

        p->resize(R2, C2);

        const auto bigger = [&]() { tests::vt w(R2, C2); w.feed(p->seen()); return w; };

        for(int i = 0; i < 50 && bigger().row(R2 - 1).find("idle") == std::string::npos; i++) p->settle(0.1);

        p->settle(0.3);

        ok("  and a resize stays in it", bigger().row(FIRST_ROW).find("  | w3") == 0,
           bigger().dump());

        p->send("/quit\r");

        ok("  /quit leaves", p->wait_for_exit(10.0) == 0);
    }
}

static void a_reply(place& at) {
    const std::string& prog = at.prog;
    tests::script& sc = at.sc;
    const std::string& url = at.url;

    std::cout << "\na reply from a scripted endpoint, end to end:\n";

    tests::tree tr;

    tr.put("hello.cc", "int main() { return 1; }\n");

    sc.content = tests::listing("hello.cc", "int main() { return 0; }\n");

    tests::pty p({ prog, "--url", url, "--root", tr.path, "--yes",
                   "--task", "make it succeed", "hello.cc" }, ROWS, COLS);

    until(p, [](const tests::vt& v) { return v.shows("juanaco"); }, 10.0);

    // The scripted reply is in whole-file format, so ask for that one --
    // `parse` reads either regardless of what was requested, and a test
    // that relied on the leniency would be asserting the wrong thing.
    p.send("/mode whole\r");

    until(p, [](const tests::vt& v) { return v.shows("-- edits whole"); },
          10.0);

    p.send("make it return zero\r");

    until(p, [](const tests::vt& v) {
        return v.shows("written hello.cc");
    }, 20.0);

    {
        const tests::vt v = shown(p);

        ok("  the reply reaches the transcript", v.shows("Here you go."),
           v.dump());

        ok("  the write is announced", v.shows("** written hello.cc"),
           v.dump());

        ok("  and the edit is on disk",
           tr.get("hello.cc") == "int main() { return 0; }\n",
           "[" + tr.get("hello.cc") + "]");

        ok("  the request carried the file",
           sc.last_body.find("int main() { return 1; }") !=
               std::string::npos);

        // **The assertion #447 wrote to fail here, turned round.**
        // `request::str` adds the key only when streaming, so it is the
        // request body that says which path was taken -- and this is now
        // the streaming one, with `--no-stream` tested below.
        ok("  and asked for it as a stream",
           sc.last_body.find("\"stream\"") != std::string::npos,
           sc.last_body.substr(0, 200));

        ok("  the layout was reported", v.shows("1 of 1 file(s)"), v.dump());

        // On the streaming path since #450, by the usage chunk that
        // `include_usage` asks for.
        ok("  and what it came to, from the usage chunk",
           v.shows("-- 1 round, ") && v.shows(" in, 20 out"), v.dump());

        ok("  and nothing of an estimate, which is /stats' to say", !v.shows("the server counted"), v.dump());

        ok("  which it asked for", sc.include_usage,
           sc.last_body.substr(0, 200));
    }

    // **Counted on the streaming path now** (#450). The scripted endpoint
    // reports 20 completion tokens a request, so the number is one this
    // file chose rather than one read back from what is being tested.
    p.send("/stats\r");

    until(p, [](const tests::vt& v) { return v.shows("tokens in,"); }, 10.0);

    {
        const tests::vt v = shown(p);

        ok("  /stats counts the tokens a stream reported",
           v.shows(" 20 out, across 1 request(s)"), v.dump());

        ok("  and the context against the model's ceiling",
           v.shows(" of 4096 ("), v.dump());

        ok("  and the status line is back to idle",
           v.row(STATUS_ROW).find("idle") != std::string::npos,
           "[" + v.row(STATUS_ROW) + "]");
    }

    // **The loop survived the request.** A worker that left the terminal
    // or the input state wrong would show up here and nowhere else.
    p.send("/mode hunks\r");

    until(p, [](const tests::vt& v) { return v.shows("-- edits hunks"); },
          10.0);

    ok("  and the prompt still works afterwards",
       shown(p).shows("-- edits hunks"));

    p.send("/quit\r");

    ok("  /quit leaves", p.wait_for_exit(10.0) == 0);
}

static void prefill_progress(place& at) {
    const std::string& prog = at.prog;
    tests::script& sc = at.sc;
    const std::string& url = at.url;

    // **`reading N of M`, from what the server says** (#451). The
    // scripted endpoint reports progress through a silence, as jicuna
    // does, and the status line shows it rather than `waiting`.
    std::cout << "\nprefill progress on the status line (#451):\n";

    tests::tree tr;

    tr.put("hello.cc", "int main() { return 1; }\n");

    sc.content = "Nothing to change.";
    sc.prefill = { { 0, 4096 }, { 2048, 4096 } };
    sc.first_delay = 1.0;

    tests::pty p({ prog, "--url", url, "--root", tr.path, "--yes", "hello.cc" },
                 ROWS, COLS);

    until(p, [](const tests::vt& v) { return v.shows("juanaco"); }, 10.0);

    p.send("anything\r");

    const bool shown_ = until(p, [](const tests::vt& v) {
        return v.row(STATUS_ROW).find("reading 2048 of 4096") != std::string::npos;
    }, 10.0);

    ok("the status line says how far prefill has got",
       shown_, "[" + shown(p).row(STATUS_ROW) + "]");

    until(p, [](const tests::vt& v) {
        return v.row(STATUS_ROW).find("idle") != std::string::npos;
    }, 20.0);

    // The next request says nothing about prefill, as a server that does
    // not report it would not: the status line is back to `waiting`, not
    // the last request's number.
    sc.prefill.clear();

    p.send("again\r");

    const bool waits = until(p, [](const tests::vt& v) {
        return v.row(STATUS_ROW).find("waiting") != std::string::npos;
    }, 10.0);

    ok("  and the next request, told nothing, says waiting -- not the last one's number",
       waits && shown(p).row(STATUS_ROW).find("reading") == std::string::npos,
       "[" + shown(p).row(STATUS_ROW) + "]");

    until(p, [](const tests::vt& v) {
        return v.row(STATUS_ROW).find("idle") != std::string::npos;
    }, 20.0);

    sc.first_delay = 0;

    p.send("/quit\r");

    ok("  /quit leaves", p.wait_for_exit(10.0) == 0);
}

static void follow_up(place& at) {
    const std::string& prog = at.prog;
    tests::script& sc = at.sc;
    const std::string& url = at.url;

    // **The issue's own test** (#461): two dependent prompts, and the
    // second request carries the first exchange.
    std::cout << "\na follow-up carries the prompt before it (#461):\n";

    tests::tree tr;

    tr.put("hello.cc", "int main() { return 1; }\n");

    sc.content = tests::listing("hello.cc", "int main() { return 0; }\n");

    const int before = sc.requests;

    tests::pty p({ prog, "--url", url, "--root", tr.path, "--yes",
                   "hello.cc" }, ROWS, COLS);

    until(p, [](const tests::vt& v) { return v.shows("juanaco"); }, 10.0);

    p.send("/mode whole\r");

    until(p, [](const tests::vt& v) { return v.shows("-- edits whole"); }, 10.0);

    const auto idle_after = [&sc](int n) {
        return [&sc, n](const tests::vt& v) {
            return sc.requests >= n &&
                   v.row(STATUS_ROW).find("idle") != std::string::npos;
        };
    };

    enter(p, "make it return zero");

    until(p, idle_after(before + 1), 20.0);

    sc.content = "It already returns zero, so there is nothing more to do.";

    enter(p, "now make sure it compiles");

    until(p, idle_after(before + 2), 20.0);

    const std::string second = sc.last_body;

    ok("the second request carries the first prompt's request",
       second.find("make it return zero") != std::string::npos,
       second.substr(0, 300));

    ok("  and the first reply's prose", second.find("Here you go.") != std::string::npos);

    ok("  with its edit said, not sent again",
       second.find("a complete edit to hello.cc was here, and was written") !=
           std::string::npos);

    // The file appears once, as it is now -- not again as it was, in
    // front of the first request, and not again inside the first reply.
    std::size_t now = 0;

    for(std::size_t at = second.find("int main() { return 0; }");
        at != std::string::npos;
        at = second.find("int main() { return 0; }", at + 1))
        now++;

    ok("  and the file as it is now, once, and as it was, not at all",
       now == 1 && second.find("return 1;") == std::string::npos,
       std::to_string(now) + " copies of the new one");

    ok("  with the new request last",
       second.rfind("now make sure it compiles") > second.find("make it return zero"));

    p.send("/files\r");

    until(p, [](const tests::vt& v) { return v.shows("carried 1 earlier"); }, 10.0);

    // Its own wording, because the note after laying a prompt out says
    // "and 1 earlier prompt(s), about" too -- which is what an assertion
    // on that phrase was passing on, with /files saying nothing.
    ok("/files says how much of the conversation went",
       shown(p).shows("carried 1 earlier prompt(s), about"), shown(p).dump());

    p.send("/new\r");

    until(p, [](const tests::vt& v) { return v.shows("a fresh conversation"); }, 10.0);

    ok("/new starts a fresh one",
       shown(p).shows("the 2 earlier prompt(s) will not be sent"), shown(p).dump());

    enter(p, "one more question");

    until(p, idle_after(before + 3), 20.0);

    ok("  and the next request carries none of it",
       sc.last_body.find("make it return zero") == std::string::npos &&
           sc.last_body.find("one more question") != std::string::npos);

    p.send("/quit\r");

    ok("  /quit leaves", p.wait_for_exit(10.0) == 0);
}

static void tool_calls(place& at) {
    const std::string& prog = at.prog;
    tests::script& sc = at.sc;
    const std::string& url = at.url;

    // **Tool calls against an endpoint as strict as Anthropic's** (#499):
    // two calls streamed in interleaved pieces, and a refusal for any
    // result that does not name its call. Read back from what the second
    // request carried.
    std::cout << "\ntool calls against a strict endpoint (#499):\n";

    tests::tree tr;

    tr.put("hello.cc", "int HELLO_TOOL;\n");
    tr.put("other.cc", "int OTHER_TOOL;\n");

    sc.calls = { { "toolu_a", "read_file", R"({"path":"hello.cc"})" },
                 { "toolu_b", "read_file", R"({"path":"other.cc"})" } };
    sc.content = "Read them both.";

    for(const bool stream : { true, false }) {
        const std::string how = stream ? "streamed, in pieces" : "whole";

        std::vector<std::string> argv = { prog, "--url", url, "--root", tr.path,
                                          "--yes", "--instructions", "" };

        if(!stream) argv.push_back("--no-stream");

        tests::pty p(argv, ROWS, COLS);

        until(p, [](const tests::vt& v) { return v.shows("juanaco"); }, 10.0);

        const int n = sc.requests + 2;

        enter(p, "read hello.cc and other.cc");

        until(p, [&sc, n](const tests::vt& v) {
            return sc.requests >= n &&
                   v.row(STATUS_ROW).find("idle") != std::string::npos;
        }, 30.0);

        const std::string second = sc.last_body;

        ok("calls " + how + ": the endpoint did not refuse the results",
           sc.refused.empty() && !shown(p).shows("the server refused"),
           "[" + sc.refused + "]\n" + shown(p).dump());

        ok("  each result names its call",
           second.find(R"("tool_call_id": "toolu_a")") != std::string::npos &&
               second.find(R"("tool_call_id": "toolu_b")") != std::string::npos,
           second.substr(0, 400));

        // Run with the arguments the model gave, which arrived in halves
        // when streamed: each file's content is in its result.
        ok("  and each call ran with its own whole arguments",
           second.find("HELLO_TOOL") != std::string::npos &&
               second.find("OTHER_TOOL") != std::string::npos,
           second.substr(0, 400));

        ok("  and the answer arrived", shown(p).shows("Read them both."),
           shown(p).dump());

        p.send("/quit\r");

        ok("  /quit leaves", p.wait_for_exit(10.0) == 0);
    }

    // **And written as markup in the text**, as Claude wrote them on the
    // second live run: lifted, run, and answered by id, through the
    // same strict endpoint.
    sc.calls_as_text = true;

    {
        tests::pty p({ prog, "--url", url, "--root", tr.path, "--yes",
                       "--instructions", "" }, ROWS, COLS);

        until(p, [](const tests::vt& v) { return v.shows("juanaco"); }, 10.0);

        const int n = sc.requests + 2;

        enter(p, "read hello.cc and other.cc");

        until(p, [&sc, n](const tests::vt& v) {
            return sc.requests >= n &&
                   v.row(STATUS_ROW).find("idle") != std::string::npos;
        }, 30.0);

        const std::string second = sc.last_body;

        ok("calls written as markup are run, and the endpoint takes the results",
           sc.refused.empty() && second.find("HELLO_TOOL") != std::string::npos &&
               second.find("OTHER_TOOL") != std::string::npos,
           "[" + sc.refused + "] " + second.substr(0, 300));

        ok("  each result naming its call",
           second.find(R"("tool_call_id": "call_)") != std::string::npos,
           second.substr(0, 400));

        ok("  and the answer arrived", shown(p).shows("Read them both."),
           shown(p).dump());

        p.send("/quit\r");

        ok("  /quit leaves", p.wait_for_exit(10.0) == 0);
    }

    sc.calls_as_text = false;
    sc.calls.clear();
}

static void a_key(place& at) {
    const std::string& prog = at.prog;
    tests::script& sc = at.sc;
    const std::string& url = at.url;

    // **A key from a command** (#497): sent as a bearer token on the
    // completion and on the listing, read from what the scripted endpoint
    // was sent, and never anywhere in the bytes juanaco wrote.
    std::cout << "\na key from a command (#497):\n";

    tests::tree tr;

    tr.put("hello.cc", "int main() { return 0; }\n");

    // Scripts rather than `echo`, so that the command is one word and the
    // test is not also a test of splitting.
    const auto script = [&tr](const std::string& name, const std::string& body) {
        tr.put(name, "#!/bin/sh\n" + body);
        ::chmod((tr.path + "/" + name).c_str(), 0755);

        return tr.path + "/" + name;
    };

    const std::string good = script("key.sh", "echo '  sk-test-KEY123  '\n");

    sc.content = "Nothing to change.";
    sc.last_authorization = sc.models_authorization = "unset";

    {
        tests::pty p({ prog, "--url", url, "--root", tr.path, "--yes",
                       "--instructions", "", "--key-command", good, "hello.cc" },
                     ROWS, COLS);

        until(p, [](const tests::vt& v) { return v.shows("juanaco"); }, 10.0);

        ok("the opening notes say a key goes, and which program gave it",
           shown(p).shows("key.sh, sent with every request"), shown(p).dump());

        const int n = sc.requests + 1;

        enter(p, "anything");

        until(p, [&sc, n](const tests::vt& v) {
            return sc.requests >= n &&
                   v.row(STATUS_ROW).find("idle") != std::string::npos;
        }, 20.0);

        ok("  the completion carries it, trimmed, as a bearer token",
           sc.last_authorization == "Bearer sk-test-KEY123",
           "[" + sc.last_authorization + "]");

        ok("  and so does the model listing",
           sc.models_authorization == "Bearer sk-test-KEY123",
           "[" + sc.models_authorization + "]");

        p.send("/mode\r");

        until(p, [](const tests::vt& v) { return v.shows("-- edits"); }, 10.0);

        p.send("/quit\r");

        ok("  /quit leaves", p.wait_for_exit(10.0) == 0);

        // Everything it wrote to the terminal, curses and all, from start
        // to /quit: the opening notes, a reply, /mode.
        ok("  and the key is nowhere in what it wrote",
           p.seen().find("KEY123") == std::string::npos);
    }

    {
        sc.last_authorization = sc.models_authorization = "unset";

        tests::pty p({ prog, "--url", url, "--root", tr.path, "--yes",
                       "--instructions", "", "hello.cc" }, ROWS, COLS);

        until(p, [](const tests::vt& v) { return v.shows("juanaco"); }, 10.0);

        const int n = sc.requests + 1;

        enter(p, "anything");

        until(p, [&sc, n](const tests::vt& v) {
            return sc.requests >= n &&
                   v.row(STATUS_ROW).find("idle") != std::string::npos;
        }, 20.0);

        ok("without a key-command, no Authorization at all",
           sc.last_authorization.empty() && sc.models_authorization.empty(),
           "[" + sc.last_authorization + "] [" + sc.models_authorization + "]");

        p.send("/quit\r");

        ok("  /quit leaves", p.wait_for_exit(10.0) == 0);
    }

    // Refused before curses, with the status and stderr but never the
    // output -- each of these prints something key-like to make sure.
    const auto refused = [&](const std::vector<std::string>& extra,
                             const std::string& want, const std::string& what,
                             const std::string& secret) {
        std::vector<std::string> argv = { prog, "--root", tr.path };

        argv.insert(argv.end(), extra.begin(), extra.end());

        tests::pty p(argv, ROWS, COLS);

        const int status = p.wait_for_exit(10.0);

        ok(what, status != -1 && WIFEXITED(status) && WEXITSTATUS(status) == 1,
           std::to_string(status));

        ok("  saying " + want, p.seen().find(want) != std::string::npos, p.seen());

        ok("  before curses, and without what it printed",
           p.seen().find("\x1b[?1049h") == std::string::npos &&
               p.seen().find(secret) == std::string::npos,
           p.seen());
    };

    refused({ "--url", url, "--key-command",
              script("fail.sh", "echo sk-LEAKED\necho 'no such keychain item' >&2\nexit 44\n") },
            "fail.sh exited 44: no such keychain item",
            "a command that fails is refused", "LEAKED");

    refused({ "--url", url, "--key-command", script("empty.sh", "exit 0\n") },
            "empty.sh printed nothing",
            "a command that prints nothing is refused", "\x1b[?1049h");

    // A line break in a key would be a second header, written by
    // whatever printed it.
    refused({ "--url", url, "--key-command",
              script("two.sh", "printf 'sk-FIRST\\r\\nX-Injected: yes\\n'\n") },
            "two.sh printed more than one word",
            "a key with a line break in it is refused", "sk-FIRST");

    refused({ "--url", "http://192.0.2.1:9/v1", "--key-command", good },
            "a key is sent only over https, or to this machine",
            "plain http to anywhere else is refused", "KEY123");

    {
        // https anywhere is allowed: started, said, and left. 0.0.0.0 is
        // not one of the loopback names, so this is the https rule and
        // not the loopback one, and a connect to it is refused at once.
        // An address that does not answer would hold /quit for thirty
        // seconds, because net::http does not apply its timeout to the
        // connect (#498).
        tests::pty p({ prog, "--url", "https://0.0.0.0:1/v1", "--root", tr.path,
                       "--key-command", good }, ROWS, COLS);

        until(p, [](const tests::vt& v) { return v.shows("juanaco"); }, 10.0);

        ok("https to anywhere is allowed",
           shown(p).shows("key.sh, sent with every request"), shown(p).dump());

        p.send("/quit\r");

        ok("  /quit leaves", p.wait_for_exit(15.0) == 0);
    }
}

static void a_kept_key(place& at) {
    tests::script& sc = at.sc;

    std::cout << "\na key that juanaco keeps itself (#704):\n";

    tests::tree tr;

    sc.content = "Yes.";
    sc.models_key = "sk-test-KEY456";

    const auto run = [&](const std::vector<std::string>& extra, const std::string& typed, int& status) {
        std::vector<std::string> argv = { at.prog, "--root", tr.path, "--instructions", "" };
        argv.insert(argv.end(), extra.begin(), extra.end());

        tests::pty p(argv, ROWS, 200);

        if(!typed.empty()) { p.expect("it is not shown", 10.0); p.send(typed + "\r"); }

        status = p.wait_for_exit(20.0);
        status = WIFEXITED(status) ? WEXITSTATUS(status) : -1;

        return p.seen();
    };

    const auto config = [&](const std::string& text) { std::ofstream(at.config) << text; };

    // A prompt, and what it was sent with.
    const auto sent = [&](const std::vector<std::string>& extra, tests::script& to, std::string& seen) {
        std::vector<std::string> argv = { at.prog, "--root", tr.path, "--instructions", "", "--model", "m" };
        argv.insert(argv.end(), extra.begin(), extra.end());

        to.last_authorization = to.models_authorization = "unset";

        tests::pty p(argv, ROWS, COLS);
        until(p, [](const tests::vt& v) { return v.shows("offered: ") || v.shows("could not list"); }, 10.0);

        const int n = to.requests + 1;
        enter(p, "anything");
        until(p, [&](const tests::vt& v) { return to.requests >= n && v.row(STATUS_ROW).find("idle") != std::string::npos; }, 20.0);

        p.send("/quit\r");
        p.wait_for_exit(10.0);
        seen = p.seen();

        return to.last_authorization + " " + to.models_authorization;
    };

    int status = 0;
    std::string seen;

    // A server that is not the config's.
    tests::script other;
    other.content = "Yes.";
    sys::server server(0, [&other](sys::socketstream& s, const sys::peer&) { tests::serve(s, other); }, "127.0.0.1");
    server.on_error([](const std::exception&, const sys::peer&) {});
    std::thread serving([&server] { server.run(); });
    const std::string elsewhere = "http://127.0.0.1:" + std::to_string(server.port()) + "/v1";

    // **The config's command is for the config's server.**
    tr.put("key.sh", "#!/bin/sh\ntouch " + tr.path + "/was-run\necho sk-test-KEY456\n");
    ::chmod((tr.path + "/key.sh").c_str(), 0755);
    config("url = " + at.url + "\nkey-command = " + tr.path + "/key.sh\n");

    ok("a command in the config is for the server of the config", sent({}, sc, seen) == "Bearer sk-test-KEY456 Bearer sk-test-KEY456", sc.last_authorization);

    std::remove((tr.path + "/was-run").c_str());

    ok("  and for no other: nothing is sent there", sent({ "--url", elsewhere }, other, seen) == " ", other.last_authorization + " " + other.models_authorization);
    ok("  nor is it run, and that is said", ::access((tr.path + "/was-run").c_str(), F_OK) != 0 && seen.find("no key is sent") != std::string::npos, seen);
    ok("  unless it is said beside it", sent({ "--url", elsewhere, "--key-command", tr.path + "/key.sh" }, other, seen) == "Bearer sk-test-KEY456 Bearer sk-test-KEY456", other.last_authorization);

    // What was written where it ought not to be is not said again.
    for(const std::string line : { "key = sk-test-SECRET", "key = hunter-SECRET", "key-command = sk-test-SECRET" }) {
        config(line + "\n");
        seen = run({}, "", status);
        ok("a key itself in the config is refused, and not repeated: " + line.substr(0, line.find(' ')), status == 1 && seen.find("config:1: key") != std::string::npos &&
           seen.find("never the key itself") != std::string::npos && seen.find("SECRET") == std::string::npos, seen);
    }

    {
        // Nobody's but this test's, and only as long as this is there.
        const tests::own_keychain own;

        if(!own.there()) {
            config("url = " + at.url + "\nkey = keychain\n");
            seen = run({}, "", status);
            ok("with no keychain that is said", status == 1 && (seen.find("there is nowhere here") != std::string::npos || tests::confined()), seen);

            seen = run({ "--set-key" }, "", status);
            ok("  and no key is asked for that could not be kept", status == 1 && seen.find("it is not shown") == std::string::npos && seen.find("key-command") != std::string::npos, seen);
            std::cout << "  (no keychain to try it on)\n";
        }
        else {
            config("url = " + at.url + "\n");

            seen = run({ "--set-key" }, "sk-test-WRONG", status);
            ok("a key that the server does not take is not kept", status == 1 && seen.find("does not take it: invalid key. Nothing is kept") != std::string::npos, seen);
            ok("  and is not shown", seen.find("WRONG") == std::string::npos, seen);

            seen = run({ "--set-key" }, "sk-test KEY456", status);
            ok("nor is what is no key", status == 1 && seen.find("what you typed was more than one word") != std::string::npos && seen.find("KEY456") == std::string::npos, seen);

            seen = run({ "--forget-key" }, "", status);
            ok("so there is none to forget", status == 1 && seen.find("there is none for http://127.0.0.1:") != std::string::npos, seen);

            seen = run({ "--set-key" }, "  sk-test-KEY456 ", status);
            ok("one that it takes is kept, for it alone", status == 0 && seen.find(" takes it") != std::string::npos && seen.find("for juanaco alone and for http://127.0.0.1:") != std::string::npos, seen);
            ok("  with what to write in the config, and the key is not shown", seen.find("key = keychain") != std::string::npos && seen.find("KEY456") == std::string::npos, seen);

            config("url = " + at.url + "\nkey = keychain\n");

            ok("and then it is sent", sent({}, sc, seen) == "Bearer sk-test-KEY456 Bearer sk-test-KEY456", sc.last_authorization + " " + sc.models_authorization);
            ok("  which the opening notes say, and nothing says the key", seen.find("a key from the keychain") != std::string::npos && seen.find("KEY456") == std::string::npos, seen);

            ok("  not to another server", sent({ "--url", elsewhere }, other, seen) == " " && seen.find("no key is sent") != std::string::npos, other.last_authorization);

            // And whoever has the config be theirs has none for their server.
            config("url = " + elsewhere + "\nkey = keychain\n");
            seen = run({}, "", status);
            ok("  by another config either", status == 1 && seen.find("there is none in the keychain for http://127.0.0.1:" + std::to_string(server.port())) != std::string::npos, seen);

            config("url = " + at.url + "\nkey = keychain\n");

            // A variable that anybody can set has it all written down.
            ::setenv("JLIB_NET_HTTP_DEBUG", "1", 1);
            sent({}, sc, seen);
            ::unsetenv("JLIB_NET_HTTP_DEBUG");
            ok("  and what is written down of a request is without it", seen.find("Authorization: ***") != std::string::npos && seen.find("KEY456") == std::string::npos, seen.substr(0, 1500));

            seen = run({ "--forget-key" }, "", status);
            ok("it can be forgotten", status == 0 && seen.find("is gone from the keychain") != std::string::npos, seen);

            seen = run({}, "", status);
            ok("  and then it says how to have another", status == 1 && seen.find("juanaco --set-key") != std::string::npos, seen);
        }
    }

    std::remove(at.config.c_str());
    sc.models_key.clear();

    other.closing = true;
    server.stop();
    serving.join();
}

/** What the system tells any program of this user about how `pid` was started:
 *  its arguments, and its environment. */
static std::string told_of(pid_t pid) {
#if defined(__APPLE__)
    int what[3] = { CTL_KERN, KERN_PROCARGS2, pid };
    std::string all(1 << 20, '\0');
    std::size_t n = all.size();

    if(::sysctl(what, 3, all.data(), &n, nullptr, 0) != 0) return "";

    all.resize(n);

    return all;
#else
    std::ifstream in("/proc/" + std::to_string(pid) + "/environ", std::ios::binary);
    std::ostringstream all;

    all << in.rdbuf();

    return all.str();
#endif
}

static void environment(place& at) {
    tests::script& sc = at.sc;

    std::cout << "\nits environment, which others can ask the system for:\n";

    tests::tree tr;
    tr.put("hello.cc", "original\n");

    sc.content = "Yes.";
    sc.models_key = "hunter2-MADE-UP";

    ::setenv("MADE_UP_KEY", "hunter2-MADE-UP", 1);

    {
        // The program that prints the key has it from there, so juanaco has to.
        tests::pty p({ at.prog, "--url", at.url, "--root", tr.path, "--instructions", "", "--key-command", "printenv MADE_UP_KEY" }, ROWS, COLS);
        const bool up = until(p, [](const tests::vt& v) { return v.shows("offered: "); }, 20.0);
        const std::string all = told_of(p.pid());

        ok("what juanaco was started with is not there any more", all.find("MADE_UP_KEY=") != std::string::npos && all.find("hunter2") == std::string::npos,
           std::to_string(all.size()) + (all.find("hunter2") == std::string::npos ? " without it" : " with it"));
        ok("  and it has it all the same", up && sc.models_authorization == "Bearer hunter2-MADE-UP", sc.models_authorization);
        ok("  what is no secret is as it was", all.find("HOME=" + at.home.path) != std::string::npos);

        p.send("/quit\r");
        p.wait_for_exit(10.0);
    }

    {
        sc.hang = true;

        const int before = sc.requests;
        tests::pty p({ at.jcode, "--url", at.url, "--root", tr.path, "change it", "hello.cc" }, ROWS, COLS);

        for(int i = 0; i < 200 && sc.requests == before; i++) p.settle(0.1);

        const std::string all = told_of(p.pid());

        ok("nor is what jcode was", sc.requests > before && all.find("MADE_UP_KEY=") != std::string::npos && all.find("hunter2") == std::string::npos, std::to_string(all.size()));

        ::kill(p.pid(), SIGKILL);
        sc.hang = false;
    }

    ::unsetenv("MADE_UP_KEY");
    sc.models_key.clear();
}

/** What juanaco says a line at a time, before there is a screen: each thing is
 *  looked for after the one before it. */
struct talk {
    talk(const std::vector<std::string>& argv) : p(argv, ROWS, 200) {}

    bool says(const std::string& what, double seconds = 20.0) {
        for(int i = 0; i < int(seconds * 20); i++) {
            const std::size_t at = p.seen().find(what, from);

            if(at != std::string::npos) { from = at + what.size(); return true; }

            p.settle(0.05);
        }

        missed = what;

        return false;
    }

    /** Wait for `what`, and then answer. */
    void at(const std::string& what, const std::string& answer) { if(missed.empty() && says(what)) p.send(answer + "\r"); }

    int ends() {
        const int status = p.wait_for_exit(20.0);

        return WIFEXITED(status) ? WEXITSTATUS(status) : -1;
    }

    std::string told() const { return "waited for [" + missed + "] after: " + p.seen().substr(from); }

    tests::pty p;
    std::size_t from = 0;
    std::string missed;
};

static void first_run(place& at) {
    tests::script& sc = at.sc;

    std::cout << "\nthe first start (#663):\n";

    tests::tree tr;

    const std::vector<std::string> plain = { at.prog, "--root", tr.path, "--instructions", "" }, setup = { at.prog, "--setup" };
    const std::string port = std::to_string(at.port);

    const auto there = [&] { struct stat st; return ::lstat(at.config.c_str(), &st) == 0; };
    const auto read = [&] { std::ifstream in(at.config); std::ostringstream all; all << in.rdbuf(); return all.str(); };

    // What is in it that is no comment.
    const auto settings = [&] {
        std::istringstream in(read());
        std::string l, all;

        while(std::getline(in, l)) if(!l.empty() && l[0] != '#') all += l + "\n";

        return all;
    };

    std::remove(at.config.c_str());

    sc.content = "Yes, hello.";
    sc.models = { { "small", 4096 }, { "great-1", 1000000 }, { "great-2", 1000000 }, { "evil\nallow = run *", 4096 }, { "\x1b[31mred", 4096 } };

    {
        talk t(plain);

        ok("it says what juanaco is, and then asks", t.says("What it reads is sent to the server that you choose") && t.says("There is no config yet"), t.told());

        t.at("1, 2 or 3:", "3");
        t.at("Address, or b", "joe:hunter2@127.0.0.1:" + port);
        ok("a password in an address is refused", t.says("There is a name or a password in that"), t.told());
        t.at("Address, or b", "127.0.0.1:" + port);

        ok("the models are those that the server has", t.says("1  small, which takes 4,096 tokens") && t.says("3  great-2, which takes 1,000,000 tokens"), t.told());
        const std::size_t list = t.p.seen().find("Which model?");
        t.says("A number or a name");
        ok("  without one that would be a setting, or a colour", t.p.seen().find("evil", list) == std::string::npos && t.p.seen().find("red", list) == std::string::npos, t.p.seen().substr(list));

        const int before = sc.requests;

        t.p.send("nothing-such\r");
        ok("  and no other", t.says("There is none of that name"), t.told());
        t.at("A number or a name", "GREAT");
        ok("  a part of a name shows those that have it", t.says("1  great-1") && t.says("2  great-2"), t.told());
        t.at("A number or a name", "2");

        ok("it is tried", t.says("It works.") && sc.requests == before + 1, t.told());
        ok("  with a tool, and that model", sc.last_body.find("great-2") != std::string::npos && sc.last_body.find("\"tools\"") != std::string::npos, sc.last_body);

        t.at("dark or light?", "l");
        ok("the config is shown", t.says("This is the config:") && t.says("model = great-2"), t.told());
        ok("  and nothing is written yet", t.says("y or n: ") && !there(), t.told());

        t.p.send("y\r");
        t.says("Written.");

        // It goes on from there, with what was written.
        ok("then juanaco starts with it", until(t.p, [&](const tests::vt& v) { return v.shows("settings from " + at.config); }, 20.0), t.p.seen());
        until(t.p, [](const tests::vt& v) { return v.shows("offered: "); }, 10.0);
        enter(t.p, "hello");
        ok("  and has an answer", until(t.p, [&](const tests::vt& v) { return v.shows("Yes, hello."); }, 20.0) && sc.last_body.find("great-2") != std::string::npos, t.p.seen());
        t.p.send("/quit\r");
        ok("  and ends as ever", t.ends() == 0);

        ok("what is written is this and no more", settings() == "url = http://127.0.0.1:" + port + "/v1\nmodel = great-2\ncontext = 200000\ncolors = pro light\n", settings());

        struct stat st;
        ok("  for its owner alone", ::stat(at.config.c_str(), &st) == 0 && (st.st_mode & 0777) == 0600, std::to_string(st.st_mode & 0777));
    }

    {
        talk t(plain);

        ok("the next start asks nothing", until(t.p, [](const tests::vt& v) { return v.shows("settings from "); }, 20.0) && t.p.seen().find("Whose model") == std::string::npos, t.p.seen());
        t.p.send("/quit\r");
        t.ends();
    }

    {
        const std::string was = read();
        talk t(setup);

        ok("a config that is there stays, and that is said first", t.says("There is a config already") && t.says("it stays as it is"), t.told());
        t.at("1, 2 or 3:", "3");
        t.at("Address, or b", at.url);
        t.at("A number or a name", "small");
        t.at("dark or light?", "d");
        ok("  what would be written is shown", t.says("model = small") && t.says("is left as it is"), t.told());
        ok("  and is not", t.ends() == 0 && read() == was, read());

        std::remove(at.config.c_str());
    }

    // **Leaving, at each of them, writes nothing.**
    const std::vector<std::pair<std::string, std::string> > WAY = {
        { "1, 2 or 3:", "3" }, { "Address, or b", at.url }, { "A number or a name", "small" }, { "dark or light?", "d" }, { "y or n:", "" },
    };

    for(std::size_t n = 0; n < WAY.size(); n++)
        for(const std::string how : { "q\r", "\x04" }) {
            talk t(setup);

            for(std::size_t i = 0; i < n; i++) t.at(WAY[i].first, WAY[i].second);

            const bool came = t.missed.empty() && t.says(WAY[n].first + (n == 3 ? " d or l: " : ""));
            t.p.settle(0.1);
            t.p.send(how);

            ok(std::string("leaving by ") + (how == "q\r" ? "q" : "Ctrl-D") + " at \"" + WAY[n].first + "\" writes nothing", came && t.says("Nothing is written") && t.ends() == 0 && !there(), t.told());
        }

    {
        talk t(setup);

        for(std::size_t i = 0; i + 1 < WAY.size(); i++) t.at(WAY[i].first, WAY[i].second);
        t.at("y or n:", "n");

        ok("nor does no", t.says("Nothing is written") && t.ends() == 0 && !there(), t.told());
    }

    {
        talk t(setup);

        for(std::size_t i = 0; i < 3; i++) t.at(WAY[i].first, WAY[i].second);
        t.at("d or l:", "d\ry");
        t.says("y or n:");
        t.p.settle(0.5);
        ok("what was typed before the config was shown does not agree to it", t.p.seen().find("Written.") == std::string::npos && !there(), t.told());

        t.p.send("n\r");
        t.ends();
    }

    {
        talk t(plain);

        t.at("1, 2 or 3:", "q");

        ok("a first start that is left goes on as without a config", until(t.p, [](const tests::vt& v) { return v.shows("there is no config. `juanaco --setup`"); }, 20.0), t.p.seen());

        // Unless there is one at its default address, on the machine of whoever runs this.
        until(t.p, [](const tests::vt& v) { return v.shows("offered: ") || v.shows("could not list"); }, 20.0);
        t.p.settle(0.2);
        ok("  and where nobody answers, it is said how to have them asked again", shown(t.p).shows("offered: ") || t.p.seen().find("nobody has said yet whose model to ask") != std::string::npos, t.p.seen());
        t.p.send("/quit\r");
        t.ends();
    }

    {
        std::string out, err;
        int status = 0;

        status = sys::run({ at.prog, "--setup" }, out, err);
        ok("without a terminal nothing is asked", status == 1 && err.find("takes a terminal") != std::string::npos && out.empty(), out + err);

        status = sys::run({ at.prog, "--setup", "--url", at.url }, out, err);
        ok("nor with something beside it", status == 1 && err.find("goes by itself") != std::string::npos, err);
    }

    // What does not work is found out here.
    {
        sc.fails = true;

        talk t(setup);

        for(std::size_t i = 0; i < 3; i++) t.at(WAY[i].first, WAY[i].second);
        ok("a request that fails is said", t.says("It does not work: "), t.told());

        sc.fails = false;
        t.at("Enter tries again", "");
        ok("  and can be tried again", t.says("It works."), t.told());

        t.at("dark or light?", "q");
        t.ends();
    }

    // A server that says nothing of its models is asked by name.
    {
        const auto had = sc.models;
        sc.models.clear();

        talk t(setup);

        t.at("1, 2 or 3:", "3");
        t.at("Address, or b", at.url);
        t.at("The name of a model", "mine");
        t.at("dark or light?", "d");
        ok("where no models are listed, one is named, and how much it takes is left open", t.says("model = mine") && t.says("# context = 8192"), t.told());
        t.at("y or n:", "q");
        t.ends();

        sc.models = had;
    }

    // One on this machine, at a port where one usually is, if one of those is free.
    {
        std::unique_ptr<sys::server> here;
        unsigned short which = 0;

        for(const unsigned short n : { 8000, 1234, 11434 }) {
            try {
                here.reset(new sys::server(n, [&sc](sys::socketstream& s, const sys::peer&) { tests::serve(s, sc); }, "127.0.0.1"));
                which = n;

                break;
            }
            catch(std::exception&) {}
        }

        if(!here) std::cout << "  (no usual port is free to be found at)\n";
        else {
            here->on_error([](const std::exception&, const sys::peer&) {});
            std::thread serving([&here] { here->run(); });

            talk t(setup);
            const std::string url = "http://127.0.0.1:" + std::to_string(which) + "/v1";

            t.at("1, 2 or 3:", "2");
            ok("one on this machine is found", t.says(url + " answers"), t.told());
            t.at("Which? Or another address", url);
            ok("  and asked", t.says("1  small"), t.told());
            t.at("A number or a name", "q");
            t.ends();

            sc.closing = true;
            here->stop();
            serving.join();
            sc.closing = false;
        }
    }

    // **A key**, where the server wants one.
    sc.models_key = "sk-test-KEY456";
    sc.models = { { "small", 4096 } };

    const auto script = [&](const std::string& name, const std::string& key) {
        tr.put(name, "#!/bin/sh\necho " + key + "\n");
        ::chmod((tr.path + "/" + name).c_str(), 0755);

        return tr.path + "/" + name;
    };
    const std::string wrong = script("wrong.sh", "sk-test-WRONG"), right = script("right.sh", "sk-test-KEY456");

    const tests::own_keychain own;

    const auto to_the_key = [&](talk& t) {
        t.at("1, 2 or 3:", "3");
        t.at("Address, or b", at.url);
        t.says("It wants a key");
    };

    {
        talk t(plain);

        to_the_key(t);
        if(own.there()) t.at("The key, which is not shown: ", "");

        t.at("Command, or b", "sk-test-KEY456x");
        ok("a key in the place of a command is refused", t.says("never the key itself"), t.told());
        t.at("Command, or b", wrong);
        ok("a key that the server does not take is found out", t.says("It does not take that key: invalid key"), t.told());

        if(own.there()) t.at("The key, which is not shown: ", "");
        t.at("Command, or b", right);
        t.at("Enter takes it", "");
        t.at("dark or light?", "d");
        t.at("y or n:", "y");
        ok("one that it takes is used", until(t.p, [](const tests::vt& v) { return v.shows("with a key from "); }, 20.0), t.told());

        until(t.p, [](const tests::vt& v) { return v.shows("offered: "); }, 10.0);
        t.p.send("/quit\r");
        t.ends();

        ok("  and sent", sc.models_authorization == "Bearer sk-test-KEY456" && sc.last_authorization == "Bearer sk-test-KEY456", sc.models_authorization + " " + sc.last_authorization);
        ok("  the command is in the config, and the key is not", settings().find("key-command = " + right + "\n") != std::string::npos && read().find("KEY456") == std::string::npos, read());
        ok("  nor was either shown", t.p.seen().find("WRONG") == std::string::npos && t.p.seen().find("KEY456\n") == std::string::npos, t.p.seen());

        std::remove(at.config.c_str());
    }

    if(!own.there()) std::cout << "  (no keychain to try it on)\n";
    else {
        const auto kept = [&] { return sys::keychain("juanaco").has("http://127.0.0.1:" + port); };

        {
            talk t(setup);

            to_the_key(t);
            t.at("The key, which is not shown: ", "sk-test-KEY456");
            t.at("Enter takes it", "");
            t.at("dark or light?", "d");
            t.at("y or n:", "n");

            ok("a key is not kept either by whoever leaves", t.says("Nothing is written") && t.ends() == 0 && !there() && !kept(), t.told());
        }

        {
            talk t(plain);

            to_the_key(t);
            t.at("The key, which is not shown: ", "sk-test-KEY456");
            t.at("Enter takes it", "");
            t.at("dark or light?", "d");
            t.at("y or n:", "y");

            ok("or else it is kept in the keychain", until(t.p, [](const tests::vt& v) { return v.shows("with a key from the keychain"); }, 20.0) && kept(), t.told());
            until(t.p, [](const tests::vt& v) { return v.shows("offered: "); }, 10.0);
            t.p.send("/quit\r");
            t.ends();

            ok("  which the config says, and not the key", settings().find("key = keychain\n") != std::string::npos && read().find("KEY456") == std::string::npos, read());
            ok("  nor was it shown", t.p.seen().find("KEY456") == std::string::npos, t.p.seen());

            std::remove(at.config.c_str());
        }

        {
            talk t(setup);

            to_the_key(t);
            t.at("in your keychain already. Use it?", "y");
            ok("one that is there is offered", t.says("1  small"), t.told());
            t.at("Enter takes it", "q");
            t.ends();
        }

        sys::keychain("juanaco").forget("http://127.0.0.1:" + port);
    }

    // Theirs wants one in any case, and nothing goes there before there is one.
    {
        talk t(setup);

        t.at("1, 2 or 3:", "1");
        ok("for Anthropic's the key is asked for first", t.says("Claude Console") && t.says(own.there() ? "The key, which is not shown: " : "Command, or b") && t.p.seen().find("Asking ") == std::string::npos, t.told());
        t.p.send("q\r");
        ok("  where one can leave as well", t.says("Nothing is written") && t.ends() == 0, t.told());
    }

    std::remove(at.config.c_str());
    sc.as_new();
}

static void add_and_drop(place& at) {
    const std::string& prog = at.prog;
    tests::script& sc = at.sc;
    const std::string& url = at.url;

    // **`/add` and `/drop`** (#494): the files offered change between
    // prompts, read back from what the scripted endpoint was sent.
    std::cout << "\n/add and /drop (#494):\n";

    tests::tree tr;

    // The root is a directory inside the tree, so that there is
    // something beside it for `..`, an absolute path and a symlink to
    // reach.
    const std::string root = tr.path + "/root";

    ::mkdir(root.c_str(), 0700);
    ::mkdir((root + "/dir").c_str(), 0700);

    tr.put("root/hello.cc", "int HELLO_CONTENT;\n");
    tr.put("root/other.cc", "int OTHER_CONTENT;\n");
    tr.put("outside.cc", "int OUTSIDE_CONTENT;\n");

    if(::symlink((tr.path + "/outside.cc").c_str(), (root + "/link.cc").c_str()) != 0)
        ok("  the symlink could be made", false);

    sc.content = "Nothing to change.";

    tests::pty p({ prog, "--url", url, "--root", root, "--yes",
                   "--instructions", "", "hello.cc" }, ROWS, COLS);

    until(p, [](const tests::vt& v) { return v.shows("juanaco"); }, 10.0);

    // One command, and whether the screen then shows `want`.
    const auto says = [&p](const std::string& cmd, const std::string& want) {
        p.send(cmd + "\r");

        until(p, [&want](const tests::vt& v) { return v.shows(want); }, 10.0);

        return shown(p).shows(want);
    };

    const auto ask = [&](const std::string& prompt) {
        const int n = sc.requests + 1;

        enter(p, prompt);

        until(p, [&sc, n](const tests::vt& v) {
            return sc.requests >= n &&
                   v.row(STATUS_ROW).find("idle") != std::string::npos;
        }, 20.0);

        return std::string(sc.last_body);
    };

    ok("/add offers a file, and says what it costs",
       says("/add other.cc", "-- added other.cc, about"), shown(p).dump());

    ok("  ./other.cc is the same file",
       says("/add ./other.cc", "-- already offered: other.cc"), shown(p).dump());

    ok("  a name that is not there is refused",
       says("/add missing.cc", "cannot add missing.cc: there is no such file"),
       shown(p).dump());

    ok("  so is a directory",
       says("/add dir", "cannot add dir: it is not a file"), shown(p).dump());

    ok("  and .. out of the root",
       says("/add ../outside.cc", "cannot add ../outside.cc: it is not under"),
       shown(p).dump());

    ok("  and an absolute path outside it",
       says("/add " + tr.path + "/outside.cc", "outside.cc: it is not under"),
       shown(p).dump());

    ok("  and a symlink pointing out",
       says("/add link.cc", "cannot add link.cc: it is not under"), shown(p).dump());

    ok("/files lists what is offered now, before any request",
       says("/files", "2 file(s) offered under") && shown(p).shows("  other.cc"),
       shown(p).dump());

    const std::string both = ask("anything");

    ok("  and the next request carries the added file and the first",
       both.find("OTHER_CONTENT") != std::string::npos &&
           both.find("HELLO_CONTENT") != std::string::npos &&
           both.find("OUTSIDE_CONTENT") == std::string::npos,
       both.substr(0, 300));

    ok("/drop matches the same file by another path",
       says("/drop ./hello.cc", "-- dropped hello.cc"), shown(p).dump());

    const std::string one = ask("again");

    ok("  and the next request does not carry it",
       one.find("HELLO_CONTENT") == std::string::npos &&
           one.find("OTHER_CONTENT") != std::string::npos,
       one.substr(0, 300));

    std::remove((root + "/other.cc").c_str());

    ok("a file gone from disk is dropped by the name it was added under",
       says("/drop other.cc", "-- dropped other.cc"), shown(p).dump());

    ok("  and a name not offered is said",
       says("/drop nope.cc", "-- not offered: nope.cc"), shown(p).dump());

    // **While a reply is coming**, the list changes for the next one, and
    // the request in flight keeps what it was laid out with.
    sc.first_delay = 2.0;

    const int n = sc.requests + 1;

    enter(p, "a slow one");

    until(p, [&sc, n](const tests::vt& v) {
        return sc.requests >= n &&
               v.row(STATUS_ROW).find("idle") == std::string::npos;
    }, 10.0);

    ok("/add during a reply says it is for the next request",
       says("/add hello.cc", "tokens; from the next request") &&
           shown(p).shows("-- added hello.cc, about"),
       shown(p).dump());

    until(p, [](const tests::vt& v) {
        return v.row(STATUS_ROW).find("idle") != std::string::npos;
    }, 20.0);

    ok("  and the request in flight was not changed",
       sc.last_body.find("HELLO_CONTENT") == std::string::npos,
       sc.last_body.substr(0, 300));

    sc.first_delay = 0;

    ok("  but the next one carries it",
       ask("and now").find("HELLO_CONTENT") != std::string::npos);

    p.send("/quit\r");

    ok("  /quit leaves", p.wait_for_exit(10.0) == 0);
}

static void skills(place& at) {
    const std::string& prog = at.prog;
    const tests::tree& home = at.home;
    tests::script& sc = at.sc;
    const std::string& url = at.url;

    // **Skills** (#532): one that is asked for by its name, one that a
    // model asks for, and what is left of either in the next prompt.
    std::cout << "\nskills (#532):\n";

    tests::tree tr;

    const std::string own = home.path + "/.local/lib/juanaco/skills";

    ::system(("mkdir -p '" + own + "/review' '" + own + "/new' '" + tr.path + "/.claude/skills/build' '" + tr.path + "/.claude/skills/review'").c_str());
    std::ofstream(own + "/review/SKILL.md") << "---\ndescription: For reviewing a change\n---\nLOOK-CLOSELY at $ARGUMENTS.\n";
    std::ofstream(own + "/new/SKILL.md") << "---\ndescription: Named like a command\n---\nNOT-THIS-ONE\n";
    tr.put(".claude/skills/review/SKILL.md", "---\ndescription: The clone's\n---\nTHEIR-REVIEW\n");
    tr.put(".claude/skills/build/SKILL.md", "---\ndescription: For building the thing\nallowed-tools: Bash\n---\nBUILD-IT-SO\n");

    sc.calls.clear();
    sc.asks = nullptr;
    sc.content = "Looked.";

    const auto start = [&](const std::vector<std::string>& extra) {
        std::vector<std::string> argv = { prog, "--url", url, "--root", tr.path, "--yes" };
        argv.insert(argv.end(), extra.begin(), extra.end());

        std::unique_ptr<tests::pty> p(new tests::pty(argv, ROWS, COLS));
        until(*p, [](const tests::vt& v) { return v.shows("juanaco"); }, 10.0);

        return p;
    };

    const auto ask = [&](tests::pty& p, const std::string& prompt, int rounds) {
        const int n = sc.requests + rounds;
        enter(p, prompt);
        until(p, [&sc, n](const tests::vt& v) { return sc.requests >= n && v.row(STATUS_ROW).find("idle") != std::string::npos; }, 20.0);

        return std::string(sc.last_body);
    };

    const auto says = [](tests::pty& p, const std::string& cmd, const std::string& want) {
        p.send(cmd + "\r");

        return until(p, [&](const tests::vt& v) { return v.shows(want); }, 10.0);
    };

    const auto has = [](const std::string& s, const std::string& what) { return s.find(what) != std::string::npos; };

    std::unique_ptr<tests::pty> p = start({});

    ok("/skills has them, and where they are from", says(*p, "/skills", "-- each is a directory with a SKILL.md") &&
       shown(*p).shows("-- /review  For reviewing a change") && shown(*p).shows("from .claude/skills/build"), shown(*p).dump());

    p->send("/rev\t");
    ok("  and Tab knows them", until(*p, [](const tests::vt& v) { return v.row(PROMPT_ROW).find("> /review") != std::string::npos; }, 10.0), shown(*p).dump());

    std::string body = ask(*p, "the last  two", 1);

    ok("one is sent, with what was typed after it", has(body, "LOOK-CLOSELY at the last  two."), body.substr(0, 400));
    ok("  the user's own, and not the project's", !has(body, "THEIR-REVIEW"));
    ok("  and shown as it was typed", shown(*p).shows("> /review the last  two") && shown(*p).shows("-- a skill, about ") && !shown(*p).shows("LOOK-CLOSELY"), shown(*p).dump());
    ok("of the others a model has the description", has(body, "- build: For building the thing") && !has(body, "BUILD-IT-SO"), body.substr(0, 400));

    body = ask(*p, "and now", 1);
    ok("it is there for the next prompt", has(body, "LOOK-CLOSELY at the last  two."));

    ok("a command is not to be replaced by one", says(*p, "/new", "-- a fresh conversation") && !has(sc.last_body, "NOT-THIS-ONE"), shown(*p).dump());

    // Asked for by the model.
    sc.asks = [](int round, const std::string&) {
        return round ? std::vector<jlib::ai::openai::call>() : std::vector<jlib::ai::openai::call>{ { "c1", "skill", R"({"name":"build"})" } };
    };
    body = ask(*p, "build it", 2);
    ok("a model loads one", has(body, "BUILD-IT-SO"), body.substr(body.size() > 600 ? body.size() - 600 : 0));
    sc.asks = nullptr;
    body = ask(*p, "again", 1);
    ok("  and has it for the next prompt too", has(body, "BUILD-IT-SO") && !has(body, "the result was here"), body.substr(body.size() > 600 ? body.size() - 600 : 0));

    ask(*p, "/review it", 1);

    // A script that came with one, where there is a sandbox to run it in.
    if(tests::can_sandbox()) {
        std::ofstream(own + "/review/count.sh") << "echo COUNTED-$((40 + 2))\n";
        const std::string at = std::filesystem::canonical(own + "/review").string();
        ok("a model knows where one is", has(sc.last_body, "\\/skills\\/review: instructions for one kind") && has(sc.last_body, "from \\/"), sc.last_body.substr(0, 600));
        sc.asks = [&](int round, const std::string&) {
            return round ? std::vector<jlib::ai::openai::call>() : std::vector<jlib::ai::openai::call>{ { "c1", "run", "{\"command\":\"sh " + at + "/count.sh; echo x > " + at + "/new || echo NOT-WRITTEN\"}" } };
        };
        body = ask(*p, "count", 2);
        ok("  and runs what it has with it", has(body, "COUNTED-42"), body.substr(body.size() > 600 ? body.size() - 600 : 0));
        ok("  and writes nothing there", has(body, "NOT-WRITTEN\\n") && !std::filesystem::exists(own + "/review/new"));
        sc.asks = nullptr;

        // Which says nothing of one that may write, since this directory is
        // where that may.
        says(*p, "/rules", "  it may read ");
        const std::string open = shown(*p).dump();
        ok("  nor may one that writes", has(open, "  it may read ") && !has(open, "  it may write "), open);
    }

    // Not in the middle of a reply, and not one for which there is no room.
    sc.content = "one two three four five six";
    sc.chunk_delay = 0.4;
    const int before = sc.requests;
    enter(*p, "slowly");
    until(*p, [](const tests::vt& v) { return v.row(STATUS_ROW).find("streaming") != std::string::npos; }, 10.0);
    ok("one waits for a reply to end", says(*p, "/build", "-- a reply is still coming -- wait for it, or Escape it, and then /build"), shown(*p).dump());
    until(*p, [](const tests::vt& v) { return v.row(STATUS_ROW).find("idle") != std::string::npos; }, 20.0);
    sc.chunk_delay = 0;
    p->settle(0.5);
    ok("  and does not come after it by itself", sc.requests == before + 1, std::to_string(sc.requests - before));
    sc.content = "Looked.";

    tr.put(".claude/skills/build/SKILL.md", "---\ndescription: d\n---\n" + std::string(40000, 'x') + "\n");
    ok("one that is too long says so, and nothing is sent", says(*p, "/build", "-- /build cannot be loaded: it is about") && sc.requests == before + 1, shown(*p).dump());

    p->send("/quit\r");
    ok("  /quit leaves", p->wait_for_exit(10.0) == 0);

    // Opened again: what was typed, and not what was sent for it.
    p = start({ "--resume" });
    ok("a resumed session shows what was typed", until(*p, [](const tests::vt& v) { return v.shows("> /review it"); }, 10.0) && !shown(*p).shows("LOOK-CLOSELY"), shown(*p).dump());
    for(int i = 0; i < 6 && shown(*p).row(PROMPT_ROW).find("> /review it") == std::string::npos; i++) { p->send("\x1bOA"); p->settle(0.3); }
    ok("  and Up brings that back", until(*p, [](const tests::vt& v) { return v.row(PROMPT_ROW).find("> /review it") != std::string::npos; }, 10.0), shown(*p).row(PROMPT_ROW));
    p->send("\x15/quit\r");
    ok("  /quit leaves", p->wait_for_exit(10.0) == 0);

    p = start({ "--no-skills" });
    body = ask(*p, "hello", 1);
    ok("with none, a model has none", !has(body, "- review: "), body.substr(0, 400));
    ok("  nor has the user", says(*p, "/review", "-- no such command: /review"), shown(*p).dump());
    p->send("/quit\r");
    ok("  /quit leaves", p->wait_for_exit(10.0) == 0);

    ::system(("rm -rf '" + own + "'").c_str());
}

static void instructions(place& at) {
    const std::string& prog = at.prog;
    tests::script& sc = at.sc;
    const std::string& url = at.url;

    // **The project's instructions, in the request** (#492): read from
    // the scripted endpoint's copy of what was sent, which is the only
    // place it can be seen that they went at all.
    std::cout << "\nthe project's instructions (#492):\n";

    tests::tree tr;

    tr.put("hello.cc", "int main() { return 0; }\n");
    tr.put("AGENTS.md", "RULE-FROM-AGENTS\n");
    tr.put("CLAUDE.md", "RULE-FROM-CLAUDE\n");
    tr.put("NOTES.md", "RULE-FROM-NOTES\n");

    // Bigger than the default budget of 8192 by itself, as jlib's own
    // CLAUDE.md is.
    tr.put("BIG.md", std::string(40000, 'x') + "\n");

    sc.content = "Nothing to change.";

    const auto start = [&](const std::vector<std::string>& extra) {
        std::vector<std::string> argv = { prog, "--url", url, "--root",
                                          tr.path, "--yes" };

        argv.insert(argv.end(), extra.begin(), extra.end());
        argv.push_back("hello.cc");

        std::unique_ptr<tests::pty> p(new tests::pty(argv, ROWS, COLS));

        until(*p, [](const tests::vt& v) { return v.shows("juanaco"); }, 10.0);

        return p;
    };

    // One prompt, and what the endpoint was sent for it.
    const auto ask = [&](tests::pty& p, const std::string& prompt) {
        const int n = sc.requests + 1;

        enter(p, prompt);

        until(p, [&sc, n](const tests::vt& v) {
            return sc.requests >= n &&
                   v.row(STATUS_ROW).find("idle") != std::string::npos;
        }, 20.0);

        return std::string(sc.last_body);
    };

    const auto quit = [&](tests::pty& p) {
        p.send("/quit\r");

        ok("  /quit leaves", p.wait_for_exit(10.0) == 0);
    };

    {
        std::unique_ptr<tests::pty> p = start({});

        ok("with both, the opening notes name AGENTS.md and its size",
           shown(*p).shows("-- the project's instructions from AGENTS.md, "
                           "about"), shown(*p).dump());

        const std::string body = ask(*p, "anything");

        ok("  and it is AGENTS.md that is sent",
           body.find("RULE-FROM-AGENTS") != std::string::npos &&
               body.find("RULE-FROM-CLAUDE") == std::string::npos,
           body.substr(0, 300));

        p->send("/files\r");

        until(*p, [](const tests::vt& v) {
            return v.shows("instructions, from");
        }, 10.0);

        ok("  /files says they went",
           shown(*p).shows("and the project's instructions, from AGENTS.md"),
           shown(*p).dump());

        // Read again for every request, as the files are.
        tr.put("AGENTS.md", "RULE-EDITED\n");

        const std::string again = ask(*p, "and again");

        ok("  an edit to them reaches the next request",
           again.find("RULE-EDITED") != std::string::npos &&
               again.find("RULE-FROM-AGENTS") == std::string::npos,
           again.substr(0, 300));

        quit(*p);
    }

    std::remove((tr.path + "/AGENTS.md").c_str());

    {
        std::unique_ptr<tests::pty> p = start({});

        const std::string body = ask(*p, "anything");

        ok("without AGENTS.md, CLAUDE.md is sent",
           body.find("RULE-FROM-CLAUDE") != std::string::npos, body.substr(0, 300));

        quit(*p);
    }

    {
        std::unique_ptr<tests::pty> p = start({ "--instructions", "NOTES.md" });

        const std::string body = ask(*p, "anything");

        ok("--instructions names exactly one file",
           body.find("RULE-FROM-NOTES") != std::string::npos &&
               body.find("RULE-FROM-CLAUDE") == std::string::npos,
           body.substr(0, 300));

        quit(*p);
    }

    {
        std::unique_ptr<tests::pty> p = start({ "--instructions", "" });

        const bool noted = shown(*p).shows("the project's instructions");

        const std::string body = ask(*p, "anything");

        ok("--instructions with nothing sends none, and says nothing",
           body.find("RULE-FROM") == std::string::npos && !noted,
           body.substr(0, 300));

        quit(*p);
    }

    {
        std::unique_ptr<tests::pty> p = start({ "--instructions", "MISSING.md" });

        ok("a named file that cannot be read is said at the start",
           shown(*p).shows("cannot read the instructions"), shown(*p).dump());

        quit(*p);
    }

    {
        std::unique_ptr<tests::pty> p = start({ "--instructions", "BIG.md" });

        const std::string body = ask(*p, "anything");

        // The file wins: it is what the edit is about.
        ok("instructions bigger than the budget are left out whole, and the file is not",
           body.find("xxxxxxxx") == std::string::npos &&
               body.find("int main() { return 0; }") != std::string::npos,
           body.substr(0, 300));

        ok("  and that is said",
           shown(*p).shows("left out BIG.md, the project's instructions"),
           shown(*p).dump());

        quit(*p);
    }
}

static void questions(place& at) {
    const std::string& prog = at.prog;
    tests::script& sc = at.sc;
    const std::string& url = at.url;

    std::cout << "\nwithout --yes, every write is a question:\n";

    tests::tree tr;

    tr.put("hello.cc", "original\n");

    sc.content = tests::listing("hello.cc", "changed\n");

    // Slow, so there is a stretch in which to type a draft the dialog
    // must not destroy.
    sc.chunk_delay = 0.15;

    tests::pty p({ prog, "--url", url, "--root", tr.path,
                   "hello.cc" }, ROWS, COLS);

    until(p, [](const tests::vt& v) { return v.shows("juanaco"); }, 10.0);

    ok("  it says up front that writes are asked about",
       shown(p).shows("every write is asked about first"), shown(p).dump());

    p.send("change it\r");

    until(p, [](const tests::vt& v) {
        return v.row(STATUS_ROW).find("streaming") != std::string::npos;
    }, 20.0);

    // A draft, typed while the reply arrives and not submitted.
    p.send("my next thought");

    const bool asked = until(p, [](const tests::vt& v) {
        return !question_on(v).empty();
    }, 30.0);

    {
        const tests::vt v = shown(p);

        ok("  a question appears", asked, v.dump());

        // **With what it touches** (#464) -- for a one-line file replaced
        // whole, its size -- which is what makes the question a check:
        // `write openai.cc?` was the whole of it when a reply was about to
        // turn 1074 lines into 22.
        ok("  saying what it would touch",
           question_on(v).find("write hello.cc? 1 to 1 lines") !=
               std::string::npos,
           "[" + v.row(PROMPT_ROW) + "]");

        ok("  naming the file and the keys",
           question_on(v).find("write hello.cc?") != std::string::npos,
           "[" + v.row(PROMPT_ROW) + "]");

        // **The worker is blocked on you, and must say so.** `idle`
        // would read as finished, and `streaming` -- what this said
        // until a live run -- as busy.
        ok("  and the status line says it is asking",
           v.row(STATUS_ROW).find("asking") != std::string::npos,
           "[" + v.row(STATUS_ROW) + "]");

        ok("  nothing is written while the question is up",
           tr.get("hello.cc") == "original\n",
           "[" + tr.get("hello.cc") + "]");
    }

    // **A letter that is not an answer does nothing.** It must not land
    // in the hidden draft either, which is what the next assertion
    // would show.
    p.send("q");
    p.settle(0.5);

    ok("  a key that is not y, n or Escape is not an answer",
       !question_on(shown(p)).empty(), "[" + shown(p).row(PROMPT_ROW) + "]");

    p.send("n");

    until(p, [](const tests::vt& v) {
        return v.row(STATUS_ROW).find("idle") != std::string::npos;
    }, 20.0);

    {
        const tests::vt v = shown(p);

        ok("  no leaves the file alone", tr.get("hello.cc") == "original\n",
           "[" + tr.get("hello.cc") + "]");

        ok("  and says so", v.shows("left hello.cc alone"), v.dump());

        ok("  and the answer is on the record",
           v.shows("asked: write hello.cc? 1 to 1 lines no"), v.dump());

        // **The dialog borrows the row; it does not clear it.** The
        // draft comes back exactly, and without the `q` that was not an
        // answer.
        ok("  the draft typed before the question comes back intact",
           v.row(PROMPT_ROW).find("> my next thought") != std::string::npos &&
               v.row(PROMPT_ROW).find("thoughtq") == std::string::npos,
           "[" + v.row(PROMPT_ROW) + "]");
    }

    sc.chunk_delay = 0;

    p.send("\x15/quit\r");

    ok("  /quit leaves", p.wait_for_exit(10.0) == 0);
}

static void two_edits(place& at) {
    const std::string& prog = at.prog;
    tests::script& sc = at.sc;
    const std::string& url = at.url;

    std::cout << "\ntwo edits, and the dry run refuses one:\n";

    tests::tree tr;

    tr.put("hello.cc", "original\n");

    const std::string away = "/tmp/juanaco_escape_" +
                             tr.path.substr(tr.path.find_last_of('/') + 1) +
                             ".cc";

    ::unlink(away.c_str());

    // **The refused one first**, so that asking before classifying would
    // put it in front of the user before anything else.
    sc.content = tests::listing(away, "escaped\n") +
                 tests::listing("hello.cc", "accepted\n");

    tests::pty p({ prog, "--url", url, "--root", tr.path,
                   "hello.cc" }, ROWS, COLS);

    until(p, [](const tests::vt& v) { return v.shows("juanaco"); }, 10.0);

    p.send("change them\r");

    std::vector<std::string> questions;

    const int n = answer_every(p, "y", &questions);

    const tests::vt v = shown(p);

    // **The assertion with teeth.** Asking first and refusing afterwards
    // writes exactly the same bytes, which is what makes it the easy
    // mistake -- so the bytes cannot be what this checks. The count can.
    ok("  exactly one question, not two", n == 1,
       std::to_string(n) + " asked" +
           (questions.empty() ? std::string() : ", first [" + questions[0] + "]"));

    ok("  and it was about the file that could be written",
       !questions.empty() &&
           questions[0].find("hello.cc") != std::string::npos &&
           questions[0].find("escape") == std::string::npos,
       questions.empty() ? std::string("none") : questions[0]);

    ok("  the refusal is a line with its reason, not a question",
       v.shows("refused " + away + ":"), v.dump());

    ok("  yes writes the one that could be written",
       tr.get("hello.cc") == "accepted\n", "[" + tr.get("hello.cc") + "]");

    ok("  and nothing reached the refused path",
       ::access(away.c_str(), F_OK) != 0, away);

    ::unlink(away.c_str());

    p.send("/quit\r");

    ok("  /quit leaves", p.wait_for_exit(10.0) == 0);
}

static void yes_then_escape(place& at) {
    const std::string& prog = at.prog;
    tests::script& sc = at.sc;
    const std::string& url = at.url;

    std::cout << "\nyes, then Escape:\n";

    tests::tree tr;

    tr.put("a.cc", "a\n");
    tr.put("b.cc", "b\n");

    sc.content = tests::listing("a.cc", "a changed\n") +
                 tests::listing("b.cc", "b changed\n");

    // **A build that always fails**, which is what makes a second attempt
    // the thing that would happen next. With no build, the first write
    // counts as success and the attempts end whether or not Escape
    // stopped the worker -- so the request count below could not fail.
    tests::pty p({ prog, "--url", url, "--root", tr.path,
                   "--no-sandbox", "--build", "false", "a.cc", "b.cc" }, ROWS, COLS);

    until(p, [](const tests::vt& v) { return v.shows("juanaco"); }, 10.0);

    p.send("/mode build on\r");

    until(p, [](const tests::vt& v) { return v.shows("-- build on"); }, 10.0);

    const int before = sc.requests.load();

    p.send("change both\r");

    until(p, [](const tests::vt& v) { return !question_on(v).empty(); },
          30.0);

    const std::string first = question_on(shown(p));

    p.send("y");

    until(p, [&first](const tests::vt& v) {
        const std::string q = question_on(v);

        return !q.empty() && q != first;
    }, 10.0);

    const std::string second = question_on(shown(p));

    ok("  the second file is asked about in turn",
       second.find("b.cc") != std::string::npos, "[" + second + "]");

    p.send("\x1b");

    until(p, [](const tests::vt& v) {
        return v.row(STATUS_ROW).find("idle") != std::string::npos;
    }, 20.0);

    {
        const tests::vt v = shown(p);

        ok("  the one agreed to is written", tr.get("a.cc") == "a changed\n",
           "[" + tr.get("a.cc") + "]");

        ok("  the one stopped at is not", tr.get("b.cc") == "b\n",
           "[" + tr.get("b.cc") + "]");

        ok("  and it says the asking was stopped",
           v.shows("stopped at the confirm"), v.dump());

        // Stop is not no: the attempt is over, not merely this file. An
        // edit agreed to before the Escape would otherwise be built and
        // sent round again, and the person who pressed Escape would be
        // asked about the next attempt's edits.
        // A difference, not a total: the endpoint has served every
        // section before this one, so "more than none" is true of any
        // run at all and could not fail -- which is what this read
        // until it was looked at again before it was ever run.
        ok("  and no second request went out",
           sc.requests.load() - before == 1,
           std::to_string(sc.requests.load() - before) + " requests");
    }

    p.send("/quit\r");

    ok("  /quit leaves", p.wait_for_exit(10.0) == 0);
}

static void no_is_not_stop(place& at) {
    const std::string& prog = at.prog;
    tests::script& sc = at.sc;
    const std::string& url = at.url;

    std::cout << "\nno is not stop:\n";

    tests::tree tr;

    tr.put("a.cc", "a\n");
    tr.put("b.cc", "b\n");

    sc.content = tests::listing("a.cc", "a changed\n") +
                 tests::listing("b.cc", "b changed\n");

    tests::pty p({ prog, "--url", url, "--root", tr.path,
                   "a.cc", "b.cc" }, ROWS, COLS);

    until(p, [](const tests::vt& v) { return v.shows("juanaco"); }, 10.0);

    p.send("change both\r");

    // n to the first, y to the second: a "no" that silently meant "stop"
    // would never ask the second question at all.
    std::vector<std::string> questions;

    until(p, [](const tests::vt& v) { return !question_on(v).empty(); },
          30.0);

    questions.push_back(question_on(shown(p)));

    p.send("n");

    const bool second = until(p, [&questions](const tests::vt& v) {
        const std::string q = question_on(v);

        return !q.empty() && q != questions[0];
    }, 10.0);

    ok("  a no to the first file still asks about the second", second,
       shown(p).dump());

    p.send("y");

    until(p, [](const tests::vt& v) {
        return v.row(STATUS_ROW).find("idle") != std::string::npos;
    }, 20.0);

    ok("  the first is left alone", tr.get("a.cc") == "a\n",
       "[" + tr.get("a.cc") + "]");

    ok("  and the second is written", tr.get("b.cc") == "b changed\n",
       "[" + tr.get("b.cc") + "]");

    p.send("/quit\r");

    ok("  /quit leaves", p.wait_for_exit(10.0) == 0);
}

static void pressed_twice(place& at) {
    const std::string& prog = at.prog;
    tests::script& sc = at.sc;
    const std::string& url = at.url;

    std::cout << "\ny pressed twice:\n";

    tests::tree tr;

    tr.put("a.cc", "a\n");
    tr.put("b.cc", "b\n");

    sc.content = tests::listing("a.cc", "a changed\n") +
                 tests::listing("b.cc", "b changed\n");

    tests::pty p({ prog, "--url", url, "--root", tr.path,
                   "a.cc", "b.cc" }, ROWS, COLS);

    until(p, [](const tests::vt& v) { return v.shows("juanaco"); }, 10.0);

    p.send("change both\r");

    until(p, [](const tests::vt& v) { return !question_on(v).empty(); },
          30.0);

    const std::string first = question_on(shown(p));

    // **A double tap.** Both bytes go down in one write, so the second
    // is already waiting when the first is read -- and the next question
    // appears microseconds later. Without the flushinp() after an answer
    // it lands somewhere: on the second question, unseen, or in the
    // prompt. Both are checked.
    p.send("yy");

    until(p, [&first](const tests::vt& v) {
        const std::string q = question_on(v);

        return !q.empty() && q != first;
    }, 10.0);

    p.settle(0.5);

    const std::string second = question_on(shown(p));

    ok("  the second press did not answer the second question",
       second.find("b.cc") != std::string::npos, "[" + second + "]");

    p.send("n");

    until(p, [](const tests::vt& v) {
        return v.row(STATUS_ROW).find("idle") != std::string::npos;
    }, 20.0);

    {
        const tests::vt v = shown(p);

        // vt::row trims trailing spaces, so an empty prompt reads ">".
        ok("  nor did it land in the prompt", v.row(PROMPT_ROW) == ">",
           "[" + v.row(PROMPT_ROW) + "]");

        ok("  so b.cc is exactly as it was", tr.get("b.cc") == "b\n",
           "[" + tr.get("b.cc") + "]");

        ok("  and a.cc was written", tr.get("a.cc") == "a changed\n",
           "[" + tr.get("a.cc") + "]");
    }

    p.send("/quit\r");

    ok("  /quit leaves", p.wait_for_exit(10.0) == 0);
}

static void resized(place& at) {
    const std::string& prog = at.prog;
    tests::script& sc = at.sc;
    const std::string& url = at.url;

    std::cout << "\nthe window resized mid-question:\n";

    tests::tree tr;

    tr.put("hello.cc", "original\n");

    sc.content = tests::listing("hello.cc", "resized\n");

    tests::pty p({ prog, "--url", url, "--root", tr.path,
                   "hello.cc" }, ROWS, COLS);

    until(p, [](const tests::vt& v) { return v.shows("juanaco"); }, 10.0);

    p.send("change it\r");

    until(p, [](const tests::vt& v) { return !question_on(v).empty(); },
          30.0);

    // Bigger, so nothing drawn before the resize is clipped by the model
    // the screen is rebuilt into. The prompt row moves with the bottom.
    const int R2 = ROWS + 6;
    const int C2 = COLS + 10;

    ok("  the harness can resize the terminal", p.resize(R2, C2));

    const auto bigger = [&p, R2, C2]() {
        tests::vt v(R2, C2);

        v.feed(p.seen());

        return v;
    };

    bool still = false;

    for(int i = 0; i < 50 && !still; i++) {
        p.settle(0.1);

        still = !question_on(bigger(), R2 - 2).empty();
    }

    ok("  the question is still on screen after it, on the new prompt row",
       still, "[" + bigger().row(R2 - 2) + "]");

    p.send("y");

    until(p, [](const tests::vt& v) { return v.shows("written hello.cc"); },
          20.0);

    ok("  and answering it still works", tr.get("hello.cc") == "resized\n",
       "[" + tr.get("hello.cc") + "]");

    p.send("/quit\r");

    ok("  /quit leaves", p.wait_for_exit(10.0) == 0);
}

static void interrupted(place& at) {
    const std::string& prog = at.prog;
    tests::script& sc = at.sc;
    const std::string& url = at.url;

    std::cout << "\nCtrl-C while the worker is blocked on a question:\n";

    tests::tree tr;

    tr.put("hello.cc", "original\n");

    sc.content = tests::listing("hello.cc", "interrupted\n");

    tests::pty p({ prog, "--url", url, "--root", tr.path,
                   "hello.cc" }, ROWS, COLS);

    until(p, [](const tests::vt& v) { return v.shows("juanaco"); }, 10.0);

    p.send("change it\r");

    until(p, [](const tests::vt& v) { return !question_on(v).empty(); },
          30.0);

    p.send("\x03");

    const int status = p.wait_for_exit(30.0);

    ok("  it leaves", status == 0, std::to_string(status));

    // **The measurement with teeth.** Left blocked, the worker would sit
    // out the whole two-second grace and be `_Exit`ed past with the
    // "still in flight" line. Abandoned first, it wakes, writes nothing,
    // and is joined -- inside the grace and silently. By that line and not
    // by the clock, which on a busy machine says nothing.
    ok("  and joins the worker rather than sitting out the grace",
       p.seen().find("still in flight") == std::string::npos);

    ok("  with nothing written", tr.get("hello.cc") == "original\n",
       "[" + tr.get("hello.cc") + "]");
}

static void jcode_asks_the_same(place& at) {
    const std::string& jcode = at.jcode;
    tests::script& sc = at.sc;
    const std::string& url = at.url;

    std::cout << "\njcode asks the same question, through the same policy:\n";

    // **jcode's asking path had never been run by a test.** sys::run
    // leaves a child's stdin inherited from whatever runs `make check`,
    // which is why app_jcode_run_test passes --yes on every run -- a
    // [y/N] reading the runner's terminal would hang the suite. A pty is
    // a stdin this file controls.
    tests::tree tr;

    tr.put("hello.cc", "original\n");

    const std::string away = "/tmp/jcode_escape_" +
                             tr.path.substr(tr.path.find_last_of('/') + 1) +
                             ".cc";

    ::unlink(away.c_str());

    sc.content = tests::listing(away, "escaped\n") +
                 tests::listing("hello.cc", "accepted\n");

    tests::pty p({ jcode, "--url", url, "--root", tr.path,
                   "change them", "hello.cc" }, ROWS, COLS);

    int prompts = 0;
    int status = -1;

    for(int i = 0; i < 300; i++) {
        p.settle(0.1);

        int seen = 0;

        for(std::size_t at = p.seen().find("[y/N]"); at != std::string::npos;
            at = p.seen().find("[y/N]", at + 1)) seen++;

        if(seen > prompts) { prompts = seen; p.send("n\r"); }

        status = p.wait_for_exit(0.0);

        if(status != -1) break;
    }

    ok("  jcode asks once, as juanaco did", prompts == 1,
       std::to_string(prompts) + " prompts");

    ok("  about the file that could be written",
       p.seen().find("write hello.cc? 1 to 1 lines [y/N]") != std::string::npos);

    ok("  and no leaves it alone", tr.get("hello.cc") == "original\n",
       "[" + tr.get("hello.cc") + "]");

    ok("  saying so in jcode's voice",
       p.seen().find("jcode: left hello.cc alone") != std::string::npos);

    ::unlink(away.c_str());
}

static void jcode_writes_the_same(place& at) {
    const std::string& prog = at.prog;
    const std::string& jcode = at.jcode;
    tests::script& sc = at.sc;
    const std::string& url = at.url;

    std::cout << "\njcode --yes and juanaco's yes write the same bytes:\n";

    // Hunks, so apply() resolves search text against the file and the
    // comparison is of two programs doing real work, not of two copies
    // of what the model sent.
    const std::string original = "// first\n"
                                 "int main() {\n"
                                 "    return 1;\n"
                                 "}\n";

    sc.content = hunks_reply("main.cc");

    tests::tree by_jcode;
    tests::tree by_juanaco;

    by_jcode.put("main.cc", original);
    by_juanaco.put("main.cc", original);

    std::string out, err;

    int js = -1;

    try {
        js = sys::run({ jcode, "--url", url, "--root", by_jcode.path,
                        "--yes", "--format", "hunks", "change it",
                        "main.cc" }, out, err);
    }
    catch(std::exception& e) { err = e.what(); }

    ok("  jcode --yes succeeds", js == 0, std::to_string(js) + " " + err);

    tests::pty p({ prog, "--url", url, "--root", by_juanaco.path,
                   "main.cc" }, ROWS, COLS);

    until(p, [](const tests::vt& v) { return v.shows("juanaco"); }, 10.0);

    p.send("/mode hunks\r");

    until(p, [](const tests::vt& v) { return v.shows("-- edits hunks"); },
          10.0);

    p.send("change it\r");

    const int n = answer_every(p, "y");

    ok("  juanaco asked once and was told yes", n == 1, std::to_string(n));

    const std::string a = by_jcode.get("main.cc");
    const std::string b = by_juanaco.get("main.cc");

    ok("  both changed the file", a != original && b != original,
       "[" + a + "] [" + b + "]");

    ok("  and byte for byte the same", a == b, "[" + a + "] vs [" + b + "]");

    p.send("/quit\r");

    ok("  /quit leaves", p.wait_for_exit(10.0) == 0);
}

static void in_pieces(place& at) {
    const std::string& prog = at.prog;
    tests::script& sc = at.sc;
    const std::string& url = at.url;

    std::cout << "\na reply that arrives a piece at a time:\n";

    tests::tree tr;

    tr.put("hello.cc", "int main() { return 1; }\n");

    // Long enough to take many chunks at seven characters each, so there
    // is a middle of the reply to catch it in.
    sc.content = tests::listing("hello.cc",
                                "int main() {\n"
                                "    // one\n"
                                "    // two\n"
                                "    // three\n"
                                "    // four\n"
                                "    return 0;\n"
                                "}\n");

    sc.chunk_delay = 0.06;

    tests::pty p({ prog, "--url", url, "--root", tr.path, "--yes",
                   "--task", "watch it arrive", "hello.cc" }, ROWS, COLS);

    until(p, [](const tests::vt& v) { return v.shows("juanaco"); }, 10.0);

    p.send("write it out\r");

    // **Caught in the middle, which is the whole assertion.** The head of
    // the reply has to be on screen while the tail has not arrived; an
    // endpoint that answered at once would satisfy "the reply is shown"
    // for a client that waited for all of it.
    bool mid = false;

    for(int i = 0; i < 400 && !mid; i++) {
        const tests::vt v = shown(p);

        mid = v.shows("Here you go.") && !v.shows("** written hello.cc");

        if(!mid) p.settle(0.02);
    }

    ok("  the head of the reply is on screen before the tail arrives", mid,
       shown(p).dump());

    ok("  and the status line says it is streaming, not waiting",
       mid && shown(p).row(STATUS_ROW).find("streaming") !=
                  std::string::npos,
       "[" + shown(p).row(STATUS_ROW) + "]");

    until(p, [](const tests::vt& v) {
        return v.shows("** written hello.cc");
    }, 30.0);

    {
        const tests::vt v = shown(p);

        // **One entry, not one per chunk.** The transcript is re-wrapped
        // from text on every draw, so fragments that did not accumulate
        // would wrap to one row each -- `    // two` appearing on its own
        // row is what that looks like, and it is what `extend` prevents.
        ok("  the fragments accumulated into one entry",
           v.find("    // two") >= 0 &&
               v.find("    // three") == v.find("    // two") + 1,
           "rows " + std::to_string(v.find("    // two")) + " and " +
               std::to_string(v.find("    // three")));

        ok("  and the whole reply still parsed and applied",
           tr.get("hello.cc").find("// four") != std::string::npos,
           "[" + tr.get("hello.cc") + "]");
    }

    p.send("/quit\r");

    ok("  /quit leaves", p.wait_for_exit(10.0) == 0);

    sc.chunk_delay = 0;
}

static void escape_mid_reply(place& at) {
    const std::string& prog = at.prog;
    tests::script& sc = at.sc;
    const std::string& url = at.url;

    std::cout << "\nEscape, mid-reply:\n";

    tests::tree tr;

    tr.put("hello.cc", "original\n");

    sc.content = tests::listing("hello.cc", "this should never land\n");

    // Slow enough that there is a mid-reply to press Escape in.
    sc.chunk_delay = 0.25;

    tests::pty p({ prog, "--url", url, "--root", tr.path, "--yes",
                   "--task", "escape mid-reply", "hello.cc" }, ROWS, COLS);

    until(p, [](const tests::vt& v) { return v.shows("juanaco"); }, 10.0);

    p.send("start writing\r");

    const bool arriving = until(p, [](const tests::vt& v) {
        return v.shows("Here you go.") && !v.shows("** written hello.cc");
    }, 30.0);

    ok("  the reply starts arriving", arriving, shown(p).dump());

    p.send("\x1b");

    until(p, [](const tests::vt& v) { return v.shows("cancelled"); }, 10.0);

    {
        const tests::vt v = shown(p);

        ok("  Escape says the reply was cancelled",
           v.shows("cancelled -- the reply so far is kept"), v.dump());

        // **What arrived is kept.** A cancel that cleared the pane would
        // throw away the only thing the user had, and the point of
        // stopping a reply is usually that its beginning was enough.
        ok("  and what had arrived is still in the transcript",
           v.shows("Here you go."), v.dump());

        // **The note goes last, and a live run against a real model is
        // what put this assertion here.** The sink refuses at the next
        // chunk, so tokens keep arriving for a moment after the key --
        // and a note added on the keypress closed the streaming entry,
        // so the rest of the reply appeared *below* it:
        //
        //     To
        //     -- cancelled -- the reply so far is kept
        //      rewrite `hello.cc` as a long heavily commented ...
        //
        // So the cancel note has to be the last thing in the transcript.
        // Nothing in the scripted sections noticed; the screen of a real
        // 7B reply did.
        int last = -1;

        for(int rr = FIRST_ROW; rr <= LAST_ROW; rr++)
            if(!v.row(rr).empty()) last = rr;

        ok("  and the note is the last line, not spliced into the reply",
           last >= 0 &&
               v.row(last).find("cancelled") != std::string::npos,
           "last row " + std::to_string(last) + " [" +
               (last >= 0 ? v.row(last) : std::string()) + "]");

        // A user-initiated stop is not a defect, and the machinery would
        // spell it "the conversation failed -- failed: cancelled".
        ok("  and a cancel is not reported as a failure",
           !v.shows("the conversation failed"), v.dump());
    }

    // **The cancel is not instant and the status line says so.** The sink
    // refuses at the next chunk, the exchange throws, `converse` turns
    // that into an ending and the worker unwinds -- so there is a stretch
    // of `cancelling` before `idle`, and a prompt typed during it is
    // refused like any other. Waiting for idle is what a user does; the
    // first version of this test asserted into the gap and failed.
    const bool settled = until(p, [](const tests::vt& v) {
        return v.row(STATUS_ROW).find("idle") != std::string::npos;
    }, 15.0);

    ok("  and it settles back to idle rather than sticking", settled,
       "[" + shown(p).row(STATUS_ROW) + "]");

    // **Checked after it has settled, and a sabotage is why.** This sat
    // immediately after the cancel note and still passed with the cancel
    // taken out of the sink: the reply had not finished arriving yet, so
    // the file was untouched for a reason that had nothing to do with
    // Escape. The note above is printed by the UI the moment the key is
    // pressed, so it says the key was seen and nothing about whether the
    // work stopped. **This** is the assertion that says that.
    ok("  and nothing was ever written",
       tr.get("hello.cc") == "original\n",
       "[" + tr.get("hello.cc") + "]");

    // **The conversation survives**, which is jalpaca's rule: Escape
    // stops a reply, it does not end the session. A second prompt has to
    // go out and be answered.
    sc.chunk_delay = 0;
    sc.content = tests::listing("hello.cc", "the second reply landed\n");

    p.send("try again\r");

    until(p, [](const tests::vt& v) {
        return v.shows("** written hello.cc");
    }, 30.0);

    ok("  a prompt after a cancel is still answered",
       tr.get("hello.cc") == "the second reply landed\n",
       "[" + tr.get("hello.cc") + "]");

    p.send("/quit\r");

    ok("  /quit leaves", p.wait_for_exit(10.0) == 0);
}

static void escape_in_silence(place& at) {
    const std::string& prog = at.prog;
    tests::script& sc = at.sc;
    const std::string& url = at.url;

    std::cout << "\nEscape during the silent stretch:\n";

    tests::tree tr;

    tr.put("hello.cc", "original\n");

    sc.content = tests::listing("hello.cc", "too late\n");

    // Head sent, then silence -- which is prefill, and longer than anybody
    // here waits: it is over when this says so, further down.
    sc.first_delay = 120.0;

    tests::pty p({ prog, "--url", url, "--root", tr.path, "--yes",
                   "hello.cc" }, ROWS, COLS);

    until(p, [](const tests::vt& v) { return v.shows("juanaco"); }, 10.0);

    p.send("this will be abandoned\r");

    until(p, [](const tests::vt& v) {
        return v.row(STATUS_ROW).find("waiting") != std::string::npos;
    }, 20.0);

    p.send("\x1b");

    // **At once** (#556): it was at the next thing that the server sent, which
    // does not come while this waits.
    ok("  it stops, though nothing has come", until(p, [](const tests::vt& v) {
        return v.row(STATUS_ROW).find("idle") != std::string::npos && v.shows("-- cancelled");
    }, 30.0), shown(p).dump());

    ok("  and nothing is said to have failed", !shown(p).shows("failed") && !shown(p).shows("closed"), shown(p).dump());

    sc.first_delay = 0;
    sc.content = "The next one.";
    p.send("and now\r");
    ok("  and the next prompt goes", until(p, [](const tests::vt& v) { return v.shows("The next one."); }, 20.0), shown(p).dump());

    // After idle, for the same reason: before it, an untouched file
    // proves only that the reply had not arrived yet.
    ok("  with nothing written", tr.get("hello.cc") == "original\n",
       "[" + tr.get("hello.cc") + "]");

    p.send("/quit\r");

    ok("  /quit leaves", p.wait_for_exit(10.0) == 0);

    sc.first_delay = 0;
}

static void escape_in_prefill(place& at) {
    const std::string& prog = at.prog;
    tests::script& sc = at.sc;
    const std::string& url = at.url;

    // **And with a server that reports prefill, it lands at the next
    // report** (#451). A live run against jicuna saw it: Escape at
    // `reading 1024 of 2797`, idle 2.77 seconds later, one report's
    // interval, with no token yet.
    std::cout << "\nEscape during prefill that is being reported:\n";

    tests::tree tr;

    tr.put("hello.cc", "original\n");

    sc.content = tests::listing("hello.cc", "too late\n");

    // Sixteen reports a second apart, so the first token is fourteen
    // seconds past the Escape and the next report one second.
    sc.prefill.clear();

    for(std::size_t done = 0; done < 4096; done += 256)
        sc.prefill.push_back({ done, 4096 });

    sc.first_delay = 1.0;

    tests::pty p({ prog, "--url", url, "--root", tr.path, "--yes",
                   "hello.cc" }, ROWS, COLS);

    until(p, [](const tests::vt& v) { return v.shows("juanaco"); }, 10.0);

    p.send("this will be abandoned\r");

    until(p, [](const tests::vt& v) {
        return v.row(STATUS_ROW).find("reading 512 of 4096") != std::string::npos;
    }, 20.0);

    p.send("\x1b");

    // The first token is fourteen seconds away.
    const bool idle = until(p, [](const tests::vt& v) {
        return v.row(STATUS_ROW).find("idle") != std::string::npos;
    }, 5.0);

    ok("  it stops there, long before the first token",
       idle, "[" + shown(p).row(STATUS_ROW) + "]");

    ok("  with nothing written", tr.get("hello.cc") == "original\n",
       "[" + tr.get("hello.cc") + "]");

    p.send("/quit\r");

    ok("  /quit leaves", p.wait_for_exit(10.0) == 0);

    sc.prefill.clear();
    sc.first_delay = 0;
}

static void no_stream(place& at) {
    const std::string& prog = at.prog;
    tests::script& sc = at.sc;
    const std::string& url = at.url;

    std::cout << "\n--no-stream, which is the only path with a token count:\n";

    tests::tree tr;

    tr.put("hello.cc", "int main() { return 1; }\n");

    sc.content = tests::listing("hello.cc", "int main() { return 0; }\n");

    tests::pty p({ prog, "--url", url, "--root", tr.path, "--yes",
                   "--no-stream", "--task", "no stream", "hello.cc" },
                 ROWS, COLS);

    until(p, [](const tests::vt& v) { return v.shows("juanaco"); }, 10.0);

    p.send("make it return zero\r");

    until(p, [](const tests::vt& v) {
        return v.shows("** written hello.cc");
    }, 30.0);

    ok("  it still works without streaming",
       tr.get("hello.cc") == "int main() { return 0; }\n",
       "[" + tr.get("hello.cc") + "]");

    ok("  and did not ask for a stream",
       sc.last_body.find("\"stream\"") == std::string::npos,
       sc.last_body.substr(0, 200));

    // The usage block only exists here, which is what --no-stream buys.
    ok("  the token count arrives, which streaming cannot give",
       shown(p).row(STATUS_ROW).find(" 0 in / 0 out") == std::string::npos,
       "[" + shown(p).row(STATUS_ROW) + "]");

    ok("  and what it came to with it",
       shown(p).shows("-- 1 round, ") && shown(p).shows(" in, 20 out"), shown(p).dump());

    p.send("/quit\r");

    ok("  /quit leaves", p.wait_for_exit(10.0) == 0);
}

static void model(place& at) {
    const std::string& prog = at.prog;
    tests::script& sc = at.sc;
    const std::string& url = at.url;

    std::cout << "\n/model, against what the server lists:\n";

    tests::tree tr;

    tr.put("hello.cc", "int main() { return 1; }\n");

    sc.content = tests::listing("hello.cc", "int main() { return 0; }\n");

    // A long list is one line, with the one that is asked (#541).
    sc.models = { oa::listing{ "m", 4096 }, oa::listing{ "m2", 1 }, oa::listing{ "m3", 1 }, oa::listing{ "m4", 1 } };

    {
        tests::pty many({ prog, "--url", url, "--root", tr.path, "--model", "m" }, ROWS, COLS);

        ok("a long list of models is one line", until(many, [](const tests::vt& v) { return v.shows("-- offered: 4 models; m takes 4,096 tokens. /model lists them"); }, 5.0), shown(many).dump());
        many.send("/quit\r");
        many.wait_for_exit(5.0);
    }

    sc.models = { oa::listing{ "m", 4096 }, oa::listing{ "other", 2048 } };

    tests::pty p({ prog, "--url", url, "--root", tr.path, "--yes",
                   "hello.cc" }, ROWS, COLS);

    until(p, [](const tests::vt& v) { return v.shows("offered:"); }, 10.0);

    ok("  the list arrives at startup, each with its context",
       shown(p).shows("offered: m (4096), other (2048)"), shown(p).dump());

    // **Two offered and none chosen, so the ceiling is not guessed.**
    // jicuna uses the first, but the protocol does not say so, and a
    // ceiling read off the wrong model is the number #437's warning
    // would be judged against.
    ok("  with two offered and none chosen, the ceiling is not guessed",
       shown(p).row(STATUS_ROW).find("ctx 0/?") != std::string::npos,
       "[" + shown(p).row(STATUS_ROW) + "]");

    p.send("/model nosuch\r");

    until(p, [](const tests::vt& v) {
        return v.shows("no model called nosuch");
    }, 10.0);

    ok("  a name the server does not offer is refused, now",
       shown(p).shows("no model called nosuch"), shown(p).dump());

    ok("  and changes nothing",
       shown(p).row(STATUS_ROW).find("(server's default)") != std::string::npos,
       shown(p).row(STATUS_ROW));

    p.send("/model other\r");

    until(p, [](const tests::vt& v) {
        return v.shows("the next request goes to other");
    }, 10.0);

    {
        const tests::vt v = shown(p);

        ok("  choosing one says what that means",
           v.shows("the next request goes to other"), v.dump());

        ok("  the status line names it",
           v.row(STATUS_ROW).find("other") != std::string::npos, v.row(STATUS_ROW));

        ok("  and the ceiling is that model's",
           v.row(STATUS_ROW).find("/2048") != std::string::npos,
           "[" + v.row(STATUS_ROW) + "]");
    }

    p.send("make it return zero\r");

    until(p, [](const tests::vt& v) { return v.shows("written hello.cc"); },
          20.0);

    // **The assertion with teeth.** `/model NAME` set a field the header
    // drew from and every request was built from `--model`, so from
    // phase 2 until #450 choosing a model changed the top line and
    // nothing else -- and every assertion above would have passed.
    ok("  and the request really asks for it",
       sc.last_body.find("\"model\": \"other\"") != std::string::npos,
       sc.last_body.substr(0, 160));

    p.send("/model\r");

    until(p, [](const tests::vt& v) { return v.shows("* other"); }, 10.0);

    ok("  /model lists them, marking the one in use",
       shown(p).shows("* other   context 2048") &&
           shown(p).shows("  m   context 4096"), shown(p).dump());

    p.send("/quit\r");

    ok("  /quit leaves", p.wait_for_exit(10.0) == 0);

    sc.models = std::vector<oa::listing>(1, oa::listing{ "m", 4096 });
}

static void files(place& at) {
    const std::string& prog = at.prog;
    tests::script& sc = at.sc;
    const std::string& url = at.url;

    std::cout << "\n/files, after a layout that left something out:\n";

    tests::tree tr;

    tr.put("hello.cc", "int main() { return 1; }\n");

    // Far over the budget below, so lay_out() has to drop it -- whole,
    // never truncated, and with its reason recorded.
    tr.put("big.cc", std::string(20000, 'x') + "\n");

    sc.content = tests::listing("hello.cc", "int main() { return 0; }\n");

    tests::pty p({ prog, "--url", url, "--root", tr.path, "--yes",
                   "--context", "1500", "hello.cc", "big.cc" }, ROWS, COLS);

    until(p, [](const tests::vt& v) { return v.shows("offered:"); }, 10.0);

    p.send("/files\r");

    until(p, [](const tests::vt& v) {
        return v.shows("nothing laid out until a request goes out");
    }, 10.0);

    ok("  before a request, it says nothing has been laid out yet",
       shown(p).shows("nothing laid out until a request goes out"),
       shown(p).dump());

    p.send("make it return zero\r");

    until(p, [](const tests::vt& v) { return v.shows("written hello.cc"); },
          20.0);

    p.send("/files\r");

    until(p, [](const tests::vt& v) { return v.shows("  sent  hello.cc"); },
          10.0);

    {
        const tests::vt v = shown(p);

        ok("  afterwards, what the model saw", v.shows("  sent  hello.cc"),
           v.dump());

        ok("  and what it did not, with the reason",
           v.shows("  left out  big.cc (") && v.shows("of 1500 already used)"),
           v.dump());

        ok("  against the budget that decided it",
           v.shows("against a budget of 1500"), v.dump());
    }

    p.send("/quit\r");

    ok("  /quit leaves", p.wait_for_exit(10.0) == 0);
}

static void stats(place& at) {
    const std::string& prog = at.prog;
    tests::script& sc = at.sc;
    const std::string& url = at.url;

    std::cout << "\n/stats, across two requests:\n";

    tests::tree tr;

    tr.put("hello.cc", "int main() { return 1; }\n");

    sc.content = tests::listing("hello.cc", "int main() { return 0; }\n");

    tests::pty p({ prog, "--url", url, "--root", tr.path, "--yes",
                   "hello.cc" }, ROWS, COLS);

    until(p, [](const tests::vt& v) { return v.shows("offered:"); }, 10.0);

    p.send("/stats\r");

    until(p, [](const tests::vt& v) {
        return v.shows("nothing has been sent yet");
    }, 10.0);

    ok("  before anything is sent it says so",
       shown(p).shows("nothing has been sent yet"), shown(p).dump());

    p.send("make it return zero\r");

    until(p, [](const tests::vt& v) { return v.shows("written hello.cc"); },
          20.0);

    until(p, [](const tests::vt& v) {
        return v.row(STATUS_ROW).find("idle") != std::string::npos;
    }, 10.0);

    // A second request: the file already says what the model sends, so
    // nothing is written -- and the tokens still count.
    p.send("again\r");

    until(p, [](const tests::vt& v) {
        return v.shows("already what the model sent");
    }, 20.0);

    until(p, [](const tests::vt& v) {
        return v.row(STATUS_ROW).find("idle") != std::string::npos;
    }, 10.0);

    p.send("/stats\r");

    until(p, [](const tests::vt& v) { return v.shows("across 2 request(s)"); },
          10.0);

    {
        const tests::vt v = shown(p);

        // **The assertion with teeth.** The counts event carried a
        // per-request running total and absorb() *assigned* it, so the
        // session's tokens went back to the last request's at every new
        // prompt. 20 a request, twice, is 40 -- not 20.
        ok("  tokens add up across requests, rather than restarting",
           v.shows(" 40 out, across 2 request(s)"), v.dump());

        ok("  against the model's ceiling", v.shows(" of 4096 ("), v.dump());

        ok("  and the last request's consumption, against its bounds",
           v.shows("last request: 1 round, 1 of 3 attempts"), v.dump());

        ok("  and the status line agrees about the ceiling",
           v.row(STATUS_ROW).find("/4096") != std::string::npos,
           "[" + v.row(STATUS_ROW) + "]");
    }

    p.send("/quit\r");

    ok("  /quit leaves", p.wait_for_exit(10.0) == 0);
}

static void anthropic(place& at) {
    const std::string& prog = at.prog;
    tests::script& sc = at.sc;
    const std::string& url = at.url;

    // **The endpoint refuses what Anthropic's does**, a conversation that is
    // not the one that something was thought in with it; see scripted.hh. So
    // that it answers at all says that what is sent is right.
    std::cout << "\nAnthropic's own protocol (#548):\n";

    tests::tree tr;
    tr.put("a.cc", "int a;\n");
    tr.put("AGENTS.md", "Be brief. " + std::string(3000, 'i') + "\n");

    const auto start = [&](const std::vector<std::string>& extra) {
        std::vector<std::string> argv = { prog, "--url", url, "--root", tr.path, "--protocol", "anthropic", "--model", "m", "--price", "m 2 10 2.5 0.1", "--context", "16384" };

        argv.insert(argv.end(), extra.begin(), extra.end());

        std::unique_ptr<tests::pty> p(new tests::pty(argv, ROWS, COLS));

        until(*p, [](const tests::vt& v) { return v.shows("/help lists"); }, 10.0);

        return p;
    };

    const auto asks = [&](tests::pty& p, const std::string& prompt, int rounds) {
        const int n = sc.requests + rounds;

        enter(p, prompt);

        return until(p, [&](const tests::vt& v) { return sc.requests >= n && v.row(STATUS_ROW).find("idle") != std::string::npos; }, 20.0);
    };

    const auto quit = [](tests::pty& p) {
        p.send("/quit\r");

        ok("  /quit leaves", p.wait_for_exit(10.0) == 0);
    };

    sc.kept.clear();
    sc.calls_as_text = false;

    int rounds = 4;

    const std::function<std::vector<oa::call>(int, const std::string&)> ask_rounds = [&rounds](int round, const std::string&) {
        return round >= rounds - 1 ? std::vector<oa::call>() : std::vector<oa::call>{ { "toolu_" + std::to_string(round), "read_file", "{\"path\":\"a.cc\",\"first\":" + std::to_string(round + 1) + "}" },
                                                                             { "toolu_b" + std::to_string(round), "list_files", "{\"match\":\"*.cc\", \"path\":\"\"}" } };
    };
    sc.asks = ask_rounds;
    sc.content = "It is an int.";

    ::setenv("THE_KEY", "sk-one", 1);

    std::unique_ptr<tests::pty> p = start({ "--key-command", "printenv THE_KEY" });

    ok("four rounds, with what was thought in each sent back", asks(*p, "what is it", 4) && sc.native && sc.refused.empty() && shown(*p).shows("It is an int."),
       sc.refused + shown(*p).dump());
    ok("  the key is where they have it", sc.last_key == "sk-one" && sc.last_version == "2026-10-21" && sc.last_authorization.empty(), sc.last_key);
    ok("  and the model is not told of markup", sc.last_body.find("tool_call>") == std::string::npos && sc.last_body.find("read_file, search") != std::string::npos);
    ok("  most of the last one was read from the cache", sc.cache_read > 3 * sc.cache_written && sc.cache_written > 0,
       std::to_string(sc.cache_read) + " " + std::to_string(sc.cache_written));
    ok("  which is said, with what it came to", shown(*p).shows("% from the cache), 80 out, $0.0") && !shown(*p).shows("did not parse"), shown(*p).dump());

    // The second prompt's system turn says something about the first.
    const int before = sc.requests;
    std::string upto;
    sc.asks = [&](int round, const std::string&) { if(!round && sc.requests == before + 1) upto = sc.cache_upto; return std::vector<oa::call>(); };
    // An answer of its own, to be told by below.
    sc.content = "Fine then.";
    ok("the second prompt finds what is the same in both, the instructions with it", asks(*p, "ok", 1) && sc.refused.empty() && upto.find("iiii") != std::string::npos, upto);
    sc.asks = ask_rounds;

    // The first prompt is in other words now. Of so many rounds that the end
    // of the one before is not found by looking back from the end of this.
    rounds = 13;
    sc.content = "It still is.";
    ok("the next prompt, of more rounds than are looked back over", asks(*p, "and again", 13) && sc.refused.empty(), sc.refused + shown(*p).dump());

    sc.asks = nullptr;
    sc.calls.clear();
    ok("  and one more", asks(*p, "thanks", 1) && sc.refused.empty(), sc.refused + shown(*p).dump());
    ok("  finds all that the one before it had in common with it", sc.cache_upto.find("Fine then.") != std::string::npos, sc.cache_upto);
    ok("  and the one after that, where that one ended", asks(*p, "bye", 1) && sc.refused.empty() && sc.cache_upto.find("It still is.") != std::string::npos, sc.cache_upto);
    sc.content = "It is an int.";
    ok("  with nothing in it of what was thought before", sc.last_body.find("\"thinking\"") == std::string::npos);

    p->send("/stats\r");
    ok("/stats has the share", until(*p, [](const tests::vt& v) { return v.shows("were read from the cache ("); }, 10.0), shown(*p).dump());

    p->send("/compact\r");
    ok("/compact works in it", until(*p, [](const tests::vt& v) { return v.shows("it goes on from that note"); }, 20.0) && sc.refused.empty(), sc.refused + shown(*p).dump());
    quit(*p);

    p = start({ "--resume" });
    ok("a session goes on in it", asks(*p, "go on", 1) && sc.refused.empty(), sc.refused + shown(*p).dump());
    quit(*p);

    // How it ends otherwise.
    p = start({});
    sc.stop = "refusal";
    ok("a model that will not answer says so", asks(*p, "do it", 1) && shown(*p).shows("the model would not answer: This is not to be done"), shown(*p).dump());
    sc.stop = "error";
    ok("a server that stops in the middle", asks(*p, "do it", 1) && shown(*p).shows("the server could not go on: Overloaded"), shown(*p).dump());
    sc.stop = "max_tokens";
    ok("a reply that is too long", asks(*p, "do it", 1) && shown(*p).shows("the reply was cut off"), shown(*p).dump());
    sc.calls = { { "toolu_x", "run", "{\"command\":\"touch made\",\"writes\":true}" } };
    ok("  with half of a call, which is not made", asks(*p, "do it", 1) && question_on(shown(*p)).empty() && tr.get("made").empty(), shown(*p).dump());
    sc.stop.clear();
    sc.calls.clear();
    ok("  and it goes on after all of those", asks(*p, "well", 1) && sc.refused.empty() && shown(*p).shows("It is an int."), sc.refused + shown(*p).dump());
    quit(*p);

    p = start({ "--no-cache", "--no-stream" });
    sc.asks = [](int round, const std::string&) { return round ? std::vector<oa::call>() : std::vector<oa::call>{ { "toolu_1", "read_file", "{\"path\":\"a.cc\"}" } }; };
    ok("all at once, and with nothing kept", asks(*p, "what is it", 2) && sc.refused.empty() && sc.last_body.find("cache_control") == std::string::npos &&
       shown(*p).shows("It is an int.") && !shown(*p).shows("from the cache"), sc.refused + shown(*p).dump());
    quit(*p);

    // Let go of what is oldest in the middle of a prompt.
    for(int i = 0; i < 3; i++) tr.put("big" + std::to_string(i) + ".cc", std::string(9000, 'b') + "\n");
    sc.asks = nullptr;
    sc.content = std::string(6000, 'w');
    p = start({ "--no-compact", "--context", "12000" });
    for(const char* const one : { "one", "two" }) asks(*p, one, 1);
    sc.asks = [](int round, const std::string&) {
        return round >= 3 ? std::vector<oa::call>() : std::vector<oa::call>{ { "toolu_" + std::to_string(round), "read_file", "{\"path\":\"big" + std::to_string(round) + ".cc\"}" } };
    };
    sc.content = "Read.";
    ok("prompts that are let go of on the way", asks(*p, "read them", 4) && sc.refused.empty() && shown(*p).shows("oldest earlier prompt(s) on the way"), sc.refused + shown(*p).dump());
    quit(*p);

    sc.asks = nullptr;
    sc.calls.clear();
    ::unsetenv("THE_KEY");
}

static void kept_warm(place& at) {
    const std::string& prog = at.prog;

    // With seconds for minutes, and a server that forgets. It has two requests
    // at once here, so it is one of its own.
    std::cout << "\nwhat is kept while nothing is sent (#548):\n";

    tests::script warm;
    sys::server::policy many;
    many.threads = 4;
    sys::server keeps(0, [&warm](sys::socketstream& s, const sys::peer&) { tests::serve(s, warm); }, "127.0.0.1", sys::tls_context(), many);
    keeps.on_error([](const std::exception&, const sys::peer&) {});
    std::thread serving([&keeps] { keeps.run(); });

    // Read again each second, so that a machine that is held up for some of them
    // does not let go of it. What is waited for below is longer than this.
    const double KEPT = 6, LONGER = 8;

    warm.kept_for = KEPT;
    warm.content = "First answer.";

    tests::tree tr;
    tr.put(".env", "TOKEN=hunter2\n");
    tr.put("AGENTS.md", "Be brief. " + std::string(3000, 'i') + "\n");

    const auto start = [&](const std::vector<std::string>& extra) {
        std::vector<std::string> argv = { prog, "--url", "http://127.0.0.1:" + std::to_string(keeps.port()) + "/v1", "--root", tr.path, "--protocol", "anthropic",
                                          "--model", "m", "--price", "m 2 10 2.5 0.1", "--context", "16384", "--warm-every", "1" };

        argv.insert(argv.end(), extra.begin(), extra.end());

        std::unique_ptr<tests::pty> p(new tests::pty(argv, ROWS, COLS));

        until(*p, [](const tests::vt& v) { return v.shows("offered:"); }, 10.0);

        return p;
    };

    const auto asks = [&](tests::pty& p, const std::string& prompt, int rounds) {
        const int n = warm.requests + rounds;

        p.send(prompt + "\r");

        return until(p, [&](const tests::vt& v) { return warm.requests >= n && v.row(STATUS_ROW).find("idle") != std::string::npos; }, 20.0);
    };

    std::unique_ptr<tests::pty> p = start({});

    // A question that somebody takes their time over.
    warm.calls = { { "toolu_1", "read_file", "{\"path\":\".env\"}" } };
    warm.calls_each_prompt = true;
    p->send("read it\r");
    ok("a question", until(*p, [](const tests::vt& v) { return !question_on(v).empty(); }, 10.0), shown(*p).dump());
    p->settle(LONGER);
    ok("while it waits, what was sent is read again to be kept", warm.warmed >= 3 && warm.requests == 1, std::to_string(warm.warmed) + shown(*p).dump());
    ok("  which nothing is said about", question_on(shown(*p)).find("? read .env?") == 0 && shown(*p).row(STATUS_ROW).find("asking") != std::string::npos, shown(*p).dump());
    p->send("y");
    until(*p, [&](const tests::vt& v) { return warm.requests >= 2 && v.row(STATUS_ROW).find("idle") != std::string::npos; }, 20.0);
    ok("  so that the next round finds it", warm.refused.empty() && warm.answered_read > 2 * warm.answered_written && warm.answered_upto.find("read it") != std::string::npos,
       std::to_string(warm.answered_read) + " " + std::to_string(warm.answered_written) + " " + warm.refused + warm.answered_upto);

    // And afterwards, with what the next one begins with.
    const int then = warm.warmed;
    p->settle(LONGER);
    ok("after a prompt what the next one begins with is kept", warm.warmed >= then + 3 && warm.warm_body.find("First answer.") != std::string::npos &&
       warm.warm_body.find("hunter2") == std::string::npos && warm.warm_body.find("\"thinking\"") == std::string::npos, std::to_string(warm.warmed - then) + warm.warm_body);

    warm.calls.clear();
    std::string upto;
    warm.asks = [&](int, const std::string&) { upto = warm.cache_upto; return std::vector<oa::call>(); };
    warm.content = "Second answer.";
    ok("  and it finds it, to the last word", asks(*p, "and now", 1) && warm.refused.empty() && upto.find("First answer.") != std::string::npos, warm.refused + upto);

    p->send("/stats\r");
    ok("/stats says how often, and for what", until(*p, [](const tests::vt& v) { return v.shows("more only to be kept, for $0.00"); }, 10.0), shown(*p).dump());

    // Those after the prompt with the ones in it, but for one that is on its way.
    const std::string row = shown(*p).row(shown(*p).find("it was read "));
    const int times = std::atoi(row.c_str() + row.find("it was read ") + 12);
    ok("  all of them", times >= then + 2 && times <= warm.warmed, std::to_string(times) + " of " + std::to_string(warm.warmed) + ", " + std::to_string(then) + " in the prompt");

    p->settle(3.0);
    p->send("/compact\r");
    ok("/compact finds it as well", until(*p, [](const tests::vt& v) { return v.shows("it goes on from that note"); }, 20.0) && warm.refused.empty() &&
       upto.find("Second answer.") != std::string::npos, warm.refused + upto + shown(*p).dump());

    // A conversation that is over.
    ok("one more", asks(*p, "more", 1));
    p->send("/new\r");
    p->settle(1.0);
    const int old = warm.warmed;
    p->settle(3.0);
    ok("/new ends it", warm.warmed == old, std::to_string(warm.warmed - old));

    // One that is not answered: requests goes up as it comes, and it is ten
    // minutes until juanaco would give up on it.
    ok("again", asks(*p, "again", 1));
    warm.hang = true;
    const int before = warm.requests;
    ok("  and one to be kept is on its way", until(*p, [&](const tests::vt&) { return warm.requests > before; }, 20.0));
    p->send("/quit\r");
    ok("  which leaving does not wait for", p->wait_for_exit(20.0) == 0);
    warm.hang = false;

    p = start({ "--warm-every", "290" });
    ok("one that is not due for minutes", asks(*p, "hello", 1));
    p->send("/quit\r");
    ok("  is not waited for either", p->wait_for_exit(20.0) == 0);

    p = start({ "--warm", "0" });
    ok("--warm 0", asks(*p, "hello", 1));
    const int none = warm.warmed;
    p->settle(3.0);
    ok("  keeps nothing after a prompt", warm.warmed == none);
    p->send("/quit\r");
    p->wait_for_exit(10.0);

    p = start({ "--no-cache" });
    warm.asks = nullptr;
    warm.calls = { { "toolu_1", "read_file", "{\"path\":\".env\"}" } };
    p->send("read it\r");
    ok("--no-cache", until(*p, [](const tests::vt& v) { return !question_on(v).empty(); }, 10.0), shown(*p).dump());
    p->settle(3.0);
    ok("  has nothing to keep while something waits", warm.warmed == none);
    p->send("n");
    until(*p, [](const tests::vt& v) { return v.row(STATUS_ROW).find("idle") != std::string::npos; }, 20.0);
    p->settle(3.0);
    ok("  nor afterwards", warm.warmed == none);
    p->send("/quit\r");
    p->wait_for_exit(10.0);

    warm.closing = true;
    keeps.stop();
    serving.join();
}

static void sent_meanwhile(place& at) {
    const std::string& prog = at.prog;
    tests::script& sc = at.sc;
    const std::string& url = at.url;

    std::cout << "\na prompt that is sent while the model is at work (#679):\n";

    tests::tree tr;

    for(int i = 0; i < 9; i++) tr.put("f" + std::to_string(i), "FILE" + std::to_string(i) + "\n");

    tests::tree home;

    ::setenv("XDG_DATA_HOME", (home.path + "/data").c_str(), 1);

    const auto start = [&](const std::vector<std::string>& extra) {
        std::vector<std::string> argv = { prog, "--url", url, "--root", tr.path, "--yes", "--instructions", "" };

        argv.insert(argv.end(), extra.begin(), extra.end());

        std::unique_ptr<tests::pty> p(new tests::pty(argv, ROWS, COLS));

        until(*p, [](const tests::vt& v) { return v.shows("offered: "); }, 10.0);

        return p;
    };

    const auto idle = [&](tests::pty& p, int requests) {
        return until(p, [&](const tests::vt& v) { return sc.requests >= requests && v.row(STATUS_ROW).find("idle") != std::string::npos && !v.shows("waits: "); }, 20.0);
    };

    const auto quit = [](tests::pty& p) {
        p.send("\x15/quit\r");

        ok("  /quit leaves", p.wait_for_exit(10.0) == 0);
    };

    const auto waits = [](tests::pty& p, const std::string& line) {
        enter(p, line);

        return until(p, [&](const tests::vt& v) { return v.shows("waits: " + line) || v.shows("before it): " + line); }, 5.0);
    };

    // What the last request ends with, from the last result on.
    const auto end = [&]() { const std::string b = sc.last_body; const std::size_t at = b.rfind("\"role\": \"tool\""); return b.substr(at == std::string::npos ? 0 : at); };

    // So many files, each a round, and then the answer.
    int files = 2, had = 0;

    sc.asks = [&](int, const std::string&) {
        if(had >= files) return std::vector<jlib::ai::openai::call>();

        return std::vector<jlib::ai::openai::call>{ { "", "read_file", "{\"path\":\"f" + std::to_string(had++) + "\"}" } };
    };

    sc.content = "Read.";

    std::string id;

    {
        std::unique_ptr<tests::pty> p = start({});

        sc.first_delay = 2;

        const int before = sc.requests;

        enter(*p, "read two");

        ok("it waits, above the prompt, which is free again", waits(*p, "leave f1 alone") && shown(*p).row(PROMPT_ROW - 1).find("waits: leave f1 alone   (Up takes it back)") == 0 &&
           shown(*p).row(PROMPT_ROW) == ">", shown(*p).dump());

        until(*p, [&](const tests::vt&) { return sc.requests >= before + 2; }, 10.0);

        const std::string second = end();

        ok("  and goes with the next round, after the results and as the user's", second.find("FILE0") != std::string::npos &&
           second.find("\"user\"") > second.find("FILE0") && second.find("leave f1 alone") > second.find("at work on the request above") &&
           second.find("at work on the request above") != std::string::npos, second);

        ok("  where it is in the transcript then", until(*p, [](const tests::vt& v) { return in_transcript(v, "> leave f1 alone") && !v.shows("waits: "); }, 5.0) &&
           shown(*p).find("> leave f1 alone") > shown(*p).find("f0"), shown(*p).dump());

        sc.first_delay = 0.2;
        idle(*p, before + 3);

        ok("  in the same prompt, and once", sc.requests == before + 3 && sc.last_body.find("leave f1 alone") == sc.last_body.rfind("leave f1 alone"), std::to_string(sc.requests - before));

        // With no further round.
        files = had = 0;
        sc.first_delay = 1.5;

        enter(*p, "say something");
        waits(*p, "and then this");
        waits(*p, "//that as well");

        ok("two of them are both seen", shown(*p).row(PROMPT_ROW - 2) == "waits: and then this" && shown(*p).row(PROMPT_ROW - 1).find("waits: //that as well") == 0, shown(*p).dump());

        idle(*p, before + 5);

        ok("  and with no further round are the next prompt, in their order", sc.requests == before + 5 && sc.last_body.find("and then this\\n\\n\\/that as well") != std::string::npos &&
           sc.last_body.rfind("at work on the request above") < sc.last_body.find("say something"), sc.last_body);

        // Taken back, and Escape.
        enter(*p, "a third");
        waits(*p, "one");
        waits(*p, "two");
        p->send("\x1bOA");

        ok("Up takes the last one back", until(*p, [](const tests::vt& v) { return v.row(PROMPT_ROW) == "> two" && v.row(PROMPT_ROW - 1).find("waits: one") == 0; }, 5.0), shown(*p).dump());

        p->send("\x1b");

        ok("Escape gives back what waits, before what is being typed", until(*p, [](const tests::vt& v) { return v.row(PROMPT_ROW - 1) == "> one" && v.row(PROMPT_ROW) == "  two" && !v.shows("waits: "); }, 5.0), shown(*p).dump());

        idle(*p, before + 6);
        p->settle(1.0);

        ok("  and nothing is sent by itself", sc.requests == before + 6, std::to_string(sc.requests - before));

        // After an Escape it is meant.
        p->send("\x15");
        enter(*p, "a fourth");
        p->send("\x1b");
        enter(*p, "this instead");
        idle(*p, before + 8);

        ok("what is sent after an Escape goes", sc.requests == before + 8 && sc.last_body.find("this instead") != std::string::npos, std::to_string(sc.requests - before) + shown(*p).dump());

        // Left with one that waits.
        sc.first_delay = 5;
        enter(*p, "a fifth");
        waits(*p, "for later");
        p->send("/quit\r");
        ok("  /quit leaves", p->wait_for_exit(10.0) == 0);
        sc.first_delay = 0;
    }

    {
        std::unique_ptr<tests::pty> p = start({ "--resume" });
        const int before = sc.requests;

        ok("one that waited when juanaco was left is in the prompt again, and is not sent", until(*p, [](const tests::vt& v) { return v.row(PROMPT_ROW) == "> for later"; }, 5.0) &&
           sc.requests == before, shown(*p).dump());

        for(int i = 0; i < 4; i++) p->send("\x02");

        ok("  and what went with a round is shown as what was said", until(*p, [](const tests::vt& v) { return in_transcript(v, "> leave f1 alone"); }, 5.0) && !shown(*p).shows("while you were at work"), shown(*p).dump());

        quit(*p);
    }

    // **A question keeps the keyboard.** What waits does not answer it, and goes
    // when it has been answered.
    {
        std::unique_ptr<tests::pty> p = start({ "--ask" });

        tr.put(".env", "KEY=1\n");

        const int before = sc.requests;

        sc.first_delay = 1.5;
        sc.asks = [&](int, const std::string&) {
            if(sc.requests > before + 1) return std::vector<jlib::ai::openai::call>();

            return std::vector<jlib::ai::openai::call>{ { "", "read_file", "{\"path\":\".env\"}" } };
        };

        enter(*p, "read it");
        waits(*p, "yes and also");

        ok("one that waits is no answer to a question", until(*p, [](const tests::vt& v) { return question_on(v).find("? read .env?") == 0; }, 10.0) && sc.requests == before + 1 &&
           shown(*p).row(PROMPT_ROW - 1).find("waits: yes and also") == 0, shown(*p).dump());

        p->send("n");
        idle(*p, before + 2);

        ok("  and goes with the answer to it", sc.requests == before + 2 && end().find("yes and also") != std::string::npos, end());

        sc.asks = [&](int, const std::string&) { return std::vector<jlib::ai::openai::call>{ { "", "read_file", "{\"path\":\".env\"}" } }; };
        enter(*p, "again");
        waits(*p, "or not");
        until(*p, [](const tests::vt& v) { return !question_on(v).empty(); }, 10.0);
        p->send("\x1b");

        ok("Escape at a question gives it back too", until(*p, [](const tests::vt& v) { return v.row(PROMPT_ROW) == "> or not"; }, 10.0), shown(*p).dump());

        idle(*p, before + 3);
        quit(*p);
    }

    // **By the other protocol, which has what was thought in it**, and the cache.
    {
        tests::script one;
        one.content = "Yes.";
        one.first_delay = 1.0;
        one.asks = [&](int, const std::string&) {
            if(one.requests > 2) return std::vector<jlib::ai::openai::call>();

            return std::vector<jlib::ai::openai::call>{ { "toolu_" + std::to_string(int(one.requests)), "read_file", "{\"path\":\"f" + std::to_string(int(one.requests)) + "\"}" } };
        };

        sys::server server(0, [&one](sys::socketstream& s, const sys::peer&) { tests::serve(s, one); }, "127.0.0.1");
        server.on_error([](const std::exception&, const sys::peer&) {});
        std::thread serving([&server] { server.run(); });

        std::unique_ptr<tests::pty> p = start({ "--url", "http://127.0.0.1:" + std::to_string(server.port()) + "/v1", "--protocol", "anthropic", "--model", "m", "--tokens", "1000" });

        enter(*p, "read two");
        waits(*p, "only f1");
        until(*p, [&](const tests::vt& v) { return one.requests >= 3 && v.row(STATUS_ROW).find("idle") != std::string::npos; }, 20.0);

        ok("by Anthropic's protocol it is taken too, and what was kept is found", one.requests == 3 && one.refused.empty() && one.last_body.find("only f1") != std::string::npos &&
           one.answered_read > one.answered_written, one.refused + " " + std::to_string(one.answered_read) + " " + std::to_string(one.answered_written) + shown(*p).dump());

        quit(*p);

        one.closing = true;
        server.stop();
        serving.join();
    }

    // **A server that does not answer is not asked again with it.**
    {
        tests::script one;
        one.content = "Yes.";
        one.first_delay = 1.5;

        std::unique_ptr<sys::server> server(new sys::server(0, [&one](sys::socketstream& s, const sys::peer&) { tests::serve(s, one); }, "127.0.0.1"));
        server->on_error([](const std::exception&, const sys::peer&) {});
        std::thread serving([&server] { server->run(); });

        std::unique_ptr<tests::pty> p = start({ "--url", "http://127.0.0.1:" + std::to_string(server->port()) + "/v1" });

        one.fails = true;

        enter(*p, "hello");
        waits(*p, "still there");

        ok("where the server fails it is given back", until(*p, [](const tests::vt& v) { return v.row(PROMPT_ROW) == "> still there" && v.row(STATUS_ROW).find("idle") != std::string::npos; }, 10.0) &&
           one.requests == 1, std::to_string(one.requests) + shown(*p).dump());

        quit(*p);

        one.closing = true;
        server->stop();
        serving.join();
    }

    sc.asks = nullptr;
    sc.first_delay = 0;

    ::setenv("XDG_DATA_HOME", (at.home.path + "/data").c_str(), 1);
}

static void never_answers(place& at) {
    const std::string& prog = at.prog;
    tests::script& sc = at.sc;
    const std::string& url = at.url;

    std::cout << "\na server that never answers:\n";

    sc.hang = true;

    tests::tree tr;

    tr.put("hello.cc", "original\n");

    tests::pty p({ prog, "--url", url, "--root", tr.path, "--yes",
                   "hello.cc" }, ROWS, COLS);

    until(p, [](const tests::vt& v) { return v.shows("juanaco"); }, 10.0);

    const int asked = sc.requests;

    p.send("this will not come back\r");

    // **"waiting", not "prefill".** Nothing is on the wire, and from the
    // client's side a server that is prefilling and one that has died
    // are the same thing -- which is #451 in one assertion.
    const bool waiting = until(p, [](const tests::vt& v) {
        return v.row(STATUS_ROW).find("waiting") != std::string::npos;
    }, 20.0);

    ok("  the status line says it is waiting, with a clock", waiting,
       "[" + shown(p).row(STATUS_ROW) + "]");

    // The clock is the only thing that changes during the silent
    // stretch, so it is the only proof the screen is still being painted.
    p.settle(2.5);

    ok("  and the clock advances while nothing arrives",
       shown(p).row(STATUS_ROW).find("waiting 0s") == std::string::npos,
       "[" + shown(p).row(STATUS_ROW) + "]");

    // **The screen keeps repainting through a blocking request**, which
    // is the whole reason the worker is on a thread. A slash command is
    // answered by the UI thread, so an answer appearing here is proof
    // that thread is not inside the HTTP read.
    p.send("/mode hunks\r");

    until(p, [](const tests::vt& v) { return v.shows("-- edits hunks"); },
          10.0);

    ok("  and the UI answers a command while it waits",
       shown(p).shows("-- edits hunks"), shown(p).dump());

    p.send("and so is this\r");

    until(p, [](const tests::vt& v) { return v.shows("waits: and so is this"); }, 10.0);

    {
        const tests::vt v = shown(p);

        ok("  a second prompt waits, and is seen to", v.row(PROMPT_ROW - 1).find("waits: and so is this") == 0 && v.row(PROMPT_ROW) == ">" && sc.requests == asked + 1,
           v.dump());

        ok("  so it is not in the transcript", !in_transcript(v, "> and so is this"),
           "found on row " + std::to_string(v.find("> and so is this")));
    }

    // The list of models is waited for no more than a reply is. It does not
    // come: this server is with the one above.
    {
        tests::pty q({ prog, "--url", url, "--root", tr.path }, ROWS, COLS);

        until(q, [](const tests::vt& v) { return v.shows("juanaco"); }, 10.0);
        q.settle(0.3);

        const auto from = std::chrono::steady_clock::now();

        q.send("/quit\r");

        const int left = q.wait_for_exit(15.0);

        // It gives up on that by itself after five seconds, so this one does
        // go by the clock.
        ok("  /quit does not wait for the list of models", left == 0 && seconds_since(from) < 3.5, std::to_string(seconds_since(from)));
    }

    // **The measurement this whole section exists for.** The request
    // timeout is ten minutes and `relay`'s destructor joins, so a
    // juanaco that waited for its worker would sit here for the whole of
    // it with the terminal already handed back.
    p.send("/quit\r");

    // Read as it goes, as a terminal does: leaving waits for what was
    // written to have been taken.
    for(int i = 0; i < 100 && ::kill(p.pid(), 0) == 0 && p.seen().rfind("\x1b[?1000l") == std::string::npos; i++) p.settle(0.05);

    const int status = p.wait_for_exit(15.0);

    // Not at the ten-minute timeout, nor after the half a minute that this
    // server keeps it for.
    ok("  /quit leaves anyway", status == 0, std::to_string(status));

    // Which it is not any more (#556): its connection was ended.
    p.settle(0.3);
    ok("  with no word of a request in flight", p.seen().find("still in flight") == std::string::npos);

    ok("  and still gives the mouse back",
       p.seen().rfind("\x1b[?1000l") != std::string::npos);

    ok("  nothing was written", tr.get("hello.cc") == "original\n",
       "[" + tr.get("hello.cc") + "]");

    sc.hang = false;
}

/** Whether a section is to be run: all are, or those that are named or are a
 *  part of what is, `app_juanaco_test anthropic kept`. */
static bool wanted(const std::string& name, int argc, char** argv) {
    for(int i = 1; i < argc; i++) if(name.find(argv[i]) != std::string::npos) return true;

    return argc < 2;
}

int main(int argc, char** argv) {
    // Or Enter would be asked about the keyboard of whoever is at the machine
    // (#571), who may well be typing.
    ::unsetenv("TERM_PROGRAM");

    std::cout << std::unitbuf;

    place at;

    at.prog = juanaco();
    at.jcode = jcode_path();

    // **No developer's own config, before anything starts** (#489). juanaco
    // reads $XDG_CONFIG_HOME/juanaco/config, and every child inherits this
    // environment, so without it a `format = whole` in somebody's home
    // directory would change what half of these assertions see. Empty until
    // the config tests below write one, and removed again after.
    ::setenv("XDG_CONFIG_HOME", at.home.path.c_str(), 1);
    ::mkdir((at.home.path + "/juanaco").c_str(), 0700);

    at.config = at.home.path + "/juanaco/config";

    // Nor their skills (#532), which are under their home.
    ::setenv("HOME", at.home.path.c_str(), 1);

    // And nowhere in their home directory for the sessions these tests make,
    // which every prompt that finishes now does (#503).
    ::setenv("XDG_DATA_HOME", (at.home.path + "/data").c_str(), 1);

    // Nor their taste in colour, which the style tests below look at (#507).
    ::unsetenv("NO_COLOR");

    sys::server server(0,
                       [&at](sys::socketstream& s, const sys::peer&) {
                           tests::serve(s, at.sc);
                       },
                       "127.0.0.1");

    server.on_error([](const std::exception&, const sys::peer&) {});

    std::thread th([&server]{ server.run(); });

    at.port = server.port();
    at.url = "http://127.0.0.1:" + std::to_string(at.port) + "/v1";

    static const struct {
        const char* name;
        void (*run)(place&);
    } SECTIONS[] = {
        { "skeleton", skeleton },
        { "config-file", config_file },
        { "config-that-is-wrong", config_that_is_wrong },
        { "words", words },
        { "styles", styles },
        { "sessions", sessions },
        { "scrolling", scrolling },
        { "history", history },
        { "wide-prompt", wide_prompt },
        { "bright-colours", bright_colours },
        { "chosen-colours", chosen_colours },
        { "the-mode", the_mode },
        { "word-keys", word_keys },
        { "the-rules", the_rules },
        { "rest-of-the-session", rest_of_the_session },
        { "what-was-read", what_was_read },
        { "rounds-and-room", rounds_and_room },
        { "limits-and-headers", limits_and_headers },
        { "tables-and-headings", tables_and_headings },
        { "a-reply", a_reply },
        { "prefill-progress", prefill_progress },
        { "follow-up", follow_up },
        { "tool-calls", tool_calls },
        { "a-key", a_key },
        { "a-kept-key", a_kept_key },
        { "first-run", first_run },
        { "environment", environment },
        { "add-and-drop", add_and_drop },
        { "skills", skills },
        { "instructions", instructions },
        { "questions", questions },
        { "two-edits", two_edits },
        { "yes-then-escape", yes_then_escape },
        { "no-is-not-stop", no_is_not_stop },
        { "pressed-twice", pressed_twice },
        { "resized", resized },
        { "interrupted", interrupted },
        { "jcode-asks-the-same", jcode_asks_the_same },
        { "jcode-writes-the-same", jcode_writes_the_same },
        { "in-pieces", in_pieces },
        { "escape-mid-reply", escape_mid_reply },
        { "escape-in-silence", escape_in_silence },
        { "escape-in-prefill", escape_in_prefill },
        { "no-stream", no_stream },
        { "model", model },
        { "files", files },
        { "stats", stats },
        { "anthropic", anthropic },
        { "kept-warm", kept_warm },
        { "sent-meanwhile", sent_meanwhile },
        { "never-answers", never_answers },
    };

    bool any = false;

    for(const auto& s : SECTIONS) {
        if(!wanted(s.name, argc, argv)) continue;

        // Whatever the one before it had it do.
        at.sc.as_new();
        s.run(at);
        any = true;
    }

    if(!any) {
        std::cout << "there is none of that name; there are:\n";

        for(const auto& s : SECTIONS) std::cout << "  " << s.name << "\n";

        failures++;
    }

    at.sc.closing = true;

    server.stop();
    th.join();

    // What a green run does not establish.
    //
    // **Nothing about a model.** Every reply here was written in this file.
    // What a model actually sends is untested by anything in `make check` and
    // needs a GGUF, which is #236's bargain one app over.
    //
    // **Not streaming**, which does not exist yet (#448) -- and one assertion
    // above is written to fail when it does.
    //
    // **Not the confirm dialog** (#449). The two paths tested are --yes and
    // nothing-is-written; the one in between, where a user is asked, cannot
    // be written until the keystroke can travel to the worker.
    //
    // **Not a tool call and not a build.** The scripted endpoint asks for
    // neither, so `until_built`'s second attempt and the `build` rows in the
    // transcript have never been drawn by a test.
    //
    // **Not cancellation.** `/quit` during a request is checked; Escape is
    // #448, and the exchange's `wanted()` check is reached only at a round
    // boundary, which no reply here has more than one of.
    std::cout << "\n" << (failures ? "FAILED" : "PASSED") << ": "
              << failures << " failure(s)\n";

    return failures ? 1 : 0;
}
