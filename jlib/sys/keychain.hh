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

#ifndef JLIB_SYS_KEYCHAIN_HH
#define JLIB_SYS_KEYCHAIN_HH

#include <exception>
#include <optional>
#include <string>
#include <vector>

namespace jlib {
namespace sys {

/**
 * Secrets, in the keeping of the system and not in a file of ours (#596).
 *
 * On macOS that is the user's Keychain. There is none elsewhere, and then this
 * says so: it does not do the next best thing, which would be a file.
 *
 * ## What it is good for
 *
 * It is encrypted, in a backup as well, and is locked when the user is not
 * logged in. A program other than the one that put a secret there is not given
 * it unless the user says so to the system.
 *
 * ## And what it is not
 *
 * - **Another build of the same program is another program**, unless both are
 *   signed by the same somebody. The user is asked again after an upgrade, once
 *   for each name if it is then put again.
 * - **Anybody may take one away, or add one of that name**, and the user is not
 *   asked, and may see what there is, by name. So what comes back is a
 *   stranger's word, and a name is not to be a secret.
 * - **The user may be asked in the middle of get()**, which then takes as long
 *   as they do. Where nobody can be asked, over ssh say, that is `refused`.
 *
 * Any number of threads may use one.
 */
class keychain {
public:
    class error : public std::exception {
    public:
        error(const std::string& msg = "") { m_msg = "keychain error: " + msg; }
        virtual ~error() {}
        virtual const char* what() const noexcept { return m_msg.c_str(); }
    protected:
        std::string m_msg;
    };

    /** There is no such thing here. */
    class unavailable : public error {
    public:
        unavailable(const std::string& msg = "") : error(msg) {}
    };

    /** The user said no, or could not be asked. */
    class refused : public error {
    public:
        refused(const std::string& msg = "") : error(msg) {}
    };

    /** Whether this system has one that is known here. */
    static bool there();

    /**
     * @param service what all that is put here is found by: a program's name
     * @throws unavailable
     */
    explicit keychain(const std::string& service);

    /** Keep one, in place of what had that name. */
    void put(const std::string& name, const std::string& secret);

    /** @return nothing if there is none of that name */
    std::optional<std::string> get(const std::string& name) const;

    /** The names of all there are. Nobody is asked about this. */
    std::vector<std::string> names() const;

    bool has(const std::string& name) const;

    /** Have it be gone, which it is if this returns, whichever build put it there. */
    void forget(const std::string& name);

private:
    std::string m_service;
};

}
}

#endif // JLIB_SYS_KEYCHAIN_HH
