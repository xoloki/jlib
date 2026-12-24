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
 *
 */

#include <jlib/apps/harness/screen.hh>

#include <algorithm>
#include <cerrno>
#include <clocale>
#include <cstdio>
#include <cstdlib>
#include <cstring>

// **Last, and that is not tidiness.** <ncurses.h> defines `timeout`, `erase`,
// `move`, `refresh` and a dozen more as macros, so a jlib header included
// after it gets its own identifiers rewritten.
#include <ncurses.h>

#include <langinfo.h>
#include <termios.h>
#include <unistd.h>

namespace jlib {
namespace apps {
namespace juanaco {

ui::ui(bool colour, bool mouse) : m_mouse(mouse) {
    // Before initscr, and not optional: without it ncurses runs in the C
    // locale and draws each *byte* as a cell, so one four-byte character
    // becomes four cells of rubbish. jalpaca found that with a model that
    // answers in emoji; a coding harness will meet it in a filename.
    std::setlocale(LC_ALL, "");

    // Asked of the locale and not the terminal, which cannot say.
    m_boxes = std::strcmp(::nl_langinfo(CODESET), "UTF-8") == 0;

    initscr();
    cbreak();
    noecho();

    // **nonl, and it is load-bearing.** curses translates Return to
    // newline on input by default, so Enter and Ctrl-J both arrive as 10
    // and nothing can tell them apart -- which makes "Enter sends, Ctrl-J
    // adds a line" impossible to implement. With nonl() Return stays
    // \r and the two are distinct keys again.
    nonl();

    // **How long an Escape waits to see whether it is the start of another
    // key**, which curses makes a whole second, and Escape is how a reply
    // is stopped (#525). A key that starts with one comes all at once, so
    // this is long enough for it. Somebody who has set ESCDELAY has their
    // reasons.
    if(!std::getenv("ESCDELAY")) set_escdelay(50);

    keypad(stdscr, TRUE);

    // Option, or Alt, or Control, and an arrow: a word at a time. What
    // Apple's Terminal sends for Option is the first of each. The others
    // are xterm's, which most terminals on Linux send, and number the key
    // held down: 3 for Alt and 5 for Control. All of them everywhere,
    // since what sends them is the terminal and not the system.
    for(const char* k : { "\033b", "\033[1;3D", "\033[1;5D" }) define_key(k, WORD_LEFT);
    for(const char* k : { "\033f", "\033[1;3C", "\033[1;5C" }) define_key(k, WORD_RIGHT);
    for(const char* k : { "\033\177", "\033\010" }) define_key(k, WORD_RUBOUT);

#ifdef VDSUSP
    // On macOS Ctrl-Y stops the program, as Ctrl-Z does but later, and
    // cbreak() leaves that alone. def_prog_mode() so that curses knows it
    // was meant; endwin() puts back what was there before either.
    struct termios tty;

    if(::tcgetattr(STDIN_FILENO, &tty) == 0) {
        tty.c_cc[VDSUSP] = _POSIX_VDISABLE;

        if(::tcsetattr(STDIN_FILENO, TCSANOW, &tty) == 0) def_prog_mode();
    }
#endif
    curs_set(1);

    // **A key read that gives up, which is what makes the worker
    // visible.** The relay reports through a descriptor and the loop has
    // to get back to it; a blocking getch() would hold the reply until
    // somebody happened to press something. 50ms is under the ~100ms
    // where a keystroke starts to feel late, and twenty wake-ups a
    // second that redraw only when an event arrived cost nothing.
    //
    // The honest alternative is to wait on the pty and the relay's pipe
    // together, which is what a reactor is for -- and it means giving up
    // getch() for a key decoder of our own, because curses owns the
    // terminal's input. Not worth it at this size; worth revisiting if
    // the poll ever shows up in a profile.
    timeout(PULSE);

    // Asked for by hand rather than through mousemask(), whose older
    // version, which macOS has, knows no button for the wheel turning
    // down. 1000 is presses, which a wheel's turn is reported as, and
    // 1006 is the form of report whose numbers are written out.
    if(m_mouse) {
        define_key("\033[<", WHEEL);
        putp("\033[?1000h\033[?1006h");
        fflush(stdout);
    }

    if(colour && has_colors()) {
        start_color();
        use_default_colors();

        // -1 is the terminal's own colour, so the transcript reads as
        // whatever the user chose rather than as this program's opinion.
        // The bright half of the terminal's own palette where there is one
        // (#517): the dim half is where yellow is brown. A theme still
        // decides what each looks like. A terminal of eight has only the
        // dim, and asking it for bold instead would be the bold that is
        // Markdown's.
        const int bright = COLORS >= 16 ? 8 : 0;

        // A prompt is the same red where it was asked and on the top line, so
        // that one scrolling up to it is seen to be about to take its place.
        init_pair(you_tone, short(COLOR_RED + bright), -1);
        init_pair(tool_tone, short(COLOR_MAGENTA + bright), -1);
        init_pair(build_tone, short(COLOR_GREEN + bright), -1);

        // Yellow only where it is the bright one: with eight colours it is
        // what notes are.
        init_pair(code_tone, short(bright ? COLOR_YELLOW + bright : COLOR_CYAN), -1);

        init_pair(ask_tone, short(COLOR_YELLOW + bright), -1);

        // Orange is only among the 256, where a theme has no say in it.
        m_orange = COLORS >= 256;

        if(m_orange) init_pair(title_tone, 208, -1);

        // Notes are most of the screen and say the least, so grey: one
        // that reads on black and on white, or the palette's own, or
        // yellow where there is no grey at all.
        init_pair(note_tone, COLORS >= 256 ? 245 : bright ? 8 : COLOR_YELLOW, -1);

        m_colour = true;
    }

    layout();
}

void ui::leave() {
    if(m_mouse) {
        putp("\033[?1006l\033[?1000l");
        fflush(stdout);
    }

    endwin();
}

int ui::raw(int wait) {
    timeout(wait);

    const int c = getch();

    if(c != WHEEL) return c;

    // The rest of a report is on its way whatever the caller was willing
    // to wait, and left unread it would be typed into the prompt. Longer
    // than it could need, since it is only ever waited out by a terminal
    // that stopped in the middle of one.
    timeout(500);

    // `button;column;row`, then M, or m for a release.
    std::string report;

    for(int d = getch(); d != 'M'; d = getch()) {
        if(d == ERR || d == 'm' || report.size() > 32) return ERR;

        report += char(d);
    }

    const int button = std::atoi(report.c_str());

    // 64 is a wheel's, and the two lowest bits which way: 2 and 3 are
    // sideways. The rest are the keys held with it.
    if(!(button & 64) || (button & 2)) return ERR;

    return button & 1 ? WHEEL_DOWN : WHEEL_UP;
}

int ui::key(int wait) {
    const int c = raw(wait);

    switch(c) {
    case ERR:           return NONE;
    case KEY_RESIZE:    return RESIZE;
    case KEY_PPAGE:     case KEY_SPREVIOUS: return PAGE_BACK;
    case KEY_NPAGE:     case KEY_SNEXT:     return PAGE_ON;
    case KEY_END:       case KEY_SEND:      return END;
    case KEY_HOME:      return HOME;
    case KEY_UP:        return UP;
    case KEY_DOWN:      return DOWN;
    case KEY_LEFT:      return LEFT;
    case KEY_RIGHT:     return RIGHT;
    case KEY_DC:        return DELETE;
    case KEY_BACKSPACE: return BACKSPACE;
    case KEY_ENTER:     return ENTER;
    }

    return c;
}

void ui::flush() { flushinp(); }

int ui::turned(int c) {
    int rows = 0;

    while(c == WHEEL_UP || c == WHEEL_DOWN) {
        rows += c == WHEEL_DOWN ? 1 : -1;
        c = raw(0);
    }

    if(c != ERR) ungetch(c);

    return rows;
}

void ui::page(const transcript& t, int pages) {
    scroll_by(t, pages * int(m_view > 3 ? m_view - 2 : 1));
}

void ui::scroll_by(const transcript& t, int rows) {
    const std::vector<line> ls = lines(t);

    const std::size_t first = first_row(ls);
    const std::size_t by = std::size_t(rows < 0 ? -rows : rows);

    const std::size_t to = rows > 0 ? first + by : first > by ? first - by : 0;

    // first_row() sees to it if this is the end.
    if(to < ls.size()) {
        m_back = true;
        m_entry = ls[to].entry;
        m_at = ls[to].at;
        m_nth = ls[to].nth;
    }
    else m_back = false;
}

bool ui::move_row(const std::string& prompt, std::size_t& caret, bool up) const {
    const std::vector<prompt_row> rows = rows_of(prompt);

    const std::size_t r = row_at(rows, caret);

    if(up ? r == 0 : r + 1 == rows.size()) return false;

    const prompt_row& to = rows[up ? r - 1 : r + 1];

    const std::string text = prompt.substr(to.from, to.to - to.from);
    const std::string kept = head(text, column_at(prompt, rows[r], caret));

    caret = to.from + kept.size();

    // The end of a row broken for width is the start of the next, so the
    // last place on it is before the space it was broken at.
    if(row_at(rows, caret) != (up ? r - 1 : r + 1))
        caret = to.from + head(text, chars_in(text, text.size()) - 1).size();

    return true;
}

void ui::layout() {
    getmaxyx(stdscr, m_rows, m_cols);

    if(m_cols < 1) m_cols = 1;

    erase();
    refresh();
}

void ui::draw(const transcript& t, const state& s, const std::string& prompt,
              std::size_t caret)
{
    const int prompt_rows = int(std::min(rows_of(prompt).size(), std::size_t(5)));

    // header, rule, [transcript], rule, prompt, status
    int view = m_rows - 4 - prompt_rows;

    if(view < 1) view = 1;

    erase();

    mvhline(1, 0, ACS_HLINE, m_cols);

    // **Into stdscr, not into a pad.** A pad has to be blitted with
    // prefresh, which writes straight to the physical screen -- and then
    // the refresh() below pushes stdscr over the top, whose copy of those
    // rows is blank because of the erase() above. The transcript was
    // painted and wiped on every draw, which is why nothing but the
    // header, the prompt and the status line was ever visible.
    //
    // Keeping the transcript as text is what makes this the simple fix
    // rather than a refresh-ordering puzzle: the lines are re-wrapped
    // here anyway, so the visible slice can go straight into the window
    // everything else is in. One window, one refresh, nothing overlapping.
    const std::vector<line> ls = lines(t);

    // A question is about what is at the end, so asking one goes there.
    // Once: the pages still turn while it waits, to read what it is about.
    if(s.question != m_question) {
        if(!s.question.empty()) m_back = false;

        m_question = s.question;
    }

    m_view = std::size_t(view);

    const std::size_t first = first_row(ls);
    const std::size_t end = std::min(ls.size(), first + m_view);

    header(over(t, s, ls, first));

    for(std::size_t i = first; i < end; i++)
        show(2 + int(i - first), ls[i]);

    mvhline(2 + view, 0, ACS_HLINE, m_cols);

    // On the rule, which is otherwise empty, because the one thing a
    // reader who has scrolled back must not think is that this is all.
    if(end < ls.size()) {
        const std::string more = " " + std::to_string(ls.size() - end) +
                                 " more below -- Ctrl-F, or End for the end ";

        attrset(A_BOLD);
        mvaddstr(2 + view, 2, head(more, std::size_t(m_cols > 3 ? m_cols - 3 : 1)).c_str());
        attrset(A_NORMAL);
    }

    const int prow = 3 + view;

    int caret_y = prow;
    int caret_x = 0;

    if(!s.question.empty()) {
        // **The question replaces the prompt, and the draft is kept.**
        // Whatever was being typed is still in `prompt` and comes back
        // when the question has been answered -- the dialog borrows the
        // row, it does not clear it.
        caret_x = show_question(s.question, prow, prompt_rows);
    }
    else {
        show_prompt(prompt, caret, prow, prompt_rows, caret_y, caret_x);
    }

    status(s);

    // **Last, after everything is painted.** `mvaddstr` leaves the cursor
    // where it finished writing, so drawing the status line after the
    // prompt parks the hardware cursor at the end of the status line --
    // which is where it sat, one row below the prompt it belongs in.
    // Anything that writes after this moves it again.
    move(caret_y, caret_x);

    refresh();
}

std::string ui::over(const transcript& t, const state& s, const std::vector<line>& ls,
                     std::size_t first) const
{
    if(s.titled) return s.task;

    const std::vector<entry>& all = t.entries();

    const bool asked = std::any_of(all.begin(), all.end(),
                                   [](const entry& e) { return e.k == kind::you; });

    // That there is no task yet, which is not a prompt.
    if(!asked) return s.task;

    if(!m_back || first >= ls.size()) return "> " + s.task;

    for(std::size_t i = ls[first].entry + 1; i-- > 0; )
        if(all[i].k == kind::you) return "> " + all[i].text;

    // Above the first of them, where nothing had been asked.
    return "";
}

void ui::header(const std::string& says) {
    const std::size_t room = std::size_t(m_cols > 1 ? m_cols - 1 : 1);

    // One line of it, whatever it was typed as, and from the edge, where a
    // prompt starts everywhere else.
    std::string task;

    for(const char c : says) task += (unsigned char)c < ' ' ? ' ' : c;

    if(chars_in(task, task.size()) > room)
        task = head(task, room > 3 ? room - 3 : room) + (room > 3 ? "..." : "");

    attrset(A_BOLD | (m_colour ? COLOR_PAIR(you_tone) : 0));
    mvaddstr(0, 0, task.c_str());
    attrset(A_NORMAL);
}

std::size_t ui::first_row(const std::vector<line>& ls) {
    const std::size_t last = ls.size() > m_view ? ls.size() - m_view : 0;

    if(!m_back) return last;

    std::size_t i = 0;

    while(i + 1 < ls.size() &&
          (ls[i + 1].entry < m_entry ||
           (ls[i + 1].entry == m_entry &&
            (ls[i + 1].at < m_at || (ls[i + 1].at == m_at && ls[i + 1].nth <= m_nth)))))
        i++;

    if(i >= last) { m_back = false; return last; }

    return i;
}

std::vector<ui::line> ui::lines(const transcript& t) const {
    std::vector<line> out;

    for(const entry& e : t.entries()) {
        const char* tag = "";

        switch(e.k) {
        case kind::you:   tag = "> ";  break;
        case kind::model: tag = "";    break;
        case kind::tool:  tag = ":: "; break;
        case kind::build: tag = "|  "; break;
        case kind::edit:  tag = "** "; break;
        case kind::note:  tag = "-- "; break;
        }

        markup::styled all;

        if(e.k == kind::model) {
            markup::paper on;

            on.colour = m_colour;
            on.boxes = m_boxes;
            on.width = std::size_t(m_cols > 1 ? m_cols - 1 : 1);

            all = markup::read(e.text, on);
        }
        else all.add(tag + e.text, markup::PLAIN);

        for(line& l : wrap(all, std::strlen(tag))) {
            l.k = e.k;
            l.entry = std::size_t(&e - &t.entries()[0]);
            l.at = all.source(l.at);

            if(!out.empty() && out.back().entry == l.entry && out.back().at == l.at)
                l.nth = out.back().nth + 1;

            out.push_back(l);
        }
    }

    return out;
}

void ui::show(int row, const line& l) const {
    tone all = plain;

    switch(l.k) {
    case kind::you:   all = you_tone;   break;
    case kind::model: all = plain;      break;
    case kind::tool:  all = tool_tone;  break;
    case kind::build: all = build_tone; break;
    case kind::edit:  all = build_tone; break;
    case kind::note:  all = note_tone;  break;
    }

    move(row, 0);

    const std::string& looks = l.what.looks;

    for(std::size_t at = 0; at < looks.size(); ) {
        const std::size_t end = std::min(looks.find_first_not_of(looks[at], at),
                                         looks.size());

        // An edit is what happened to somebody's files, so it stands out
        // from the build output it shares a colour with. A prompt is as it
        // is on the top line.
        const char look = looks[at];

        attr_t how = (look & (markup::BOLD | markup::HEADING)) ||
                             l.k == kind::edit || l.k == kind::you
                         ? A_BOLD : A_NORMAL;

        // Bold is what `**bold**` is too, so a heading has something of its
        // own: a colour, and where there is no orange, a line.
        if((look & markup::HEADING) && !(m_colour && m_orange)) how |= A_UNDERLINE;

        if(m_colour)
            how |= COLOR_PAIR(look & markup::CODE                  ? code_tone
                              : look & markup::FAINT               ? note_tone
                              : (look & markup::HEADING) && m_orange ? title_tone : all);

        attrset(how);
        addnstr(l.what.text.c_str() + at, int(end - at));

        at = end;
    }

    attrset(A_NORMAL);
}

std::vector<ui::line> ui::wrap(const markup::styled& all, std::size_t lead) const {
    const std::string& text = all.text;

    std::vector<line> out;

    const auto add = [&out](const markup::styled& what, std::size_t at) {
        line l;

        l.what = what;
        l.at = at;

        out.push_back(l);
    };

    const std::size_t width = m_cols > 1 ? std::size_t(m_cols - 1) : 1;

    std::size_t from = 0;

    while(from < text.size()) {
        const std::size_t nl = text.find('\n', from);
        const std::size_t end = nl == std::string::npos ? text.size() : nl;

        markup::styled rest = all.part(from, end - from);

        if(rest.text.empty()) add(rest, from);

        while(!rest.text.empty()) {
            const std::string& line = rest.text;

            std::size_t take = head(line, width).size();
            std::size_t next = take;

            // The last space that fits, or the one just past the edge,
            // which is a word that ends exactly there.
            const std::size_t space =
                next < line.size() ? line.rfind(' ', next) : std::string::npos;

            const std::size_t first = line.find_first_not_of(' ', lead);

            if(space != std::string::npos && first < space) {
                const std::size_t word = line.find_first_not_of(' ', space);

                const std::string following =
                    word == std::string::npos
                        ? std::string()
                        : line.substr(word, line.find(' ', word) - word);

                // A word no row can hold is cut where it falls: moving it
                // down would leave this row short and still have to cut
                // it.
                if(space == next || head(following, width) == following) {
                    take = line.find_last_not_of(' ', space) + 1;
                    next = word == std::string::npos ? line.size() : word;
                }
            }

            add(rest.part(0, take), end - line.size());

            rest = rest.part(next);
            lead = 0;
        }

        from = nl == std::string::npos ? text.size() : nl + 1;
    }

    if(out.empty()) add(markup::styled(), 0);

    return out;
}

std::vector<ui::prompt_row> ui::rows_of(const std::string& prompt) const {
    const std::size_t width = prompt_width();

    std::vector<prompt_row> out;

    for(std::size_t from = 0;;) {
        const std::size_t nl = prompt.find('\n', from);
        const std::size_t end = nl == std::string::npos ? prompt.size() : nl;

        for(;;) {
            const std::string rest = prompt.substr(from, end - from);
            const std::size_t fits = head(rest, width).size();

            // What is left fits, or is only spaces past the edge.
            if(rest.find_first_not_of(' ', fits) == std::string::npos) break;

            const std::size_t space = rest.rfind(' ', fits);
            const std::size_t first = rest.find_first_not_of(' ');

            const std::size_t take = space != std::string::npos && first < space
                                         ? rest.find_first_not_of(' ', space) : fits;

            out.push_back({ from, from + take });

            from += take;
        }

        out.push_back({ from, end });

        if(nl == std::string::npos) return out;

        from = nl + 1;
    }
}

std::size_t ui::row_at(const std::vector<prompt_row>& rows, std::size_t caret) {
    std::size_t r = 0;

    while(r + 1 < rows.size() && rows[r + 1].from <= caret) r++;

    return r;
}

std::size_t ui::column_at(const std::string& prompt, const prompt_row& row,
                          std::size_t caret) const
{
    return std::min(chars_in(prompt.substr(row.from), caret - row.from), prompt_width());
}

int ui::show_question(const std::string& q, int row, int rows) {
    for(int i = 0; i < rows; i++) {
        move(row + i, 0);
        clrtoeol();
    }

    const std::string keys = "   [y] yes   [n] no   [Esc] stop asking";
    const std::string line = "? " + q;

    // The one line that waits for somebody.
    attrset(A_BOLD | (m_colour ? COLOR_PAIR(ask_tone) : 0));

    mvaddstr(row, 0, head(line, std::size_t(m_cols > 1 ? m_cols - 1 : 1)).c_str());

    attrset(A_NORMAL);

    const int at = int(chars_in(line, line.size()));

    if(at + int(keys.size()) < m_cols) mvaddstr(row, at, keys.c_str());

    return at < m_cols ? at : m_cols - 1;
}

void ui::show_prompt(const std::string& prompt, std::size_t caret,
                     int row, int height, int& y, int& x)
{
    const std::vector<prompt_row> rows = rows_of(prompt);

    const int at = int(row_at(rows, caret));
    const int first = at >= height ? at - height + 1 : 0;

    for(int i = 0; i < height; i++) {
        const std::size_t r = std::size_t(first + i);

        mvaddstr(row + i, 0, (i == 0 ? "> " : "  "));

        if(r < rows.size())
            addstr(head(prompt.substr(rows[r].from, rows[r].to - rows[r].from),
                        prompt_width()).c_str());
    }

    y = row + (at - first);
    x = int(column_at(prompt, rows[std::size_t(at)], caret)) + 2;
}

void ui::status(const state& s) {
    char buf[256];

    // **Against the model's ceiling, which is what #437's warning is
    // read against** -- not the budget lay_out() fits files into, which
    // is this program's own choice and says nothing about memory. A
    // ceiling nobody reported is "?", not a number from somewhere else.
    const unsigned int top = s.ceiling();

    std::snprintf(buf, sizeof(buf), " %llu in / %llu out   ctx %u/%s",
                  s.tokens_in, s.tokens_out, s.context_used,
                  top ? std::to_string(top).c_str() : "?");

    const std::string counts = buf;

    const std::string bounds = "   rounds " + std::to_string(s.rounds) +
                               "   attempts " + std::to_string(s.attempts);

    std::string line;

    // **Whether a request is in flight belongs on screen, and so does
    // how long it has been.** A harness that looks identical while
    // waiting and while idle is the thing the worker was added to avoid
    // -- the user cannot tell "thinking" from "did not take my Return".
    //
    // Elapsed seconds, and during prefill how far the server says it has
    // got -- never an estimate: prefill is superlinear and
    // machine-dependent, so a bar computed here would be invented. A
    // server that says nothing gets an honest clock.
    // **`asking`, while a write question is up**, because then the worker
    // is blocked on the person and not on the stream -- a live run read
    // `streaming 7s` beside a dialog, which says the program is busy
    // when in fact it is waiting for you. Same rule as `waiting` rather
    // than `prefill`: say what is true.
    if(!s.working) line += "   idle";
    else {
        // **`reading N of M`, when the server has said** (#451): the one
        // number juanaco could not have made up, from the one party that
        // knows it. Without it, `waiting` is still what is true.
        line += s.cancelling        ? "   cancelling "
              : !s.question.empty() ? "   asking "
              : s.streaming         ? "   streaming "
              : s.prefill_total     ? "   reading " +
                                          std::to_string(s.prefill_done) +
                                          " of " +
                                          std::to_string(s.prefill_total) + " "
                                    : "   waiting ";

        line += std::to_string(s.elapsed) + "s";
    }

    // **What it is being asked with, on the right** (#517), where there
    // was nothing, so that the top line is the prompt's. When both do not
    // fit, the bounds go first, being what `/mode` says, then how, and
    // then with what.
    const std::string how = "  " + s.mode_name() + (s.build ? "  build" : "");

    const std::string choices[][2] = {
        { counts + bounds + line, s.model_name() + how },
        { counts + line, s.model_name() + how },
        { counts + line, s.model_name() },
        { counts + line, "" }
    };

    const std::size_t width = std::size_t(m_cols > 1 ? m_cols - 1 : 1);

    for(const std::string (&c)[2] : choices) {
        const std::size_t left = chars_in(c[0], c[0].size());
        const std::size_t right = chars_in(c[1], c[1].size());

        line = c[0];

        if(left + 3 + right > width) continue;

        line += std::string(width - left - right, ' ') + c[1];

        break;
    }

    line = head(line, width);

    if(m_colour) attron(COLOR_PAIR(note_tone));

    mvaddstr(m_rows - 1, 0, line.c_str());

    if(m_colour) attroff(COLOR_PAIR(note_tone));
}

}
}
}
