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

#include <jlib/apps/browser/screen.hh>

#include <jlib/util/utf8.hh>

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>

// Last: see harness/terminal.cc.
#include <ncurses.h>

namespace jlib {
namespace apps {
namespace browser {

using util::utf8_columns;
using util::utf8_decode;

namespace {

/** A line longer than this is hard to come back from the end of. */
const int WIDEST = 100;

/** The most of a string that goes in some columns. */
std::string head(const std::string& s, std::size_t columns) {
    std::size_t at = 0;

    for(std::size_t b = 0, column = 0; b < s.size(); at = b) {
        column += utf8_columns(utf8_decode(s, b));

        if(column > columns) break;
    }

    return s.substr(0, at);
}

/** The same, saying so if that is not all of it. */
std::string shortened(const std::string& s, std::size_t columns) {
    return utf8_columns(s) <= columns ? s : columns < 4 ? head(s, columns) : head(s, columns - 3) + "...";
}

/** The end of a string, which is what somebody typing wants to see. */
std::string tail(const std::string& s, std::size_t columns) {
    std::size_t at = 0;

    for(std::size_t over = utf8_columns(s); over > columns && at < s.size(); )
        over -= utf8_columns(utf8_decode(s, at));

    return s.substr(at);
}

/**
 * For a terminal that has only ASCII, as many columns of it.
 *
 * And no control characters for any. A page's text has none, and neither do its
 * links, but a URL here may be from a server and a message about one from it.
 */
std::string drawable(const std::string& s, bool boxes) {
    std::string out;

    for(std::size_t at = 0; at < s.size(); ) {
        const std::size_t start = at;
        const char32_t c = utf8_decode(s, at);

        if(c < 0x20 || (c >= 0x7F && c < 0xA0)) { out += ' '; continue; }

        if(boxes || c < 0x80) {
            if(c == 0xFFFD) out += boxes ? "\xef\xbf\xbd" : "?";
            else out.append(s, start, at - start);
            continue;
        }

        switch(c) {
        case U'│': out += '|'; break;
        case U'─': case U'–': case U'—': out += '-'; break;
        case U'═': out += '='; break;
        case U'▸': out += '+'; break;
        case U'▾': out += '-'; break;
        case U'•': case U'◦': case U'▪': case U'·': out += '*'; break;
        case U'“': case U'”': out += '"'; break;
        case U'‘': case U'’': out += '\''; break;
        default: out.append(utf8_columns(c), '?');
        }
    }

    return out;
}

}

screen::screen(bool colour, bool mouse) : terminal(mouse, true) {
    if(colour && has_colors()) {
        start_color();
        use_default_colors();

        // As juanaco has them: the terminal's own colours, and of those the
        // bright ones where there are any.
        const int bright = COLORS >= 16 ? 8 : 0;

        init_pair(link_tone, short(COLOR_CYAN + bright), -1);
        init_pair(code_tone, short(COLOR_GREEN + bright), -1);
        init_pair(fold_tone, short(COLOR_MAGENTA + bright), -1);
        init_pair(found_tone, COLOR_BLACK, COLOR_YELLOW);
        init_pair(warn_tone, short(COLOR_RED + bright), -1);
        init_pair(note_tone, COLORS >= 256 ? 245 : bright ? 8 : COLOR_YELLOW, -1);

        m_colour = true;

        // Terminals say that they have all of them, if they do, in a place of
        // its own: what terminfo has to say ends at 256.
        const char* const all = std::getenv("COLORTERM");

        m_shades = all && (std::strstr(all, "truecolor") || std::strstr(all, "24bit")) ? shades::all
            : COLORS >= 256 ? shades::many : shades::few;
    }

    layout();
}

void screen::layout() {
    getmaxyx(stdscr, m_rows, m_cols);

    if(m_cols < 1) m_cols = 1;
    if(m_rows < 1) m_rows = 1;

    // All of it again, whatever was written over.
    m_painted.clear();
    clearok(stdscr, TRUE);

    erase();
    refresh();
}

/** Something to write before a letter for it to be of a colour, or on one. */
std::string screen::colour(const std::uint8_t* c, bool behind) const {
    const std::string which = behind ? "48;" : "38;";

    if(m_shades == shades::all) return which + "2;" + std::to_string(c[0]) + ";" + std::to_string(c[1]) + ";" + std::to_string(c[2]);

    // The 256: six of each, or 24 greys, whichever is nearer.
    static const int STEPS[6] = { 0, 95, 135, 175, 215, 255 };

    int six[3], off = 0;

    for(int k = 0; k < 3; k++) {
        six[k] = 0;
        for(int i = 1; i < 6; i++) if(std::abs(STEPS[i] - c[k]) < std::abs(STEPS[six[k]] - c[k])) six[k] = i;
        off += (STEPS[six[k]] - c[k]) * (STEPS[six[k]] - c[k]);
    }

    const int grey = std::max(0, std::min(23, ((c[0] + c[1] + c[2]) / 3 - 3) / 10)), level = 8 + 10 * grey;
    int grey_off = 0;

    for(int k = 0; k < 3; k++) grey_off += (level - c[k]) * (level - c[k]);

    return which + "5;" + std::to_string(grey_off < off ? 232 + grey : 16 + 36 * six[0] + 6 * six[1] + six[2]);
}

std::string screen::strip_of(const reader& r, const view& v, std::size_t row) const {
    std::string out;

    if((v.contents && !beside()) || r.top() + row >= r.rows()) return out;

    for(const reader::strip& s : r.strips(r.top() + row)) {
        const util::image::picture& p = *s.of;

        std::size_t column = std::size_t(left(v.contents)) + s.column;
        std::string before;

        out += "\033[" + std::to_string(row + 3) + ";" + std::to_string(column + 1) + "H";

        for(std::size_t x = 0; x < p.width && column + 1 < std::size_t(m_cols); x++, column++) {
            static const std::uint8_t NOTHING[4] = {};

            const std::uint8_t* const top = &p.rgba[(s.row * 2 * p.width + x) * 4];
            const std::uint8_t* const bottom = s.row * 2 + 1 < p.height ? top + p.width * 4 : NOTHING;

            const bool a = top[3] >= 128, b = bottom[3] >= 128;

            if(m_shades == shades::none || m_shades == shades::few) {
                // By how much light there is in it, as it was done on paper.
                static const std::string LIGHT = " .:-=+*#%@";

                const auto light = [](const std::uint8_t* c) { return (c[0] * 3 + c[1] * 6 + c[2]) * c[3] / 2550; };
                out += LIGHT[std::size_t(((light(top) + light(bottom)) * 9 + 255) / 510)];
                continue;
            }

            std::string now, what;

            if(!m_boxes) {
                // One to a cell, where there are no half ones.
                std::uint8_t c[3];
                for(int k = 0; k < 3; k++) c[k] = std::uint8_t(a && b ? (top[k] + bottom[k]) / 2 : a ? top[k] : bottom[k]);

                now = a || b ? colour(c, true) : "0";
                what = " ";
            }
            else if(a && b) { now = colour(top, false) + ";" + colour(bottom, true); what = "▀"; }
            else if(a) { now = "0;" + colour(top, false); what = "▀"; }
            else if(b) { now = "0;" + colour(bottom, false); what = "▄"; }
            else { now = "0"; what = " "; }

            if(now != before) out += "\033[" + now + "m";

            before = now;
            out += what;
        }

        out += "\033[0m";
    }

    return out;
}

int screen::pane() const { return std::min(40, m_cols / 3); }

std::size_t screen::page_columns(bool contents) const {
    return std::size_t(std::max(1, std::min(WIDEST, m_cols - left(contents) - 1)));
}

std::size_t screen::page_room(bool contents) const {
    return std::size_t(std::max(1, m_cols - left(contents) - 1));
}

std::size_t screen::page_rows() const { return std::size_t(std::max(1, m_rows - 4)); }

void screen::put(int row, int column, const std::string& s) const {
    if(row < 0 || row >= m_rows || column < 0 || column >= m_cols) return;

    mvaddstr(row, column, drawable(head(s, std::size_t(m_cols - column)), m_boxes).c_str());
}

void screen::tone_on(tone t, unsigned also) const {
    attrset(attr_t(also) | (m_colour && t != plain ? attr_t(COLOR_PAIR(t)) : attr_t(0)));
}

void screen::draw(const reader& r, const view& v) {
    erase();

    tone_on(plain, A_BOLD);
    put(0, 1, shortened(v.title, std::size_t(std::max(1, m_cols - 2))));
    attrset(A_NORMAL);

    mvhline(1, 0, ACS_HLINE, m_cols);
    mvhline(m_rows - 2, 0, ACS_HLINE, m_cols);

    if(!v.contents || beside()) draw_page(r, v);
    if(v.contents) draw_contents(r, v);

    // Last, since it is where the cursor is left.
    draw_bottom(v);

    // What is over what curses has, and has to be put there again if either is
    // not what it was. And if not, not, or it would flicker at every key.
    std::vector<std::pair<std::string, std::string> > now(page_rows());
    std::string all;

    m_painted.resize(now.size());

    for(std::size_t i = 0; i < now.size(); i++) {
        now[i].first = strip_of(r, v, i);

        if(now[i].first.empty() && m_painted[i].first.empty()) continue;

        const int row = 2 + int(i);

        for(int c = 0; c < m_cols; c++) {
            const chtype k = mvinch(row, c);
            now[i].second.append(reinterpret_cast<const char*>(&k), sizeof k);
        }

        if(now[i] == m_painted[i]) continue;

        wredrawln(stdscr, row, 1);
        all += now[i].first;
    }

    // The cursor was moved by the looking.
    if(v.typing) draw_bottom(v);
    else move(m_rows - 1, 0);

    refresh();

    if(!all.empty()) {
        std::fputs(("\0337" + all + "\0338").c_str(), stdout);
        std::fflush(stdout);
    }

    m_painted.swap(now);
}

void screen::draw_page(const reader& r, const view& v) const {
    const int from = left(v.contents);

    for(std::size_t i = 0; i < page_rows() && r.top() + i < r.rows(); i++) {
        bool cut = false;
        std::size_t column = 0;

        for(const reader::span& s : r.row(r.top() + i, &cut)) {
            unsigned also = 0;

            if(s.looks & util::page::BOLD) also |= A_BOLD;
#ifdef A_ITALIC
            if(s.looks & util::page::ITALIC) also |= A_ITALIC;
#endif
            if(s.link) also |= A_UNDERLINE;
            if(s.field || s.picture) also |= A_BOLD;
            if(s.chosen || (s.found && !m_colour)) also |= A_REVERSE;

            tone_on(s.found && !s.chosen ? found_tone : s.link || s.field || s.picture ? link_tone : s.fold ? fold_tone :
                    s.looks & util::page::PICTURE ? note_tone : s.looks & util::page::CODE ? code_tone : plain, also);

            // Each where it belongs, so that a character the terminal thinks
            // is of another width puts out one of them and not the row.
            put(2 + int(i), from + int(column), s.text);

            column += utf8_columns(s.text);
        }

        if(cut) {
            tone_on(note_tone, A_BOLD);
            put(2 + int(i), m_cols - 1, ">");
        }

        attrset(A_NORMAL);
    }
}

std::size_t screen::first_heading(const reader& r, const view& v) const {
    const std::size_t all = r.headings().size(), rows = page_rows();

    if(all <= rows) return 0;

    return std::min(all - rows, v.heading - std::min(v.heading, rows / 2));
}

void screen::draw_contents(const reader& r, const view& v) const {
    const int wide = beside() ? pane() : m_cols - 1;

    if(beside()) mvvline(2, wide, ACS_VLINE, int(page_rows()));

    if(r.headings().empty()) {
        tone_on(note_tone);
        put(2, 1, head("No headings.", std::size_t(wide - 1)));
        attrset(A_NORMAL);
        return;
    }

    int least = 6;

    for(const reader::heading& h : r.headings()) least = std::min(least, h.level);

    const std::size_t first = first_heading(r, v);

    for(std::size_t i = 0; i < page_rows() && first + i < r.headings().size(); i++) {
        const reader::heading& h = r.headings()[first + i];
        const int in = 1 + 2 * std::min(h.level - least, 4);

        const bool here = first + i == v.heading;

        tone_on(plain, here ? (v.in_contents ? A_REVERSE : A_BOLD) : 0);
        put(2 + int(i), in, shortened(h.text, std::size_t(std::max(1, wide - in - 1))));
    }

    attrset(A_NORMAL);
}

void screen::draw_bottom(const view& v) const {
    const int row = m_rows - 1;
    const std::size_t room = std::size_t(std::max(1, m_cols - 2));

    if(v.typing) {
        const auto seen = [&v](const std::string& s) {
            return v.secret ? std::string(utf8_columns(s), '*') : s;
        };

        const std::string before = seen(v.typed.substr(0, v.caret));
        const std::size_t asked = utf8_columns(v.asks);

        // Room for the caret to be after the last of it.
        const std::size_t left = room > asked + 1 ? room - asked - 1 : 1;
        const std::string shown = tail(before, left);

        tone_on(plain, A_BOLD);
        put(row, 1, v.asks);
        attrset(A_NORMAL);
        put(row, 1 + int(asked), head(shown + seen(v.typed.substr(v.caret)), left));

        curs_set(1);
        move(row, std::min(m_cols - 1, 1 + int(asked + utf8_columns(shown))));

        return;
    }

    const std::size_t at = utf8_columns(v.at);

    tone_on(v.warns ? warn_tone : note_tone);
    put(row, 1, shortened(v.says, room > at + 2 ? room - at - 2 : 1));

    tone_on(note_tone);
    if(room > at) put(row, 1 + int(room - at), v.at);
    attrset(A_NORMAL);

    curs_set(0);
    move(row, 0);
}

int screen::heading_at(int row, int column, const reader& r, const view& v) const {
    if(!v.contents || row < 2 || row >= 2 + int(page_rows()) || (beside() && column >= pane())) return -1;

    const std::size_t at = first_heading(r, v) + std::size_t(row - 2);

    return at < r.headings().size() ? int(at) : -1;
}

bool screen::on_page(int& row, int& column, const view& v) const {
    row -= 2;
    column -= left(v.contents);

    return row >= 0 && row < int(page_rows()) && column >= 0 && (!v.contents || beside());
}

}
}
}
