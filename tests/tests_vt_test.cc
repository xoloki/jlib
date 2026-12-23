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

// The screen model the pty tests read through, tested on its own (#485).
//
// Every assertion about what juanaco shows goes through tests/vt.hh, so a
// sequence it models wrongly makes those assertions wrong in either direction.
// It discarded scroll regions, and a live run's transcript was reported as a
// juanaco redraw bug that no real terminal showed. These feed it the exact
// bytes for each sequence it models and check the screen a terminal would
// have. What a green run does not establish: that ncurses sends only these --
// a sequence nobody has listed is still discarded, and will be found the way
// this one was.

#include "vt.hh"

#include <iostream>
#include <string>

namespace tests = jlib::tests;

static int failures = 0;

static void ok(const std::string& what, bool good, const std::string& detail = "") {
    if(!good) ++failures;
    std::cout << (good ? "  ok   " : "  FAIL ") << what;
    if(!detail.empty() && !good) std::cout << ":\n" << detail;
    std::cout << "\n";
}

static const std::string ESC = "\x1b";

/** Rows 0..4 of a 6x10 screen holding A..E, cursor left on row 0. */
static tests::vt five() {
    tests::vt v(6, 10);

    v.feed(ESC + "[1;1HA" + ESC + "[2;1HB" + ESC + "[3;1HC" + ESC + "[4;1HD" +
           ESC + "[5;1HE");

    return v;
}

static std::string rows(const tests::vt& v) {
    std::string out;

    for(int r = 0; r < 6; r++) out += (v.row(r).empty() ? std::string(".") : v.row(r)) + (r < 5 ? " " : "");

    return out;
}

int main() {
    std::cout << "scrolling inside a region:\n";

    {
        // **The sequence ncurses sends for a transcript** (#485): a region
        // over rows 2-4, then scroll it up one. Rows outside it do not move.
        tests::vt v = five();

        v.feed(ESC + "[2;4r" + ESC + "[S");

        ok("SU moves the region's rows up and blanks its bottom",
           rows(v) == "A C D . E .", rows(v));
    }

    {
        tests::vt v = five();

        v.feed(ESC + "[2;4r" + ESC + "[T");

        ok("SD moves them down and blanks its top", rows(v) == "A . B C E .",
           rows(v));
    }

    {
        // A line feed on the region's last row scrolls the region, and only
        // the region: B C D become C D and a blank row, which the X lands on.
        tests::vt v = five();

        v.feed(ESC + "[2;4r" + ESC + "[4;1H\nX");

        ok("LF at the bottom margin scrolls the region",
           rows(v) == "A C D X E .", rows(v));
    }

    {
        tests::vt v = five();

        v.feed(ESC + "[2;4r" + ESC + "[4;1H" + ESC + "D");

        ok("and so does IND", rows(v) == "A C D . E .", rows(v));
    }

    {
        tests::vt v = five();

        v.feed(ESC + "[2;4r" + ESC + "[2;1H" + ESC + "M");

        ok("RI at the top margin scrolls it the other way",
           rows(v) == "A . B C E .", rows(v));
    }

    {
        tests::vt v = five();

        v.feed(ESC + "[2;4r" + ESC + "[3;1H" + ESC + "[L");

        ok("IL inserts at the cursor's row, inside the region",
           rows(v) == "A B . C E .", rows(v));

        tests::vt w = five();

        w.feed(ESC + "[2;4r" + ESC + "[2;1H" + ESC + "[M");

        ok("and DL deletes there", rows(w) == "A C D . E .", rows(w));
    }

    {
        // Without a region, the whole screen is the region: what the model
        // did before is still what an unscrolled LF does.
        tests::vt v = five();

        v.feed(ESC + "[6;1H\nZ");

        ok("with no region set, LF on the last row scrolls the screen",
           rows(v) == "B C D E . Z", rows(v));
    }

    {
        tests::vt v = five();

        v.feed(ESC + "[2;4r");

        ok("setting a region homes the cursor",
           v.cursor_row() == 0 && v.cursor_col() == 0);
    }

    std::cout << "\nsaving the cursor and going back to it (#514):\n";

    {
        tests::vt v = five();

        // As ncurses scrolls the rows from two to five, from the last of them.
        v.feed(ESC + "[5;1H" + ESC + "7" + ESC + "[2;5r" + ESC + "8\r\n" + ESC + "[1;6r");

        ok("round setting a region, so that a LF is on its last row and scrolls it",
           rows(v) == "A C D E . .", rows(v));
    }

    {
        tests::vt v(2, 20);

        v.feed("ab" + ESC + "[1m" + ESC + "7" + ESC + "[m" + ESC + "[2;9Hx" + ESC + "8cd");

        ok("  to the column, and in the style it was saved in",
           v.row(0) == "abcd" && v.style("cd") == "bold", v.row(0) + " " + v.style("cd"));
    }

    std::cout << "\nerasing the display, by its parameter:\n";

    {
        tests::vt v = five();

        v.feed(ESC + "[3;1H" + ESC + "[J");

        ok("ED 0 erases from the cursor down", rows(v) == "A B . . . .", rows(v));
    }

    {
        tests::vt v = five();

        v.feed(ESC + "[3;1H" + ESC + "[1J");

        ok("ED 1 erases up to and including the cursor",
           rows(v) == ". . . D E .", rows(v));
    }

    {
        tests::vt v = five();

        v.feed(ESC + "[2J");

        ok("ED 2 erases all of it", rows(v) == ". . . . . .", rows(v));
    }

    std::cout << "\nrepeating a character, which only some terminals offer (#502):\n";

    {
        tests::vt v(2, 10);

        v.feed("ab" + ESC + "[3bc");

        ok("REP writes that many more, and the cursor follows",
           v.row(0) == "abbbbc", "[" + v.row(0) + "]");

        // ncurses puts the attributes on before the character and moves the
        // cursor after the run, so neither is what is repeated.
        v.feed(ESC + "[2;1H" + ESC + "[7mx" + ESC + "[2b" + ESC + "[mz");

        ok("  of the character, not of what came round it",
           v.row(1) == "xxxz", "[" + v.row(1) + "]");
    }

    {
        tests::vt v(2, 10);

        v.feed("k" + ESC + "[9b");

        ok("  and a run can fill the row", v.row(0) == "kkkkkkkkkk" && v.row(1).empty(),
           "[" + v.row(0) + "]");
    }

    std::cout << "\nbold and colour, cell by cell (#507):\n";

    {
        tests::vt v(4, 20);

        v.feed("aa" + ESC + "[1mbb" + ESC + "[36mcc" + ESC + "[mdd" + ESC + "[32mee" +
               ESC + "[39mff" + ESC + "[1;33mgg" + ESC + "[22mhh");

        ok("each text has the style it was written in",
           v.style("aa") == "plain" && v.style("bb") == "bold" &&
               v.style("cc") == "bold 36" && v.style("dd") == "plain" &&
               v.style("ee") == "32" && v.style("ff") == "plain" &&
               v.style("gg") == "bold 33" && v.style("hh") == "33");

        ok("  text in two of them is mixed, and text not there is absent",
           v.style("ab") == "mixed" && v.style("zz") == "absent");

        v.feed(ESC + "[m" + ESC + "[4;1H\n");

        ok("  it scrolls with the text",
           v.find("aa") == -1 && v.row(0).empty());

        v.feed(ESC + "[2;1H" + ESC + "[1mup" + ESC + "[4;1H\n");

        ok("  to the row the text goes to", v.find("up") == 0 && v.style("up") == "bold");

        v.feed(ESC + "[1;1H" + ESC + "[mup");

        ok("  and writing over it replaces it", v.style("up") == "plain");

        v.feed(ESC + "[3;1H" + ESC + "[38;5;1mred" + ESC + "[m");

        ok("  and a 256-colour number is a colour, and not taken for bold",
           v.style("red") == "38;5;1", v.style("red"));
    }

    std::cout << "\n" << (failures ? "FAILED" : "PASSED") << ": " << failures
              << " failure(s)\n";

    return failures ? 1 : 0;
}
