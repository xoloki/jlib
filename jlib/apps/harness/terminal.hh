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

#ifndef JLIB_APPS_HARNESS_TERMINAL_HH
#define JLIB_APPS_HARNESS_TERMINAL_HH

#include <functional>
#include <string>

namespace jlib {
namespace apps {

/**
 * The terminal, taken and given back, and the keys that come from it. juanaco
 * draws on one and so does jynx.
 *
 * `endwin()` runs from the destructor so a throw on the way out of main still
 * puts the terminal back -- jalpaca's rule, and the reason it uses curses at
 * all rather than forty lines of tcsetattr.
 */
class terminal {
public:
    /**
     * What key() gives for a key that is not a character. Names of our own,
     * so that this is the only place that knows curses': it defines `move`,
     * `erase` and a dozen more as macros, and a header of ours included after
     * it gets its own identifiers rewritten.
     */
    enum named {
        NONE = -1,   ///< none came in time
        RESIZE = 0x1010, PAGE_BACK, PAGE_ON, END, HOME, UP, DOWN, LEFT, RIGHT,
        DELETE, BACKSPACE, ENTER, BACK_TAB,
        CLICK,       ///< of the left button; see clicked_row()
        PASTE,       ///< of any length; see pasted()
        NEW_LINE     ///< Enter, with Shift held or Option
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
     * @param mouse  whether to ask for the wheel; see key()
     * @param clicks whether a click is a key as well, CLICK
     * @param text   whether what is typed may have several lines. A paste is
     *               then one key, PASTE, and not each of the keys that are in
     *               it, where a line break is the same as Enter; and Enter with
     *               Shift held is NEW_LINE
     */
    explicit terminal(bool mouse, bool clicks = false, bool text = false);

    terminal(const terminal&) = delete;
    terminal& operator=(const terminal&) = delete;

    virtual ~terminal() { leave(); }

    /** Give the terminal back, as it was. */
    void leave();

    /**
     * Let another program have it for a while, and take it again after. The
     * window may be of another size by then, so what draws is to ask and to
     * draw all of it.
     */
    void aside(const std::function<void()>& meanwhile);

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
     * A click is reported too. Unless it was asked for it is read and
     * dropped, or its numbers would be typed into the prompt.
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

    /** Where the last CLICK was, from 0. */
    int clicked_row() const { return m_click_row; }
    int clicked_column() const { return m_click_col; }

    /** What the last PASTE was: text and line breaks, whatever else was in it. */
    const std::string& pasted() const { return m_pasted; }

protected:
    // Whether the locale has the characters boxes are drawn with.
    bool m_boxes = false;

private:
    /** The next key as curses has it, and the wheel; key() without the names. */
    int raw(int wait);

    void modes();

    /** Read up to where a paste ends. */
    void paste();

    // How long a key is waited for, in milliseconds; terminal.cc says why.
    static const int PULSE = 50;

    bool m_mouse = false;
    bool m_clicks = false;
    bool m_text = false;
    std::string m_pasted;
    int m_click_row = -1;
    int m_click_col = -1;
};

}
}

#endif // JLIB_APPS_HARNESS_TERMINAL_HH
