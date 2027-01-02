/* -*- mode: C++ c-basic-offset: 4 -*-
 *
 * Copyright (c) 2027 Joey Yandle <xoloki@gmail.com>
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

#ifndef JLIB_APPS_HARNESS_SETUP_HH
#define JLIB_APPS_HARNESS_SETUP_HH

/**
 * @file
 *
 * The first start (#663): a few questions, and a config that comes of them.
 *
 * Before curses, a line at a time, so that what was said stays above. **It
 * loosens nothing**: what would have less asked about is a comment in the file,
 * for whoever wants it. And **nothing is kept until all of it has been seen**,
 * not the key either.
 */

#include <jlib/ai/openai.hh>

#include <iosfwd>
#include <string>
#include <vector>

namespace jlib {
namespace apps {
namespace juanaco {
namespace setup {

/** What has been answered. */
struct answers {
    std::string url;
    std::string model;
    unsigned int context = 0;       ///< what the model takes, or 0 if nobody said
    bool kept = false;              ///< the key is in the keychain, or is to be
    std::string key_command;        ///< or what prints it; or neither
    bool light = false;
};

/** The most that `context` is set to, whatever a model takes: all of it is sent
 *  again with every round. */
const unsigned int ENOUGH = 200000;

/** What is written for them. `day` is when. */
std::string text(const answers& a, const std::string& day);

/** The one request that is made to see whether it works. */
std::string trial(const std::string& model, bool native);

/**
 * An address as somebody types one, as `url` has it: with a scheme, without a
 * slash at its end, and with `/v1` where there was only a host.
 *
 * @return why it is none, or empty
 */
std::string address(const std::string& typed, std::string& url);

/** Those whose name can be written in a line of the config. **A server may say
 *  anything**, and a name with a line break in it would be a setting. */
std::vector<ai::openai::listing> usable(const std::vector<ai::openai::listing>& all);

/** Those that somebody means by what they typed: the one of that name, or all
 *  that have it in theirs. */
std::vector<ai::openai::listing> meant(const std::vector<ai::openai::listing>& all, const std::string& typed);

/**
 * Write it where there is nothing, for its owner alone, with the directories
 * that it takes.
 *
 * @return why not, or empty. What is there is never written over
 */
std::string write(const std::string& path, const std::string& text);

/** Whether this is a first start: nothing where the config would be, and
 *  somebody at a terminal. */
bool is_first();

/** How it ended. */
enum class end { written, left, failed };

/** Ask. With a config there already, it is shown what would have been written,
 *  and that is all. */
end run(std::ostream& out);

}
}
}
}

#endif // JLIB_APPS_HARNESS_SETUP_HH
