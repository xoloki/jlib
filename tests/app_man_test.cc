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

// A manual page has an entry for each option that its program's --help has, and
// names none that is not there.

#include <jlib/sys/sys.hh>

#include <cctype>
#include <exception>
#include <fstream>
#include <iostream>
#include <iterator>
#include <set>
#include <sstream>
#include <string>

static int failures = 0;

static void ok(const std::string& what, bool good, const std::string& detail = "") {
    if(good) {
        std::cout << "  ok   " << what << "\n";
        return;
    }

    ++failures;
    std::cerr << "  FAIL " << what << ": " << detail << "\n";
}

static void replace(std::string& s, const std::string& from, const std::string& to) {
    for(std::size_t at = 0; (at = s.find(from, at)) != std::string::npos; at += to.size())
        s.replace(at, from.size(), to);
}

/** Every --option in a text. */
static std::set<std::string> options(const std::string& s) {
    std::set<std::string> all;

    for(std::size_t at = 0; (at = s.find("--", at)) != std::string::npos; ) {
        const bool begins = at == 0 || (s[at - 1] != '-' && !std::isalnum((unsigned char)s[at - 1]));
        std::size_t end = at + 2;

        while(end < s.size() && (std::islower((unsigned char)s[end]) || s[end] == '-')) end++;

        if(begins && end > at + 2 && s[at + 2] != '-') all.insert(s.substr(at, end - at));

        at = end;
    }

    return all;
}

/** Those of a that are not in b. */
static std::string missing(const std::set<std::string>& a, const std::set<std::string>& b) {
    std::string s;

    for(const std::string& o : a) if(!b.count(o)) s += " " + o;

    return s;
}

struct program {
    std::string name;
    std::string section;
    bool always;        ///< built whatever libraries there are
};

int main() {
    const program programs[] = {
        { "jhttpd", "8", true }, { "jynx", "1", true }, { "jmail", "1", true }, { "jcode", "1", true }, { "jicuna", "1", true },
        { "jicama", "1", false }, { "juanaco", "1", false }
    };

    for(const program& p : programs) {
        const std::string path = "../jlib/apps/" + p.name;
        const std::string file = std::string(JLIB_TEST_MAN) + "/" + p.name + "." + p.section;

        std::ifstream in(file);
        std::string page((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());

        ok(p.name + " has a page", !page.empty(), "nothing in " + file);
        if(page.empty()) continue;

        if(!std::ifstream(path)) {
            if(p.always) ok(p.name, false, "it is not at " + path);
            else std::cout << "  not built: " << p.name << "\n";

            continue;
        }

        // An option is "Fl \-name" there, and "\-\-name" in an example.
        replace(page, "\\-", "-");
        replace(page, "Fl -", "--");

        std::string entries, rest;
        std::istringstream lines(page);

        for(std::string line; std::getline(lines, line); ) {
            if(line.compare(0, 3, ".\\\"") == 0) continue;
            if(line.compare(0, 6, ".It --") == 0) entries += line + "\n";

            rest += line + "\n";
        }

        try {
            std::string out, err;
            const int status = jlib::sys::run({ path, "--help" }, out, err);
            const std::set<std::string> help = options(out);

            ok(p.name + " --help", status == 0 && help.count("--help"), std::to_string(status) + ", " + out + err);

            const std::string unsaid = missing(help, options(entries)), unknown = missing(options(rest), help);

            ok(p.name + ": each option has an entry", unsaid.empty(), "there is none for" + unsaid);
            ok(p.name + ": there is no other", unknown.empty(), "--help does not have" + unknown);
        }
        catch(std::exception& e) {
            ok(p.name, false, e.what());
        }
    }

    return failures ? 1 : 0;
}
