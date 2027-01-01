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

#include <jlib/apps/harness/colours.hh>

#include <algorithm>
#include <cctype>
#include <sstream>

namespace jlib {
namespace apps {
namespace colours {

namespace {

const char* const NAMES[PARTS] = { "prompt", "heading", "code", "tool", "build", "edit", "note", "question",
                                   "mode-ask", "mode-edits", "mode-auto" };

const char* const HUES[] = { "black", "red", "green", "yellow", "blue", "magenta", "cyan", "white" };

// Black of the 256, since bold makes grey of the palette's in some terminals.
const int BLACK = 16;

/** A set as it is for 256 colours: the eight that are text, and what is behind
 *  the three modes, which are in black. */
struct set {
    const char* name;
    bool light;
    int text[8];
    int modes[3];
};

// **Chosen by what can be read**: each at 4.5 to 1 or more, on black and on a
// dark grey, or on white and on cream. app_colours_test holds them to it. No
// mode is red, which is BYPASS.
//
//                        prompt heading code tool build edit note question
const set SETS[] = {
    { "classic", true,  { 160,   94,     58,  127, 22,   22,  242, 25 },  { 10, 11, 13 } },

    // Red to yellow.
    { "warm",    false, { 203,   208,    221, 173, 180,  214, 138, 227 }, { 180, 220, 208 } },
    { "warm",    true,  { 160,   94,     58,  95,  58,   125, 242, 88 },  { 180, 220, 208 } },

    // Violet to green.
    { "cool",    false, { 141,   39,     86,  111, 115,  84,  103, 159 }, { 78, 45, 141 } },
    { "cool",    true,  { 92,    25,     23,  62,  22,   22,  60,  18 },  { 78, 45, 141 } },

    // Greys, and a colour for what has happened to a file, what waits for an
    // answer, and what is done without one.
    { "pro",     false, { 255,   252,    73,  249, 249,  114, 245, 214 }, { 250, 221, 208 } },
    { "pro",     true,  { 232,   235,    24,  239, 239,  22,  242, 94 },  { 250, 221, 208 } },
};

/** What juanaco was drawn in before there was a choice. The terminal's own palette, in the
 *  bright half of it where there is one, so that a theme decides (#517). */
palette classic(int colours) {
    const int bright = colours >= 16 ? 8 : 0;
    const int black = colours >= 256 ? BLACK : 0;

    palette p;

    const auto text = [&](part which, int fg) { p[std::size_t(which)].fg = fg; };
    const auto block = [&](part which, int bg) { p[std::size_t(which)] = { black, bg }; };

    text(part::prompt, 1 + bright);
    text(part::tool, 5 + bright);
    text(part::build, 2 + bright);
    text(part::edit, 2 + bright);

    // Yellow only where it is the bright one: with eight colours it is what
    // notes are.
    text(part::code, bright ? 11 : 6);
    text(part::question, 3 + bright);

    // Orange is only among the 256. Without, a heading has a line under it.
    if(colours >= 256) text(part::heading, 208);

    // Notes are most of the screen and say the least, so grey: one that reads on
    // black and on white, or the palette's own, or yellow where there is none.
    text(part::note, colours >= 256 ? 245 : bright ? 8 : 3);

    block(part::asks, 2 + bright);
    block(part::edits, 3 + bright);
    block(part::automatic, 5 + bright);

    return p;
}

bool is_grey(int c) {
    const std::array<int, 3> is = rgb(c);
    const auto ends = std::minmax_element(is.begin(), is.end());

    return *ends.second - *ends.first <= 40;
}

/** The nearest of the first `colours`, a grey for a grey and a colour for a
 *  colour; of text, one that is not lost on what is behind it. */
int nearest(int c, int colours, bool text, bool light) {
    if(c < colours) return c;

    const std::array<int, 3> want = rgb(c);
    const bool grey = is_grey(c);

    int best = -1;
    long least = 0;

    for(int i = 0; i < colours && i < 16; i++) {
        if(text && (light ? i == 3 || i == 7 || i == 10 || i == 11 || i >= 14 : i == 0 || i == 4)) continue;
        if(grey != (i == 0 || i == 7 || i == 8 || i == 15)) continue;

        const std::array<int, 3> is = rgb(i);

        long far = 0;

        for(std::size_t k = 0; k < 3; k++) far += long(is[k] - want[k]) * (is[k] - want[k]);

        if(best < 0 || far < least) { best = i; least = far; }
    }

    return best;
}

/** A name or a number; -2 if it is neither. */
int one(const std::string& text) {
    if(text == "default") return -1;
    if(text == "grey" || text == "gray") return 245;
    if(text == "orange") return 208;

    const bool bright = text.compare(0, 7, "bright-") == 0;

    for(int i = 0; i < 8; i++)
        if(text.compare(bright ? 7 : 0, std::string::npos, HUES[i]) == 0) return i + (bright ? 8 : 0);

    if(text.empty() || text.size() > 3) return -2;

    int n = 0;

    for(const unsigned char c : text) {
        if(!std::isdigit(c)) return -2;

        n = 10 * n + (c - '0');
    }

    return n < 256 ? n : -2;
}

std::string spell_one(int c) {
    return c < 0 ? "default" : c < 16 ? std::string(c < 8 ? "" : "bright-") + HUES[c % 8] : std::to_string(c);
}

std::string listed(const std::vector<std::string>& all) {
    std::string s;

    for(std::size_t i = 0; i < all.size(); i++) s += (!i ? "" : i + 1 == all.size() ? " or " : ", ") + all[i];

    return s;
}

}

const char* name_of(part p) { return NAMES[std::size_t(p)]; }

std::vector<std::string> sets() { return { "pro", "warm", "cool", "classic" }; }

std::vector<std::string> parts() { return std::vector<std::string>(NAMES, NAMES + PARTS); }

std::string choose(const std::string& text, choice& c) {
    std::istringstream words(text);

    std::string set, ground;

    for(std::string w; words >> w; ) {
        bool is = false;

        for(const std::string& s : sets()) is = is || s == w;

        std::string& into = is ? set : ground;

        if((!is && w != "dark" && w != "light") || !into.empty())
            return "is " + listed(sets()) + ", and dark or light after it, not '" + text + "'";

        into = w;
    }

    if(set.empty() && ground.empty()) return "is " + listed(sets()) + ", and dark or light after it";

    c.set = set.empty() ? DEFAULT : set;
    c.light = ground == "light";

    return "";
}

std::string choose(const std::string& which, const std::string& text, choice& c) {
    for(std::size_t i = 0; i < PARTS; i++) {
        if(which != NAMES[i]) continue;

        std::istringstream in(text);
        std::vector<std::string> w;

        for(std::string s; in >> s; ) w.push_back(s);

        if(w.size() == 1 && w[0] == "preset") { c.own.erase(part(i)); return ""; }

        ink k;

        if(w.size() == 1 || (w.size() == 3 && w[1] == "on")) {
            k.fg = one(w[0]);

            if(w.size() == 3) k.bg = one(w[2]);

            // A mode is a block, so one colour is that of the block.
            if(w.size() == 1 && part(i) >= part::asks && k.fg >= 0) k = { BLACK, k.fg };

            if(k.fg > -2 && k.bg > -2) { c.own[part(i)] = k; return ""; }
        }

        return "is a colour such as red, bright-red, 208 or default, or two, as in black on 208; or preset, not '" + text + "'";
    }

    return "is for none of " + listed(parts());
}

std::string spell(const ink& i) { return spell_one(i.fg) + (i.bg < 0 ? "" : " on " + spell_one(i.bg)); }

std::string spell(const choice& c) { return c.set + (c.light ? " light" : " dark"); }

palette on(const choice& c, int colours) {
    palette p = classic(colours);

    for(const set& s : SETS) {
        if(c.set != s.name || c.light != s.light) continue;

        for(std::size_t i = 0; i < 8; i++) {
            // A grey one is as what is in bold, where there are no shades, so it
            // is left with none and has a line under it.
            if(part(i) == part::heading && colours < 256 && is_grey(s.text[i])) continue;

            p[i].fg = nearest(s.text[i], colours, true, c.light);
        }

        // With fewer colours the three would not be told apart, and classic's are.
        if(colours >= 256) for(std::size_t i = 0; i < 3; i++) p[8 + i].bg = s.modes[i];
    }

    for(const auto& o : c.own) {
        ink k = o.second;

        k.fg = nearest(k.fg, colours, k.bg < 0, c.light);
        k.bg = nearest(k.bg, colours, false, c.light);

        p[std::size_t(o.first)] = k;
    }

    return p;
}

std::array<int, 3> rgb(int c) {
    static const int FIRST[16][3] = { { 0, 0, 0 }, { 205, 0, 0 }, { 0, 205, 0 }, { 205, 205, 0 }, { 0, 0, 238 }, { 205, 0, 205 },
                                      { 0, 205, 205 }, { 229, 229, 229 }, { 127, 127, 127 }, { 255, 0, 0 }, { 0, 255, 0 }, { 255, 255, 0 },
                                      { 92, 92, 255 }, { 255, 0, 255 }, { 0, 255, 255 }, { 255, 255, 255 } };

    if(c < 0 || c > 255) return { { 0, 0, 0 } };
    if(c < 16) return { { FIRST[c][0], FIRST[c][1], FIRST[c][2] } };
    if(c >= 232) return { { 8 + 10 * (c - 232), 8 + 10 * (c - 232), 8 + 10 * (c - 232) } };

    const auto level = [](int n) { return n ? 55 + 40 * n : 0; };

    c -= 16;

    return { { level(c / 36), level(c / 6 % 6), level(c % 6) } };
}

}
}
}
