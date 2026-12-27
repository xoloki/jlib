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

// What Tab makes of a line (#541), with no screen.

#include <jlib/apps/harness/input.hh>

#include <iostream>
#include <string>
#include <vector>

using namespace jlib::apps::juanaco;

static int failures = 0;

static void ok(const std::string& what, bool good, const std::string& detail = "") {
    if(!good) ++failures;
    std::cout << (good ? "  ok   " : "  FAIL ") << what;
    if(!good && !detail.empty()) std::cout << ": " << detail;
    std::cout << std::endl;
}

int main() {
    std::vector<std::string> can, told;
    std::string of;

    const chooser what = [&](const std::vector<std::string>& before, const std::string& word) { told = before; of = word; return can; };

    // `|` is the caret, before and after.
    const auto tab = [&](const std::string& line) {
        const std::size_t at = line.find('|');
        const completion c = complete(line.substr(0, at) + line.substr(at + 1), at, what);
        std::string out = c.text;
        out.insert(c.caret, "|");
        for(const std::string& s : c.choices) out += " " + s;
        return out;
    };
    const auto is = [&](const std::string& name, const std::string& from, const std::string& to) { const std::string got = tab(from); ok(name, got == to, got); };

    can = { "claude-fable-5-1", "claude-opus-5", "claude-fable-5", "claude-fable-5-2" };

    is("as far as all of them agree", "/model claude-fa|", "/model claude-fable-5|");
    ok("  told of the words before, and of this one", told == std::vector<std::string>{ "/model" } && of == "claude-fa");
    is("  and then what there is to choose from, in order", "/model claude-fable-5|", "/model claude-fable-5| claude-fable-5 claude-fable-5-1 claude-fable-5-2");
    is("with nothing typed, all that they begin with", "/model |", "/model claude-|");
    ok("  which is a word of its own", told.size() == 1 && of.empty());
    is("the only one is finished, with a space", "/model claude-o|", "/model claude-opus-5 |");
    is("  and one that is whole gets one", "/model claude-opus-5|", "/model claude-opus-5 |");
    is("one that is none stays", "/model gpt|", "/model gpt|");
    is("in the middle of a word it does nothing", "/model claude-|o", "/model claude-|o");
    is("before a space it does, and that is the space", "/model claude-o| x", "/model claude-opus-5| x");
    is("  which it goes past when there is no more", "/model claude-opus-5| x", "/model claude-opus-5 |x");

    can = { "src/" };
    is("a directory goes on", "/add s|", "/add src/|");
    is("  and has nothing to choose from but itself", "/add src/|", "/add src/| src/");

    can = { "b\xc3\xa9", "b\xc3\xa8" };
    is("not half of a character", "/add |", "/add b|");
    is("  nor any more of it", "/add b|", "/add b| b\xc3\xa8 b\xc3\xa9");

    can = { "x", "x" };
    is("one that is there twice is one", "/drop |", "/drop x |");

    can = {};
    is("nothing to choose from", "/add a|", "/add a|");
    ok("a caret that is nowhere", complete("ab", 9, what).text == "ab");

    std::cout << (failures ? "FAILED " + std::to_string(failures) : "all ok") << std::endl;
    return failures ? 1 : 0;
}
