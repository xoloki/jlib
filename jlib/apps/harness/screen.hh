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
 * What juanaco draws. The keys, and taking the terminal and giving it back, are
 * terminal.hh's; curses is included by the two .cc files and by nothing else.
 */

#include <jlib/apps/harness/input.hh>
#include <jlib/apps/harness/markup.hh>
#include <jlib/apps/harness/model.hh>
#include <jlib/apps/harness/terminal.hh>

#include <cstddef>
#include <string>
#include <vector>

namespace jlib {
namespace apps {
namespace juanaco {

/**
 * The terminal, and everything drawn on it.
 *
 * Called `ui` and not `screen` because ncurses declares `struct screen` in the
 * global namespace, and screen.cc has both in front of it. jalpaca gets away
 * with the name by being at file scope, where its class hides the struct.
 */
class ui : public terminal {
public:
    /** A pair for each thing that has a colour, in the order that
     *  colours::part has them in, and one more. */
    enum tone { plain = 0, you_tone, title_tone, code_tone, tool_tone, build_tone, edit_tone, note_tone, ask_tone,
                asks_tone, edits_tone, auto_tone, bypass_tone };

    static tone tone_of(colours::part p) { return tone(int(p) + 1); }

    /**
     * @param chosen what to draw in
     * @param colour whether to use any, where the terminal has it
     * @param mouse  whether to ask for the wheel; see terminal::key()
     */
    ui(const colours::choice& chosen, bool colour, bool mouse);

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
    /** Take these colours from here on (#531), for what is on the screen too. */
    void paint(const colours::choice& c);

    /** Whether a thing is in bold where it is, and so in a sample of it. */
    static bool is_bold(colours::part p) {
        using colours::part;

        return p != part::code && p != part::tool && p != part::build && p != part::note;
    }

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
        colours::part as = colours::part::note;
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
    int show_question(const std::string& q, bool lasting, int row, int rows);

    /** The rows a question takes, with the keys that answer it on the last:
     *  one if it fits, and otherwise wrapped over as many as five (#519). */
    std::vector<std::string> question_rows(const std::string& q, bool lasting) const;

    /** What was sent and waits (#679), the newest last: a row each, and three of
     *  them or `most`. */
    std::vector<std::string> waiting_rows(const std::vector<std::string>& lines, int most) const;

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

    // Whether a heading has a colour of its own.
    bool m_title = false;

    // What it is drawn in.
    colours::choice m_chosen;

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
