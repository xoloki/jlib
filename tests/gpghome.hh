/* -*- mode: C++ c-basic-offset: 4 -*-
 *
 * Copyright (c) 1999 Joey Yandle <xoloki@gmail.com>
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

#ifndef JLIB_TESTS_GPGHOME_HH
#define JLIB_TESTS_GPGHOME_HH

#include <jlib/crypt/gpg.hh>

#include <cstdlib>
#include <filesystem>
#include <iostream>
#include <string>

#include <unistd.h>

namespace jlib {
namespace tests {

/** What `make check` takes for a test that could not run. */
[[noreturn]] inline void skip(const std::string& why) {
    std::cout << "SKIP: " << why << std::endl;
    std::_Exit(77);
}

/**
 * Keys that are nobody's, in a directory that goes when this does. The keys of
 * whoever runs this are in another, which nothing here looks into.
 */
class gpg_home {
public:
    gpg_home() {
        // Not in TMPDIR, whose name on macOS is about as long as that of a
        // socket may be, and gpg has one in there.
        char name[] = "/tmp/jlib-gpg-XXXXXX";
        if(!::mkdtemp(name)) skip("there is no place for keys");
        m_name = name;
    }

    /** Its agent stays when all else has gone, unless it is told. */
    ~gpg_home() {
        if(std::system(("gpgconf --homedir '" + m_name + "' --kill all > /dev/null 2>&1").c_str())) {}
        std::error_code e;
        std::filesystem::remove_all(m_name, e);
    }

    gpg_home(const gpg_home&) = delete;
    gpg_home& operator=(const gpg_home&) = delete;

    const std::string& name() const { return m_name; }

    /** For all that this program does from here on, and what it starts. */
    void use() const { ::setenv("GNUPGHOME", m_name.c_str(), 1); }

private:
    std::string m_name;
};

/** One to sign with and to encrypt to, without a password. False if there is none to be had. */
inline bool make_key(crypt::gpg::ctx& c, const std::string& whose) {
    return gpgme_err_code(gpgme_op_createkey(c.gpgme(), whose.c_str(), "default", 0, 0, nullptr, GPGME_CREATE_NOPASSWD | GPGME_CREATE_FORCE)) == GPG_ERR_NO_ERROR;
}

/** Give one of them what the other has said is its key. */
inline bool hand_over(crypt::gpg::ctx& from, crypt::gpg::ctx& to, const std::string& whose) {
    const crypt::gpg::data::ptr k = crypt::gpg::data::create();
    if(gpgme_op_export(from.gpgme(), whose.c_str(), 0, k->gpgme())) return false;
    k->rewind();
    return !gpgme_op_import(to.gpgme(), k->gpgme());
}

}
}

#endif // JLIB_TESTS_GPGHOME_HH
