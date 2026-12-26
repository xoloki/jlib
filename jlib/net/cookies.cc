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

#include <jlib/net/cookies.hh>

#include <jlib/util/URL.hh>

#include <arpa/inet.h>

#include <algorithm>
#include <initializer_list>
#include <stdexcept>
#include <string_view>

namespace jlib {
namespace net {

namespace {

/** Of one site, and of all: 6.1 asks for no fewer than 50 and 3000. */
const std::size_t MOST_OF_ONE = 180;
const std::size_t MOST = 3000;

/** A name and a value together, and what an attribute may be. */
const std::size_t LONGEST = 4096;
const std::size_t LONGEST_ATTRIBUTE = 1024;

/** How long a site is remembered without a visit, and how it is written down that there was one. */
const std::time_t DAY = 24 * 60 * 60;
const std::time_t WITHOUT_A_VISIT = 30 * DAY;

/** What is kept begins with this, and then when it was. */
const std::string FIRST = "jlib cookies 1 ";

bool one_of(std::string_view s, std::initializer_list<std::string_view> all) {
    return std::find(all.begin(), all.end(), s) != all.end();
}

std::string lower(std::string s) {
    for(char& c : s) if(c >= 'A' && c <= 'Z') c = char(c + 0x20);
    return s;
}

std::string trimmed(const std::string& s) {
    const std::size_t a = s.find_first_not_of(" \t"), b = s.find_last_not_of(" \t");

    return a == std::string::npos ? "" : s.substr(a, b - a + 1);
}

bool is_address(const std::string& host) {
    unsigned char bytes[16];

    return host.find(':') != std::string::npos || host.find('[') != std::string::npos ||
        ::inet_pton(AF_INET, host.c_str(), bytes) == 1;
}

/** 5.1.3: whether a host is in a domain, or is it. An address is in none, which site() sees to. */
bool in_domain(const std::string& host, const std::string& domain) {
    if(host == domain) return true;

    return host.size() > domain.size() && host.compare(host.size() - domain.size(), domain.size(), domain) == 0 &&
        host[host.size() - domain.size() - 1] == '.';
}

/** 5.1.4: whether a path is under another. */
bool in_path(const std::string& path, const std::string& of) {
    return path.compare(0, of.size(), of) == 0 &&
        (path.size() == of.size() || of.back() == '/' || path[of.size()] == '/');
}

struct place {
    std::string scheme, host, path;
    bool good = false;
};

place place_of(const std::string& url) {
    place p;

    try {
        util::URL u;
        u.parse(url.substr(0, url.find('#')));

        p.scheme = u.get_protocol();
        p.host = lower(u.get_host());
        p.path = u.get_path().substr(0, u.get_path().find('?'));
        p.good = (p.scheme == "http" || p.scheme == "https") && !p.host.empty();
    }
    catch(std::exception&) {}

    if(p.path.empty() || p.path[0] != '/') p.path = "/" + p.path;

    return p;
}

}

std::string cookies::site(const std::string& host) {
    if(is_address(host)) return host;

    // By name, some of those where anybody can have a site of their own.
    static const std::initializer_list<std::string_view> SHARED = {
        "github.io", "gitlab.io", "pages.dev", "workers.dev", "vercel.app", "netlify.app", "herokuapp.com",
        "blogspot.com", "appspot.com", "web.app", "firebaseapp.com", "cloudfront.net", "azurewebsites.net",
        "readthedocs.io", "ngrok.io", "ngrok-free.app", "fly.dev", "onrender.com", "surge.sh", "glitch.me",
        "wordpress.com", "tumblr.com", "neocities.org", "codeberg.page", "sourceforge.io", "s3.amazonaws.com"
    };

    // The last labels of it, from the back.
    std::vector<std::size_t> starts;

    for(std::size_t at = host.size(); at != std::string::npos && starts.size() < 5; ) {
        at = at ? host.rfind('.', at - 1) : std::string::npos;
        starts.push_back(at == std::string::npos ? 0 : at + 1);
    }

    const std::size_t labels = starts.size();

    // How many of them are not somebody's.
    std::size_t shared = 1;

    if(labels >= 2) {
        const std::string last = host.substr(starts[0]);
        const std::string second = host.substr(starts[1], starts[0] - 1 - starts[1]);

        if(last.size() == 2 && one_of(second, { "ac", "co", "com", "edu", "gob", "gov", "gouv", "go", "id", "ltd", "me", "mil",
                                                "ne", "net", "nom", "or", "org", "plc", "sch" }))
            shared = 2;
    }

    for(std::size_t i = 1; i < labels; i++) if(one_of(host.substr(starts[i]), SHARED)) shared = i + 1;

    return shared < labels ? host.substr(starts[shared]) : host;
}

bool cookies::date(const std::string& s, std::time_t& out) {
    // Anything but these is between two of what there is.
    const auto part = [](unsigned char c) {
        return !(c == 0x09 || (c >= 0x20 && c <= 0x2F) || (c >= 0x3B && c <= 0x40) || (c >= 0x5B && c <= 0x60) ||
                 (c >= 0x7B && c <= 0x7E));
    };

    int hour = -1, minute = 0, second = 0, day = -1, month = -1, year = -1;

    for(std::size_t at = 0; at < s.size(); ) {
        while(at < s.size() && !part((unsigned char)s[at])) at++;

        std::size_t end = at;
        while(end < s.size() && part((unsigned char)s[end])) end++;

        const std::string t = s.substr(at, end - at);
        at = end;

        // A number of so many digits, at a place, with no more after them.
        const auto number = [&t](std::size_t& i, std::size_t least, std::size_t most, int& n) {
            const std::size_t from = i;

            for(n = 0; i < t.size() && t[i] >= '0' && t[i] <= '9' && i - from < most; i++) n = n * 10 + (t[i] - '0');

            return i - from >= least && !(i < t.size() && t[i] >= '0' && t[i] <= '9');
        };

        int a, b, c;
        std::size_t i = 0;

        if(hour < 0 && number(i, 1, 2, a) && i < t.size() && t[i++] == ':' && number(i, 1, 2, b) && i < t.size() &&
           t[i++] == ':' && number(i, 1, 2, c)) {
            hour = a; minute = b; second = c;
            continue;
        }

        i = 0;
        if(day < 0 && number(i, 1, 2, a)) { day = a; continue; }

        if(month < 0 && t.size() >= 3) {
            static const std::string MONTHS = "janfebmaraprmayjunjulaugsepoctnovdec";
            const std::size_t m = MONTHS.find(lower(t.substr(0, 3)));

            if(m != std::string::npos && m % 3 == 0) { month = int(m / 3); continue; }
        }

        i = 0;
        if(year < 0 && number(i, 2, 4, a)) year = a;
    }

    if(year >= 70 && year <= 99) year += 1900;
    else if(year >= 0 && year <= 69) year += 2000;

    if(hour < 0 || day < 1 || day > 31 || month < 0 || year < 1601 || hour > 23 || minute > 59 || second > 59) return false;

    std::tm tm = {};
    tm.tm_year = year - 1900;
    tm.tm_mon = month;
    tm.tm_mday = day;
    tm.tm_hour = hour;
    tm.tm_min = minute;
    tm.tm_sec = second;

    out = ::timegm(&tm);

    // The 31st of February is not one.
    return tm.tm_mon == month;
}

void cookies::take(const std::string& url, const util::http::fields& sent, std::time_t now) {
    const place p = place_of(url);

    if(!p.good) return;

    {
        std::lock_guard<std::mutex> hold(m_lock);

        for(const std::string& s : sent.all("Set-Cookie")) take_one(p.scheme, p.host, p.path, s, now);
    }

    if(m_keeper && p.scheme == "https") keep(site(p.host), now);
}

/** 5.6 and 5.7 of 6265bis: reading one, and whether to keep it. */
void cookies::take_one(const std::string& scheme, const std::string& host, const std::string& path,
                       const std::string& s, std::time_t now)
{
    // One of these in a cookie would be in a request.
    for(const char c : s) if(((unsigned char)c < 0x20 && c != '\t') || c == 0x7F) return;

    std::size_t at = std::min(s.size(), s.find(';'));

    const std::string pair = s.substr(0, at);
    const std::size_t equals = pair.find('=');

    cookie c;

    if(equals != std::string::npos) c.name = trimmed(pair.substr(0, equals));
    c.value = trimmed(equals == std::string::npos ? pair : pair.substr(equals + 1));

    if((c.name.empty() && c.value.empty()) || c.name.size() + c.value.size() > LONGEST) return;

    std::string domain;
    bool age = false;

    while(at < s.size()) {
        const std::size_t end = std::min(s.size(), s.find(';', at + 1));
        const std::string one = s.substr(at + 1, end - at - 1);
        const std::size_t eq = one.find('=');

        const std::string name = lower(trimmed(one.substr(0, eq)));
        const std::string value = eq == std::string::npos ? "" : trimmed(one.substr(eq + 1));

        at = end;

        if(value.size() > LONGEST_ATTRIBUTE) continue;

        if(name == "expires") {
            std::time_t t;
            if(!age && date(value, t)) { c.lasts = true; c.until = t; }
        }
        else if(name == "max-age") {
            const bool less = !value.empty() && value[0] == '-';

            if(value.size() == std::size_t(less) || value.find_first_not_of("0123456789", less) != std::string::npos) continue;

            // Before Expires, whichever comes first. A year and a bit is the
            // most there is, which is more digits than are looked at.
            const long most = 400L * 24 * 60 * 60;
            const long n = less ? 0 : value.size() > 9 ? most : std::min(most, std::stol(value));

            age = c.lasts = true;
            c.until = n ? now + n : 0;
        }
        else if(name == "domain") domain = lower(value.empty() || value[0] != '.' ? value : value.substr(1));
        else if(name == "path") c.path = value.empty() || value[0] != '/' ? "" : value;
        else if(name == "secure") c.secure = true;
        else if(name == "samesite") {
            const std::string v = lower(value);
            c.site = v == "strict" ? cookie::same::strict : v == "none" ? cookie::same::none : cookie::same::lax;
        }
    }

    // "The user agent rejects": for where nobody has anything, or for somebody
    // else.
    if(!domain.empty() && domain != host) {
        if(!in_domain(host, domain) || !in_domain(domain, site(host))) return;
        c.host_only = false;
    }
    else if(!domain.empty()) {
        // For all under it as well, unless it is not one of anybody's.
        c.host_only = is_address(host) || domain.find('.') == std::string::npos ||
            (site(host) == host && site("x." + host) != host);
    }

    c.domain = domain.empty() ? host : domain;

    const bool safe = c.safely = scheme == "https";

    if(c.secure && !safe) return;
    if(c.site == cookie::same::none && !c.secure) return;

    // The names that say something, so that whoever is sent them can believe it.
    const std::string name = lower(c.name);

    if(name.compare(0, 9, "__secure-") == 0 && !c.secure) return;
    if(name.compare(0, 7, "__host-") == 0 && (!c.secure || !domain.empty() || c.path != "/")) return;

    if(c.path.empty()) {
        // 5.1.4: the directory that it was sent from.
        const std::size_t slash = path.rfind('/');
        c.path = slash == 0 || slash == std::string::npos ? "/" : path.substr(0, slash);
    }

    // What was not sent safely does not take the place of what was.
    if(!safe)
        for(const cookie& o : m_all)
            if(o.secure && o.name == c.name && (in_domain(o.domain, c.domain) || in_domain(c.domain, o.domain)) &&
               in_path(c.path, o.path))
                return;

    c.made = c.used = ++m_count;

    const auto old = std::find_if(m_all.begin(), m_all.end(), [&c](const cookie& o) {
        return o.name == c.name && o.domain == c.domain && o.path == c.path && o.host_only == c.host_only;
    });

    if(old != m_all.end()) {
        c.made = old->made;
        m_all.erase(old);
    }

    // One that has gone already is how a site takes one back.
    if(c.lasts && c.until <= now) return;

    m_all.push_back(std::move(c));
    make_room();
}

/** Without the one that has gone unused for longest, where there are too many. */
void cookies::make_room() {
    const std::string whose = site(m_all.back().domain);

    const auto theirs = [&whose](const cookie& c) { return site(c.domain) == whose; };

    const bool too_many = std::size_t(std::count_if(m_all.begin(), m_all.end(), theirs)) > MOST_OF_ONE;

    if(!too_many && m_all.size() <= MOST) return;

    auto worst = m_all.end();

    for(auto i = m_all.begin(); i != m_all.end(); ++i)
        if((!too_many || theirs(*i)) && (worst == m_all.end() || i->used < worst->used)) worst = i;

    m_all.erase(worst);
}

std::string cookies::give(const std::string& url, const asking& what, std::time_t now) {
    const place p = place_of(url);

    if(!p.good) return "";

    // Not before, and not for http, over which none of it would go.
    if(m_keeper && p.scheme == "https") bring(site(p.host), now);

    // Whether another site is behind it, of which http is one and https another.
    bool strange = false;

    if(!what.from.empty()) {
        const place f = place_of(what.from);
        strange = !f.good || site(f.host) != site(p.host) || f.scheme != p.scheme;
    }

    std::lock_guard<std::mutex> hold(m_lock);

    m_all.erase(std::remove_if(m_all.begin(), m_all.end(), [now](const cookie& c) { return c.lasts && c.until <= now; }),
                m_all.end());

    std::vector<cookie*> all;

    for(cookie& c : m_all) {
        if(c.host_only ? c.domain != p.host : !in_domain(p.host, c.domain)) continue;
        if(!in_path(p.path, c.path)) continue;
        if(c.secure && p.scheme != "https") continue;
        if(strange && (c.site == cookie::same::strict || (c.site == cookie::same::lax && what.post))) continue;

        all.push_back(&c);
    }

    // The nearest path first, and of those the oldest.
    std::sort(all.begin(), all.end(), [](const cookie* a, const cookie* b) {
        return a->path.size() != b->path.size() ? a->path.size() > b->path.size() : a->made < b->made;
    });

    std::string out;

    m_count++;

    for(cookie* const c : all) {
        c->used = m_count;
        out += (out.empty() ? "" : "; ") + (c->name.empty() ? "" : c->name + "=") + c->value;
    }

    return out;
}

std::size_t cookies::clear() {
    std::lock_guard<std::mutex> hold(m_lock);

    const std::size_t n = m_all.size();
    m_all.clear();

    // Nothing is known of what is remembered, and so what is not here now is
    // not taken to be gone from there.
    m_kept.clear();
    m_cleared++;

    return n;
}

// -- From one time to the next

/**
 * As the site would send them, one to a line, each after the host that it is
 * from and the time it goes at:
 *
 *     jlib cookies 1 1766700000
 *     www.example.com 1798236000 id=1; Path=/; SameSite=Lax
 *     example.com - session=2; Path=/; Domain=example.com
 */
std::string cookies::written(const std::string& whose, std::time_t now, std::size_t* many) const {
    std::vector<const cookie*> all;

    for(const cookie& c : m_all) {
        if(!c.safely || (c.lasts && c.until <= now) || site(c.domain) != whose) continue;

        // From the directory of a page, and it could not be said as an attribute.
        if(c.path.find(';') != std::string::npos) continue;

        all.push_back(&c);
    }

    std::sort(all.begin(), all.end(), [](const cookie* a, const cookie* b) { return a->made < b->made; });

    std::string out;

    for(const cookie* const c : all) {
        out += c->domain + " " + (c->lasts ? std::to_string((long long)c->until) : "-") + " " + c->name + "=" + c->value + "; Path=" + c->path;
        if(!c->host_only) out += "; Domain=" + c->domain;
        out += c->site == cookie::same::strict ? "; SameSite=Strict" : c->site == cookie::same::none ? "; SameSite=None" : "; SameSite=Lax";
        out += "\n";
    }

    if(many) *many = all.size();

    return out;
}

/** @return false if it is not to be had any more. @throws if it is not what was written */
bool cookies::read(const std::string& whose, const std::string& what, std::time_t now) {
    const auto bad = [] { return std::runtime_error("what was kept is not what was put there"); };

    // A number that a time can be, and nothing else.
    const auto number = [](std::string_view s, std::time_t& t) {
        if(s.empty() || s.size() > 12 || s.find_first_not_of("0123456789") != std::string_view::npos) return false;

        t = std::time_t(std::stoll(std::string(s)));
        return true;
    };

    std::size_t at = what.find('\n');
    std::time_t then;

    if(what.compare(0, FIRST.size(), FIRST) != 0 || at == std::string::npos ||
       !number(std::string_view(what).substr(FIRST.size(), at - FIRST.size()), then))
        throw bad();

    // Nor from tomorrow, which is a clock that has been put right, or somebody
    // who would like it to last.
    if(now - then > WITHOUT_A_VISIT || then - now > DAY) return false;

    for(at++; at < what.size(); ) {
        const std::size_t end = std::min(what.size(), what.find('\n', at));
        const std::string line = what.substr(at, end - at);
        at = end + 1;

        const std::size_t a = line.find(' '), b = a == std::string::npos ? a : line.find(' ', a + 1);

        if(b == std::string::npos) throw bad();

        const std::string host = line.substr(0, a), until = line.substr(a + 1, b - a - 1);
        std::time_t t = 0;

        // Of this site, by a name that is written as one is here.
        if(place_of("https://" + host + "/").host != host || site(host) != whose || (until != "-" && !number(until, t))) throw bad();

        if(until != "-" && t <= now) continue;

        // By the same way in as from the site itself, and last what it is not
        // to say for itself.
        take_one("https", host, "/", line.substr(b + 1) + "; Secure" + (until == "-" ? "" : "; Max-Age=" + std::to_string((long long)(t - now))), now);
    }

    return true;
}

/** Have what is remembered of a site, if it is and is not here yet. */
void cookies::bring(const std::string& whose, std::time_t now) {
    // Whoever comes second waits, since what they would send is not known yet.
    std::lock_guard<std::mutex> one(m_keeping);

    unsigned long cleared, forgotten;

    {
        std::lock_guard<std::mutex> hold(m_lock);

        if(m_kept.count(whose)) return;

        // Whatever comes of it, once is enough.
        m_kept[whose] = kept();
        cleared = m_cleared;
        forgotten = m_forgotten[whose];
    }

    try {
        const std::vector<std::string> all = m_keeper->sites();

        if(std::find(all.begin(), all.end(), whose) == all.end()) return;

        const std::string what = m_keeper->get(whose);

        bool fresh;

        {
            std::lock_guard<std::mutex> hold(m_lock);

            // Somebody has said to forget it in the meantime.
            if(cleared != m_cleared || forgotten != m_forgotten[whose]) return;

            const std::vector<cookie> before = m_all;

            try { fresh = read(whose, what, now); }
            catch(...) { m_all = before; throw; }

            if(fresh) {
                kept& k = m_kept[whose];
                k.here = true;
                k.last = written(whose, now);
                // Not when this is, so that this visit is written down.
                k.when = 0;
            }
            else m_trouble = whose + " was remembered, and is not any more: nobody has been there for thirty days";
        }

        if(!fresh) m_keeper->forget(whose);
    }
    catch(std::exception& e) {
        std::lock_guard<std::mutex> hold(m_lock);
        m_trouble = whose + " is remembered, but could not be had: " + e.what();
    }
}

/**
 * Have those that came over https go over nothing else from here on, as they
 * will when they are had again. Nor can what comes over http take their place.
 */
void cookies::bind(const std::string& whose) {
    for(cookie& c : m_all) if(c.safely && site(c.domain) == whose) c.secure = true;
}

/** Put what there is of a site where it is remembered, if it is, and if that is not there already. */
void cookies::keep(const std::string& whose, std::time_t now) {
    std::lock_guard<std::mutex> one(m_keeping);

    std::string what;
    unsigned long cleared, forgotten;

    {
        std::lock_guard<std::mutex> hold(m_lock);

        const auto k = m_kept.find(whose);

        if(k == m_kept.end() || !k->second.here) return;

        bind(whose);
        what = written(whose, now);
        cleared = m_cleared;
        forgotten = m_forgotten[whose];

        if(what == k->second.last && now - k->second.when < DAY) return;
    }

    try {
        if(what.empty()) m_keeper->forget(whose);
        else m_keeper->put(whose, FIRST + std::to_string((long long)now) + "\n" + what);

        std::unique_lock<std::mutex> hold(m_lock);

        // Somebody has said to forget it while it was being put there, and
        // that is what counts.
        if(forgotten != m_forgotten[whose]) {
            hold.unlock();
            return m_keeper->forget(whose);
        }

        if(cleared != m_cleared) return;

        kept& k = m_kept[whose];
        k.here = !what.empty();
        k.last = what;
        k.when = now;
    }
    catch(std::exception& e) {
        std::lock_guard<std::mutex> hold(m_lock);
        m_trouble = "What is remembered of " + whose + " could not be changed: " + e.what();
    }
}

std::size_t cookies::remember(const std::string& url, std::time_t now) {
    const place p = place_of(url);

    if(!m_keeper || !p.good || p.scheme != "https") return 0;

    const std::string whose = site(p.host);

    // Whoever says this is at the keys, and is not to be kept waiting there.
    std::unique_lock<std::mutex> one(m_keeping, std::try_to_lock);

    if(!one) throw std::runtime_error("the last question about it has not been answered yet");

    std::size_t n = 0;
    std::string what;

    {
        std::lock_guard<std::mutex> hold(m_lock);
        what = written(whose, now, &n);
    }

    if(!n) return 0;

    m_keeper->put(whose, FIRST + std::to_string((long long)now) + "\n" + what);

    std::lock_guard<std::mutex> hold(m_lock);

    bind(whose);

    kept& k = m_kept[whose];
    k.here = true;
    k.last = what;
    k.when = now;

    return n;
}

std::vector<std::string> cookies::remembered() const { return m_keeper ? m_keeper->sites() : std::vector<std::string>(); }

void cookies::forget(const std::string& whose) {
    {
        std::lock_guard<std::mutex> hold(m_lock);

        m_all.erase(std::remove_if(m_all.begin(), m_all.end(), [&whose](const cookie& c) { return site(c.domain) == whose; }), m_all.end());
        m_kept[whose] = kept();
        m_forgotten[whose]++;
    }

    // Not after waiting for what is being done with the keeper: keep() looks
    // again when it is.
    if(m_keeper) m_keeper->forget(whose);
}

std::string cookies::trouble() {
    std::lock_guard<std::mutex> hold(m_lock);

    std::string s;
    s.swap(m_trouble);

    return s;
}

std::size_t cookies::size() const {
    std::lock_guard<std::mutex> hold(m_lock);

    return m_all.size();
}

}
}
