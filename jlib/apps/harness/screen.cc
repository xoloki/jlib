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
#include <cstdio>
#include <cstdlib>
#include <cstring>

// **Last, and that is not tidiness.** <ncurses.h> defines `timeout`, `erase`,
// `move`, `refresh` and a dozen more as macros, so a jlib header included
// after it gets its own identifiers rewritten.
#include <ncurses.h>

namespace jlib {
namespace apps {
namespace juanaco {

ui::ui(bool colour, bool mouse) : terminal(mouse, false, true) {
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

        // How much is asked about (#660): a block each, and none of them red,
        // which is --bypass. In black and not in the terminal's background,
        // or on white it would be white on yellow. That of the 256 where there
        // is one, since bold makes grey of the palette's in some terminals.
        const short black = COLORS >= 256 ? 16 : COLOR_BLACK;

        init_pair(asks_tone, black, short(COLOR_GREEN + bright));
        init_pair(edits_tone, black, short(COLOR_YELLOW + bright));
        init_pair(auto_tone, black, short(COLOR_MAGENTA + bright));

        // Notes are most of the screen and say the least, so grey: one
        // that reads on black and on white, or the palette's own, or
        // yellow where there is no grey at all.
        init_pair(note_tone, COLORS >= 256 ? 245 : bright ? 8 : COLOR_YELLOW, -1);

        m_colour = true;
    }

    layout();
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
    const int prompt_rows = int(std::min(
        s.question.empty() ? rows_of(prompt).size()
                           : question_rows(s.question, s.lasting).size(),
        std::size_t(5)));

    // What was sent and waits, above the prompt that it was typed in, as long as
    // there is some of the transcript to be seen (#679).
    const std::vector<std::string> waits = waiting_rows(s.queued->all(), std::max(0, m_rows - 8 - prompt_rows));

    // header, rule, [transcript], rule, what waits, prompt, status
    int view = m_rows - 4 - prompt_rows - int(waits.size());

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

    if(m_colour) attron(COLOR_PAIR(note_tone));

    for(std::size_t i = 0; i < waits.size(); i++) mvaddstr(3 + view + int(i), 0, waits[i].c_str());

    if(m_colour) attroff(COLOR_PAIR(note_tone));

    const int prow = 3 + view + int(waits.size());

    int caret_y = prow;
    int caret_x = 0;

    if(!s.question.empty()) {
        // **The question replaces the prompt, and the draft is kept.**
        // Whatever was being typed is still in `prompt` and comes back
        // when the question has been answered -- the dialog borrows the
        // row, it does not clear it.
        caret_x = show_question(s.question, s.lasting, prow, prompt_rows);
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

std::vector<std::string> ui::question_rows(const std::string& q, bool lasting) const {
    const std::string keys = std::string("[y] yes   ") +
                             (lasting ? "[a] yes, all session   " : "") +
                             "[n] no   [Esc] stop asking";
    const std::size_t width = std::size_t(m_cols > 1 ? m_cols - 1 : 1);

    std::string rest = "? " + q;

    if(chars_in(rest, rest.size()) + 3 + keys.size() <= width)
        return { rest + "   " + keys };

    std::vector<std::string> out;

    while(!rest.empty()) {
        // Four rows of it, and that there is more: part of it is a name, and
        // that is as long as whoever made it up likes.
        if(out.size() == 3 && chars_in(rest, rest.size()) > width) {
            out.push_back(head(rest, width > 3 ? width - 3 : width) + "...");

            break;
        }

        std::string row = head(rest, width);

        if(row.size() < rest.size()) {
            const std::size_t space = row.rfind(' ');

            if(space != std::string::npos && space > row.size() / 2) row = row.substr(0, space + 1);
        }

        out.push_back(row);
        rest = rest.substr(row.size());
    }

    out.push_back(head(keys, width));

    return out;
}

std::vector<std::string> ui::waiting_rows(const std::vector<std::string>& lines, int most) const {
    const std::size_t width = std::size_t(m_cols > 1 ? m_cols - 1 : 1);
    const std::string back = "   (Up takes it back)";

    std::vector<std::string> out;

    if(lines.empty() || most < 1) return out;

    // The last of them, which is the one that Up is about.
    const std::size_t rows = std::min(lines.size(), std::size_t(std::min(most, 3)));

    for(std::size_t i = lines.size() - rows; i < lines.size(); i++) {
        const bool first = i == lines.size() - rows, last = i + 1 == lines.size();
        const std::string and_more = first && i ? " (and " + std::to_string(i) + " before it)" : "";

        std::string row = "waits" + and_more + ": ";

        for(const char c : lines[i]) row += (unsigned char)c < ' ' ? ' ' : c;

        const std::size_t room = last && width > 60 ? width - back.size() : width;

        if(chars_in(row, row.size()) > room) row = head(row, room > 3 ? room - 3 : room) + (room > 3 ? "..." : "");

        out.push_back(row + (room < width ? back : ""));
    }

    return out;
}

int ui::show_question(const std::string& q, bool lasting, int row, int rows) {
    for(int i = 0; i < rows; i++) {
        move(row + i, 0);
        clrtoeol();
    }

    const std::vector<std::string> lines = question_rows(q, lasting);

    // The keys are on the last row, by themselves when there was no room for
    // them after the question: it is no use to be asked and not told how to
    // answer.
    for(int i = 0; i < rows && std::size_t(i) < lines.size(); i++) {
        const std::string& l = lines[std::size_t(i)];
        const std::size_t keys = std::size_t(i) + 1 == lines.size() ? l.rfind("[y] yes") : std::string::npos;

        // The one line that waits for somebody.
        attrset(A_BOLD | (m_colour ? COLOR_PAIR(ask_tone) : 0));
        mvaddstr(row + i, 0, l.substr(0, keys).c_str());
        attrset(A_NORMAL);

        if(keys != std::string::npos) addstr(l.substr(keys).c_str());
    }

    const int at = int(chars_in("? " + q, q.size() + 2));

    return lines.size() == 1 && at < m_cols ? at : 0;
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
    //
    // But for one that is over what a prompt may come to, `context`: that is
    // the one that runs out (#600).
    const unsigned int most = s.ceiling();
    const unsigned int top = most ? std::min(most, s.budget) : 0;

    // With a plus where some of it was by a model that has no price.
    const std::string spent =
        s.spent > 0 ? "   " + dollars(s.spent) + (s.unpriced ? "+" : "") : std::string();

    std::snprintf(buf, sizeof(buf), " %s in / %s out%s   ctx %u/%s",
                  grouped(s.tokens_in).c_str(), grouped(s.tokens_out).c_str(),
                  spent.c_str(), s.context_used,
                  top ? std::to_string(top).c_str() : "?");

    const std::string counts = buf;

    const std::string bounds = (s.rounds ? "   rounds " + std::to_string(s.rounds)
                                         : std::string()) +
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
              : !s.running.empty()  ? "   running " + s.running + " "
              : s.streaming         ? "   streaming "
              : s.prefill_total     ? "   reading " +
                                          std::to_string(s.prefill_done) +
                                          " of " +
                                          std::to_string(s.prefill_total) + " "
                                    : "   waiting ";

        // Of a command its own, since that is what one wonders about.
        line += std::to_string(s.question.empty() && !s.cancelling && !s.running.empty() ? s.running_for : s.elapsed) + "s";
    }

    // What a monitor has said that no model has been told (#591).
    if(s.waiting) line += "   " + std::to_string(s.waiting) + " waiting";

    // **What it is being asked with, on the right** (#517), where there
    // was nothing, so that the top line is the prompt's. When both do not
    // fit, the bounds go first, being what `/mode` says, then how, and
    // then with what. How much is asked about stays (#660).
    const rules::leave leave = *s.leave;

    // With nothing asked about (#635) that is about the prompts that a monitor
    // wakes, where there is one.
    const bool watched = s.bypass && s.monitors && !s.monitors->empty();
    const std::string whose = watched ? "  monitors" : "";
    const std::string how = "  " + s.mode_name() + (s.build ? "  build" : "") + whose;

    std::string mode = !s.bypass || watched ? std::string(" ") + rules::spell(leave) + " " : "";

    // **In front of all else and never left out**: the rest is cut where there
    // is no room, and this is what it is not to be mistaken about.
    const std::string loud = s.bypass ? " BYPASS: no sandbox, nothing is asked " : "";
    const std::string terse = s.bypass ? " BYPASS " : "";

    const std::string choices[][3] = {
        { counts + bounds + line, s.model_name() + how, loud },
        { counts + line, s.model_name() + how, loud },
        { counts + bounds + line, s.model_name() + how, terse },
        { counts + line, s.model_name() + how, terse },
        { counts + line, s.model_name() + whose, terse },
        { counts + line, whose, terse }
    };

    std::string warning = terse;

    const std::size_t width = std::size_t(m_cols > 1 ? m_cols - 1 : 1);
    bool fits = false;

    for(const std::string (&c)[3] : choices) {
        const std::size_t left = c[2].size() + chars_in(c[0], c[0].size());
        const std::size_t right = chars_in(c[1], c[1].size()) + (mode.empty() ? 0 : 1 + mode.size());

        line = c[0];

        if(left + 3 + right > width) continue;

        line += std::string(width - left - right, ' ') + c[1];
        warning = c[2];
        fits = true;

        break;
    }

    warning = warning.substr(0, width);

    // Beside BYPASS and without whose it is, it would say the opposite.
    if(!fits && s.bypass) mode.clear();

    mode = mode.substr(0, width - warning.size());
    line = head(line, width - warning.size() - mode.size());

    if(!warning.empty()) {
        attrset(A_BOLD | A_REVERSE | (m_colour ? COLOR_PAIR(you_tone) : 0));
        mvaddstr(m_rows - 1, 0, warning.c_str());
        attrset(A_NORMAL);
    }

    if(m_colour) attron(COLOR_PAIR(note_tone));

    mvaddstr(m_rows - 1, int(warning.size()), line.c_str());

    if(m_colour) attroff(COLOR_PAIR(note_tone));

    if(mode.empty()) return;

    attrset(A_BOLD | (!m_colour                             ? A_REVERSE
                      : leave == rules::leave::ask          ? COLOR_PAIR(asks_tone)
                      : leave == rules::leave::automatic    ? COLOR_PAIR(auto_tone)
                                                            : COLOR_PAIR(edits_tone)));
    mvaddstr(m_rows - 1, int(width - mode.size()), mode.c_str());
    attrset(A_NORMAL);
}

}
}
}
