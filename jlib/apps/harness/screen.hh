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

#ifndef JLIB_APPS_HARNESS_SCREEN_HH
#define JLIB_APPS_HARNESS_SCREEN_HH

/**
 * The terminal: everything that is drawn and every key that is read. curses is
 * included by screen.cc and by nothing else.
 */

#include <jlib/apps/harness/input.hh>
#include <jlib/apps/harness/markup.hh>
#include <jlib/apps/harness/model.hh>

#include <cstddef>
#include <string>
#include <vector>

namespace jlib {
namespace apps {
namespace juanaco {

/**
 * The terminal, and everything drawn on it.
 *
 * `endwin()` runs from the destructor so a throw on the way out of main still
 * puts the terminal back -- jalpaca's rule, and the reason it uses curses at
 * all rather than forty lines of tcsetattr.
 *
 * Called `ui` and not `screen` because ncurses declares `struct screen` in the
 * global namespace, and screen.cc has both in front of it. jalpaca gets away
 * with the name by being at file scope, where its class hides the struct.
 */
class ui {
public:
    enum tone { plain = 0, you_tone, note_tone, tool_tone, build_tone, code_tone, ask_tone,
                title_tone };

    /**
     * What key() gives for a key that is not a character. juanaco's own names,
     * so that this is the only place that knows curses': it defines `move`,
     * `erase` and a dozen more as macros, and a header of ours included after
     * it gets its own identifiers rewritten.
     */
    enum named {
        NONE = -1,   ///< none came in time
        RESIZE = 0x1010, PAGE_BACK, PAGE_ON, END, HOME, UP, DOWN, LEFT, RIGHT,
        DELETE, BACKSPACE, ENTER
    };

    /**
     * What key() gives for the wheel, up and down. WHEEL is the start of a
     * report, before it has been read.
     *
     * Well past KEY_MAX, because curses numbers the keys terminfo has and it
     * does not name from there on: some eighty of them, from the eighth.
     */
    static const int WHEEL = 0x1000, WHEEL_UP = 0x1001, WHEEL_DOWN = 0x1002;

    /** And for the keys that go by a word (#525). */
    static const int WORD_LEFT = 0x1003, WORD_RIGHT = 0x1004, WORD_RUBOUT = 0x1005;

    /**
     * @param colour whether to use any, where the terminal has it
     * @param mouse  whether to ask for the wheel; see key()
     */
    ui(bool colour, bool mouse);

    ~ui() { leave(); }

    /** Give the terminal back, as it was. */
    void leave();

    /**
     * The next key, or NONE when none came in `wait` milliseconds.
     *
     * **The wheel is one, and has to be asked for** (#514). On the alternate
     * screen a terminal turns it into arrow keys, and those are for what was
     * sent before. They cannot be told apart by how fast they come: measured
     * on Apple's Terminal, the end of a scroll sends one at a time as much as
     * 120ms apart, and a held key repeats every 83. What asking costs is
     * selecting text by dragging, which then wants a key held with it.
     *
     * A click is reported too and is nobody's business here, so it is read
     * and dropped, or its numbers would be typed into the prompt.
     */
    int key(int wait = PULSE);

    /**
     * How many rows the wheel has turned, down being more than 0, from the
     * turn `c` and any more already waiting. One flick is hundreds of them,
     * and each on its own would be a screen drawn.
     */
    int turned(int c);

    /** Drop whatever has been typed and not read. */
    static void flush();

    ui(const ui&) = delete;
    ui& operator=(const ui&) = delete;

    /**
     * Turn a page of the transcript, back when `pages` is negative (#512).
     *
     * A page is a screen less two rows, so that the last lines read are still
     * there to go on from.
     */
    void page(const transcript& t, int pages);

    /** Move the view by so many rows, back when negative. */
    void scroll_by(const transcript& t, int rows);

    /**
     * Move `caret` up a row of the prompt, or down one, to the same column or
     * the end of a shorter row. False when there is no row that way.
     *
     * Rows as they are on the screen, not lines as they were typed, or a
     * paragraph would be one key from top to bottom.
     */
    bool move_row(const std::string& prompt, std::size_t& caret, bool up) const;

    /** Back to the end, and to following what arrives. */
    void follow() { m_back = false; }

    /** Rebuild for the terminal's current size. */
    void layout();

    /**
     * Draw everything.
     *
     * One function rather than a set of partial updates, because the
     * transcript is re-wrapped from text on every draw -- which is the whole
     * point of keeping it as text, and cheap enough at these sizes that
     * paying it on each keystroke is simpler than tracking what changed.
     */
    void draw(const transcript& t, const state& s, const std::string& prompt,
              std::size_t caret);

private:
    /** The next key as curses has it, and the wheel; key() without the names. */
    int raw(int wait);

    void header(const std::string& says);

    /**
     * One row of the transcript, what it is a row of, and where it came from:
     * which entry, how far into that entry's own text, and which it is of the
     * rows that came from there, since a table's row can be several (#527).
     * Rows are made afresh at every width, and a table laid out afresh with
     * them, and the text an entry has is not, so that is what a reader's
     * place is kept as.
     */
    struct line {
        markup::styled what;
        kind k = kind::note;
        std::size_t entry = 0;
        std::size_t at = 0;
        std::size_t nth = 0;
    };

    /**
     * What the top line says when the view starts at `first` (#527): the
     * prompt that what is there answers, so that somebody reading back can
     * see what was asked, and at the end the one being worked on. Above the
     * first there is none, and it says nothing. `--task` is a title, and stays.
     */
    std::string over(const transcript& t, const state& s, const std::vector<line>& ls,
                     std::size_t first) const;

    /**
     * The row at the top of the view (#512): the last screen's worth, or
     * wherever a reader who has scrolled back is reading. Scrolled as far as
     * the end, or with the end in view after a resize, is not scrolled back.
     */
    std::size_t first_row(const std::vector<line>& ls);

    /**
     * The transcript as screen lines, wrapped to the current width.
     *
     * A model's reply has its Markdown read (#507), here and not when it
     * arrives: the entry keeps the text as it came, because that is what goes
     * back to the model and what the edits are parsed from. Everything else
     * is as it was written, a prompt with stars in it included.
     */
    std::vector<line> lines(const transcript& t) const;

    /**
     * Draw one of them. The tag is there as well as the colour, so that a
     * terminal with none, or a reader who cannot tell two apart, is not
     * missing anything.
     */
    void show(int row, const line& l) const;

    /**
     * Break text to the current width: between words where one ends in time,
     * and always on a character boundary.
     *
     * Counted with head() rather than `std::string::size`, because a wrap
     * that counts bytes cuts a multi-byte character in half and curses then
     * draws the halves as two cells of nothing.
     *
     * `lead` is how much of the text is its tag. A break needs a word before
     * it, and neither the tag nor a line's indentation is one: breaking there
     * would leave `--` or nothing at all on a row of its own.
     */
    std::vector<line> wrap(const markup::styled& all, std::size_t lead) const;

    /** A row of the prompt, as where it starts and ends in it. */
    struct prompt_row {
        std::size_t from;
        std::size_t to;
    };

    /** How many characters of the prompt a row holds: less the `> `, and a
     *  column for the caret to be past the last of them in. */
    std::size_t prompt_width() const { return std::size_t(m_cols > 3 ? m_cols - 3 : 1); }

    /**
     * The prompt as rows (#516), broken between words where it can be.
     *
     * Nothing is dropped at a break, as it is in the transcript, because this
     * is being typed and the caret has to have somewhere to be. The spaces
     * stay at the end of the row they follow, past its edge if need be.
     */
    std::vector<prompt_row> rows_of(const std::string& prompt) const;

    /** Which of them the caret is on: at a break it is on the later. */
    static std::size_t row_at(const std::vector<prompt_row>& rows, std::size_t caret);

    /** The caret's column in its row, in characters rather than bytes. */
    std::size_t column_at(const std::string& prompt, const prompt_row& row,
                          std::size_t caret) const;

    /**
     * Draws a write question where the prompt goes; returns the caret column.
     *
     * The keys are on the line because a dialog that has to be learned is a
     * dialog that gets answered wrongly, and because `[y]` is what the pty
     * test looks for -- a question is recognised by its keys, not its wording.
     */
    int show_question(const std::string& q, int row, int rows);

    /**
     * Draws the prompt, and puts the row and column the caret belongs at in
     * `y` and `x`.
     */
    void show_prompt(const std::string& prompt, std::size_t caret,
                     int row, int height, int& y, int& x);

    void status(const state& s);

    int m_rows = 0;
    int m_cols = 0;
    bool m_colour = false;
    bool m_mouse = false;

    // Whether there is an orange, and the characters boxes are drawn with.
    bool m_orange = false;
    bool m_boxes = false;

    // How long a key is waited for, in milliseconds; screen.cc says why.
    static const int PULSE = 50;

    // How many rows of transcript the last draw had room for.
    std::size_t m_view = 1;

    // Whether somebody has scrolled back, and then where they are reading:
    // see `line`. What arrives meanwhile goes on below and does not move it.
    bool m_back = false;
    std::size_t m_entry = 0;
    std::size_t m_at = 0;
    std::size_t m_nth = 0;

    // The question last drawn, to tell a new one.
    std::string m_question;
};

}
}
}

#endif // JLIB_APPS_HARNESS_SCREEN_HH
