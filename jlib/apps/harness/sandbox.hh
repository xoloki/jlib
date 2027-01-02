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
 */

#ifndef JLIB_APPS_HARNESS_SANDBOX_HH
#define JLIB_APPS_HARNESS_SANDBOX_HH

/**
 * @file sandbox.hh
 *
 * Running the project's build, and a model's commands (#543), where they can do
 * little else (#520).
 *
 * The rules (#519) decide whether a build runs. What it then does is up to the
 * tree, and a model that may write the tree can have a build do anything that
 * the user can. So it runs in the operating system's own sandbox.
 *
 * ## What it may do
 *
 * - **Write** in the project and the temporary directories. Not to `.git`,
 *   where a hook is a program that git runs later, and outside of this; see
 *   `manner::commits` for one that is about git.
 * - **Read** the project, and what is outside of the home directory: compilers
 *   and their headers. Not the home directory, which is where keys are.
 * - **Connect** to this machine and no other, tests having servers of their own.
 * - **Nothing through anybody else.** It has no way to ask launchd for a
 *   service, and so none to open an application, to start something outside, or
 *   to be given a password from the Keychain. With `network = all` it can speak
 *   to launchd, there being no other way to look up a name, and is still given
 *   no service that acts for it; it could turn off an agent of the user's.
 *
 * `sandbox-read`, `sandbox-write` and `network` open what a project needs.
 *
 * ## One that only reads
 *
 * `manner::reads_only` is for what nobody was asked about: **nothing it does may
 * matter to anybody**. It writes in a directory of its own, `$TMPDIR`, and
 * nowhere else, not in the temporary directories that others use; it has no
 * network, this machine included; it is not given the environment, where people
 * keep keys, but for a few that are none; and it reads the project and the system's
 * programs and libraries, but not all else that is outside of the home
 * directory, since what it reads is sent to a model.
 *
 * ## How
 *
 * With `sandbox-exec` on macOS, which is told what is closed by name, and with
 * `bwrap` on Linux, which is told by what is there; see bwrap.hh for what that
 * makes of a file that is not there yet.
 *
 * ## What it is not
 *
 * It is not `sys::box`, which does one computation and has no files at all. And
 * what it can read outside of the home directory is all that the user can.
 */

#include <jlib/apps/harness/rules.hh>

#include <chrono>
#include <functional>
#include <string>
#include <vector>

namespace jlib {
namespace apps {
namespace sandbox {

/** What it may connect to. */
enum class network { none, loopback, all };

struct settings {
    bool on = true;

    /** Directories or files, absolute, beyond those that are always open. What
     *  may be written may be read. */
    std::vector<std::string> read, write;

    network reach = network::loopback;
};

/**
 * A path for `sandbox-read` or `sandbox-write`, with `~` for the home directory.
 *
 * @return what is wrong with it, or empty
 */
std::string parse_path(const std::string& text, std::string& into);

/** `none`, `loopback` or `all`. @return what is wrong with it, or empty */
std::string parse_network(const std::string& text, network& into);

/**
 * Why there is no sandbox here, or empty if there is one.
 *
 * Found by using it, once: macOS does not confine what is confined already,
 * and says so only when asked to.
 */
const std::string& missing();

/**
 * A directory that is the `$TMPDIR` of all that is confined, there until this
 * program ends. Empty if none could be made. **Whatever is in it was written by
 * a model**, and so it is not the user's own, which other programs believe.
 */
const std::string& scratch();

/** What came of running something. */
struct outcome {
    int status = 0;         ///< its own, or 128 and the signal that ended it
    std::string output;     ///< what it wrote to either, in that order
    bool late = false;      ///< it was ended when its time was up
};

/** How something is run. */
struct manner {
    settings box;

    /** It changes nothing; see above. Only a sandbox can hold it to that. */
    bool reads_only = false;

    /** Its `$TMPDIR` is scratch(), though nothing confines it. One that is
     *  confined always has that, so that what one of them made there can be put
     *  in the project by another. **And it can name what it needs** when it
     *  fails, being a command and not the build; see explain(). */
    bool shares_scratch = false;

    /**
     * Names in the environment that it is given though it only reads, and with
     * them the network, and what macOS checks a certificate with (#580). For one
     * program that somebody has said is to have them, and nothing else on its
     * line. It has a home of its own, which no other can write in: what would be
     * there is its config, and that can name programs to run.
     */
    std::vector<std::string> lent;

    /** And names that it is not given, being lent to somebody else. */
    std::vector<std::string> kept_back;

    /** What it reads, or nothing. */
    std::string input;

    /** A directory to go in front of its PATH, or none. */
    std::string front;

    /** Called several times a second while it runs. What that takes is not
     *  counted in `most`. */
    std::function<void()> meanwhile;

    /** What is closed to it in the project, for reading and for writing. */
    std::vector<rules::closure> unread, unwritten;

    /**
     * That is closed to one that is not confined too, and nothing else is
     * (#635). **Where there is a sandbox to do it with**, and then it can make
     * none of its own, nor run what is run as somebody else, `sudo` and `ps`;
     * and not to what another program does for it.
     */
    bool closed_all_the_same = false;

    /**
     * It may write in `.git`, being a git command that somebody agreed to. **But
     * for what git takes a program from, and would run outside of this**: hooks,
     * the config, what says where those are, and a rebase that is half done,
     * whose list can have commands in it.
     */
    bool commits = false;

    /** Where it is run, or empty for where this is. */
    std::string where;

    /** How long it may take, or 0 for as long as it does. */
    std::chrono::seconds most{0};

    /** Told what it writes as it does. */
    std::function<void(const std::string&)> heard;

    /** A session of its own: no terminal to read keys from or to write to, and
     *  all that it started can be ended with it. Without, Ctrl-C at the
     *  terminal reaches it, which is for a program that has no screen. */
    bool apart = true;

    /** Asked several times a second; false ends it. */
    std::function<bool()> wanted;
};

/**
 * Take what this program was started with in its environment from where others
 * can read it. **To be the first thing in main()**, before there is a thread.
 *
 * Any program can ask the system for the environment of another of the same user,
 * and on macOS no sandbox can forbid it: a command could have the key that it was
 * not given from juanaco itself, with nobody asked. But what the system gives is
 * what is in one place in memory, as it was put there at the start and as it is
 * now. So all of it is copied and written over there, but for what is no secret;
 * to this program it is as it was.
 *
 * It does nothing for any other program that has a key in its environment.
 */
void hide_environment();

/**
 * Run a program, with no shell, nothing to read, and confined if `how` says so.
 *
 * @param root the project, which is what it may write in
 * @throws std::runtime_error if it could not be started, if it was to be
 *         confined and there is no sandbox, or if it was stopped
 */
outcome run(const std::vector<std::string>& argv, const std::string& root, const manner& how);

/**
 * Have macOS find its compiler, before something is run that may want it (#567).
 *
 * `/usr/bin/cc`, `make` and `git` ask `xcrun` where the real one is. In here that
 * complains of what is closed to it, until the answer is in `$TMPDIR`, and what
 * it says would be sent to a model with the rest. It is tried once, all of them
 * having the same `$TMPDIR`, and not again if it was stopped or took too long, and
 * does nothing where there is no sandbox or no Xcode. It never throws.
 *
 * @param how what is about to be run
 */
void find_compiler(const std::string& root, const manner& how);

/** What one that failed in there could and could not do, for a model; empty for
 *  one that nothing was closed to. */
std::string explain(const manner& how);

/** The same for a person, a line for each. */
std::vector<std::string> describe(const settings& s);

/** The profile that macOS is given, and the paths that it names. */
struct profile {
    std::string text;
    std::vector<std::string> parameters;    ///< `NAME=path`
};

/** @param scratch the directory of its own of one that only reads */
profile profile_for(const std::string& root, const manner& how, const std::string& scratch);

}
}
}

#endif // JLIB_APPS_HARNESS_SANDBOX_HH
