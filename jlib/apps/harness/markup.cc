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

#include <jlib/apps/harness/markup.hh>

#include <algorithm>

namespace jlib {
namespace apps {
namespace markup {

namespace {

const std::size_t NONE = std::string::npos;

bool in(char c, const char* set) {
    return std::string(set).find(c) != NONE;
}

/** ASCII only. A byte of anything else counts as punctuation, so that bold
 *  works against text whose script puts no spaces between words. */
bool word(char c) {
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
           (c >= '0' && c <= '9') || c == '_';
}

std::size_t run(const std::string& l, std::size_t at, char c) {
    std::size_t n = 0;

    while(at + n < l.size() && l[at + n] == c) n++;

    return n;
}

/** Where the code span opened by the `n` backticks at `at` closes: a run of
 *  exactly as many. */
std::size_t span_end(const std::string& l, std::size_t at, std::size_t n) {
    for(std::size_t i = at + n; (i = l.find('`', i)) != NONE; ) {
        const std::size_t m = run(l, i, '`');

        if(m == n) return i;

        i += m;
    }

    return NONE;
}

/** Whether the `**` at `at` can open bold. Not before a `/`, which is a glob. */
bool opens(const std::string& l, std::size_t at) {
    return at + 2 < l.size() && !in(l[at + 2], " \t*)]},;:!?/") &&
           (at == 0 || !word(l[at - 1]));
}

/** Whether the one at `at` can close it. */
bool closes(const std::string& l, std::size_t at) {
    return !in(l[at - 1], " \t([{,") && (at + 2 >= l.size() || !word(l[at + 2]));
}

/** The `**` that closes bold whose text starts at `from`, looking past code. */
std::size_t bold_end(const std::string& l, std::size_t from) {
    for(std::size_t i = from; i + 1 < l.size(); i++) {
        if(l[i] == '`') {
            const std::size_t n = run(l, i, '`');
            const std::size_t end = span_end(l, i, n);

            i = (end == NONE ? i : end) + n - 1;
        }
        else if(i > from && l[i] == '*' && l[i + 1] == '*' && closes(l, i))
            return i;
    }

    return NONE;
}

/** One line of prose, over `base`. */
void prose(const std::string& l, char base, bool ticks, styled& out) {
    std::size_t end = NONE;   // where the bold being read closes

    for(std::size_t i = 0; i < l.size(); ) {
        if(i == end) {
            end = NONE;
            i += 2;

            continue;
        }

        const char how = char(base | (end == NONE ? PLAIN : BOLD));

        if(l[i] == '`') {
            const std::size_t n = run(l, i, '`');
            const std::size_t close = span_end(l, i, n);

            if(close == NONE) { out.add(l.substr(i, n), how); i += n; continue; }

            std::string code = l.substr(i + n, close - i - n);

            // "`` `x` ``" is how code with a backtick in it is written, and
            // the spaces are part of the writing.
            if(n > 1 && code.size() > 2 && code[0] == ' ' && code.back() == ' ')
                code = code.substr(1, code.size() - 2);

            out.add(ticks ? l.substr(i, close + n - i) : code, char(how | CODE));

            i = close + n;

            continue;
        }

        if(end == NONE && l[i] == '*' && i + 1 < l.size() && l[i + 1] == '*' &&
           opens(l, i) && (end = bold_end(l, i + 2)) != NONE) {
            i += 2;

            continue;
        }

        out.add(l.substr(i, 1), how);

        i++;
    }
}

bool starts(const std::string& l, const char* with) {
    return l.rfind(with, 0) == 0;
}

bool blank(const std::string& l) { return l.find_first_not_of(" \t\r") == NONE; }

std::string trimmed(const std::string& l) {
    const std::size_t from = l.find_first_not_of(" \t\r");

    return from == NONE ? "" : l.substr(from, l.find_last_not_of(" \t\r") - from + 1);
}

/** How many hashes make `l` a heading, or 0. */
std::size_t hashes(const std::string& l) {
    const std::size_t n = run(l, 0, '#');

    return n >= 1 && n <= 6 && n < l.size() && l[n] == ' ' && !blank(l.substr(n)) ? n : 0;
}

/** The line of `s` that starts at `from`, and whether all of it is there. */
struct next_line {
    std::string text;
    bool whole = false;   ///< ended, so it will not change
    std::size_t after = NONE;
};

next_line line_at(const std::string& s, std::size_t from) {
    next_line l;

    if(from >= s.size()) return l;

    const std::size_t nl = s.find('\n', from);

    l.text = s.substr(from, nl == NONE ? NONE : nl - from);
    l.whole = nl != NONE;
    l.after = nl == NONE ? s.size() : nl + 1;

    return l;
}

// ------------------------------------------------------------------- widths

/** How wide one character is, by the ranges that matter here: not all of
 *  Unicode's, which is 400 lines of table that change every year. */
std::size_t wide(char32_t c) {
    struct range { char32_t from, to; };

    // Joiners, accents that go on the character before, and the mark that
    // asks for an emoji in colour.
    static const range NOTHING[] = { { 0x0300, 0x036f }, { 0x200b, 0x200f }, { 0x20d0, 0x20ff },
                                     { 0xfe00, 0xfe0f } };

    static const range TWO[] = {
        { 0x1100, 0x115f }, { 0x231a, 0x231b }, { 0x23e9, 0x23ec }, { 0x23f0, 0x23f0 },
        { 0x23f3, 0x23f3 }, { 0x25fd, 0x25fe }, { 0x2614, 0x2615 }, { 0x2648, 0x2653 },
        { 0x267f, 0x267f }, { 0x2693, 0x2693 }, { 0x26a1, 0x26a1 }, { 0x26aa, 0x26ab },
        { 0x26bd, 0x26be }, { 0x26c4, 0x26c5 }, { 0x26ce, 0x26ce }, { 0x26d4, 0x26d4 },
        { 0x26ea, 0x26ea }, { 0x26f2, 0x26f3 }, { 0x26f5, 0x26f5 }, { 0x26fa, 0x26fa },
        { 0x26fd, 0x26fd }, { 0x2705, 0x2705 }, { 0x270a, 0x270b }, { 0x2728, 0x2728 },
        { 0x274c, 0x274c }, { 0x274e, 0x274e }, { 0x2753, 0x2755 }, { 0x2757, 0x2757 },
        { 0x2795, 0x2797 }, { 0x27b0, 0x27b0 }, { 0x2b1b, 0x2b1c }, { 0x2b50, 0x2b50 },
        { 0x2b55, 0x2b55 }, { 0x2e80, 0x303e }, { 0x3041, 0xa4cf }, { 0xac00, 0xd7a3 },
        { 0xf900, 0xfaff }, { 0xfe30, 0xfe6f }, { 0xff00, 0xff60 }, { 0xffe0, 0xffe6 },
        { 0x1f300, 0x1f64f }, { 0x1f680, 0x1f6ff }, { 0x1f7e0, 0x1f7eb }, { 0x1f900, 0x1f9ff },
        { 0x1fa70, 0x1faff }, { 0x20000, 0x3fffd } };

    for(const range& r : NOTHING) if(c >= r.from && c <= r.to) return 0;
    for(const range& r : TWO) if(c >= r.from && c <= r.to) return 2;

    return 1;
}

/** The character at `at`, which is moved past it. A byte that is not the
 *  start of one is taken as itself. */
char32_t next(const std::string& s, std::size_t& at) {
    const unsigned char c = (unsigned char)s[at++];
    const int more = c >= 0xf0 ? 3 : c >= 0xe0 ? 2 : c >= 0xc0 ? 1 : 0;

    char32_t out = more == 3 ? c & 0x07 : more == 2 ? c & 0x0f : more == 1 ? c & 0x1f : c;

    for(int i = 0; i < more && at < s.size() && ((unsigned char)s[at] & 0xc0) == 0x80; i++)
        out = (out << 6) | ((unsigned char)s[at++] & 0x3f);

    return out;
}

/** How many bytes of `s` fit in `width` columns, and one character whatever. */
std::size_t fitting(const std::string& s, std::size_t width) {
    std::size_t at = 0, used = 0;

    while(at < s.size()) {
        std::size_t to = at;

        used += wide(next(s, to));

        if(used > width && at) break;

        at = to;
    }

    return at;
}

// ------------------------------------------------------------------- tables

/** The cells of a row, without the bars at its ends. A bar inside backticks
 *  is code and not a bar, and neither is one with a backslash before it. */
std::vector<std::string> cells(const std::string& l) {
    const std::string row = trimmed(l);

    std::vector<std::string> out(1);

    for(std::size_t i = !row.empty() && row[0] == '|' ? 1 : 0; i < row.size(); i++) {
        if(row[i] == '`') {
            const std::size_t n = run(row, i, '`');
            const std::size_t end = span_end(row, i, n);
            const std::size_t to = end == NONE ? i + n : end + n;

            out.back() += row.substr(i, to - i);
            i = to - 1;
        }
        else if(row[i] == '\\' && i + 1 < row.size() && row[i + 1] == '|') {
            out.back() += '|';
            i++;
        }
        else if(row[i] == '|') out.push_back("");
        else out.back() += row[i];
    }

    if(out.size() > 1 && blank(out.back())) out.pop_back();

    for(std::string& c : out) c = trimmed(c);

    return out;
}

enum class side { left, middle, right };

/** What a line of dashes says of each column, or nothing if it is not one. */
std::vector<side> dashes(const std::string& l) {
    std::vector<side> out;

    if(l.find('|') == NONE) return out;

    for(const std::string& c : cells(l)) {
        const bool a = !c.empty() && c[0] == ':', b = c.size() > 1 && c.back() == ':';
        const std::string between = c.substr(a, c.size() - a - b);

        if(between.empty() || between.find_first_not_of('-') != NONE)
            return std::vector<side>();

        out.push_back(a && b ? side::middle : b ? side::right : side::left);
    }

    return out;
}

/** A cell as rows of no more than `width` columns, broken between words. */
std::vector<styled> fold(const styled& cell, std::size_t width) {
    std::vector<styled> out;

    styled rest = cell;

    while(columns(rest.text) > width) {
        const std::size_t fits = fitting(rest.text, width);
        const std::size_t space = rest.text.rfind(' ', fits);

        std::size_t take = fits, after = fits;

        if(space != NONE && space > 0) {
            take = space;
            after = rest.text.find_first_not_of(' ', space);
        }

        out.push_back(rest.part(0, take));
        rest = rest.part(after == NONE ? rest.text.size() : after);
    }

    out.push_back(rest);

    return out;
}

/** No column is made narrower than this to fit the others in. */
const std::size_t NARROW = 8;

/**
 * How wide to make columns that want `want`, in `room` altogether: the ones
 * that want no more than their share have it, and the rest share what is
 * left. Empty when somebody would have less than NARROW.
 */
std::vector<std::size_t> shares(std::vector<std::size_t> want, std::size_t room) {
    std::vector<std::size_t> out(want.size(), 0);

    std::size_t left = want.size();

    for(bool settled = false; left && !settled; ) {
        const std::size_t share = room / left;

        settled = true;

        for(std::size_t i = 0; i < want.size(); i++)
            if(!out[i] && want[i] <= share) {
                out[i] = want[i];
                room -= want[i];
                left--;
                settled = false;
            }
    }

    for(std::size_t i = 0; i < want.size(); i++)
        if(!out[i]) {
            out[i] = room / left;
            room -= out[i];
            left--;

            if(out[i] < NARROW) return std::vector<std::size_t>();
        }

    return out;
}

struct row {
    std::size_t source;
    std::vector<styled> cells;
};

/**
 * Lay out a table, its header first, or say it cannot be.
 *
 * @param ruled where in the reply the line of dashes is, which the line under
 *              the header stands for
 */
bool lay_out(const std::vector<row>& rows, const std::vector<side>& sides,
             std::size_t ruled, const paper& on, styled& out)
{
    const std::size_t n = sides.size();

    std::vector<std::size_t> want(n, 1);

    for(const row& r : rows)
        for(std::size_t i = 0; i < n; i++)
            want[i] = std::max(want[i], columns(r.cells[i].text));

    const std::size_t bars = 3 * (n - 1);

    if(on.width <= bars) return false;

    const std::vector<std::size_t> widths = shares(want, on.width - bars);

    if(widths.empty()) return false;

    std::string rule;

    for(std::size_t i = 0; i < n; i++) {
        if(i) rule += on.boxes ? "\u2500\u253c\u2500" : "-+-";

        for(std::size_t k = 0; k < widths[i]; k++) rule += on.boxes ? "\u2500" : "-";
    }

    // Folded first, because if any row is taller than a line then what
    // belongs to which has to be shown, and each has a line under it.
    std::vector<std::vector<std::vector<styled> > > folded;

    bool tall = false;

    for(const row& r : rows) {
        folded.push_back(std::vector<std::vector<styled> >());

        for(std::size_t i = 0; i < n; i++) {
            folded.back().push_back(fold(r.cells[i], widths[i]));

            if(folded.size() > 1 && folded.back().back().size() > 1) tall = true;
        }
    }

    for(std::size_t r = 0; r < rows.size(); r++) {
        if(r) out.add("\n", PLAIN);

        if(r == 1 || (r && tall)) {
            out.from(r == 1 ? ruled : rows[r - 1].source);
            out.add(rule, FAINT);
            out.add("\n", PLAIN);
        }

        std::size_t height = 1;

        for(const std::vector<styled>& c : folded[r]) height = std::max(height, c.size());

        for(std::size_t h = 0; h < height; h++) {
            if(h) out.add("\n", PLAIN);

            out.from(rows[r].source);

            for(std::size_t i = 0; i < n; i++) {
                const styled part = h < folded[r][i].size() ? folded[r][i][h] : styled();
                const std::size_t spare = widths[i] - std::min(widths[i], columns(part.text));
                const std::size_t before = sides[i] == side::right    ? spare
                                         : sides[i] == side::middle ? spare / 2 : 0;

                if(i) {
                    out.add(" ", PLAIN);
                    out.add(on.boxes ? "\u2502" : "|", FAINT);
                    out.add(" ", PLAIN);
                }

                out.add(std::string(before, ' '), PLAIN);
                out.text += part.text;
                out.looks += part.looks;

                if(i + 1 < n) out.add(std::string(spare - before, ' '), PLAIN);
            }
        }
    }

    // A header by itself, which the first row is about to come under.
    if(rows.size() == 1) {
        out.add("\n", PLAIN);
        out.from(ruled);
        out.add(rule, FAINT);
    }

    return true;
}

}

std::size_t columns(const std::string& text) {
    std::size_t out = 0;

    for(std::size_t at = 0; at < text.size(); ) out += wide(next(text, at));

    return out;
}

std::size_t styled::source(std::size_t at) const {
    if(origins.empty()) return at;

    // The last that starts no later. The first is at 0, so there is one.
    const auto past = std::upper_bound(origins.begin(), origins.end(), at,
                                       [](std::size_t a, const origin& o) { return a < o.shown; });

    return (past - 1)->source + (at - (past - 1)->shown);
}

styled read(const std::string& reply, const paper& on) {
    styled out;

    std::size_t fence = 0;    // how many backticks opened the block we are in
    bool hunk = false;        // in a search/replace block, fenced or not
    bool above = true;        // whether the line above is blank, or there is none

    for(std::size_t from = 0; from < reply.size(); ) {
        const next_line now = line_at(reply, from);
        const std::string& l = now.text;

        const std::size_t indent = l.find_first_not_of(" \t");
        const std::size_t n = indent == NONE ? 0 : run(l, indent, '`');
        const std::size_t after = indent == NONE ? 0 : indent + n;

        const bool below = above;

        above = blank(l);

        // Where the line is, unless a heading puts one of its own before it.
        const std::size_t h = hunk || fence ? 0 : hashes(l);

        // One hash is a comment as often as a title, and which it is, is told
        // by what follows, so until that has come it stays as it was written.
        const next_line then = line_at(reply, now.whole ? now.after : reply.size());

        const bool title = h >= 2 || (h == 1 && below && then.whole && blank(then.text));

        if(title && !below) {
            out.from(from);
            out.add("\n", PLAIN);
        }

        // The block first: a fence inside one is part of the file it edits.
        if(hunk || starts(l, "<<<<<<< SEARCH")) {
            hunk = !starts(l, ">>>>>>> REPLACE");

            out.from(from);
            out.add(l, CODE);
        }
        else if(fence) {
            if(n >= fence && l.find_first_not_of(" \t\r", after) == NONE) fence = 0;

            out.from(from);
            out.add(l, CODE);
        }
        else if(n >= 3 && l.find('`', after) == NONE) {
            fence = n;

            out.from(from);
            out.add(l, CODE);
        }
        else if(title) {
            std::string text = trimmed(l.substr(h));

            // `## Closed ##`, which some write.
            const std::size_t last = text.find_last_not_of('#');

            if(last != NONE && last + 1 < text.size() && text[last] == ' ') text = trimmed(text.substr(0, last));

            out.from(from);
            prose(text, HEADING, !on.colour, out);
        }
        else {
            const std::vector<side> sides =
                on.width && l.find('|') != NONE && now.whole ? dashes(then.text) : std::vector<side>();

            if(!sides.empty() && cells(l).size() == sides.size()) {
                std::vector<row> rows;
                next_line last = then;

                const auto take = [&](const std::string& line, std::size_t source, char base) {
                    std::vector<std::string> in = cells(line);

                    // More than there are columns for: in the last, or what
                    // they say would be lost.
                    while(in.size() > sides.size()) {
                        const std::string over = in.back();

                        in.pop_back();
                        in.back() += " | " + over;
                    }

                    in.resize(sides.size());

                    rows.push_back({ source, {} });

                    for(const std::string& c : in) {
                        styled cell;

                        prose(c, base, !on.colour, cell);
                        rows.back().cells.push_back(cell);
                    }
                };

                take(l, from, BOLD);

                while(last.whole) {
                    const next_line more = line_at(reply, last.after);

                    if(more.text.find('|') == NONE || run(trimmed(more.text), 0, '`') >= 3) break;

                    take(more.text, last.after, PLAIN);
                    last = more;
                }

                if(lay_out(rows, sides, now.after, on, out)) {
                    if(last.whole) out.add("\n", PLAIN);

                    from = last.after;
                    above = false;

                    continue;
                }
            }

            out.from(from);
            prose(l, PLAIN, !on.colour, out);
        }

        if(now.whole) out.add("\n", PLAIN);

        from = now.after;
    }

    return out;
}

}
}
}
