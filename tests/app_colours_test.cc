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

// What juanaco is drawn in (#531): that all of it can be read, that no two things
// which have to be told apart are alike, and what a config may say.

#include <jlib/apps/harness/colours.hh>

#include <algorithm>
#include <array>
#include <cmath>
#include <iostream>
#include <string>
#include <vector>

namespace colours = jlib::apps::colours;

using colours::part;

static int failures = 0;

static void ok(const std::string& what, bool good, const std::string& detail = "") {
    if(good) { std::cout << "  ok   " << what << "\n"; return; }

    ++failures;
    std::cerr << "  FAIL " << what << ": " << detail << "\n";
}

/** How much light there is in it, as the web's guidelines reckon it. */
static double light_of(const std::array<int, 3>& c) {
    double v[3];

    for(std::size_t i = 0; i < 3; i++) {
        const double x = c[i] / 255.0;

        v[i] = x <= 0.03928 ? x / 12.92 : std::pow((x + 0.055) / 1.055, 2.4);
    }

    return 0.2126 * v[0] + 0.7152 * v[1] + 0.0722 * v[2];
}

/** 1 for the same, 21 for black on white. */
static double contrast(const std::array<int, 3>& a, const std::array<int, 3>& b) {
    const double x = light_of(a), y = light_of(b);

    return (std::max(x, y) + 0.05) / (std::min(x, y) + 0.05);
}

static const colours::ink& of(const colours::palette& p, part w) { return p[std::size_t(w)]; }

static std::vector<colours::choice> each() {
    std::vector<colours::choice> all;

    for(const std::string& s : colours::sets()) for(const bool light : { false, true }) { colours::choice c; c.set = s; c.light = light; all.push_back(c); }

    return all;
}

static void can_be_read() {
    std::cout << "every set, on what it is for:\n";

    const std::array<int, 3> BLACK{ { 0, 0, 0 } }, GREY{ { 30, 30, 30 } }, WHITE{ { 255, 255, 255 } }, CREAM{ { 253, 246, 227 } };

    for(const colours::choice& c : each()) {
        // What is a theme's to change is not ours to measure.
        const bool ours = c.set != "classic" || c.light;
        const colours::palette p = colours::on(c, 256);

        std::string bad;

        for(std::size_t i = 0; ours && i < 8; i++)
            for(const std::array<int, 3>& behind : c.light ? std::vector<std::array<int, 3> >{ WHITE, CREAM } : std::vector<std::array<int, 3> >{ BLACK, GREY })
                if(contrast(colours::rgb(p[i].fg), behind) < 4.5) bad += std::string(" ") + colours::name_of(part(i)) + " " + colours::spell(p[i]);

        ok(colours::spell(c) + " can be read", bad.empty(), bad);

        bad.clear();

        for(const int have : { 256, 16, 8 }) {
            const colours::palette q = colours::on(c, have);

            for(const colours::ink& k : q) if(k.fg >= have || k.bg >= have || k.fg < -1) bad += " " + std::to_string(have) + ": " + colours::spell(k);

            const int a = of(q, part::asks).bg, e = of(q, part::edits).bg, u = of(q, part::automatic).bg;

            if(a == e || e == u || a == u || a < 0 || e < 0 || u < 0) bad += " " + std::to_string(have) + ": two modes are alike";
            if(a % 8 == 1 || e % 8 == 1 || u % 8 == 1) { if(have <= 16 || a < 16) bad += " " + std::to_string(have) + ": a mode is red"; }

            // With eight there are no shades, and what matters is in bold.
            if(have > 8 && (of(q, part::note) == of(q, part::prompt) || of(q, part::note) == of(q, part::question) || of(q, part::note) == of(q, part::edit)))
                bad += " " + std::to_string(have) + ": a note is as what matters";

            // Nothing that is lost on what is behind it.
            if(ours) for(std::size_t i = 0; i < 8; i++) if(q[i].fg >= 0 && (c.light ? q[i].fg == 7 || q[i].fg == 15 || q[i].fg == 11 || q[i].fg == 3 : q[i].fg == 0 || q[i].fg == 16))
                bad += " " + std::to_string(have) + ": " + colours::name_of(part(i)) + " is lost";
        }

        for(const int have : { 256, 16, 8 }) if(of(colours::on(c, have), part::code) == colours::ink() || (have > 8 && of(colours::on(c, have), part::code) == of(colours::on(c, have), part::tool)))
            bad += " " + std::to_string(have) + ": code is as the rest";

        ok("  and the modes are told apart, and it fits a terminal with fewer", bad.empty(), bad);
    }
}

static void as_it_was() {
    std::cout << "\nclassic is what there was:\n";

    const auto is = [](int have) {
        std::string all;

        colours::choice c;
        c.set = "classic";

        for(const colours::ink& k : colours::on(c, have)) all += colours::spell(k) + "; ";

        return all;
    };

    ok("with 256", is(256) == "bright-red; 208; bright-yellow; bright-magenta; bright-green; bright-green; 245; bright-yellow; "
                              "16 on bright-green; 16 on bright-yellow; 16 on bright-magenta; ", is(256));
    ok("with 16", is(16) == "bright-red; default; bright-yellow; bright-magenta; bright-green; bright-green; bright-black; bright-yellow; "
                            "black on bright-green; black on bright-yellow; black on bright-magenta; ", is(16));
    ok("with 8", is(8) == "red; default; cyan; magenta; green; green; yellow; yellow; black on green; black on yellow; black on magenta; ", is(8));
}

static void what_may_be_said() {
    std::cout << "\nwhat a config may say:\n";

    const auto set = [](const std::string& text) { colours::choice c; const std::string why = colours::choose(text, c); return why.empty() ? colours::spell(c) : "no"; };

    for(const auto& [said, is] : std::vector<std::pair<std::string, std::string> >{
            { "warm", "warm dark" }, { "light", "pro light" }, { "dark", "pro dark" }, { "classic", "classic dark" }, { "cool light", "cool light" }, { "light pro", "pro light" }, { " pro  dark ", "pro dark" },
            { "", "no" }, { "hot", "no" }, { "warm cool", "no" }, { "warm light dark", "no" }, { "warm light x", "no" } })
        ok("colors = " + said, set(said) == is, set(said));

    const auto one = [](const std::string& which, const std::string& text) {
        colours::choice c;
        const std::string why = colours::choose(which, text, c);

        return why.empty() ? c.own.empty() ? std::string("none") : colours::spell(c.own.begin()->second) : "no: " + why;
    };

    for(const auto& [said, is] : std::vector<std::pair<std::string, std::string> >{
            { "208", "208" }, { "0", "black" }, { "255", "255" }, { "bright-red", "bright-red" }, { "red", "red" }, { "grey", "245" }, { "orange", "208" }, { "default", "default" },
            { "black on 208", "black on 208" }, { "default on blue", "default on blue" }, { "preset", "none" } })
        ok("color-heading = " + said, one("heading", said) == is, one("heading", said));

    for(const std::string bad : { "", "256", "-1", "1e1", "0208", "reddish", "bright", "bright-", "bright-208", "red on", "on red", "red on blue on green", "red blue green", "#ff8700" })
        ok("color-heading = " + bad + " is refused", one("heading", bad).find("no: is a colour such as") == 0, one("heading", bad));

    ok("and what has none", one("headings", "red").find("no: is for none of prompt, heading,") == 0, one("headings", "red"));
    ok("one colour for a mode is the block's", one("mode-auto", "208") == "16 on 208" && one("mode-auto", "white on red") == "white on red" && one("mode-auto", "default") == "default",
       one("mode-auto", "208"));

    ok("and with nothing said it is pro, for a dark background", colours::spell(colours::choice()) == "pro dark", colours::spell(colours::choice()));

    colours::choice c;
    colours::choose("heading", "99", c);
    colours::choose("warm", c);

    ok("what is chosen by itself stays over a set", of(colours::on(c, 256), part::heading).fg == 99 && of(colours::on(c, 256), part::code).fg == 221);

    colours::choose("heading", "preset", c);
    ok("  until it is given back", of(colours::on(c, 256), part::heading).fg == 208);

    colours::choose("code", "220", c);
    ok("one that a terminal does not have is the nearest", of(colours::on(c, 16), part::code).fg == 11 && of(colours::on(c, 8), part::code).fg == 3,
       colours::spell(of(colours::on(c, 16), part::code)) + " " + colours::spell(of(colours::on(c, 8), part::code)));

    for(const bool light : { false, true }) {
        colours::choice pro;
        pro.light = light;

        ok("a grey heading has a line under it where there are no shades" + std::string(light ? ", on white too" : ""),
           of(colours::on(pro, 16), part::heading) == colours::ink() && of(colours::on(pro, 8), part::heading) == colours::ink() && of(colours::on(pro, 256), part::heading).fg > 15);
    }

    c.light = true;
    ok("  that can be read there", of(colours::on(c, 16), part::code).fg != 11 && of(colours::on(c, 16), part::code).fg != 3, colours::spell(of(colours::on(c, 16), part::code)));
}

int main() {
    can_be_read();
    as_it_was();
    what_may_be_said();

    std::cout << "\n" << (failures ? "FAILED" : "PASSED") << ": " << failures << " failure(s)\n";

    return failures ? 1 : 0;
}
