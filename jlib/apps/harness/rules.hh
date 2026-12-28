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

#ifndef JLIB_APPS_HARNESS_RULES_HH
#define JLIB_APPS_HARNESS_RULES_HH

/**
 * @file rules.hh
 *
 * What a model may do (#519): allow, ask or deny, for every read, edit and
 * command, in one place that all of them go through.
 *
 * ## No model is trusted more than another
 *
 * Nothing here knows which model is asking, or whether it runs on this
 * machine. A local one's words stay here and its tools do not: a build runs
 * what it wrote.
 *
 * ## It is not a sandbox
 *
 * It decides what jcode does for a model. A build is allowed or not, and what
 * the build then does is not seen from here: that is sandbox.hh (#520).
 */

#include <atomic>
#include <map>
#include <memory>
#include <set>
#include <string>
#include <vector>

namespace jlib {
namespace apps {
namespace rules {

/** What is to be done. A search is a read of every file it shows, and `outside`
 *  is to run a command where nothing holds it, which a `run` is not. */
enum class act { read, edit, run, fetch, outside };

enum class answer { allow, ask, deny };

/**
 * What is done without asking when no rule says (#570): nothing, edits, or all
 * that can only change the project, commands and builds being held to that by
 * the sandbox.
 */
enum class leave { ask, edits, automatic };

/** One that several have, and that can be changed while they do: somebody who
 *  is asked for the fifth time wants the sixth not to be. */
typedef std::shared_ptr<std::atomic<leave> > standing;

/** Why a command was allowed when it was by `leave::automatic`, which is worth
 *  no more than the sandbox that it is run in. */
extern const char* const BY_LEAVE;

const char* spell(leave l);
const char* spell(act a);

/** The same at the start of a question, where nobody is to read over it. */
const char* in_question(act a);

const char* spell(answer a);

/** One rule, as `deny = read secrets/` has it. */
struct rule {
    answer says = answer::ask;
    act what = act::read;
    std::string pattern;

    /** Where it was written, or for one of our own why it is there. */
    std::string where;
};

/**
 * Read a rule: `read`, `edit`, `run`, `outside` or `fetch`, and then a pattern.
 *
 * ## Patterns for files
 *
 * - `*` and `?` stay within a name and `**` goes through directories. Nothing
 *   else is special, so `[id].tsx` is a file called that.
 * - **With no `/` it is a name, wherever it is**: `*.pem`.
 * - **With one it is a path from the root**: `src/main.cc`. `./Makefile` is
 *   the one at the top.
 * - **Ending in `/` it is a directory** and everything in it.
 *
 * One that could never match, being absolute or having a `..` in it, is an
 * error: it would look like a file kept back, and not be one.
 *
 * For `run` it is the whole command, and `*` is anything. An `allow` with a
 * star in it is about one command and not several: `git diff*` is not
 * `git diff; make install`, nor `git diff $(...)`. What holds back is read
 * widely here too, and `deny = run git push*` is about each part of a line. A
 * shell has more ways to say a thing than a pattern can know, so it is there to
 * be asked or not, and the sandbox is the limit (#520).
 *
 * For `outside` it is the same, about a command that is to run where there is no
 * such limit. A `run` that lets through is not about those, and one that holds
 * back is.
 *
 * ## Patterns for pages
 *
 * For `fetch` it is a host, `docs.python.org`, or one and where on it, with `*`
 * for anything: `docs.rs/serde*`. An `allow` is that host and no other. What
 * holds back is all that is under it as well, `deny = fetch example.org` being
 * about `www.example.org` too.
 *
 * @return what is wrong with it, or empty
 */
std::string parse(answer says, const std::string& text, const std::string& where,
                  rule& into);

/**
 * Whether `path`, from the root, is one of those that `pattern` lets through:
 * as an `allow` is read, which is no more than it says. False for a pattern
 * that is not one; see parse().
 */
bool matches(const std::string& pattern, const std::string& path);

/**
 * What a session has been told and has seen, which some answers turn on.
 *
 * It lasts as long as the conversation does, since what a model has read is in
 * there. `granted` is not kept with a saved one, any more than `yes` is:
 * coming back to a session must not quietly bring back leave to do things.
 */
struct memory {
    /** What was answered with yes for the session: `edit src/a.cc`. */
    std::set<std::string> granted;

    /** The files read that may hold a secret. */
    std::vector<std::string> secrets;

    /** The commands that were run in the sandbox, and in words what came of each:
     *  for somebody who is asked whether one may run outside of it. */
    std::map<std::string, std::string> tried;

    /** Whether a build has been agreed to since the last of those was read,
     *  and since a model last changed anything. */
    bool built = false;

    bool operator==(const memory&) const = default;
};

/** What was decided, and because of what. */
struct ruling {
    answer says = answer::ask;

    /** The rule that said so, in words; empty when none did, and it is what is
     *  done when none does. */
    std::string why;

    /** It goes out of the machine, so that after a secret was read it is asked
     *  about each time. */
    bool out = false;
};

/**
 * Files that are closed, or open again, to a program that is run in the project:
 * a regular expression for their whole path. **The last one that matches
 * counts.**
 */
struct closure {
    bool open = false;
    std::string regex;

    /** It is not closed, and is only to stay where it is: what is in it would
     *  have another name if it had. */
    bool stays = false;

    bool operator==(const closure&) const = default;
};

/** One for a file or a directory by its path, and all that is in it. */
closure close_path(const std::string& path);

/** The directories that `path` is in, from `root` down and without it, each to
 *  stay where it is. */
std::vector<closure> keep_above(const std::string& root, const std::string& path);

/**
 * The rules in force.
 *
 * ## Which one counts
 *
 * **Deny beats ask, and ask beats allow**, whatever order they were written
 * in, so that adding a rule can only be read one way. When none matches, a
 * read is allowed and an edit or a command is asked about.
 *
 * **A rule that holds back is read widely and one that lets through is
 * not.** `deny` and `ask` take no notice of case, a filesystem often taking
 * none, and cover all of a directory that they match. `allow` means the files
 * that it says.
 *
 * ## The ones that are always there
 *
 * - **Denied**: `.git`, where a hook is a program that git runs, and juanaco's
 *   own config and sessions, where these rules are. No rule changes that.
 * - **Asked about**: reading what usually holds a secret, and editing
 *   `AGENTS.md` and `CLAUDE.md`, which are instructions to every later
 *   session. An `allow` changes that only by naming the file, or by being the
 *   same pattern: `allow = read **` was not written with `.env` in mind.
 */
class gate {
public:
    gate();

    void add(const rule& r) { m_rules.push_back(r); }

    /** One of our own: asked about, unless an `allow` names it. */
    void hold(act what, const std::string& pattern, const std::string& why);

    /**
     * What `yes` means: an edit that no rule matches is not asked about.
     */
    void allow_edits(bool yes) { *m_leave = yes ? leave::edits : leave::ask; }

    /** The same and more, by what somebody else may change. */
    void follow(const standing& s) { m_leave = s; }

    /** The build the user named, which is allowed when no rule matches. */
    void name_build(const std::string& command) { m_build = command; }

    /**
     * May `what` be done to `target`?
     *
     * @param target a path from the root, or a command
     * @param full   the same path as the filesystem has it, for the
     *               directories that are denied wherever the root is
     */
    ruling judge(act what, const std::string& target,
                 const std::string& full = std::string()) const;

    /**
     * May a program that is lent something be called so (#580)?
     *
     * By the rules about running, each about all of the call: its words are what
     * a shell has made of them, so that a `;` in one is a letter in it. **When
     * none matches it is asked about**, whatever is done without asking else.
     */
    ruling judge_call(const std::string& call) const;

    /**
     * Whether what is in `target` may be a secret, however it came to be
     * read: one of the names that usually are, or one that a rule holds back.
     */
    bool secret(const std::string& target, const std::string& full = std::string()) const;

    /**
     * The same answers, for a program that asks nobody (#543): what would be
     * denied or asked about here is closed to it, unless `known` has it agreed
     * to. `.git` and juanaco's own are not in it, being the sandbox's to close.
     *
     * @param root as the filesystem has it
     * @param ours whether our own rules are in it, or only the user's: a
     *             project's tests may well make a `.pem` and read it
     */
    std::vector<closure> closed(act what, const std::string& root, const memory& known,
                                bool ours = true) const;

    /** What a `deny` of the user's closes, and nothing else: for a program that
     *  is held to no more than that (#635). */
    std::vector<closure> denied(act what, const std::string& root) const;

    /** The patterns of the user's own that let `what` through. */
    std::vector<std::string> allowed(act what) const;

    /** The rules in force, a line for each, in the order they count. */
    std::vector<std::string> describe() const;

private:
    std::vector<rule> m_rules;      ///< the user's
    std::vector<rule> m_held;       ///< our own that ask
    std::vector<std::string> m_private;

    standing m_leave = std::make_shared<std::atomic<leave> >(leave::ask);
    std::string m_build;
};

/** Where juanaco keeps its config and its sessions, each by every name it has. */
std::vector<std::string> own_directories();

/** `command`, and then each of the parts that a shell might run by itself. By the
 *  characters and not by the quotes round them, so there may be too many. */
std::vector<std::string> parts_of(const std::string& command);

/** The one of the two that lets less through. */
const ruling& stricter(const ruling& a, const ruling& b);

}
}
}

#endif // JLIB_APPS_HARNESS_RULES_HH
