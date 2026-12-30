/* -*- mode: C++ c-basic-offset: 4  -*-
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

#ifndef JLIB_TESTS_VT_HH
#define JLIB_TESTS_VT_HH

/**
 * Just enough terminal to answer "what is on the screen".
 *
 * ### Why this exists, having been argued against
 *
 * `pty.hh` says interpreting escape sequences is "writing a terminal
 * emulator, which is far more than a test harness should be", and takes the
 * other road: match the stream, and accept that the question answered is
 * "did the program ever paint this" rather than "is this visible".
 *
 * That was wrong, and twice over. Stream matching passed a deliberately
 * broken build once (a negative assertion read before the paint arrived) and
 * then passed a **genuinely** broken juanaco: the transcript was blitted from
 * a pad and immediately wiped by the following `refresh()`, so every slash
 * command painted its answer and then erased it. Nothing was visible but the
 * header, the prompt and the status line. Every assertion in the suite passed,
 * on both platforms, and the bug was found by a human looking at the screen.
 *
 * The distinction between painted and visible is not a refinement, then. It is
 * the difference between working and not, so the harness has to model it.
 *
 * ### What it models, which is only what curses emits here
 *
 * `CUP` (`ESC[r;cH`), `VPA` (`ESC[rd`), the four one-axis moves
 * (`ESC[nA/B/C/D`), `EL` (`ESC[K`, `ESC[0K`, `ESC[1K`, `ESC[2K`), `ED`
 * (`ESC[J`, `ESC[0J`, `ESC[1J`, `ESC[2J`), the three character edits --
 * `DCH` (`ESC[nP`), `ICH` (`ESC[n@`) and `ECH` (`ESC[nX`) -- **scrolling**:
 * the region (`DECSTBM`, `ESC[t;br`), `SU` and `SD` (`ESC[nS`, `ESC[nT`),
 * `IL` and `DL` (`ESC[nL`, `ESC[nM`), `IND`, `RI` and `NEL` (`ESC D`,
 * `ESC M`, `ESC E`) -- `REP` (`ESC[nb`), `DECSC` and `DECRC` (`ESC 7`,
 * `ESC 8`), and `CR`, `LF` and `BS`, with `LF` at the region's
 * bottom margin scrolling it. `SGR` (`ESC[...m`) is kept as far as bold and
 * the foreground colour, per cell, and style() reads it (#507), and as far as
 * the background and reversed, which behind() reads (#660). Every other
 * CSI -- cursor visibility and the like -- is parsed and discarded, and the two character-set sequences (`ESC(B`)
 * are skipped.
 *
 * **The character edits were added after they bit, which is this file's
 * rule.** ncurses shortens a line in the middle with `DCH` when that is
 * cheaper than rewriting it -- measured for #450: one `ESC[nP` to turn
 * `... streaming 0s` into `... asking 0s` -- and discarding it reconstructed
 * `askeaming 0s`, which no terminal ever showed. It surfaced only because a
 * sabotage changed the line's length, which means an assertion on any line
 * whose length changes could have been failing, or passing, for the wrong
 * reason. xterm's terminfo offers all three, so all three are here.
 *
 * **Scrolling was added the same way, and it bit harder** (#485). This list
 * said ncurses set a scroll region but did not depend on it for the drawing
 * asserted here. It does: once the transcript has more lines than its rows,
 * ncurses moves the unchanged ones with `ESC[t;br` and `ESC[S` rather than
 * rewriting them, and a model that discarded both left the old rows where
 * they were and wrote the new text over them -- `written math.cc, 17 to 21
 * lines& v) {`, the tail of a line that had scrolled away on any real
 * terminal. That was reported as a juanaco redraw bug and put in #484 as a
 * phase before anyone had looked at a real screen.
 *
 * **And `REP`, which only Linux sends** (#502). A long run of one character
 * goes out as the character and `ESC[nb`, "n more of those", where the
 * terminal's description offers it: Ubuntu's `xterm` does and macOS's does
 * not. So a test drawing a row of `k`s passed on the one and, with this
 * discarding the sequence, saw a single `k` on the other.
 *
 * **And saving the cursor, round a scroll region** (#514). Setting a region
 * homes the cursor, so ncurses saves it before and restores it after, and
 * the `LF` that follows scrolls because it is on the region's last row.
 * Without the restore it was a `LF` at the top, which scrolls nothing, and a
 * prompt going to a second line was written over its first.
 *
 * ### What it does not model, and where that will bite
 *
 * - **Line wrap at the right margin.** A write past the last column is
 *   truncated rather than wrapped.
 * - **Width.** One byte is one cell, so a multi-byte character occupies as
 *   many cells as it has bytes and a wide character is counted as one. Enough
 *   for ASCII assertions and wrong for anything else.
 * - **Alternate screens and tabs.**
 *
 * It is a diagnostic instrument, not a terminal. When an assertion disagrees
 * with a real terminal, this file is the thing to doubt first.
 */

#include <cctype>
#include <cstddef>
#include <string>
#include <vector>

namespace jlib {
namespace tests {

class vt {
public:
    vt(int rows, int cols)
        : m_rows(rows), m_cols(cols), m_bottom(rows - 1),
          m_cells(std::size_t(rows * cols))
    {}

    /** Apply bytes.  Can be called repeatedly as more arrive. */
    void feed(const std::string& bytes) {
        for(std::size_t i = 0; i < bytes.size(); i++) {
            const unsigned char c = static_cast<unsigned char>(bytes[i]);

            if(c == 27) { i = escape(bytes, i); continue; }

            if(c == '\r') { m_col = 0; continue; }
            if(c == '\n') { index(); m_col = 0; continue; }
            if(c == '\b') { if(m_col) m_col--; continue; }
            if(c == 7) continue;                        // bell

            if(c < 32) continue;                        // anything else control

            put(char(c));
        }
    }

    /** One row, trailing blanks removed. */
    std::string row(int r) const {
        if(r < 0 || r >= m_rows) return "";

        std::string out;

        for(int c = 0; c < m_cols; c++) out += m_cells[std::size_t(r * m_cols + c)].ch;

        while(!out.empty() && out.back() == ' ') out.pop_back();

        return out;
    }

    /** Every row, for a failure message that shows what was there instead. */
    std::string dump() const {
        std::string out;

        for(int r = 0; r < m_rows; r++) {
            out += std::to_string(r);
            out += r < 10 ? "  |" : " |";
            out += row(r);
            out += "\n";
        }

        return out;
    }

    /** The first row containing `text`, or -1.  Visible, not merely painted. */
    int find(const std::string& text) const {
        for(int r = 0; r < m_rows; r++)
            if(row(r).find(text) != std::string::npos) return r;

        return -1;
    }

    bool shows(const std::string& text) const { return find(text) >= 0; }

    /**
     * How `text` looks where it first appears: `plain`, `bold`, `36`, or
     * `bold 36`, the number being SGR's for the foreground colour, and
     * `38;5;245` for one of the 256 (#517). `mixed` if
     * it is not one style throughout, and `absent` if it is not there.
     */
    std::string style(const std::string& text) const {
        const int r = find(text);

        if(r < 0 || text.empty()) return "absent";

        const std::size_t at = std::size_t(r * m_cols) + row(r).find(text);
        const glyph& g = m_cells[at];

        for(std::size_t i = 1; i < text.size(); i++)
            if(m_cells[at + i].bold != g.bold || m_cells[at + i].fg != g.fg)
                return "mixed";

        if(!g.fg) return g.bold ? "bold" : "plain";

        return (g.bold ? "bold " : "") +
               (g.fg < PALETTE ? std::to_string(g.fg)
                               : "38;5;" + std::to_string(g.fg - PALETTE));
    }

    /**
     * What is behind `text` where it first appears in row `r`: `plain`,
     * `reversed`, or SGR's number for the background, `48;5;16` for one of the
     * 256 (#660). `mixed` and `absent` as for style().
     */
    std::string behind(int r, const std::string& text) const {
        const std::size_t c = row(r).find(text);

        if(c == std::string::npos || text.empty()) return "absent";

        const std::size_t at = std::size_t(r * m_cols) + c;
        const glyph& g = m_cells[at];

        for(std::size_t i = 1; i < text.size(); i++)
            if(m_cells[at + i].bg != g.bg || m_cells[at + i].reversed != g.reversed)
                return "mixed";

        const std::string back = !g.bg         ? ""
                               : g.bg < PALETTE ? std::to_string(g.bg)
                                                : "48;5;" + std::to_string(g.bg - PALETTE);

        if(g.reversed) return back.empty() ? "reversed" : "reversed " + back;

        return back.empty() ? "plain" : back;
    }

    int cursor_row() const { return m_row; }
    int cursor_col() const { return m_col; }

private:
    /** Where the 256 colours start in `glyph::fg`, past SGR's own numbers. */
    static const int PALETTE = 1000;

    /** What a cell holds; a blank one has no style. `fg` 0 is the default. */
    struct glyph {
        char ch = ' ';
        bool bold = false;
        int fg = 0;
        int bg = 0;
        bool reversed = false;
    };

    /** One cell; callers keep `r` and `c` inside the screen. */
    glyph& cell(int r, int c) { return m_cells[std::size_t(r * m_cols + c)]; }

    void put(char ch) {
        m_last = ch;

        if(m_row >= 0 && m_row < m_rows && m_col >= 0 && m_col < m_cols)
            cell(m_row, m_col) = glyph{ ch, m_bold, m_fg, m_bg, m_reversed };

        if(m_col < m_cols - 1) m_col++;
    }

    void down() { if(m_row < m_rows - 1) m_row++; }

    /** Down a row, or at the region's bottom margin, scroll the region. */
    void index() {
        if(m_row == m_bottom) scroll_up(m_top, 1);
        else down();
    }

    /** Up a row, or at the region's top margin, scroll it the other way. */
    void reverse_index() {
        if(m_row == m_top) scroll_down(m_top, 1);
        else if(m_row > 0) m_row--;
    }

    /**
     * Rows `from` to the region's bottom move up `k`, and blank rows come in
     * at the bottom. With `from` the top margin it is SU; with the cursor's
     * row it is DL.
     */
    void scroll_up(int from, int k) {
        if(from < m_top || from > m_bottom) return;

        for(int r = from; r <= m_bottom; r++)
            for(int c = 0; c < m_cols; c++)
                cell(r, c) = r + k <= m_bottom ? cell(r + k, c) : glyph();
    }

    /** The other way: SD, or IL at the cursor's row. */
    void scroll_down(int from, int k) {
        if(from < m_top || from > m_bottom) return;

        for(int r = m_bottom; r >= from; r--)
            for(int c = 0; c < m_cols; c++)
                cell(r, c) = r - k >= from ? cell(r - k, c) : glyph();
    }

    void erase_line(int mode) {
        if(m_row < 0 || m_row >= m_rows) return;

        const int from = mode == 1 ? 0 : (mode == 2 ? 0 : m_col);
        const int to = mode == 1 ? m_col + 1 : m_cols;

        for(int c = from; c < to && c < m_cols; c++)
            cell(m_row, c) = glyph();
    }

    void erase_all() {
        m_cells.assign(std::size_t(m_rows * m_cols), glyph());
    }

    /** ED: 0 from the cursor to the end, 1 from the start to the cursor. */
    void erase_display(int mode) {
        if(mode == 2 || mode == 3) { erase_all(); return; }

        const int at = m_row * m_cols + m_col;

        for(int i = 0; i < m_rows * m_cols; i++)
            if(mode == 1 ? i <= at : i >= at) m_cells[std::size_t(i)] = glyph();
    }

    /** Consume one escape sequence; returns the index of its last byte. */
    std::size_t escape(const std::string& s, std::size_t at) {
        if(at + 1 >= s.size()) return at;

        const char kind = s[at + 1];

        // ESC(B and friends: a character set selection, two bytes of payload.
        if(kind == '(' || kind == ')' || kind == '*' || kind == '+')
            return at + 2 < s.size() ? at + 2 : s.size() - 1;

        // IND, RI and NEL: the two-byte forms of moving a row and scrolling
        // at the margin.
        if(kind == 'D') { index(); return at + 1; }
        if(kind == 'M') { reverse_index(); return at + 1; }
        if(kind == 'E') { index(); m_col = 0; return at + 1; }

        // DECSC and DECRC, which keep the style along with the place.
        if(kind == '7') { m_saved = { m_row, m_col, m_bold, m_fg, m_bg, m_reversed }; return at + 1; }

        if(kind == '8') {
            m_row = m_saved.row;
            m_col = m_saved.col;
            m_bold = m_saved.bold;
            m_fg = m_saved.fg;
            m_bg = m_saved.bg;
            m_reversed = m_saved.reversed;

            return at + 1;
        }

        if(kind != '[') return at + 1;                  // ESC something: skip

        // CSI: parameters, then a final byte in @..~
        std::size_t i = at + 2;
        std::string params;

        while(i < s.size() && !(s[i] >= '@' && s[i] <= '~')) {
            params += s[i];
            i++;
        }

        if(i >= s.size()) return s.size() - 1;          // incomplete; drop it

        const char final_byte = s[i];

        // A private sequence (ESC[?25l and the like) changes nothing here.
        if(!params.empty() && (params[0] == '?' || params[0] == '>'))
            return i;

        std::vector<int> n = numbers(params);

        switch(final_byte) {
        case 'H': case 'f':
            m_row = (n.size() > 0 && n[0] > 0 ? n[0] : 1) - 1;
            m_col = (n.size() > 1 && n[1] > 0 ? n[1] : 1) - 1;
            break;

        case 'd':
            m_row = (n.size() > 0 && n[0] > 0 ? n[0] : 1) - 1;
            break;

        case 'G':
            m_col = (n.size() > 0 && n[0] > 0 ? n[0] : 1) - 1;
            break;

        case 'A': m_row -= n.empty() || !n[0] ? 1 : n[0]; break;
        case 'B': m_row += n.empty() || !n[0] ? 1 : n[0]; break;
        case 'C': m_col += n.empty() || !n[0] ? 1 : n[0]; break;
        case 'D': m_col -= n.empty() || !n[0] ? 1 : n[0]; break;

        case 'K': erase_line(n.empty() ? 0 : n[0]); break;
        case 'J': erase_display(n.empty() ? 0 : n[0]); break;

        // The scroll region. xterm homes the cursor when it is set, and so
        // does ncurses' idea of it; a region that is not one is ignored.
        case 'r': {
            const int top = (n.size() > 0 && n[0] > 0 ? n[0] : 1) - 1;
            const int bottom = (n.size() > 1 && n[1] > 0 ? n[1] : m_rows) - 1;

            if(top < bottom && bottom < m_rows) {
                m_top = top;
                m_bottom = bottom;
            }

            m_row = 0;
            m_col = 0;

            break;
        }

        case 'S': scroll_up(m_top, n.empty() || !n[0] ? 1 : n[0]); break;
        case 'T': scroll_down(m_top, n.empty() || !n[0] ? 1 : n[0]); break;

        // Insert and delete lines, inside the region and from the cursor's
        // row; outside the region they do nothing, as on xterm.
        case 'L': scroll_down(m_row, n.empty() || !n[0] ? 1 : n[0]); break;
        case 'M': scroll_up(m_row, n.empty() || !n[0] ? 1 : n[0]); break;

        // Delete characters: the rest of the line shifts left, and blanks
        // come in at the right margin.
        case 'P': {
            const int k = n.empty() || !n[0] ? 1 : n[0];

            for(int c = m_col; c < m_cols; c++)
                cell(m_row, c) = c + k < m_cols ? cell(m_row, c + k) : glyph();

            break;
        }

        // Insert blanks: the rest of the line shifts right, and what passes
        // the right margin is lost.
        case '@': {
            const int k = n.empty() || !n[0] ? 1 : n[0];

            for(int c = m_cols - 1; c >= m_col; c--)
                cell(m_row, c) = c - k >= m_col ? cell(m_row, c - k) : glyph();

            break;
        }

        // Erase characters: blanks in place, nothing moves.
        case 'X': {
            const int k = n.empty() || !n[0] ? 1 : n[0];

            for(int c = m_col; c < m_cols && c < m_col + k; c++)
                cell(m_row, c) = glyph();

            break;
        }

        // Repeat the character just written. More than a row of them would
        // only be written over the last column.
        case 'b': {
            const int k = n.empty() || !n[0] ? 1 : n[0];

            for(int c = 0; m_last && c < k && c < m_cols; c++) put(m_last);

            break;
        }

        case 'm': style_by(n); break;

        default: break;
        }

        if(m_row < 0) m_row = 0;
        if(m_col < 0) m_col = 0;
        if(m_row >= m_rows) m_row = m_rows - 1;
        if(m_col >= m_cols) m_col = m_cols - 1;

        return i;
    }

    /** SGR. No parameter is a 0, which is back to plain. */
    void style_by(const std::vector<int>& n) {
        if(n.empty()) { m_bold = m_reversed = false; m_fg = m_bg = 0; }

        for(std::size_t i = 0; i < n.size(); i++) {
            if(n[i] == 0) { m_bold = m_reversed = false; m_fg = m_bg = 0; }
            else if(n[i] == 1) m_bold = true;
            else if(n[i] == 22) m_bold = false;
            else if(n[i] == 7) m_reversed = true;
            else if(n[i] == 27) m_reversed = false;
            else if(n[i] == 49) m_bg = 0;
            else if(n[i] == 39) m_fg = 0;
            else if((n[i] >= 30 && n[i] <= 37) || (n[i] >= 90 && n[i] <= 97)) m_fg = n[i];
            else if((n[i] >= 40 && n[i] <= 47) || (n[i] >= 100 && n[i] <= 107)) m_bg = n[i];

            // 256 and true colour bring parameters of their own, which are
            // not styles: `38;5;1` is a red, not a bold. True colour is
            // passed over.
            else if(n[i] == 38 || n[i] == 48) {
                if(n[i] == 38 && i + 2 < n.size() && n[i + 1] == 5) m_fg = PALETTE + n[i + 2];
                if(n[i] == 48 && i + 2 < n.size() && n[i + 1] == 5) m_bg = PALETTE + n[i + 2];

                i += i + 1 < n.size() && n[i + 1] == 2 ? 4 : 2;
            }
        }
    }

    static std::vector<int> numbers(const std::string& params) {
        std::vector<int> out;

        std::size_t i = 0;

        while(i < params.size()) {
            int v = 0;
            bool any = false;

            while(i < params.size() &&
                  std::isdigit(static_cast<unsigned char>(params[i]))) {
                v = v * 10 + (params[i] - '0');
                any = true;
                i++;
            }

            if(any) out.push_back(v);
            else if(params[i] == ';') out.push_back(0);

            while(i < params.size() && params[i] != ';') i++;

            if(i < params.size()) i++;
        }

        return out;
    }

    int m_rows;
    int m_cols;
    int m_row = 0;
    int m_col = 0;

    // What REP repeats; 0 until something has been written.
    char m_last = 0;

    // What the next character is written in.
    bool m_bold = false;
    int m_fg = 0;
    int m_bg = 0;
    bool m_reversed = false;

    // What DECRC goes back to: home, until something has been saved.
    struct saved {
        int row = 0;
        int col = 0;
        bool bold = false;
        int fg = 0;
        int bg = 0;
        bool reversed = false;
    } m_saved;

    // The scroll region, inclusive; the whole screen until one is set.
    int m_top = 0;
    int m_bottom;

    std::vector<glyph> m_cells;
};

} // namespace tests
} // namespace jlib

#endif // JLIB_TESTS_VT_HH
