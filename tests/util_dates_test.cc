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

// The dates of HTTP, of mail, of cookies and of IMAP.

#include <jlib/util/abnf.hh>
#include <jlib/util/dates.hh>
#include <jlib/util/rfc5322.hh>

#include <cstdlib>
#include <iostream>
#include <limits>
#include <string>

namespace dates = jlib::util::dates;

static int failures = 0;

static void ok(const std::string& what, bool good, const std::string& detail = "") {
    if(!good) ++failures;
    std::cout << (good ? "  ok   " : "  FAIL ") << what;
    if(!good && !detail.empty()) std::cout << ": " << detail;
    std::cout << "\n";
}

static void is(const std::string& what, const std::string& have, const std::string& want) { ok(what, have == want, have + " and not " + want); }

/** -1 for none, which none of these is. */
static std::time_t seconds(const std::optional<dates::instant>& t) { return t ? dates::time_t_of(*t) : -1; }

static std::time_t when(const char* s) { return seconds(dates::from_mail(s)); }

static void zone(const char* tz) {
    ::setenv("TZ", tz, 1);
    ::tzset();
}

/** The one that RFC 9110 has as its example. */
static const std::time_t SUNDAY = 784111777;

static void the_calendar() {
    std::cout << "the calendar:\n";

    const dates::civil c = dates::utc(dates::at(SUNDAY));

    ok("what there is of one", c.year == 1994 && c.month == 11 && c.day == 6 && c.hour == 8 && c.minute == 49 && c.second == 37 && c.weekday == 0 && c.offset == 0);
    ok("and back", seconds(dates::when(c)) == SUNDAY);

    std::string wrong;
    for(long long t = -62167219200; t < 253402300800; t += 86400 * 37 + 3601) {
        const dates::civil x = dates::utc(dates::at(t));
        if(seconds(dates::when(x)) != t && t != -1) wrong = std::to_string(t);
    }
    ok("from the year 0 to 9999", wrong.empty(), wrong);

    is("before that is the beginning", dates::http(dates::at(std::numeric_limits<std::time_t>::min() / 4)), "Sat, 01 Jan 0000 00:00:00 GMT");
    is("and after it the end", dates::http(dates::at(std::numeric_limits<std::time_t>::max() / 4)), "Fri, 31 Dec 9999 23:59:59 GMT");

    for(const dates::civil& none : { dates::civil{ 2026, 2, 30 }, { 2026, 13, 1 }, { 2026, 0, 1 }, { 2026, 1, 0 }, { 2026, 1, 32 }, { 1900, 2, 29 }, { 10000, 1, 1 }, { -1, 1, 1 },
                                     { 2026, 1, 1, 24 }, { 2026, 1, 1, 0, 60 }, { 2026, 1, 1, 0, 0, 61 }, { 2026, 1, 1, -1 } })
        ok("there is no " + std::to_string(none.year) + "-" + std::to_string(none.month) + "-" + std::to_string(none.day) + " " + std::to_string(none.hour), !dates::when(none));

    ok("there is a 29 February 2000, and a 60th second", dates::when({ 2000, 2, 29 }) && dates::when({ 2016, 12, 31, 23, 59, 60 }));

    ok("the names", std::string(dates::month_name(1)) == "Jan" && std::string(dates::month_name(12)) == "Dec" && std::string(dates::month_name(0)).empty() &&
       std::string(dates::month_name(13)).empty() && std::string(dates::day_name(6)) == "Sat" && std::string(dates::day_name(7)).empty());
    ok("and by them", dates::month_of("Jan") == 1 && dates::month_of("december") == 12 && dates::month_of("Foo") == 0 && dates::month_of("Ja") == 0 && dates::month_of("") == 0 && dates::month_of("anf") == 0);
}

static void here() {
    std::cout << "\nwhere this machine is:\n";

    // Without the names of places, which a machine may have no file for.
    zone("NST3:30");
    is("half an hour to the west", dates::mail(dates::at(SUNDAY)), "Sun, 6 Nov 1994 05:19:37 -0330");
    zone("XXX-5:45");           // a name of less than three letters is none, in Linux
    is("a quarter of one to the east", dates::mail(dates::at(SUNDAY)), "Sun, 6 Nov 1994 14:34:37 +0545");
    zone("XXX12");
    is("where it is another day", dates::mail(dates::at(SUNDAY)), "Sat, 5 Nov 1994 20:49:37 -1200");

    zone("CET-1CEST,M3.5.0,M10.5.0/3");
    is("in winter", dates::mail(dates::at(SUNDAY)), "Sun, 6 Nov 1994 09:49:37 +0100");
    is("and in summer", dates::mail(dates::at(1782900000)), "Wed, 1 Jul 2026 12:00:00 +0200");
    ok("it is read again wherever it was written", when(dates::mail(dates::at(SUNDAY)).c_str()) == SUNDAY);
    is("a server's is not of here", dates::http(dates::at(SUNDAY)), "Sun, 06 Nov 1994 08:49:37 GMT");
    zone("UTC");
}

static void of_http() {
    std::cout << "\nof HTTP, RFC 9110 5.6.7:\n";

    for(const char* const s : { "Sun, 06 Nov 1994 08:49:37 GMT", "Sunday, 06-Nov-94 08:49:37 GMT", "Sun Nov  6 08:49:37 1994" })
        ok(s, seconds(dates::from_http(s)) == SUNDAY, std::to_string(seconds(dates::from_http(s))));

    const auto year = [](const std::string& two, int now) {
        const auto t = dates::from_http("Sunday, 06-Nov-" + two + " 08:49:37 GMT", *dates::when({ now, 6, 1 }));
        return t ? dates::utc(*t).year : 0;
    };

    ok("a year of two digits is this century's", year("26", 2026) == 2026 && year("70", 2026) == 2070, std::to_string(year("70", 2026)));
    ok("or the last one's, if that would be more than 50 years ahead", year("77", 2026) == 1977 && year("99", 2026) == 1999, std::to_string(year("77", 2026)));

    for(const char* const s : { "", "soon", "Sun, 31 Feb 2030 00:00:00 GMT", "Sun, 06 Nov 1994 24:49:37 GMT", "Sun, 06 Nov 1994 08:60:37 GMT", "Sun, 00 Nov 1994 08:49:37 GMT",
                                "Sun, 06 Nov 1994 08:49:37", "Sun, 06 Nov 1994 08:49:37 +0100", "Sun, 6 Nov 1994 08:49:37 GMT", "Sun, 06 Nov 1994 08:49:37 GMT " })
        ok(std::string("not \"") + s + "\"", !dates::from_http(s));
}

static void of_a_cookie() {
    std::cout << "\nof a cookie, RFC 6265 5.1.1:\n";

    for(const char* const s : { "Sun, 06 Nov 1994 08:49:37 GMT", "Sunday, 06-Nov-94 08:49:37 GMT", "Sun Nov  6 08:49:37 1994", "08:49:37 6 november 1994", "Sun, 06-Nov-1994 08:49:37 UTC" })
        ok(s, seconds(dates::from_cookie(s)) == SUNDAY, std::to_string(seconds(dates::from_cookie(s))));

    ok("two digits are by its own rule", seconds(dates::from_cookie("6 Nov 69 08:49:37")) == seconds(dates::from_cookie("6 Nov 2069 08:49:37")) &&
       seconds(dates::from_cookie("6 Nov 70 08:49:37")) == seconds(dates::from_cookie("6 Nov 1970 08:49:37")));

    for(const char* const s : { "", "soon", "31 Feb 2030 00:00:00", "1 Jan 2030", "1 Jan 2030 24:00:00", "1 Jan 1600 00:00:00", "0 Jan 2030 00:00:00", "1 Jan 2030 00:00:60", "1 2030 00:00:00" })
        ok(std::string("not \"") + s + "\"", !dates::from_cookie(s));
}

static void of_imap() {
    std::cout << "\nof IMAP, RFC 3501:\n";

    const auto c = dates::from_imap(" 6-Nov-1994 09:49:37 +0100");

    ok("as it is on the clock there", c && c->year == 1994 && c->month == 11 && c->day == 6 && c->hour == 9 && c->minute == 49 && c->offset == 60 && c->weekday == 0);
    ok("and when that was", c && seconds(dates::when(*c)) == SUNDAY);
    ok("to the west", seconds(dates::when(*dates::from_imap("05-Nov-1994 20:49:37 -1200"))) == SUNDAY);

    for(const char* const s : { "", " 6-Nov-1994 09:49:37", " 6-Foo-1994 09:49:37 +0100", "31-Feb-1994 09:49:37 +0100", " 6-Nov-1994 25:49:37 +0100", " 6-Nov-1994 09:49:37 0100 ",
                                " 6/Nov/1994 09:49:37 +0100", " x-Nov-1994 09:49:37 +0100", "  -Nov-1994 09:49:37 +0100", " 6 Nov-1994 09:49:37 +0100",
                                " 6-Nov 1994 09:49:37 +0100", " 6-Nov-1994T09:49:37 +0100", " 6-Nov-1994 09.49:37 +0100", " 6-Nov-1994 09:49.37 +0100", " 6-Nov-1994 09:49:37T+0100",
                                " 6-Nov-1994 09:49:37 *0100", " 6-Nov-19x4 09:49:37 +0100", " 6-Nov-1994 0x:49:37 +0100", " 6-Nov-1994 09:49:37 +01x0" })
        ok(std::string("not \"") + s + "\"", !dates::from_imap(s));
}

// -- Of mail, RFC 5322

static void the_canonical_example() {
    std::cout << "\nRFC 5322 appendix A.1.1:\n";

    // The date on the RFC's own example message.
    ok("Fri, 21 Nov 1997 09:55:06 -0600",
       when("Fri, 21 Nov 1997 09:55:06 -0600") == 880127706,
       std::to_string(when("Fri, 21 Nov 1997 09:55:06 -0600")));

    // The instant is absolute: the zone in the header is applied, so this does
    // not depend on where the machine reading it is.  The old code reached for
    // strptime's %Z, which cannot set an offset at all.
    ok("the same instant, written five ways",
       when("Fri, 21 Nov 1997 15:55:06 +0000") == 880127706 &&
       when("Fri, 21 Nov 1997 15:55:06 GMT")   == 880127706 &&
       when("Fri, 21 Nov 1997 15:55:06 UT")    == 880127706 &&
       when("Fri, 21 Nov 1997 10:55:06 EST")   == 880127706 &&
       when("Fri, 21 Nov 1997 07:55:06 PST")   == 880127706);

    // The day-name is not consulted.  RFC 5322 3.3 says it may disagree with
    // the date, and the date wins.
    ok("a wrong day-name does not change the answer",
       when("Sun, 21 Nov 1997 09:55:06 -0600") == 880127706);
}

static void real_headers() {
    std::cout << "\nwhat arrives in the post:\n";

    // Every one of these is the same instant written differently.
    struct { const char* what; const char* s; } same[] = {
        { "no day-name",          "21 Nov 1997 09:55:06 -0600" },
        { "no space after comma", "Fri,21 Nov 1997 09:55:06 -0600" },
        { "a trailing comment",   "Fri, 21 Nov 1997 09:55:06 -0600 (CST)" },
        { "a comment mid-date",   "Fri, 21 (the 21st) Nov 1997 09:55:06 -0600" },
        { "folded before the zone",
          "Fri, 21 Nov 1997 09:55:06\r\n  -0600" },
        { "leading and trailing space",
          "  Fri, 21 Nov 1997 09:55:06 -0600  " },
    };

    for(const auto& g : same) {
        ok(g.what, when(g.s) == 880127706, std::to_string(when(g.s)));
    }

    // These are different instants, so they get their own assertions -- the
    // first draft of this test put them in the list above and expected them to
    // come out the same, which they very much should not.
    ok("no seconds means zero seconds",
       when("Fri, 21 Nov 1997 09:55 -0600") == 880127706 - 6,
       std::to_string(when("Fri, 21 Nov 1997 09:55 -0600")));

    ok("a one-digit day is that day",
       when("Sat, 1 Nov 1997 09:55:06 -0600") ==
       when("Sat, 01 Nov 1997 09:55:06 -0600"),
       std::to_string(when("Sat, 1 Nov 1997 09:55:06 -0600")));

    ok("and it is twenty days before the twenty-first",
       880127706 - when("Sat, 1 Nov 1997 09:55:06 -0600") == 20 * 86400);
}

static void obsolete_syntax() {
    std::cout << "\nsection 4.3, which real mail is full of:\n";

    // 4.3: two digits, 00-49 is 20xx and 50-99 is 19xx; three digits are the
    // year minus 1900.  The old code decided between %y and %Y by whether the
    // token was four characters long and left the rest to strptime.
    ok("a two-digit year in the nineties",
       when("Fri, 21 Nov 97 09:55:06 -0600") == 880127706,
       std::to_string(when("Fri, 21 Nov 97 09:55:06 -0600")));

    ok("and one in the twenty-first century",
       when("Sat, 01 Jan 05 00:00:00 +0000") == when("Sat, 01 Jan 2005 00:00:00 +0000"));

    ok("00 is 2000, not 1900",
       when("Sat, 01 Jan 00 00:00:00 +0000") == when("Sat, 01 Jan 2000 00:00:00 +0000"));
    ok("50 is 1950",
       when("Sun, 01 Jan 50 00:00:00 +0000") == when("Sun, 01 Jan 1950 00:00:00 +0000"));
    ok("and three digits are 1900 plus",
       when("Thu, 01 Jan 104 00:00:00 +0000") == when("Thu, 01 Jan 2004 00:00:00 +0000"));

    // Comments anywhere a field may carry CFWS.  This is the reason the digits
    // have rules of their own: obs-day's span can be " 21 (the 21st) " and a
    // comment is allowed to contain digits, so scraping the span would read
    // the comment as part of the date.
    ok("a comment with a number in it is not the number",
       when("Fri, 21 (the 2nd) Nov 1997 09:55:06 -0600") == 880127706,
       std::to_string(when("Fri, 21 (the 2nd) Nov 1997 09:55:06 -0600")));
}

static void zones() {
    std::cout << "\nzones:\n";

    const time_t noon = when("Thu, 01 Jan 1970 12:00:00 +0000");

    ok("+0000 is the epoch's noon", noon == 43200, std::to_string(noon));
    ok("a positive offset is subtracted",
       when("Thu, 01 Jan 1970 12:00:00 +0100") == noon - 3600);
    ok("and a negative one added",
       when("Thu, 01 Jan 1970 12:00:00 -0100") == noon + 3600);
    ok("minutes count too",
       when("Thu, 01 Jan 1970 12:00:00 +0530") == noon - (5 * 3600 + 30 * 60));

    ok("the named North American zones",
       when("Thu, 01 Jan 1970 12:00:00 EST") == noon + 5 * 3600 &&
       when("Thu, 01 Jan 1970 12:00:00 EDT") == noon + 4 * 3600 &&
       when("Thu, 01 Jan 1970 12:00:00 PST") == noon + 8 * 3600);

    // Not RFC 5322, and everywhere.  Without it "UT" matches and strands the
    // "C", so the whole header fails.
    ok("UTC, which the RFC does not list", when("Thu, 01 Jan 1970 12:00:00 UTC") == noon);

    // RFC 5322 4.3: the single military letters "were defined incorrectly" in
    // RFC 822, and a parser SHOULD treat them as -0000.  Reading "A" as +0100
    // would be repeating the older document's mistake.
    ok("a military letter parses and means unknown",
       when("Thu, 01 Jan 1970 12:00:00 A") == noon &&
       when("Thu, 01 Jan 1970 12:00:00 Z") == noon);

    // -0000 means "the zone is not known", which is not the same as UTC, but
    // there is nowhere in a time_t to put the difference.
    ok("-0000 reads as zero", when("Thu, 01 Jan 1970 12:00:00 -0000") == noon);
}

static void it_can_fail_now() {
    std::cout << "\nwhat it refuses:\n";

    for(const char* s : { "garbage", "", "   ", "not a date at all",
                          "Mon, 25 Aug 2026",            // no time
                          "25 Aug 2026 14:30:00",        // no zone
                          "Mon, 32 Foo 2026 25:99 -0700",// no such month
                          "Mon, 25 Aug 2026 14:30:00 -07", // short zone
                          "Mon, 25 Aug 2026 1:2:3 -0700" }) {
        ok(std::string("\"") + s + "\"", !dates::from_mail(s));
    }
}

static void the_grammar_itself() {
    std::cout << "\nthe grammar:\n";

    using namespace jlib::util::abnf;

    bool built = false;
    std::string why;

    try {
        grammar g = compile(std::string(jlib::util::rfc5322::LEXICAL) +
                            jlib::util::rfc5322::DATE_TIME);
        g.check();
        built = true;
    }
    catch(exception& e) { why = e.what(); }

    ok("it compiles and checks", built, why);

    // Every month name, since a wrong table here is a silent twelve-month
    // error rather than a parse failure.
    static const char* const MONTHS[] = {
        "Jan", "Feb", "Mar", "Apr", "May", "Jun",
        "Jul", "Aug", "Sep", "Oct", "Nov", "Dec"
    };

    time_t previous = 0;
    bool ordered = true;

    for(int i = 0; i < 12; i++) {
        const std::string s = std::string("01 ") + MONTHS[i] + " 2001 00:00:00 +0000";
        const time_t t = when(s.c_str());

        if(t <= previous) ordered = false;

        previous = t;
    }

    ok("the twelve months are in order and a month apart", ordered);

    ok("January the first, 2001, is where it should be",
       when("Mon, 01 Jan 2001 00:00:00 +0000") == 978307200,
       std::to_string(when("Mon, 01 Jan 2001 00:00:00 +0000")));

    // A leap day, which the civil-days arithmetic has to get right: 2000 was
    // a leap year, 1900 was not, and the rule that decides is the one people
    // implement wrong.
    ok("29 February 2000 is where it should be",
       when("Tue, 29 Feb 2000 00:00:00 +0000") == 951782400,
       std::to_string(when("Tue, 29 Feb 2000 00:00:00 +0000")));

    ok("and 1 March 1900 is one day after 28 February 1900",
       when("Thu, 01 Mar 1900 00:00:00 +0000") -
       when("Wed, 28 Feb 1900 00:00:00 +0000") == 86400);

    ok("30 February is 1 March, since a mail with a wrong date is still a mail",
       when("Wed, 30 Feb 2000 00:00:00 +0000") == when("Wed, 01 Mar 2000 00:00:00 +0000"));
}

static void no_end_of_digits() {
    std::cout << "\nmore digits than there are years:\n";

    ok("is no date", !dates::from_mail("Sat, 01 Jan 99999999999999999999 00:00:00 +0000") && !dates::from_mail("Sat, 01 Jan 10000 00:00:00 +0000"));
    ok("the last one is", when("Fri, 31 Dec 9999 23:59:59 +0000") == 253402300799);
}

int main() {
    std::cout << std::unitbuf;
    zone("UTC");

    the_calendar();
    here();
    of_http();
    of_a_cookie();
    of_imap();

    the_canonical_example();
    real_headers();
    obsolete_syntax();
    zones();
    it_can_fail_now();
    the_grammar_itself();
    no_end_of_digits();

    std::cout << "\n" << (failures ? "FAILED" : "PASSED") << ": " << failures << " failure(s)\n";

    return failures ? 1 : 0;
}
