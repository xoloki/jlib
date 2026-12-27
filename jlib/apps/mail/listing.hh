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

#ifndef JLIB_APPS_MAIL_LISTING_HH
#define JLIB_APPS_MAIL_LISTING_HH

#include <cstddef>
#include <ctime>
#include <string>
#include <vector>

namespace jlib {
namespace apps {
namespace mail {

/**
 * A list with one of it chosen, and as many rows of it shown as there is room
 * for: mails, or folders. There is no terminal in this, as there is none in
 * browser::reader, so that a test can ask it.
 */
class listing {
public:
    struct row {
        std::string who;        ///< or empty, if it has only the one thing in it
        std::string what;
        std::string when;
        bool marked = false;    ///< one that has not been read
    };

    /**
     * Other rows. What is chosen is where it was in the list, or the last.
     * @param chosen or this one, if it is there
     */
    void set(std::vector<row> rows, std::size_t chosen);

    void size(std::size_t height);

    bool empty() const { return m_rows.empty(); }
    const std::vector<row>& rows() const { return m_rows; }

    std::size_t top() const { return m_top; }
    std::size_t chosen() const { return m_chosen; }

    /** One on, or so many, or back. @return false if there was none that way */
    bool move(long by);

    /** By screens, less one row. */
    bool page(int by) { return move(by * long(m_height > 1 ? m_height - 1 : 1)); }

    void home() { m_chosen = 0; settle(); }
    void end() { m_chosen = m_rows.empty() ? 0 : m_rows.size() - 1; settle(); }

    /** Choose what is at a row of those shown. @return false if there is none */
    bool choose(std::size_t shown);

private:
    void settle();

    std::vector<row> m_rows;
    std::size_t m_chosen = 0;
    std::size_t m_top = 0;
    std::size_t m_height = 1;
};

/**
 * When something came, as short as it can be said: "10:14" if it was today,
 * "27 Dec" this year, and else "2025-12-27". By the clock on the wall here.
 */
std::string when(std::time_t t, std::time_t now);

}
}
}

#endif // JLIB_APPS_MAIL_LISTING_HH
