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

#ifndef JLIB_APPS_HARNESS_SKILL_HH
#define JLIB_APPS_HARNESS_SKILL_HH

/**
 * @file skill.hh
 *
 * Instructions for one kind of task, in the context when that task comes up and
 * not before (#532).
 *
 * **The format is Claude Code's**: a directory for each, whose name is the
 * skill's, and in it a `SKILL.md` that starts with fields between two `---` and
 * goes on with the instructions. Of one that nobody has asked for, a model has
 * the name and the `description`.
 *
 * ## Whose words they are
 *
 * A project's came with the project, and its `AGENTS.md` is no different: text
 * that somebody else may have written, for a model to do as it says. Nothing can
 * check that. What holds is that whatever comes of it goes through the rules as
 * if there were no skill, so a field that hands out leave, as `allowed-tools`
 * does elsewhere, is not read at all. Nor is a line that has a command run as the
 * skill is loaded: a model gets it as it is written.
 *
 * The user's own is found before a project's of the same name, so that a clone
 * cannot put another in its place.
 */

#include <jlib/apps/harness/jcode.hh>

#include <string>
#include <vector>

namespace jlib {
namespace apps {
namespace skill {

struct skill {
    std::string name;           ///< its directory's
    std::string description;    ///< on one line
    std::string at;             ///< the directory, resolved
    std::string from;           ///< and as somebody would write it
    std::string wrong;          ///< why it cannot be used, or empty

    bool offered = true;        ///< may a model ask for it: `disable-model-invocation`
};

/** Where a project has its own, under its root. */
extern const char* const IN_PROJECT;

/**
 * Take a `SKILL.md` apart.
 *
 * Of YAML what these files have: a value on its line, in quotes or not, one that
 * goes on in the lines below it, and `>` and `|`.
 *
 * @param s    gets the description and whether it is offered
 * @param body gets what comes after the fields
 * @return what is wrong with it, or empty
 */
std::string parse(const std::string& text, skill& s, std::string& body);

/**
 * All that there are, by name, those that cannot be used as well.
 *
 * @param dirs the user's, the first of which wins; the project's come after them
 */
std::vector<skill> find(const std::string& root, const std::vector<std::string>& dirs);

/** The one called `name`, or null. */
const skill* named(const std::vector<skill>& all, const std::string& name);

/**
 * What a skill says, read now.
 *
 * `$ARGUMENTS` in it is what was given with it, and where it has none and there
 * was something, that is at the end.
 *
 * @param most how many tokens there is room for. It is **refused and not cut**:
 *             half of some instructions are others
 * @return what is wrong, or empty
 */
std::string load(const skill& s, const std::string& arguments, std::size_t most, std::string& into);

/** The prompt that `/name arguments` is. */
std::string prompt(const skill& s, const std::string& arguments, const std::string& text);

/** How that begins, its second line as well. */
inline const std::string TYPED = "The user typed: /";
inline const std::string LOADS = "That loads the skill \"";

/** Whether `text` is what prompt() made, and if so what was typed. */
inline bool made(const std::string& text, std::string& typed) {
    const std::size_t end = text.find('\n');

    if(text.compare(0, TYPED.size(), TYPED) != 0 || end == std::string::npos ||
       text.compare(end + 1, LOADS.size(), LOADS) != 0)
        return false;

    typed = text.substr(TYPED.size() - 1, end - TYPED.size() + 1);

    return true;
}

/** What a prompt is called: itself, or what was typed. */
inline std::string title(const std::string& text) {
    std::string typed;

    return made(text, typed) ? typed : text;
}

/**
 * The tool that a model asks for one with. What there is to ask for is in its
 * description, and so in every request: with a lot of them, the descriptions are
 * cut to keep to a twentieth of the context.
 *
 * It gives other files of a skill's directory too, which may be where a model
 * cannot read.
 */
jcode::tool make(const std::vector<skill>& all, const jcode::guard& may, std::size_t context);

/** Whether there is one that a model may ask for. */
bool any_offered(const std::vector<skill>& all);

}
}
}

#endif
