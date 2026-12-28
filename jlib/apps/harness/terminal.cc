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

#include <jlib/apps/harness/terminal.hh>

#include <clocale>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>

// **Last, and that is not tidiness.** <ncurses.h> defines `timeout`, `erase`,
// `move`, `refresh` and a dozen more as macros, so a jlib header included
// after it gets its own identifiers rewritten.
#include <ncurses.h>

#include <dlfcn.h>
#include <langinfo.h>
#include <termios.h>
#include <unistd.h>

namespace jlib {
namespace apps {

namespace {

// How a terminal says where a paste begins and ends, once it was asked to. Past
// KEY_MAX, as WHEEL is.
const int PASTE_BEGINS = 0x1006, PASTE_ENDS = 0x1007;

// Enter with a key held, from a terminal that says so.
const int HELD_ENTER = 0x1008;

/**
 * Whether Shift is held, where that cannot be read (#571): Apple's Terminal
 * sends the same for Enter with it and without. macOS tells any program which
 * keys are, so it is asked when an Enter comes.
 *
 * Looked up when it is first wanted, which most who run this never do, and not
 * linked: it is a large library for one question. Nowhere but in that terminal,
 * and not over ssh, where the keyboard is another machine's.
 */
bool shift_held() {
#if defined(__APPLE__)
    typedef std::uint64_t (*flags_state)(std::int32_t);

    static const flags_state ask = []() -> flags_state {
        const char* const program = std::getenv("TERM_PROGRAM");

        if(!program || std::strcmp(program, "Apple_Terminal") != 0 || std::getenv("SSH_CONNECTION")) return 0;

        void* const lib = ::dlopen("/System/Library/Frameworks/CoreGraphics.framework/CoreGraphics", RTLD_LAZY);

        return lib ? reinterpret_cast<flags_state>(::dlsym(lib, "CGEventSourceFlagsState")) : 0;
    }();

    // Of the session's keyboards, all of them; and kCGEventFlagMaskShift.
    return ask && (ask(0) & 0x20000);
#else
    return false;
#endif
}

}

terminal::terminal(bool mouse, bool clicks, bool text)
    : m_mouse(mouse), m_clicks(clicks), m_text(text)
{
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

    // def_prog_mode() so that curses knows that these were meant; endwin()
    // puts back what was there before either.
    struct termios tty;

    if(::tcgetattr(STDIN_FILENO, &tty) == 0) {
        // **Ctrl-C throws away no key that has not been read yet.** curses
        // looks whether there is one and then reads it, and if it is thrown
        // away between the two it waits for another, for as long as that
        // takes: the program was told to leave and did not. 2 times in 300,
        // with two keys right before the Ctrl-C.
        tty.c_lflag |= NOFLSH;

#ifdef VDSUSP
        // On macOS Ctrl-Y stops the program, as Ctrl-Z does but later, and
        // cbreak() leaves that alone.
        tty.c_cc[VDSUSP] = _POSIX_VDISABLE;
#endif

        if(::tcsetattr(STDIN_FILENO, TCSANOW, &tty) == 0) def_prog_mode();
    }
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

    modes();
}

/** What curses does not ask the terminal for, or not so that it can be done again. */
void terminal::modes() {
    // Asked for by hand rather than through mousemask(), whose older
    // version, which macOS has, knows no button for the wheel turning
    // down. 1000 is presses, which a wheel's turn is reported as, and
    // 1006 is the form of report whose numbers are written out.
    if(m_text) {
        define_key("\033[200~", PASTE_BEGINS);
        define_key("\033[201~", PASTE_ENDS);

        // Shift-Enter in two spellings, and Option-Enter.
        for(const char* k : { "\033[13;2u", "\033[27;2;13~", "\033\r" }) define_key(k, HELD_ENTER);

        putp("\033[?2004h");
        fflush(stdout);
    }

    if(m_mouse) {
        define_key("\033[<", WHEEL);
        putp("\033[?1000h\033[?1006h");
        fflush(stdout);
    }
}

void terminal::paste() {
    m_pasted.clear();

    // It comes all at once, however long it is. Longer than it could need, for
    // a terminal that never says where it ends.
    timeout(500);

    bool after_return = false;

    for(int c = getch(); c != PASTE_ENDS && c != ERR; c = getch()) {
        const bool feed = c == '\n' && after_return;

        after_return = c == '\r';

        // `\r` is what a terminal makes of a line break, and `\r\n` one of two.
        if(feed) continue;

        // And with an Escape before it, which in here is no key.
        if(c == '\r' || c == '\n' || c == HELD_ENTER) m_pasted += '\n';

        // A tab moves the cursor by as much as it likes, and the prompt is
        // drawn by counting.
        else if(c == '\t') m_pasted += "    ";
        else if(c >= ' ' && c < 256 && c != 0x7f) m_pasted += char(c);
    }
}

void terminal::leave() {
    if(m_text) {
        putp("\033[?2004l");
        fflush(stdout);
    }

    if(m_mouse) {
        putp("\033[?1006l\033[?1000l");
        fflush(stdout);
    }

    endwin();
}

void terminal::aside(const std::function<void()>& meanwhile) {
    leave();
    meanwhile();

    // What was typed there and not read was for there.
    ::tcflush(STDIN_FILENO, TCIFLUSH);

    // Which is how curses is told to have it back.
    clearok(stdscr, TRUE);
    refresh();
    modes();
}

int terminal::raw(int wait) {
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

    // The left button, with no key held.
    if(button == 0 && m_clicks) {
        const char* at = std::strchr(report.c_str(), ';');

        m_click_col = at ? std::atoi(at + 1) - 1 : -1;
        at = at ? std::strchr(at + 1, ';') : 0;
        m_click_row = at ? std::atoi(at + 1) - 1 : -1;

        return CLICK;
    }

    // 64 is a wheel's, and the two lowest bits which way: 2 and 3 are
    // sideways. The rest are the keys held with it.
    if(!(button & 64) || (button & 2)) return ERR;

    return button & 1 ? WHEEL_DOWN : WHEEL_UP;
}

int terminal::key(int wait) {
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
    case KEY_ENTER:
    case '\r':          return m_text && shift_held() ? int(NEW_LINE) : c == '\r' ? c : int(ENTER);
    case HELD_ENTER:    return NEW_LINE;
    case KEY_BTAB:      return BACK_TAB;
    case PASTE_BEGINS:  paste(); return PASTE;
    case PASTE_ENDS:    return NONE;
    }

    return c;
}

void terminal::flush() { flushinp(); }

int terminal::turned(int c) {
    int rows = 0;

    while(c == WHEEL_UP || c == WHEEL_DOWN) {
        rows += c == WHEEL_DOWN ? 1 : -1;
        c = raw(0);
    }

    if(c != ERR) ungetch(c);

    return rows;
}

}
}
