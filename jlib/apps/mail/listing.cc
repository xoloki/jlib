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

#include <jlib/apps/mail/listing.hh>

#include <jlib/util/dates.hh>

#include <algorithm>

namespace jlib {
namespace apps {
namespace mail {

void listing::set(std::vector<row> rows, std::size_t chosen) {
    m_rows = std::move(rows);
    m_chosen = chosen;
    settle();
}

void listing::size(std::size_t height) {
    m_height = std::max<std::size_t>(height, 1);
    settle();
}

bool listing::move(long by) {
    const std::size_t was = m_chosen;

    if(by < 0) m_chosen -= std::min(m_chosen, std::size_t(-by));
    else m_chosen += std::size_t(by);

    settle();

    return m_chosen != was;
}

bool listing::choose(std::size_t shown) {
    if(shown >= m_height || m_top + shown >= m_rows.size()) return false;

    m_chosen = m_top + shown;

    return true;
}

/** What is chosen is there, and is shown, and there are no empty rows that need not be. */
void listing::settle() {
    m_chosen = std::min(m_chosen, m_rows.empty() ? 0 : m_rows.size() - 1);
    m_top = std::min({ m_top, m_chosen, m_rows.size() > m_height ? m_rows.size() - m_height : 0 });
    if(m_chosen >= m_top + m_height) m_top = m_chosen - m_height + 1;
}

std::string when(std::time_t t, std::time_t now) {
    if(!t) return "";

    const util::dates::civil a = util::dates::local(util::dates::at(t)), b = util::dates::local(util::dates::at(now));
    const auto two = [](int n) { return (n < 10 ? "0" : "") + std::to_string(n); };

    if(a.year != b.year) return std::to_string(a.year) + "-" + two(int(a.month)) + "-" + two(int(a.day));
    if(a.month != b.month || a.day != b.day) return std::to_string(a.day) + " " + util::dates::month_name(a.month);

    return two(a.hour) + ":" + two(a.minute);
}

}
}
}
