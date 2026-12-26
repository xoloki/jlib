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

#ifndef JLIB_APPS_HARNESS_FETCH_HH
#define JLIB_APPS_HARNESS_FETCH_HH

/**
 * @file fetch.hh
 *
 * A page from the web, for a model to read (#518).
 *
 * It is the one tool that reaches outside of the machine, and that goes both
 * ways.
 *
 * ## Out
 *
 * **An address is enough to carry something away**, in its query or its path or
 * the name of its host, and no `/undo` brings that back. So a site is asked
 * about, and with leave to do things unasked (rules::leave::automatic) an
 * address that could carry much is. After a secret was read, each is. That
 * bounds what can be sent and does not rule it out.
 *
 * ## In
 *
 * **A page is by a stranger, and is handed to a model that writes code.** It is
 * marked as a page's words. What it talks a model into is asked about, or held
 * by the sandbox, as if the model had thought of it.
 */

#include <jlib/apps/harness/jcode.hh>

#include <jlib/sys/address.hh>

#include <string>

namespace jlib {
namespace apps {
namespace fetch {

enum class when { off, ask, on };

struct settings {
    /** `ask` is each site, with leave to do things unasked as well. */
    when how = when::on;

    /** Which addresses may be connected to: not this machine, nor its network. */
    sys::address_check allow = [](const sys::address& a) { return a.is_public(); };

    /** For a test, which has a server of its own. */
    bool https_only = true;

    /** Seconds for all of a page. */
    double overall = 30;

    /** The most of one that a model is given at once, in bytes. */
    std::size_t most = 24 * 1024;
};

/**
 * `text` as an address to be fetched: with `https://`, and nothing after a `#`.
 *
 * @return what is wrong with it, or empty
 */
std::string parse(const std::string& text, bool https_only, std::string& url);

/** The host of one that parse() gave, in small letters. */
std::string host_of(const std::string& url);

/**
 * Why an address could carry something out, or empty.
 *
 * By how much there is in it, since nothing else can be told: a file sent in
 * base64 looks like many a real one.
 */
std::string carries(const std::string& url);

/** The tool. It lasts for a prompt, and keeps what it has read for that long. */
jcode::tool make(const jcode::guard& may, const settings& s);

}
}
}

#endif // JLIB_APPS_HARNESS_FETCH_HH
