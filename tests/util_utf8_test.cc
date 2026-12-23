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

// Holding a character until it is whole.
//
// Not for the reason #185 gives.  ncurses accumulates an incomplete multibyte
// sequence across waddstr calls by itself, so a streamed emoji was always
// drawn as one cell -- measured, and written down in jlib/util/utf8.hh.  What
// it cannot do is finish a sequence that never completes: a reply cut short
// mid-character leaves ncurses holding bytes, and the newline jalpaca writes
// next comes out as a literal ^J, so the transcript loses the line break at
// exactly the point a reader needs it.
//
// Holding means ncurses is never given a partial sequence at all.  That half
// -- what reaches the screen -- needs a pty, a terminal emulator and a model,
// and is in the python harness.  This is the rule about where a character
// ends, which is arithmetic and wants no terminal.
//
// It is in jlib/util rather than beside jalpaca because the screen is not the
// only place a partial sequence is a problem: jserve sends one SSE event per
// token, so the same four bytes become four JSON texts that do not parse
// (#249).  A terminal reassembles adjacent bytes and a JSON parser does not,
// which is why one of those was invisible and the other is an exception in
// somebody's client.

#include <jlib/util/utf8.hh>

#include <iostream>
#include <string>
#include <vector>

using jlib::util::utf8_stream;

static int failures = 0;

static void ok(const std::string& what, bool good, const std::string& detail = "") {
    if(!good) ++failures;
    std::cout << (good ? "  ok   " : "  FAIL ") << what;
    if(!detail.empty()) std::cout << ": " << detail;
    std::cout << "\n";
}

/** A string as hex, so a failure says which bytes rather than drawing them. */
static std::string hex(const std::string& s) {
    static const char* d = "0123456789abcdef";

    std::string out;

    for(char ch : s) {
        const unsigned char c = static_cast<unsigned char>(ch);

        out += d[c >> 4];
        out += d[c & 0xF];
        out += ' ';
    }

    return out;
}

/** U+1F604, the character from the issue. */
static const std::string SMILE = "\xf0\x9f\x98\x84";

static void a_character_arriving_in_pieces() {
    std::cout << "\nthe four tokens TinyLlama encodes an emoji as:\n";

    utf8_stream s;

    // 29871[20] 243[f0] 162[9f] 155[98] 135[84] -- a space, then the four
    // bytes as four separate byte-fallback tokens.
    ok("the space goes straight through", s.feed(" ") == " ");

    ok("the lead byte draws nothing", s.feed("\xf0").empty());
    ok("  nor the first continuation", s.feed("\x9f").empty());
    ok("  nor the second", s.feed("\x98").empty());

    const std::string last = s.feed("\x84");

    ok("and the last one delivers the whole character", last == SMILE, hex(last));

    ok("  leaving nothing held", s.pending() == 0);
    ok("  and nothing to drop at the end", s.end() == 0);
}

static void a_character_arriving_whole() {
    std::cout << "\na vocabulary that has the character as one token:\n";

    // Gemma 2 has it as 239634[f09f9884], which is why #183's setlocale fix
    // looked like the whole story.
    utf8_stream s;

    ok("passes straight through", s.feed(SMILE) == SMILE);
    ok("  holding nothing", s.pending() == 0);

    ok("and so does a mixed piece",
       s.feed("hi " + SMILE + "!") == "hi " + SMILE + "!");
}

static void a_piece_that_ends_mid_character() {
    std::cout << "\na piece that ends half way through a character:\n";

    utf8_stream s;

    const std::string first = s.feed("ok \xf0\x9f");

    ok("the complete part is drawn", first == "ok ", hex(first));
    ok("  and the rest is held", s.pending() == 2);

    const std::string rest = s.feed("\x98\x84 done");

    ok("the next piece completes it", rest == SMILE + " done", hex(rest));
    ok("  and holds nothing further", s.pending() == 0);
}

static void a_reply_that_stops_mid_character() {
    std::cout << "\na reply that stops mid character:\n";

    // The case that makes end() necessary rather than tidy: ESC during a
    // reply, or a model that runs out of budget between byte-fallback tokens.
    utf8_stream s;

    s.feed("\xf0\x9f\x98");

    ok("three bytes are waiting", s.pending() == 3);

    ok("end() gives them up, and says how many", s.end() == 3);

    ok("  leaving the stream clean for the next reply", s.pending() == 0);

    ok("  which starts again from nothing", s.feed("a") == "a");
}

static void bytes_that_cannot_start_a_character() {
    std::cout << "\nbytes that cannot start a character:\n";

    utf8_stream s;

    // A continuation with no lead.  Drawing it is the bug; holding it forever
    // is the failure this class exists to prevent.
    ok("a stray continuation is dropped", s.feed("\x9f").empty());
    ok("  and not held", s.pending() == 0);

    // C0 and C1 are always overlong, F5 and above exceed U+10FFFF.
    ok("an overlong lead is dropped", s.feed("\xc0").empty() && s.pending() == 0);
    ok("a lead past U+10FFFF is dropped", s.feed("\xf5").empty() && s.pending() == 0);

    ok("and good text on either side still arrives",
       s.feed("a\x9f" "b") == "ab");
}

static void a_lead_byte_that_is_never_finished() {
    std::cout << "\na lead byte interrupted by the next character:\n";

    utf8_stream s;

    // Held bytes that can never complete must not swallow what follows them.
    const std::string out = s.feed("\xf0\x9f" "hello");

    ok("the broken sequence is dropped", out == "hello", hex(out));

    ok("  and the good character that ended it is kept", s.pending() == 0);

    const std::string two = s.feed("\xe2\x98" "\xe2\x98\x83");

    ok("a second lead cancels the first, and itself completes",
       two == "\xe2\x98\x83", hex(two));
}

static void where_a_fragment_may_be_cut() {
    std::cout << "\nwhether a fragment ends on a character boundary:\n";

    // The other question the same table answers, and the one jserve needs
    // (#249): not "is this valid" but "may this be handed on as it stands".
    using jlib::util::utf8_ends_mid_character;

    ok("an empty string ends on a boundary, vacuously",
       !utf8_ends_mid_character(""));

    ok("so does ASCII", !utf8_ends_mid_character("hello"));

    ok("and a complete character", !utf8_ends_mid_character("hi " + SMILE));

    for(std::size_t n = 1; n < 4; n++)
        ok("  " + std::to_string(n) + " byte(s) of one does not",
           utf8_ends_mid_character(SMILE.substr(0, n)));

    // Only the tail decides.  A broken sequence earlier in the string is not
    // this function's business -- it is not a validator, and saying so is
    // cheaper than pretending otherwise.
    ok("a broken sequence in the middle is not asked about",
       !utf8_ends_mid_character("\xf0\x9f" "ok"));

    ok("a lone continuation byte is not a boundary",
       utf8_ends_mid_character("\x9f"));

    ok("  nor are four of them", utf8_ends_mid_character("\x9f\x9f\x9f\x9f"));

    // A two-byte character ends after two bytes, and a naive "is the last byte
    // a continuation" test would call this unfinished.
    ok("a two-byte character is complete at two bytes",
       !utf8_ends_mid_character("caf\xc3\xa9"));
}

static void a_character_at_a_time() {
    std::cout << "\ndecoding, and back:\n";

    // Every one there is, so the bounds are met from both sides.
    bool same = true;

    for(char32_t c = 0; c <= 0x10FFFF && same; c++) {
        if(c >= 0xD800 && c <= 0xDFFF) continue;

        std::string s;
        jlib::util::utf8_append(s, c);

        std::size_t at = 0;
        same = jlib::util::utf8_valid(s) && jlib::util::utf8_decode(s, at) == c && at == s.size();

        if(!same) std::cout << "  .. U+" << std::hex << unsigned(c) << std::dec << "\n";
    }

    ok("every character survives the round trip", same);

    std::string bad;
    jlib::util::utf8_append(bad, 0xD800);
    jlib::util::utf8_append(bad, 0x110000);
    ok("what is not a character is written as U+FFFD", bad == "\xef\xbf\xbd\xef\xbf\xbd", hex(bad));

    const auto count = [](const std::string& s) {
        std::size_t at = 0;
        int n = 0;
        while(at < s.size()) if(jlib::util::utf8_decode(s, at) == 0xFFFD) n++;
        return n;
    };

    // Unicode's own example of how many, from its section on U+FFFD.
    ok("one for each good beginning",
       count("a\xf1\x80\x80\xe1\x80\xc2" "b\x80" "c\x80\xbf" "d") == 6,
       std::to_string(count("a\xf1\x80\x80\xe1\x80\xc2" "b\x80" "c\x80\xbf" "d")));
}

static void how_wide_it_is() {
    std::cout << "\nhow wide it is:\n";

    const auto is = [](const std::string& what, const std::string& s, std::size_t want) {
        const std::size_t got = jlib::util::utf8_columns(s);
        ok(what, got == want, std::to_string(got));
    };

    is("a letter is one", "a", 1);
    is("with an accent of its own", "\xc3\xa9", 1);
    is("or put on after", "e\xcc\x81", 1);
    is("a Chinese character is two", "\xe4\xbd\xa0\xe5\xa5\xbd", 4);
    is("and so is a pizza", "\xf0\x9f\x8d\x95", 2);
    is("a fullwidth letter", "\xef\xbc\xa1", 2);
    is("a syllable spelled out in jamo", "\xe1\x84\x92\xe1\x85\xa1\xe1\x86\xab", 2);
    is("a zero-width space", "\xe2\x80\x8b", 0);
    is("and what is not to be printed", "\x1b\x07\x7f\xc2\x9b", 0);
}

int main() {
    std::cout << std::unitbuf;

    a_character_arriving_in_pieces();
    a_character_arriving_whole();
    a_piece_that_ends_mid_character();
    a_reply_that_stops_mid_character();
    bytes_that_cannot_start_a_character();
    a_lead_byte_that_is_never_finished();
    where_a_fragment_may_be_cut();
    a_character_at_a_time();
    how_wide_it_is();

    // What a green run does not establish.
    //
    // **That anything is drawn correctly.**  Every assertion here is about
    // which bytes come back out; what ncurses then does with them is the half
    // that needs a pty, a terminal emulator and a model.  The ^J that this
    // whole change exists to prevent is invisible from here -- it is in the
    // harness run recorded on #185 and in the branch write-up.
    //
    // Not that the sequences are *valid* UTF-8 beyond their length: an
    // overlong three-byte form or a surrogate passes through here, because
    // where a character ends is the only question being asked.  What produced
    // these bytes is the model's own tokenizer, and ai::pretokenizer has the
    // strict decoder for when the codepoint itself matters.
    //
    // And nothing about combining characters.  A base plus a combining mark is
    // two characters that occupy one cell, which curses handles and this does
    // not participate in -- but it is the next thing that will look like this
    // bug and is not (#176 is the related normalisation question).
    std::cout << "\n" << (failures ? "FAILED" : "PASSED") << ": " << failures
              << " failure(s)\n";

    return failures ? 1 : 0;
}
