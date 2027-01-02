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

#include <jlib/apps/harness/settings.hh>

#include <jlib/sys/sys.hh>
#include <jlib/ai/anthropic.hh>
#include <jlib/util/URL.hh>

#include <algorithm>
#include <cctype>
#include <cerrno>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <fstream>

#include <sys/stat.h>

namespace jlib {
namespace apps {
namespace juanaco {

namespace {

/** A whole number with nothing after it, or false. */
bool whole_number(const std::string& v, unsigned long long& n) {
    if(v.empty() || v.find_first_not_of("0123456789") != std::string::npos)
        return false;

    errno = 0;
    n = std::strtoull(v.c_str(), 0, 10);

    return errno == 0;
}

/** Whether two names of header fields are one, which case does not decide. */
bool same_field(const std::string& a, const std::string& b) {
    return a.size() == b.size() &&
           std::equal(a.begin(), a.end(), b.begin(), [](unsigned char x, unsigned char y) {
               return std::tolower(x) == std::tolower(y);
           });
}

/**
 * `Name: value` into `into`, over one of the same name, or why not (#521).
 */
std::string add_header(const std::string& text, header_fields& into) {
    const std::size_t colon = text.find(':');

    const std::string name = text.substr(0, colon);

    // RFC 9110's token, which is all a name may be.
    const bool token = !name.empty() &&
        std::all_of(name.begin(), name.end(), [](unsigned char c) {
            return std::isalnum(c) || (c && std::strchr("!#$%&'*+-.^_`|~", c));
        });

    if(colon == std::string::npos || !token)
        return "header is Name: value, not '" + text + "'";

    // A key in the file is a key anything here can read; see read_key().
    for(const char* const secret : { "authorization", "proxy-authorization", "x-api-key", "cookie" })
        if(same_field(name, secret))
            return "header does not take " + name + ", which is a secret: "
                   "key-command runs the program that prints the key";

    // What the request is framed by, which a second one would contradict.
    for(const char* const ours : { "host", "content-length", "content-type",
                                   "transfer-encoding", "connection", "expect", "te",
                                   "trailer", "upgrade", "accept-encoding" })
        if(same_field(name, ours)) return "header does not take " + name + ", which juanaco sends itself";

    const std::size_t from = text.find_first_not_of(" \t", colon + 1);

    if(from == std::string::npos) return "header " + name + " has no value";

    const std::string value = text.substr(from, text.find_last_not_of(" \t") - from + 1);

    // A line break would be the start of another field, or of the body.
    for(const unsigned char c : value)
        if(c < ' ' || c == 0x7f) return "header " + name + " has a control character in it";

    for(auto& h : into)
        if(same_field(h.first, name)) { h.second = value; return ""; }

    into.push_back({ name, value });

    return "";
}

/** A directory as the filesystem names it, or empty if there is none. */
std::string real_directory(const std::string& path) {
    char* r = ::realpath(path.c_str(), 0);

    if(!r) return "";

    const std::string out = r;

    std::free(r);

    return out;
}

}

std::string apply(const setting& v, options& o, state& s) {
    const std::string& n = v.name;

    unsigned long long u = 0;

    const auto number = [&](unsigned long long most) -> bool {
        return whole_number(v.value, u) && u <= most;
    };

    const auto onoff = [&](bool& b) -> std::string {
        if(v.value == "on" || v.value == "true") { b = true; return ""; }
        if(v.value == "off" || v.value == "false") { b = false; return ""; }

        return n + " is on or off, not '" + v.value + "'";
    };

    if(n == "url") { o.url = v.value; return ""; }
    if(n == "model") { o.model = v.value; return ""; }
    if(n == "build") { o.build = v.value; return ""; }

    if(n == "sandbox") return onoff(o.box.on);
    if(n == "commands") return onoff(o.commands);

    if(n == "monitors") return onoff(o.watch);
    if(n == "compact") return onoff(o.compact);
    if(n == "skills") return onoff(o.skills);

    if(n == "skill-dir") {
        std::string path;

        const std::string why = sandbox::parse_path(v.value, path);

        if(!why.empty()) return n + " " + why;

        o.skill_dirs.push_back(path);

        return "";
    }

    if(n == "monitor") {
        monitor::spec m;

        const std::string why = monitor::parse(v.value, m);

        if(!why.empty()) return n + " " + why;

        // A later one is instead, as a price is.
        o.monitors.erase(std::remove_if(o.monitors.begin(), o.monitors.end(), [&](const monitor::spec& x) { return x.name == m.name; }), o.monitors.end());
        o.monitors.push_back(m);

        return "";
    }

    if(n == "lend") {
        lend::loan l;

        const std::string why = lend::parse(v.value, l);

        if(!why.empty()) return n + " " + why;

        // A later one is instead, as a price is.
        o.loans.erase(std::remove_if(o.loans.begin(), o.loans.end(), [&](const lend::loan& x) { return x.program == l.program; }), o.loans.end());
        o.loans.push_back(l);

        return "";
    }

    if(n == "fetch") {
        if(v.value != "on" && v.value != "off" && v.value != "ask") return "fetch is on, off or ask, not '" + v.value + "'";

        o.fetch = v.value == "on" ? fetch::when::on : v.value == "off" ? fetch::when::off : fetch::when::ask;

        return "";
    }

    // As often as there are paths, as `allow` is.
    if(n == "sandbox-read" || n == "sandbox-write") {
        std::string path;

        const std::string why = sandbox::parse_path(v.value, path);

        if(!why.empty()) return n + " " + why;

        (n == "sandbox-read" ? o.box.read : o.box.write).push_back(path);

        return "";
    }

    if(n == "network") {
        const std::string why = sandbox::parse_network(v.value, o.box.reach);

        return why.empty() ? "" : n + " " + why;
    }

    // **What is wrong here is not repeated**: it may be the key itself, and this
    // is said on a screen, or to a log.
    if(n == "key" || n == "key-command") {
        if(v.value.compare(0, 3, "sk-") == 0 || (n == "key" && v.value != "keychain" && v.value != "none"))
            return std::string(n == "key" ? "key is keychain or none" : "key-command is a program that prints the key") +
                   ", and never the key itself, which anything that runs as you could read here. `juanaco --set-key` puts it in the keychain, for juanaco alone";

        // The last that is said is the one there is.
        o.key_kept = n == "key" && v.value == "keychain";
        o.key_command = n == "key" ? "" : v.value;

        return "";
    }

    if(n == "header") return add_header(v.value, o.headers);

    if(n == "allow" || n == "ask" || n == "deny") {
        rules::rule r;

        const std::string why = rules::parse(n == "allow" ? rules::answer::allow
                                             : n == "ask" ? rules::answer::ask
                                                          : rules::answer::deny,
                                             v.value, v.where, r);

        if(why.empty()) o.rules.push_back(r);

        return why;
    }

    if(n == "instructions") {
        o.instructions = v.value;
        o.instructions_named = true;

        return "";
    }

    if(n == "context") {
        if(!number(0xffffffffu) || u == 0)
            return "context is a number of tokens, not '" + v.value + "'";

        o.context = std::size_t(u);

        return "";
    }

    if(n == "price") {
        const std::vector<std::string> w = words(v.value);

        price p;

        const auto dollars = [](const std::string& t, double& d) {
            char* end = 0;

            errno = 0;
            d = std::strtod(t.c_str(), &end);

            return !t.empty() && !*end && !errno && d >= 0 && d < 1e6;
        };

        if((w.size() != 3 && w.size() != 5) || !dollars(w[1], p.in) || !dollars(w[2], p.out) ||
           (w.size() == 5 && (!dollars(w[3], p.keep) || !dollars(w[4], p.kept))))
            return "price is a model, and dollars for a million tokens in and out, and maybe for those "
                   "written to a cache and read from it, not '" + v.value + "'";

        // What Anthropic asks for most of theirs. For the newer ones it is less
        // to read, and that is to be said: better too much here than too little.
        if(w.size() == 3) { p.keep = 1.25 * p.in; p.kept = 0.1 * p.in; }

        o.prices[w[0]] = p;

        return "";
    }

    // To have none again, over a config that sets one.
    if(n == "rounds" && v.value == "none") { s.rounds = 0; return ""; }

    if(n == "monitor-rounds") {
        if(!number(1000000) || !u) return n + " is a whole number and at least 1, not '" + v.value + "'";

        o.monitor_rounds = unsigned(u);

        return "";
    }

    if(n == "tokens" || n == "rounds" || n == "attempts") {
        if(!number(0xffffffffu))
            return n + " is a whole number, not '" + v.value + "'";

        // None of either sends nothing, and was reported as the limit having
        // been reached (#511). No tokens is the server's own limit.
        if(u == 0 && n != "tokens") return n + " is at least 1";

        (n == "tokens" ? o.tokens : n == "rounds" ? s.rounds : s.attempts) =
            unsigned(u);

        return "";
    }

    if(n == "timeout") {
        char* end = 0;

        errno = 0;

        const double d = v.value.empty() ? 0 : std::strtod(v.value.c_str(), &end);

        if(v.value.empty() || *end || errno || !(d > 0) || d > 1e9)
            return "timeout is a number of seconds, not '" + v.value + "'";

        o.timeout = d;

        return "";
    }

    if(n == "format") {
        if(v.value == "whole") { s.edits = jcode::format::whole; return ""; }
        if(v.value == "hunks") { s.edits = jcode::format::hunks; return ""; }

        return "format is whole or hunks, not '" + v.value + "'";
    }

    // `loop` is /mode build: `build` names the command, and this says
    // whether it runs between attempts.
    if(n == "loop") return onoff(s.build);
    if(n == "yes") {
        bool edits = false;

        if(v.value == "auto") { *o.leave = rules::leave::automatic; return ""; }

        if(!onoff(edits).empty()) return "yes is on, off or auto, not '" + v.value + "'";

        *o.leave = edits ? rules::leave::edits : rules::leave::ask;

        return "";
    }

    // **Said about a project, by name, or not at all**: anywhere else it
    // would be a yes to projects nobody was thinking of.
    if(n == "unattended") {
        if(!v.section) return "unattended is for a project's own section, [directory], in the config";

        return onoff(o.unattended);
    }
    // Nor this, about any: it is not to be on for having been left on.
    if(n == "bypass") return "bypass is not a setting: it is said each time, as --bypass";

    if(n == "protocol") {
        if(v.value == "openai") o.protocol = options::speech::openai;
        else if(v.value == "anthropic") o.protocol = options::speech::anthropic;
        else if(v.value == "by-url") o.protocol = options::speech::by_url;
        else return "protocol is openai, anthropic or by-url, not '" + v.value + "'";

        return "";
    }
    if(n == "cache") return onoff(o.cache);

    if(n == "warm") {
        if(!number(24 * 60)) return "warm is a number of minutes, or 0 for not at all, not '" + v.value + "'";

        o.warm = unsigned(u);

        return "";
    }

    if(n == "warm-every") {
        if(!number(299) || !u) return "warm-every is a number of seconds, less than the 300 that it is kept, not '" + v.value + "'";

        o.warm_every = unsigned(u);

        return "";
    }
    if(n == "stream") return onoff(o.stream);
    if(n == "color") return onoff(o.color);

    if(n == "colors" || n.compare(0, 6, "color-") == 0) {
        const std::string why = n == "colors" ? colours::choose(v.value, s.colours) : colours::choose(n.substr(6), v.value, s.colours);

        return why.empty() ? why : n + " " + why;
    }

    if(n == "mouse") return onoff(o.mouse);

    return "no such setting: " + n;
}

std::string grouped(unsigned long long n) {
    std::string s = std::to_string(n);

    for(std::size_t at = s.size(); at > 3; ) s.insert(at -= 3, 1, ',');

    return s;
}

std::string dollars(double d) {
    char text[64];

    std::snprintf(text, sizeof(text), d < 0.0995 ? "$%.3f" : "$%.2f", d);

    return text;
}

std::string config_path() {
    const char* x = std::getenv("XDG_CONFIG_HOME");

    if(x && x[0] == '/') return std::string(x) + "/juanaco/config";

    const char* h = std::getenv("HOME");

    if(h && *h) return std::string(h) + "/.config/juanaco/config";

    return "";
}

std::vector<std::string> skill_dirs(const options& o) {
    std::vector<std::string> all;

    // Not beside the config, which is closed to a model's commands: a skill may
    // come with a script.
    const char* const h = std::getenv("HOME");

    if(h && h[0] == '/') all.push_back(std::string(h) + "/.local/lib/juanaco/skills");

    all.insert(all.end(), o.skill_dirs.begin(), o.skill_dirs.end());

    return all;
}

config read_config(const std::string& path, const std::string& root,
                   std::string& error) {
    config c;

    if(path.empty()) return c;

    // Asked of stat() rather than the stream, which promises nothing about
    // errno: missing is fine, anything else that is not a readable file is
    // not.
    struct stat st;

    if(::stat(path.c_str(), &st) != 0) {
        if(errno == ENOENT) return c;

        error = path + ": " + std::strerror(errno);

        return c;
    }

    std::ifstream in(path.c_str());

    if(S_ISDIR(st.st_mode) || !in) {
        error = path + ": " + (S_ISDIR(st.st_mode) ? "a directory, not a file"
                                                    : "cannot be read");

        return c;
    }

    c.path = path;

    const std::string here = real_directory(root.empty() ? "." : root);

    struct section {
        std::string written;
        std::size_t depth = 0;
        std::vector<setting> settings;
    };

    std::vector<setting> top;

    // A deque, so `into` survives the next section being added.
    std::deque<section> matched;

    // Where the lines being read go: the top, a matching section, or nowhere.
    std::vector<setting>* into = &top;
    std::vector<setting> ignored;

    std::string line;

    for(unsigned int number = 1; std::getline(in, line); number++) {
        const std::string where = path + ":" + std::to_string(number);

        const std::size_t first = line.find_first_not_of(" \t\r");

        if(first == std::string::npos || line[first] == '#') continue;

        const std::size_t last = line.find_last_not_of(" \t\r");

        const std::string text = line.substr(first, last - first + 1);

        if(text[0] == '[') {
            if(text.size() < 3 || text.back() != ']') {
                error = where + ": a section is [directory]";

                return c;
            }

            std::string dir = text.substr(1, text.size() - 2);

            const char* h = std::getenv("HOME");

            if(dir[0] == '~' && (dir.size() == 1 || dir[1] == '/') && h)
                dir = h + dir.substr(1);

            const std::string real = real_directory(dir);

            const bool in_it =
                !real.empty() && !here.empty() &&
                (here == real || real == "/" ||
                 here.compare(0, real.size() + 1, real + "/") == 0);

            if(in_it) {
                section sec;

                sec.written = text.substr(1, text.size() - 2);
                sec.depth = real == "/" ? 0 : real.size();

                matched.push_back(sec);

                into = &matched.back().settings;
            }
            else {
                ignored.clear();

                into = &ignored;
            }

            continue;
        }

        const std::size_t eq = text.find('=');

        if(eq == std::string::npos || eq == 0) {
            error = where + ": not name = value";

            return c;
        }

        setting v;

        v.name = text.substr(0, text.find_last_not_of(" \t", eq - 1) + 1);

        const std::size_t value = text.find_first_not_of(" \t", eq + 1);

        v.value = value == std::string::npos ? "" : text.substr(value);
        v.where = where;
        v.section = into != &top;

        into->push_back(v);
    }

    // The order they apply in: the top, then the sections from the least
    // specific to the most. Stable, so two sections for one directory apply
    // in the order they were written.
    std::stable_sort(matched.begin(), matched.end(),
                     [](const section& a, const section& b) {
                         return a.depth < b.depth;
                     });

    c.settings = top;

    for(const section& sec : matched) {
        c.sections.push_back(sec.written);
        c.settings.insert(c.settings.end(), sec.settings.begin(),
                          sec.settings.end());
    }

    return c;
}

std::vector<std::string> words(const std::string& line) {
    std::vector<std::string> out;

    std::size_t i = 0;

    while(i < line.size()) {
        while(i < line.size() && line[i] == ' ') i++;

        const std::size_t start = i;

        while(i < line.size() && line[i] != ' ') i++;

        if(i > start) out.push_back(line.substr(start, i - start));
    }

    return out;
}

bool read_key(const std::string& command, std::string& key, std::string& why) {
    const std::vector<std::string> argv = words(command);

    if(argv.empty()) { why = "names no program"; return false; }

    std::string out, err;
    int status = 0;

    try { status = sys::run(argv, out, err); }
    catch(std::exception& e) {
        why = argv[0] + " could not be run: " + e.what();

        return false;
    }

    if(status != 0) {
        const std::string first = err.substr(0, err.find('\n'));

        why = argv[0] + " exited " + std::to_string(status) +
              (first.empty() ? std::string() : ": " + first);

        return false;
    }

    return one_token(out, argv[0] + " printed", key, why);
}

bool one_token(const std::string& out, const std::string& whose, std::string& key, std::string& why) {
    const std::size_t from = out.find_first_not_of(" \t\r\n");

    if(from == std::string::npos) { why = whose + " nothing"; return false; }

    const std::string got =
        out.substr(from, out.find_last_not_of(" \t\r\n") - from + 1);

    for(const char c : got)
        if((unsigned char)c <= ' ' || c == 0x7f) {
            why = whose + " more than one word, or a control "
                  "character; a key is one token";

            return false;
        }

    key = got;

    return true;
}

bool is_here(const std::string& url) {
    try {
        const std::string host = util::URL(url).get_host();

        return same_field(host, "localhost") || host == "::1" || host == "[::1]" ||
               (host.rfind("127.", 0) == 0 && host.find_first_not_of("0123456789.") == std::string::npos);
    }
    catch(std::exception&) { return false; }
}

bool may_carry_key(const std::string& url, std::string& why) {
    try {
        const util::URL u(url);

        const std::string scheme = u.get_protocol();

        if(scheme == "https") return true;

        if(scheme == "http" && is_here(url)) return true;

        why = "a key is sent only over https, or to this machine, and " + url +
              " is neither";
    }
    catch(std::exception& e) {
        why = "the url does not parse: " + std::string(e.what());
    }

    return false;
}

bool native(const options& o) {
    if(o.protocol != options::speech::by_url) return o.protocol == options::speech::anthropic;

    try { return same_field(util::URL(o.url).get_host(), "api.anthropic.com"); }
    catch(std::exception&) { return false; }    // which sending it will say
}

unsigned int most_tokens(const options& o, const state& s) {
    if(o.tokens || !native(o)) return o.tokens;

    for(const ai::openai::listing& l : s.offered)
        if(l.id == s.model && l.output) return l.output;

    return 32000;
}

util::http::fields sent_with(const std::string& key, const header_fields& headers, bool native) {
    util::http::fields out;

    if(!key.empty()) {
        if(native) out.add("x-api-key", key);
        else out.add("Authorization", "Bearer " + key);
    }

    for(const auto& h : headers) out.add(h.first, h.second);

    if(native && !out.has("anthropic-version")) out.add("anthropic-version", ai::anthropic::VERSION);

    return out;
}

listing_request ask_for_models(const std::string& url, const std::string& key,
                               const header_fields& headers, bool native)
{
    listing_request out{ url + "/models", sent_with(key, headers, native) };

    std::string host;

    try { host = util::URL(url).get_host(); }
    catch(std::exception&) { return out; }    // which sending it will say

    if(!native && !same_field(host, "api.anthropic.com")) return out;

    if(!out.send.has("anthropic-version")) out.send.add("anthropic-version", ai::anthropic::VERSION);

    out.url += "?limit=1000";

    return out;
}

}
}
}
