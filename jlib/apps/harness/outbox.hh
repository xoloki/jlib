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

#ifndef JLIB_APPS_HARNESS_OUTBOX_HH
#define JLIB_APPS_HARNESS_OUTBOX_HH

/**
 * @file
 *
 * What was sent while the model was at work, until it can be told (#679).
 */

#include <cstddef>
#include <functional>
#include <mutex>
#include <string>
#include <vector>

namespace jlib {
namespace apps {
namespace juanaco {

/**
 * Lines that wait, oldest first. **Both threads take from it**: the worker
 * between two rounds, and the one with the keyboard to give them back or to send
 * them when there was no further round. So each of them is had by one of the two,
 * and by one alone.
 */
class outbox {
public:
    typedef std::vector<std::string> lines;

    void put(const std::string& line) {
        std::lock_guard<std::mutex> guard(m_mutex);

        m_lines.push_back(line);
    }

    /** All of them, which are then no longer here. */
    lines take() {
        std::lock_guard<std::mutex> guard(m_mutex);

        lines all;

        all.swap(m_lines);

        return all;
    }

    /** The same if `fits` says so of them, and otherwise none. */
    lines take_if(const std::function<bool(const lines&)>& fits) {
        std::lock_guard<std::mutex> guard(m_mutex);

        lines all;

        if(!m_lines.empty() && fits(m_lines)) all.swap(m_lines);

        return all;
    }

    /** The last one, to be changed or not sent at all; false if there is none. */
    bool take_back(std::string& line) {
        std::lock_guard<std::mutex> guard(m_mutex);

        if(m_lines.empty()) return false;

        line = m_lines.back();
        m_lines.pop_back();

        return true;
    }

    /** What is in it, to be shown and saved. */
    lines all() const {
        std::lock_guard<std::mutex> guard(m_mutex);

        return m_lines;
    }

private:
    mutable std::mutex m_mutex;
    lines m_lines;
};

}
}
}

#endif // JLIB_APPS_HARNESS_OUTBOX_HH
