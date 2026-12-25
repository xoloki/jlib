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

#ifndef JLIB_SYS_CUTOFF_HH
#define JLIB_SYS_CUTOFF_HH

#include <sys/socket.h>

#include <mutex>
#include <set>

namespace jlib {
namespace sys {

/**
 * A way to end what other threads are waiting for on their sockets (#398).
 *
 * A timeout is for one read, and starts again with the next: a server that
 * sends a byte at a time is never late. And who reads through a TLS stream is
 * not told of each. So this ends it from outside. Whoever makes a connection
 * is given one of these, and when somebody calls cut(), a read that is waiting
 * comes back with the end of the stream, and nothing more can be connected.
 *
 * It does not say why: is_cut() does. And it cannot help with the looking up of
 * a name, which is getaddrinfo's.
 */
class cutoff {
public:
    cutoff() = default;

    cutoff(const cutoff&) = delete;
    cutoff& operator=(const cutoff&) = delete;

    /** End it: all there are, and all that would come after. */
    void cut() {
        std::lock_guard<std::mutex> hold(m_lock);

        m_cut = true;

        // And not close(): the descriptor is somebody's, who may be using it.
        for(const int fd : m_all) ::shutdown(fd, SHUT_RDWR);
    }

    bool is_cut() const {
        std::lock_guard<std::mutex> hold(m_lock);

        return m_cut;
    }

    /** Have a socket ended with the others. @return false if it is too late */
    bool add(int fd) {
        std::lock_guard<std::mutex> hold(m_lock);

        if(!m_cut) m_all.insert(fd);

        return !m_cut;
    }

    /** Before it is closed, or it would be somebody else's that is ended. */
    void remove(int fd) {
        std::lock_guard<std::mutex> hold(m_lock);

        m_all.erase(fd);
    }

private:
    mutable std::mutex m_lock;
    std::set<int> m_all;
    bool m_cut = false;
};

}
}

#endif // JLIB_SYS_CUTOFF_HH
