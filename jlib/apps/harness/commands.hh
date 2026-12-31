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

#ifndef JLIB_APPS_HARNESS_COMMANDS_HH
#define JLIB_APPS_HARNESS_COMMANDS_HH

/**
 * The slash commands, and a session kept on disk and brought back.
 */

#include <jlib/apps/harness/input.hh>
#include <jlib/apps/harness/model.hh>
#include <jlib/apps/harness/session.hh>

#include <cstdint>
#include <string>
#include <vector>

namespace jlib {
namespace apps {
namespace juanaco {

/** Whether a submitted line is a command rather than a prompt: a slash and a
 *  word, and not a path or several lines. */
bool is_command(const std::string& line);

/** Lines that were sent one after another, as one prompt (#679): a paragraph
 *  each, and `//x` as the `/x` that it stands for. */
std::string together(const std::vector<std::string>& lines);

/**
 * Whether `offered` and `typed` name one file: as written, or after both are
 * taken to their path under the root. As written first, so that a file gone
 * from disk can still be dropped by the name it was offered under.
 */
bool same_file(const std::string& root, const std::string& offered,
               const std::string& typed);

/** When, to the minute, as the clock on this machine has it. */
std::string clock_of(std::int64_t microseconds);

/**
 * A session as a line of a list (#503).
 *
 * The first prompt is somebody's text and `--sessions` writes it straight to
 * a terminal, so control characters are taken out rather than obeyed.
 */
std::string describe(const session::listed& l);

/** A URL to keep in a file, which is one with no password in it. */
std::string without_userinfo(const std::string& url);

/**
 * Save the session, if there is something to save that has not been (#503).
 *
 * After every prompt, so that a crash or a closed terminal loses the one in
 * flight and no more, and on the way out for an `/add` or a `/mode` since. A
 * session with no finished prompt is not one yet, so starting juanaco and
 * leaving it leaves nothing behind.
 */
void keep(const session::store* store, const options& o, state& s, transcript& t);

/**
 * What a resumed conversation said, back in the transcript (#503), as the
 * next request will carry it: the edits and the results were not kept, and
 * each says so where it was.
 */
void replay(const std::vector<std::vector<ai::message> >& conversation, transcript& t);

/**
 * Returns false when the command was /quit.
 *
 * `options` is read as well as `state` so an answer can name what the program
 * was started with -- "build on" with no `--build` is a thing a user needs
 * told at the moment they type it, not one request later when nothing ran.
 */
/**
 * What a word of a command can be, for Tab (#541): the commands, the models that
 * are offered, the files. Nothing for a prompt that is not one.
 */
chooser choices(const options& o, const state& s);

/** What /undo or /redo was agreed to: `n` prompts, or -1 for the last undo. */
void go_back(state& s, transcript& t, int n);

bool command(const std::string& line, state& s, transcript& t,
             const options& o, const session::store* store);

}
}
}

#endif // JLIB_APPS_HARNESS_COMMANDS_HH
