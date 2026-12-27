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

#include <jlib/apps/mail/panes.hh>

#include <jlib/util/utf8.hh>

#include <algorithm>

// Last: see harness/terminal.cc.
#include <ncurses.h>

namespace jlib {
namespace apps {
namespace mail {

using util::utf8_columns;
using util::utf8_decode;

void panes::cell(int row, int column, std::size_t columns, const std::string& s) const {
    std::string out;
    std::size_t used = 0;
    const std::size_t wide = utf8_columns(s), dots = wide > columns && columns > 3 ? 3 : 0;

    for(std::size_t at = 0; at < s.size(); ) {
        const std::size_t from = at, n = utf8_columns(utf8_decode(s, at));
        if(used + n + dots > columns) break;

        out.append(s, from, at - from);
        used += n;
    }

    if(wide > columns) { out.append(dots, '.'); used += dots; }
    if(used < columns) out.append(columns - used, ' ');

    put(row, column, out);
}

void panes::draw_list(const listing& l, const view& v, const std::string& nothing) {
    // Pictures are written over what curses has, and it does not know.
    if(std::any_of(m_painted.begin(), m_painted.end(), [](const auto& p) { return !p.first.empty(); })) clearok(stdscr, TRUE);
    m_painted.clear();

    erase();

    const std::size_t room = std::size_t(std::max(1, m_cols - 2));

    tone_on(plain, A_BOLD);
    cell(0, 1, room, v.title);
    attrset(A_NORMAL);

    mvhline(1, 0, ACS_HLINE, m_cols);
    mvhline(m_rows - 2, 0, ACS_HLINE, m_cols);

    if(l.empty()) {
        tone_on(note_tone);
        put(2, 3, nothing);
    }

    // The same for all of the list, or they would move as it is gone through.
    std::size_t whose = 0, time = 0;

    for(const listing::row& r : l.rows()) {
        whose = std::max(whose, utf8_columns(r.who));
        time = std::max(time, utf8_columns(r.when));
    }

    whose = std::min(whose, std::min<std::size_t>(28, room / 3));
    if(room < 40) time = 0;

    const std::size_t from = whose ? whose + 5 : 3;
    const std::size_t what = room > from + time + 2 ? room - from - time - (time ? 2 : 0) : 1;

    for(std::size_t i = 0; i < page_rows() && l.top() + i < l.rows().size(); i++) {
        const listing::row& r = l.rows()[l.top() + i];
        const int row = 2 + int(i);
        const unsigned also = (l.top() + i == l.chosen() ? unsigned(A_REVERSE) : 0) | (r.marked ? unsigned(A_BOLD) : 0);

        // All of the row, so that what is chosen is one bar.
        tone_on(plain, also);
        cell(row, 1, room, "");
        put(row, 1, r.marked ? (m_boxes ? " \u25cf" : " *") : "  ");
        if(whose) cell(row, 4, whose, r.who);
        cell(row, 1 + int(from), what, r.what);
        if(time) put(row, 1 + int(room - utf8_columns(r.when)), r.when);
    }

    attrset(A_NORMAL);

    // Last, since it is where the cursor is left.
    draw_bottom(v);
    refresh();
}

}
}
}
