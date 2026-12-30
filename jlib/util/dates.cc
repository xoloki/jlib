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

#include <jlib/util/abnf.hh>
#include <jlib/util/dates.hh>
#include <jlib/util/http.hh>
#include <jlib/util/rfc5322.hh>
#include <jlib/util/util.hh>

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <map>

namespace jlib {
namespace util {
namespace dates {

namespace {

namespace chrono = std::chrono;

const char* const MONTHS[] = { "Jan", "Feb", "Mar", "Apr", "May", "Jun", "Jul", "Aug", "Sep", "Oct", "Nov", "Dec" };
const char* const DAYS[] = { "Sun", "Mon", "Tue", "Wed", "Thu", "Fri", "Sat" };

const instant FIRST = chrono::sys_days(chrono::year(0) / 1 / 1);
const instant LAST = chrono::sys_days(chrono::year(10000) / 1 / 1) - chrono::seconds(1);

/** What a grammar has seen to be digits. One that is too long for a year is none. */
int number(std::string_view s) {
    int n = 0;
    for(const char c : s) if(c >= '0' && c <= '9') n = std::min(n * 10 + (c - '0'), 100000);

    return n;
}

chrono::seconds clock(const civil& c) {
    return chrono::hours(c.hour) + chrono::minutes(c.minute - c.offset) + chrono::seconds(c.second);
}

/** "08:49:37", which has a rule for each of the three. */
void time_from(const abnf::match& m, civil& c) {
    c.hour = number(m["hour"].text());
    c.minute = number(m["minute"].text());
    c.second = number(m["second"].text());
}

const abnf::grammar& mail_rules() {
    static const abnf::grammar g = [] {
        abnf::grammar g = abnf::compile(std::string(rfc5322::LEXICAL) + rfc5322::DATE_TIME);
        g.check();
        return g;
    }();

    return g;
}

/**
 * RFC 5322 4.3, the zones that are names, in hours. One letter is not in it: 4.3
 * says that they were defined the wrong way round, and are to be taken for UTC.
 */
int zone(const std::string& name) {
    static const std::map<std::string, int> ZONES = {
        { "EST", -5 }, { "EDT", -4 }, { "CST", -6 }, { "CDT", -5 }, { "MST", -7 }, { "MDT", -6 }, { "PST", -8 }, { "PDT", -7 }
    };

    const auto i = ZONES.find(upper(name));

    return i == ZONES.end() ? 0 : i->second * 60;
}

}

civil utc(instant t) {
    t = std::clamp(t, FIRST, LAST);

    const chrono::sys_days day = chrono::floor<chrono::days>(t);
    const chrono::year_month_day d(day);
    const chrono::hh_mm_ss h(t - day);

    return { int(d.year()), unsigned(d.month()), unsigned(d.day()), int(h.hours().count()), int(h.minutes().count()),
             int(h.seconds().count()), chrono::weekday(day).c_encoding(), 0 };
}

civil local(instant t) {
    t = std::clamp(t, FIRST, LAST);

    const std::time_t s = time_t_of(t);
    std::tm a = {};

    // For how far it is from UTC, and no more.
    if(!::localtime_r(&s, &a)) return utc(t);

    const int offset = int(a.tm_gmtoff / 60);
    civil c = utc(t + chrono::minutes(offset));
    c.offset = offset;

    return c;
}

std::optional<instant> when(const civil& c) {
    const chrono::year_month_day d = chrono::year(c.year) / int(c.month) / int(c.day);

    if(c.year < 0 || c.year > 9999 || !d.ok() || c.hour < 0 || c.hour > 23 || c.minute < 0 || c.minute > 59 || c.second < 0 || c.second > 60)
        return std::nullopt;

    return chrono::sys_days(d) + clock(c);
}

const char* month_name(unsigned month) { return month >= 1 && month <= 12 ? MONTHS[month - 1] : ""; }
const char* day_name(unsigned weekday) { return weekday < 7 ? DAYS[weekday] : ""; }

unsigned month_of(std::string_view name) {
    const std::string three = lower(std::string(name.substr(0, 3)));

    for(unsigned i = 0; i < 12; i++) if(three == lower(MONTHS[i])) return i + 1;

    return 0;
}

std::string http(instant t) {
    const civil c = utc(t);
    char s[64];

    std::snprintf(s, sizeof(s), "%s, %02u %s %04d %02d:%02d:%02d GMT", day_name(c.weekday), c.day, month_name(c.month), c.year, c.hour, c.minute, c.second);

    return s;
}

std::string mail(instant t) {
    const civil c = local(t);
    const int off = std::abs(c.offset);
    char s[64];

    std::snprintf(s, sizeof(s), "%s, %u %s %04d %02d:%02d:%02d %c%02d%02d", day_name(c.weekday), c.day, month_name(c.month), c.year, c.hour, c.minute, c.second,
                  c.offset < 0 ? '-' : '+', off / 60, off % 60);

    return s;
}

std::optional<instant> from_http(std::string_view s, instant now) {
    const abnf::grammar& g = util::http::grammar();
    civil c;

    // One by one, and not by the rule for all three: what they name is not the same.
    if(const abnf::parse_result r = g.at("IMF-fixdate").try_parse(s)) {
        const abnf::match m = r.root();

        c.day = unsigned(number(m["day"].text()));
        c.month = month_of(m["month"].text());
        c.year = number(m["year"].text());
        time_from(m, c);
    }
    else if(const abnf::parse_result r = g.at("rfc850-date").try_parse(s)) {
        const abnf::match m = r.root();
        const std::string_view date = m["date2"].text();        // whose year has no name

        if(date.size() < 2) return std::nullopt;

        c.day = unsigned(number(m["day"].text()));
        c.month = month_of(m["month"].text());
        c.year = utc(now).year / 100 * 100 + number(date.substr(date.size() - 2));
        time_from(m, c);

        const civil far = utc(now + chrono::years(50));
        if(c.year > far.year) c.year -= 100;
    }
    else if(const abnf::parse_result r = g.at("asctime-date").try_parse(s)) {
        const abnf::match m = r.root();
        const std::string_view date = m["date3"].text();        // "Nov  6"
        const std::size_t space = date.find(' ');

        if(space == std::string_view::npos) return std::nullopt;

        c.day = unsigned(number(date.substr(space)));
        c.month = month_of(m["month"].text());
        c.year = number(m["year"].text());
        time_from(m, c);
    }
    else return std::nullopt;

    return when(c);
}

std::optional<instant> from_mail(std::string_view s) {
    static const abnf::options how = [] {
        abnf::options o;
        o.captures = abnf::options::capture_policy::listed;
        o.capture_only = { "day-digits", "month", "year-digits", "hour-digits", "minute-digits", "second-digits", "zone-sign", "zone-offset", "obs-zone" };
        return o;
    }();

    abnf::match m;

    try { m = mail_rules().at("date-time").parse(trim(std::string(s)), how); }
    catch(const abnf::exception&) { return std::nullopt; }

    civil c;
    const std::string_view year = m["year-digits"].text();

    // 4.3 again: two digits are of this century to 49, and three are how many
    // years after 1900.
    c.year = number(year);
    if(year.size() == 2) c.year += c.year < 50 ? 2000 : 1900;
    else if(year.size() == 3) c.year += 1900;

    if(c.year > 9999) return std::nullopt;

    c.month = month_of(m["month"].text());
    c.day = 1;
    c.hour = number(m["hour-digits"].text());
    c.minute = number(m["minute-digits"].text());
    c.second = m["second-digits"] ? number(m["second-digits"].text()) : 0;

    if(m["zone-offset"]) {
        const std::string_view o = m["zone-offset"].text();

        c.offset = number(o.substr(0, 2)) * 60 + number(o.substr(2, 2));
        if(m["zone-sign"].text() == "-") c.offset = -c.offset;
    }
    else if(m["obs-zone"]) c.offset = zone(m["obs-zone"].str());

    return chrono::sys_days(chrono::year(c.year) / int(c.month) / 1) + chrono::days(number(m["day-digits"].text()) - 1) + clock(c);
}

std::optional<instant> from_cookie(std::string_view s) {
    // Anything but these is between two of what there is.
    const auto part = [](unsigned char c) {
        return !(c == 0x09 || (c >= 0x20 && c <= 0x2F) || (c >= 0x3B && c <= 0x40) || (c >= 0x5B && c <= 0x60) || (c >= 0x7B && c <= 0x7E));
    };

    int hour = -1, minute = 0, second = 0, day = -1, year = -1;
    unsigned month = 0;

    for(std::size_t at = 0; at < s.size(); ) {
        while(at < s.size() && !part((unsigned char)s[at])) at++;

        std::size_t end = at;
        while(end < s.size() && part((unsigned char)s[end])) end++;

        const std::string_view t = s.substr(at, end - at);
        at = end;

        // A number of so many digits, at a place, with no more after them.
        const auto digits = [&t](std::size_t& i, std::size_t least, std::size_t most, int& n) {
            const std::size_t from = i;

            for(n = 0; i < t.size() && t[i] >= '0' && t[i] <= '9' && i - from < most; i++) n = n * 10 + (t[i] - '0');

            return i - from >= least && !(i < t.size() && t[i] >= '0' && t[i] <= '9');
        };

        int a, b, c;
        std::size_t i = 0;

        if(hour < 0 && digits(i, 1, 2, a) && i < t.size() && t[i++] == ':' && digits(i, 1, 2, b) && i < t.size() && t[i++] == ':' && digits(i, 1, 2, c)) {
            hour = a; minute = b; second = c;
            continue;
        }

        i = 0;
        if(day < 0 && digits(i, 1, 2, a)) { day = a; continue; }

        if(!month && t.size() >= 3 && (month = month_of(t))) continue;

        i = 0;
        if(year < 0 && digits(i, 2, 4, a)) year = a;
    }

    if(year >= 70 && year <= 99) year += 1900;
    else if(year >= 0 && year <= 69) year += 2000;

    if(hour < 0 || day < 1 || year < 1601 || second > 59) return std::nullopt;

    return when({ year, month, unsigned(day), hour, minute, second });
}

std::optional<civil> from_imap(std::string_view s) {
    if(s.size() != 26 || s[2] != '-' || s[6] != '-' || s[11] != ' ' || s[14] != ':' || s[17] != ':' || s[20] != ' ' || (s[21] != '+' && s[21] != '-'))
        return std::nullopt;

    for(const std::size_t i : { 0, 1, 7, 8, 9, 10, 12, 13, 15, 16, 18, 19, 22, 23, 24, 25 })
        if((s[i] < '0' || s[i] > '9') && !(i == 0 && s[i] == ' ')) return std::nullopt;

    civil c = { number(s.substr(7, 4)), month_of(s.substr(3, 3)), unsigned(number(s.substr(0, 2))), number(s.substr(12, 2)), number(s.substr(15, 2)), number(s.substr(18, 2)) };
    c.offset = (s[21] == '-' ? -1 : 1) * (number(s.substr(22, 2)) * 60 + number(s.substr(24, 2)));

    const std::optional<instant> t = when(c);
    if(!t) return std::nullopt;

    // The day of the week is there to be had, though it does not say it.
    c.weekday = utc(*t + chrono::minutes(c.offset)).weekday;

    return c;
}

}
}
}
