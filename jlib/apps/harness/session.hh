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

#ifndef JLIB_APPS_HARNESS_SESSION_HH
#define JLIB_APPS_HARNESS_SESSION_HH

/**
 * juanaco's sessions on disk (#503): what a conversation is made of, one JSON
 * file each, in a directory per project.
 *
 * ## What is not here, on purpose
 *
 * **No key and no `yes`.** There is no field for either, so no caller can
 * save one by accident: a key in a file is what #497 exists to avoid, and
 * resuming must not quietly bring back writing without asking.
 *
 * **No file contents.** A conversation arrives as jcode::remember() left it
 * (#461), with the files, the edits and the tool results already taken out.
 *
 * ## One serialiser for a turn
 *
 * Each prompt is stored as an `ai::openai::request` holding its turns, which
 * is the shape that already writes and reads tool calls and the ids their
 * results name. A second one here would be a second thing to keep in step
 * with the protocol.
 */

#include <jlib/ai/chat.hh>

#include <cstdint>
#include <exception>
#include <string>
#include <vector>

namespace jlib {
namespace apps {
namespace session {

class exception : public std::exception {
public:
    exception(const std::string& msg = "") : m_msg("session exception: " + msg) {}

    const char* what() const noexcept override { return m_msg.c_str(); }

protected:
    std::string m_msg;
};

/** One session. */
struct saved {
    /** When it began, `20261223-141502`; empty until it is first saved. */
    std::string id;

    /**
     * When it was last saved, in microseconds since the epoch, and 0 before
     * that. store::save() compares it with the file's to notice that somebody
     * else has saved the same session since.
     */
    std::int64_t at = 0;

    /** The endpoint the model below was chosen from. */
    std::string url;
    std::string model;

    std::string format;       ///< "whole" or "hunks"
    bool loop = false;        ///< whether the build runs between attempts
    unsigned int rounds = 0;  ///< 0 for no limit
    unsigned int attempts = 0;

    /** The files offered, relative to the root. */
    std::vector<std::string> names;

    /** The files read that may hold a secret, by name and with nothing of
     *  what was in them: the conversation may have it (#519). */
    std::vector<std::string> secrets;

    /** Every prompt, oldest first, each as jcode::remember() left it. */
    std::vector<std::vector<ai::message> > conversation;

    /**
     * The last of them had not ended (#566): it was saved on its way, after each
     * round, so that a machine that goes down takes a round and not an hour.
     */
    bool unfinished = false;

    /** What was sent and had not reached the model (#679), as it was typed. */
    std::vector<std::string> waiting;
};

/** One line of a list. */
struct listed {
    std::string id;
    std::int64_t at = 0;
    std::size_t prompts = 0;
    std::string first;        ///< how the first prompt began, one line of it
    bool unfinished = false;  ///< saved::unfinished

    /** Why it could not be read, and then nothing above but `id` is set. */
    std::string error;
};

/**
 * Whether `text` has the shape of an id: `YYYYMMDD-HHMMSS`, and `-N` after it
 * when two began in one second.
 *
 * It decides whether the argument after `--resume` is an id or a file, and it
 * is checked before an id becomes part of a path.
 */
bool is_id(const std::string& text);

/**
 * `$XDG_DATA_HOME/juanaco`, or `~/.local/share/juanaco` when that is unset or
 * relative, which the basedir spec says to ignore. Empty with no `HOME`.
 */
std::string data_home();

/** The sessions of one project. */
class store {
public:
    /**
     * @param home data_home(), or a test's own directory
     * @param root the project, which must exist: it is resolved, so that a
     *             symlink to it finds the same sessions
     */
    store(const std::string& home, const std::string& root);

    /** Where they are, whether or not anything has been saved there. */
    const std::string& directory() const { return m_dir; }

    /** @throws exception naming the file, if it cannot be read as one */
    saved load(const std::string& id) const;

    /** Newest first, and the ones that cannot be read last. */
    std::vector<listed> list() const;

    /**
     * Write it, giving it an id if it has none and a new `at`.
     *
     * Written beside the file and renamed over it, so a crash leaves the last
     * good one, under a lock, so that two processes cannot both decide the
     * file is theirs.
     *
     * @return the id it had, when the file had been saved by somebody else
     *         since `at` and this went to a new one instead; else empty
     */
    std::string save(saved& s) const;

private:
    std::string path(const std::string& id) const;

    std::string m_root;
    std::string m_dir;
};

}
}
}

#endif // JLIB_APPS_HARNESS_SESSION_HH
