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

#ifndef JLIB_APPS_HARNESS_UNDO_HH
#define JLIB_APPS_HARNESS_UNDO_HH

/**
 * @file undo.hh
 *
 * All of a project as it was before a prompt changed it, and back to that
 * (#577).
 *
 * What a command does to a project cannot be told by reading it, and to ask
 * about each is to be answered without being read. So it is made undoable, and
 * then it need not be asked about.
 *
 * ## A snapshot
 *
 * A copy of the whole tree, `.git` and what git ignores with it, that shares
 * what is in the files with the tree until one of the two changes. macOS makes
 * one in a single call, and for a jlib with its builds it takes a twentieth of a
 * second. It is kept in juanaco's own directory, which no command can write.
 *
 * ## Whose a change is
 *
 * What there was is written down before a prompt and after it. **What is not as
 * the prompt left it has been changed by somebody else since**, and is theirs:
 * it is left alone, and said to be. What was changed by hand while a prompt ran
 * looks like the model's.
 */

#include <cstdint>
#include <map>
#include <string>
#include <vector>

namespace jlib {
namespace apps {
namespace undo {

/** What a file is known by, without reading it. */
struct stamp {
    std::uint64_t size = 0;
    std::int64_t changed = 0;       ///< in nanoseconds
    std::uint32_t mode = 0;

    bool operator==(const stamp&) const = default;
};

/** Every file of a tree by its path from the top, a directory with a `/` at the
 *  end. */
typedef std::map<std::string, stamp> listing;

enum class kind { changed, made, gone };

/** One file, and what was done to it, which is to be put right. */
struct change {
    std::string name;
    kind what = kind::changed;
};

/** What an undo would do, or did. */
struct plan {
    std::vector<change> files;          ///< to be put back; not those in `.git`
    std::vector<std::string> kept;      ///< changed since by somebody else
    std::vector<std::string> failed;    ///< and why
    bool git = false;                   ///< `.git` is put back
    bool git_kept = false;              ///< it is not, being changed since
    unsigned prompts = 0;

    bool empty() const { return files.empty() && !git; }
};

/** In words: `2 changed, 1 made, .git`. */
std::string spell(const plan& p);

class history {
public:
    /**
     * @param dir  for the snapshots, where no command can write
     * @param root the project
     */
    history(const std::string& dir, const std::string& root);

    /**
     * Before the first change of a prompt.
     *
     * @return why there is no snapshot, or empty if there is one
     */
    std::string begin();

    /** When the prompt is over. A snapshot of what did not change is dropped. */
    void end();

    /** Why the last begin() made none, or empty. */
    const std::string& missing() const { return m_missing; }

    /** How many prompts there are to undo. */
    unsigned size() const;

    /** What it would be to undo the last `n`; fewer if there are fewer. */
    plan look(unsigned n) const;

    /** Do that. Undoes nothing that look() did not say. */
    plan back(unsigned n);

    /** The same of the last undo, until the next begin(). */
    bool undone() const;
    plan look_again() const;
    plan again();

private:
    struct entry;

    std::string start();
    std::vector<entry> entries(const std::string& in) const;
    plan compare(const std::vector<entry>& of) const;
    void put_back(plan& p, const entry& to) const;
    std::string make(const std::string& at) const;
    void settle(const std::string& at) const;

    /** What there is, those that were put back being what they were. */
    listing here() const;
    listing known(listing l) const;

    std::string m_dir;
    std::string m_root;
    std::string m_missing;
    std::string m_now;      ///< the one that begin() made, until end()
};

/** How many are kept. */
const unsigned MOST = 10;

}
}
}

#endif // JLIB_APPS_HARNESS_UNDO_HH
