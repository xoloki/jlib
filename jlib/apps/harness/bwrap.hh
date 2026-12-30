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

#ifndef JLIB_APPS_HARNESS_BWRAP_HH
#define JLIB_APPS_HARNESS_BWRAP_HH

/**
 * @file bwrap.hh
 *
 * The sandbox of Linux (#520), which is made of namespaces, by `bwrap`. What it
 * may do is what sandbox.hh says, and this is how.
 *
 * ## By what is there, and not by name
 *
 * macOS is told which names are closed. Here a program is given a machine in
 * which some files are not to be had: something else is mounted over each, and
 * so **only over what is there when it starts**. What it makes under a name that
 * is closed to it can only be found when it is over, and is then moved out of
 * the project; see `watch`.
 *
 * All but the filter is the same on any system, so that it can be tried on one
 * that has no bwrap.
 */

#include <jlib/apps/harness/sandbox.hh>

#include <functional>
#include <map>
#include <set>
#include <string>
#include <vector>

namespace jlib {
namespace apps {
namespace sandbox {
namespace bwrap {

/** By where it is and not by PATH, since a profile of AppArmor's goes by that. */
extern const char* const PROGRAM;

/** Where things are, all of them as the filesystem has them. */
struct places {
    std::string root;                       ///< the project
    std::set<std::string> homes;            ///< closed, but for what is opened in them
    std::vector<std::string> repository;    ///< what git has outside of the project
    std::vector<std::string> own;           ///< juanaco's, closed whatever is opened
    std::string scratch;                    ///< `$TMPDIR`
    std::string tmp;                        ///< what is `/tmp` to one that writes
    std::string lent;                       ///< the home of one that is lent something

    /** Directories and what is there in place of each; see `made_elsewhere`. */
    std::map<std::string, std::string> instead;
};

/**
 * What bwrap is told, for one that is confined: all that comes before the
 * program.
 *
 * @throws std::runtime_error if more is closed than bwrap can be told
 */
std::vector<std::string> confining(const places& at, const manner& how);

/** The same for one to which some files are closed and nothing else is. */
std::vector<std::string> closing(const places& at, const manner& how);

/**
 * What a program must not make in the project and could not be kept from making,
 * since there was nothing to mount anything over: **a hook, a skill, or
 * instructions to every later session**.
 *
 * Made before it runs, and asked when nothing of it is running any more.
 */
class watch {
public:
    watch(const places& at, const manner& how);

    /**
     * Move what was not there before out of the project, to `into`, and put back
     * a link that is another now.
     *
     * @return a line about each, or nothing
     */
    std::vector<std::string> set_right(const std::string& into) const;

private:
    /** Each that is there under a name that is closed, and where it goes if it
     *  is a link. */
    std::map<std::string, std::string> closed() const;

    places m_at;
    manner m_how;
    std::map<std::string, std::string> m_before;
};

/**
 * What may be written outside of the project and is not there yet, on which
 * nothing can be mounted either. **To make it takes writing in the directory
 * that it is in**, which nobody has agreed to. So there is another directory in
 * that one's place, with what it has in it to be read, and what was made there
 * by a name that was agreed to is moved to where it is to be, when it is over.
 */
class made_elsewhere {
public:
    /** @param dir an empty directory, for as long as this is. Only asked for if
     *             there is something to be put in it. */
    made_elsewhere(const places& at, const manner& how, const std::function<std::string()>& dir);

    /** For `places::instead`. */
    const std::map<std::string, std::string>& instead() const { return m_instead; }

    /** Move it. @return a line about each that could not be, or that was made
     *  there and nobody has agreed to */
    std::vector<std::string> set_right() const;

private:
    std::map<std::string, std::string> m_instead;
    std::set<std::string> m_agreed, m_there;
};

/**
 * What the kernel is to refuse, as it wants to be told; empty if this processor
 * is not one that it is written for.
 *
 * **What no namespace is in the way of**: the keys of the user's session, and
 * sockets of a kind that is not known here, of which one reaches the machine
 * that a virtual one runs on.
 *
 * @param network whether it may have any, its own loopback included
 */
std::string filter(bool network);

}
}
}
}

#endif // JLIB_APPS_HARNESS_BWRAP_HH
