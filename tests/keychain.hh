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

#ifndef JLIB_TESTS_KEYCHAIN_HH
#define JLIB_TESTS_KEYCHAIN_HH

// A keychain of a test's own, and never that of whoever runs it.
//
// macOS finds a user's keychain by HOME. So this makes a directory, has HOME be
// that, and makes a keychain in it, with a password that is no secret. Nothing
// in jlib or in jynx knows of it, and so there is no way in that is there for
// tests. If it cannot be seen to be ours there is none, and nothing is tried.
//
// To be made before anything in the process has asked for a keychain.
//
// **And nothing is to read what another program has put there**, a test what
// jynx has or jynx what a test has: macOS asks whoever is at the screen, who is
// only running `make check`.

#include <jlib/sys/sys.hh>

#include <cstdlib>
#include <exception>
#include <filesystem>
#include <string>
#include <unistd.h>

namespace jlib {
namespace tests {

class own_keychain {
public:
    own_keychain() {
        char name[] = "/tmp/jlib-keychain-XXXXXX";

        if(!::mkdtemp(name)) return;

        // As it is written after /tmp, which is a link.
        m_home = std::filesystem::canonical(name).string();
        std::filesystem::create_directories(m_home + "/Library/Keychains");
        std::filesystem::create_directories(m_home + "/Library/Preferences");

        if(const char* const h = std::getenv("HOME")) m_was = h;
        ::setenv("HOME", m_home.c_str(), 1);

        const std::string file = m_home + "/Library/Keychains/login.keychain-db";
        const auto security = [](std::vector<std::string> all) {
            all.insert(all.begin(), "/usr/bin/security");
            std::string out, err;
            return sys::run(all, out, err) == 0 ? out : "";
        };

        try {
            security({ "create-keychain", "-p", "test", file });

            // Whose it is, before anything is put there.
            if(security({ "default-keychain" }).find(m_home) == std::string::npos) security({ "default-keychain", "-s", file });

            m_there = security({ "default-keychain" }).find(m_home) != std::string::npos;
            if(m_there) security({ "set-keychain-settings", file });
        }
        catch(std::exception&) {}
    }

    ~own_keychain() {
        if(m_home.empty()) return;

        ::setenv("HOME", m_was.c_str(), 1);

        std::error_code e;
        std::filesystem::remove_all(m_home, e);
    }

    own_keychain(const own_keychain&) = delete;
    own_keychain& operator=(const own_keychain&) = delete;

    bool there() const { return m_there; }

private:
    std::string m_home, m_was;
    bool m_there = false;
};

}
}

#endif // JLIB_TESTS_KEYCHAIN_HH
