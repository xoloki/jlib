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

#ifndef JLIB_APPS_HARNESS_KEEPING_HH
#define JLIB_APPS_HARNESS_KEEPING_HH

/**
 * @file
 *
 * The key, kept where macOS gives it to juanaco and to no other program (#704).
 *
 * **And for one server.** Whoever can start juanaco can say `--url`, and then a
 * key that only juanaco is given would still go wherever they like. So it is kept
 * by the name of its server, and looked for by that.
 */

#include <jlib/apps/harness/model.hh>

#include <jlib/ai/openai.hh>

#include <iosfwd>
#include <string>
#include <vector>

namespace jlib {
namespace apps {
namespace juanaco {

/**
 * What a key is kept under: `api.anthropic.com`, with the port where it is
 * another than one would expect, and with `http://` where that is what it is.
 * Empty if `url` is none.
 */
std::string server_of(const std::string& url);

/** Whether two are one server, for which one key is right. */
bool same_server(const std::string& a, const std::string& b);

/** The key for the server of `url`, or why there is none. macOS may ask the user. */
bool kept_key(const std::string& url, std::string& key, std::string& why);

/** What somebody else said, as one line that can be shown, and no more of it than
 *  one would read. */
std::string plain(const std::string& said);

/** What a server said when it was asked for its models. */
struct answered {
    unsigned int status = 0;                    ///< 0 if nobody answered
    std::vector<ai::openai::listing> models;
    std::string why;                            ///< why there are none, as one line

    bool ok() const { return status >= 200 && status < 300; }
    bool refused() const { return status == 401 || status == 403; }
};

/** Ask the server of `o` with `key`, which costs nothing. Does not throw. */
answered try_server(const options& o, const std::string& key, double timeout = 15);

/**
 * Ask for a key with the echo off, try it on the server, and keep it. One that
 * the server refuses is not kept; where nobody answers it is, and that is said.
 *
 * @return what the program ends with
 */
int set_key(const options& o, std::ostream& out, std::ostream& err);

/** Take it away. */
int forget_key(const options& o, std::ostream& out, std::ostream& err);

}
}
}

#endif // JLIB_APPS_HARNESS_KEEPING_HH
