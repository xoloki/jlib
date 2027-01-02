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

#ifndef JLIB_APPS_HARNESS_LEND_HH
#define JLIB_APPS_HARNESS_LEND_HH

/**
 * @file lend.hh
 *
 * A program that is lent something, a token, to be used from inside of a
 * sandbox that has not got it (#580). `gh` is what it was made for.
 *
 * A sandbox is for a whole line of commands: with a token in it every program on
 * the line would have it, and the network to send it with. So **the program is
 * not run there. What is there by its name is a stand-in**, a few lines of shell
 * that leave what they were asked in a file and wait. juanaco, outside, holds
 * each call to the rules, asks somebody if need be, runs the real one in a
 * sandbox of its own that does have the token, and leaves what it said.
 *
 * So it can be in a loop, before a pipe or in a `$(...)`, and each call is one
 * that a rule can be about: by then the shell has made of the quotes and the
 * variables what they are.
 *
 * ## What is not trusted
 *
 * All that the stand-in writes is a model's, and juanaco reads it from outside of
 * the sandbox. So nothing there is followed: a file that is a link is no call,
 * nor is one more than so long, and what is written there is only ever a new
 * file.
 *
 * ## What a loan is
 *
 * **What is lent is known to the model**, and was given by somebody who decided
 * that. It is taken out of what the program says, as an accident is to be had for
 * nothing, and that is all: gh's own `--jq` can say it in base64, and what gh
 * starts has it too (#676, #711). To hide it from there would be a promise for one
 * program that holds mostly, and would take things away from gh, which sends
 * people to `--bypass`. What counts is what a token may do. See wide().
 */

#include <jlib/apps/harness/rules.hh>
#include <jlib/apps/harness/sandbox.hh>

#include <functional>
#include <memory>
#include <string>
#include <vector>

namespace jlib {
namespace apps {
namespace lend {

/** `lend = gh GH_TOKEN`: a program, and what it is given of the environment. */
struct loan {
    std::string program;
    std::vector<std::string> names;
};

/** @return what is wrong with it, or empty */
std::string parse(const std::string& text, loan& into);

/** One call, as it would be typed: a word with anything odd in it in quotes. */
std::string spell(const std::vector<std::string>& call);

/** Whether a call may be made: what to say if not, or empty. */
typedef std::function<std::string(const std::vector<std::string>& call)> judge;

/**
 * The stand-ins for one command, for as long as this lives.
 *
 * Nothing is lent that the environment has not got, or that is not there to be
 * run.
 */
class desk {
public:
    /**
     * @param loans what there is
     * @param root  the project
     * @param like  how the command itself is run: what is closed to it is
     *              closed to these
     * @param may   asked before each call
     */
    desk(const std::vector<loan>& loans, const std::string& root, const sandbox::manner& like, const judge& may);
    ~desk();

    desk(const desk&) = delete;
    desk& operator=(const desk&) = delete;

    /** Where the stand-ins are, to go in front of PATH; empty if there are none. */
    const std::string& path() const { return m_bin; }

    /** See to what has been asked for since. To be called again and again. */
    void serve();

private:
    struct inner;

    std::unique_ptr<inner> m;
    std::string m_bin;
};

/** Which of `loans` cannot be, and why, a line for each. */
std::vector<std::string> missing(const std::vector<loan>& loans);

/**
 * Which of them can do more than they have to, a line for each: a token of
 * GitHub's that is not limited to chosen repositories, which shows in how it
 * begins. What it is is not said. Empty where there is none, or nobody can tell.
 */
std::vector<std::string> wide(const std::vector<loan>& loans);

}
}
}

#endif // JLIB_APPS_HARNESS_LEND_HH
