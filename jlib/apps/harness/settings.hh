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

#ifndef JLIB_APPS_HARNESS_SETTINGS_HH
#define JLIB_APPS_HARNESS_SETTINGS_HH

/**
 * Settings: from a flag, from the config file, and the key from the program
 * that prints it.
 */

#include <jlib/sys/cutoff.hh>
#include <jlib/apps/harness/model.hh>

#include <jlib/util/http.hh>

#include <memory>
#include <string>
#include <vector>

namespace jlib {
namespace apps {
namespace juanaco {

/**
 * One `name = value`, from the config file or from a flag (#489).
 *
 * **One shape for both, so there is one table and one parser.** A flag is
 * the setting of the same name with `--` in front, and a boolean flag is the
 * setting with `on` or `off`. So `--context 16k` and `context = 16k` are
 * refused by the same words, which before #489 they were not: the flag went
 * through `atoll` and became 16.
 */
struct setting {
    std::string name;
    std::string value;
    std::string where;   ///< `FILE:LINE`, or the flag, for the complaint

    /** Whether it is from a project's section of the file. */
    bool section = false;
};

/**
 * Apply one setting, or say why not.
 *
 * Into `options` for what is decided once, and into `state` for what `/mode`
 * changes later -- the split `options` describes -- so the defaults stay
 * where they are documented rather than being copied here.
 */
std::string apply(const setting& v, options& o, state& s);

/**
 * Where the config file is: `$XDG_CONFIG_HOME/juanaco/config`, or under
 * `~/.config` when that is unset, as #484 decided.
 *
 * A relative `XDG_CONFIG_HOME` is ignored, because the basedir spec says to:
 * it would mean a different file in every directory juanaco is started from.
 * Empty when there is neither that nor a `HOME`.
 */
std::string config_path();

/** Where the user's skills are (#532): `~/.local/lib/juanaco/skills`, and then
 *  where the config says. The first that has one of a name wins. */
std::vector<std::string> skill_dirs(const options& o);

/** What the file said, and which of its sections were for this project. */
struct config {
    std::string path;                      ///< empty if no file was read
    std::vector<setting> settings;         ///< in the order they apply
    std::vector<std::string> sections;     ///< as written, the ones applied
};

/**
 * Read the config file for a project rooted at `root`: the lines before the
 * first section, then each section `root` is in, least specific first, so
 * the most specific is applied last and wins.
 *
 * **A missing file is not an error**, because most people never write one.
 * A file that is there and cannot be read is, and so is a line that is not
 * `name = value`, `[directory]`, a comment or blank: the error is said with
 * its line before curses starts, which is the same reason usage errors are.
 *
 * **A section naming a directory that does not exist matches nothing.** A
 * project that moved should not stop juanaco starting anywhere else.
 *
 * Only a whole line is a comment. A `#` after a value is part of it,
 * because a build command can contain one.
 */
config read_config(const std::string& path, const std::string& root,
                   std::string& error);

/** A command's text with the leading slash removed, split on spaces. */
std::vector<std::string> words(const std::string& line);

/**
 * Ask the server what it offers, on a thread of its own (#450).
 *
 * **Its own relay, not the request's.** The first version of this took the
 * worker slot at startup, which meant a prompt typed while the list was in
 * flight was refused with "still working" -- for a question the user never
 * asked. A probe and a request are unrelated and run side by side.
 *
 * **A short timeout, deliberately not the request's ten minutes.** A model
 * list is answered from memory; jicuna reads every model's context at
 * startup so that this route never touches a disk. Anything slower than a
 * few seconds is a server that is not there, and the user should be told so
 * while they can still do something about the URL.
 */
/**
 * Run `command` and take what it printed as the key (#497), or say why not.
 *
 * **A command, not a variable, and not the file.** The config file is read
 * by anything that can read the home directory, which on this machine is
 * every agent running as the user. And juanaco runs the build command as a
 * child, so a key in `ANTHROPIC_API_KEY` would be handed to `make` and
 * everything it starts. A command lets the key stay in the Keychain until
 * asked for, and then live only in this process.
 *
 * **What it printed is never said**, in an error or anywhere else; the
 * complaint is the program's name, its status and the first line of its
 * stderr. And it must be one token: a key carrying a line break would be a
 * second HTTP header, written by whatever printed it.
 */
bool read_key(const std::string& command, std::string& key, std::string& why);

/** The one word that is in `out`, without the space around it, or why that is no
 *  key, which begins with `whose`: `pass printed`. What it was is not said. */
bool one_token(const std::string& out, const std::string& whose, std::string& key, std::string& why);

/** Whether the server of `url` is on this machine. By its number or as
 *  `localhost`: a name may begin with `127.` and be anybody's. */
bool is_here(const std::string& url);

/**
 * Whether a key may be sent to `url` (#497): over https, which jlib checks
 * the certificate and host name of, or to this machine. A bearer key on plain
 * http to anywhere else is readable by anyone on the path.
 */
bool may_carry_key(const std::string& url, std::string& why);

/** What every request carries: the key, and what `header` added (#521). To
 *  Anthropic's own protocol, the key as it has it and what it was written for. */
util::http::fields sent_with(const std::string& key, const header_fields& headers,
                             bool native = false);

/** Whether it is Anthropic's own protocol that is spoken (#548), and not the
 *  one that everybody has from OpenAI. */
bool native(const options& o);

/** The most that a reply may come to, or 0 to leave it to the server. In
 *  Anthropic's own protocol it has to be a number: what the model can, where the
 *  list says that, since to ask for more than is used costs nothing. */
unsigned int most_tokens(const options& o, const state& s);

/** A request for the list of models: where to, and with what. */
struct listing_request {
    std::string url;
    util::http::fields send;

    /** Ends it when juanaco leaves (#556), whatever the server is doing. */
    std::shared_ptr<sys::cutoff> cut = std::make_shared<sys::cutoff>();
};

/**
 * How to ask `url` for its models (#521).
 *
 * **Anthropic's list is its own API and not the OpenAI one**, though it is at
 * the same path: it wants `anthropic-version`, which its chat endpoint does
 * not, and answers twenty to a page. All of them are asked for, a thousand
 * being its most, because `/model` refuses a name that is not on the list.
 */
listing_request ask_for_models(const std::string& url, const std::string& key,
                               const header_fields& headers, bool native = false);

}
}
}

#endif // JLIB_APPS_HARNESS_SETTINGS_HH
