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

// Every program that takes options says which version it is, and that it can.

#include <jlib/sys/sys.hh>

#include <exception>
#include <fstream>
#include <iostream>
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

struct program {
    std::string name;
    bool always;        ///< built whatever libraries there are
    bool help = true;
};

int main() {
    const program programs[] = {
        { "jhttpd", true }, { "jynx", true }, { "jmail", true }, { "jcode", true }, { "jicuna", true }, { "jchat", true },
        { "jneural", true, false },
        { "jicama", false }, { "juanaco", false }, { "jalpaca", false }, { "jcurve", false }, { "jgpg", false }, { "jhypermusic", false }
    };

    for(const program& p : programs) {
        const std::string path = "../jlib/apps/" + p.name;

        if(!std::ifstream(path)) {
            if(p.always) ok(p.name, false, "it is not at " + path);
            else std::cout << "  not built: " << p.name << "\n";

            continue;
        }

        try {
            std::string out, err;
            int status = jlib::sys::run({ path, "--version" }, out, err);

            ok(p.name + " --version", status == 0 && out == p.name + " (jlib) " + JLIB_TEST_VERSION + "\n" && err.empty(),
               std::to_string(status) + ", " + out + err);

            if(!p.help) continue;

            out.clear();
            err.clear();
            status = jlib::sys::run({ path, "--help" }, out, err);

            // jhypermusic says it on stderr.
            ok(p.name + " --help", status == 0 && (out + err).find("--version") != std::string::npos,
               std::to_string(status) + ", " + out + err);
        }
        catch(std::exception& e) {
            ok(p.name, false, e.what());
        }
    }

    return failures ? 1 : 0;
}
