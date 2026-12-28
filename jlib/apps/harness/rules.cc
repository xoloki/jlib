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

#include <jlib/apps/harness/rules.hh>

#include <algorithm>
#include <cstdlib>

#include <limits.h>
#include <stdlib.h>

namespace jlib {
namespace apps {
namespace rules {

std::vector<std::string> parts_of(const std::string& command) {
    std::vector<std::string> out{ command };

    for(std::size_t at = 0; at < command.size(); ) {
        const std::size_t end = std::min(command.find_first_of(";|&`(){}\n\r", at), command.size());
        const std::string part = command.substr(at, end - at);
        const std::size_t from = part.find_first_not_of(" \t");

        if(from != std::string::npos) out.push_back(part.substr(from, part.find_last_not_of(" \t") - from + 1));

        at = end + 1;
    }

    return out;
}

namespace {

const std::string::size_type NONE = std::string::npos;

/** ASCII only: a name in another alphabet is matched as it is written. */
char lower(char c) { return c >= 'A' && c <= 'Z' ? char(c - 'A' + 'a') : c; }

/**
 * Whether `pattern` matches all of `text`.
 *
 * By rows, one for each character of the pattern, and not by trying and going
 * back: the text may be a name that a model made up, and a pattern with a few
 * stars in it takes for ever on the wrong one the other way.
 *
 * @param path `*` and `?` stop at a `/`, and only `**` does not
 */
bool match(const std::string& pattern, const std::string& text, bool path, bool nocase) {
    std::vector<char> now(text.size() + 1, 0);

    now[0] = 1;

    for(std::size_t i = 0; i < pattern.size(); i++) {
        std::vector<char> next(text.size() + 1, 0);

        if(pattern[i] == '*') {
            const bool any = !path || (i + 1 < pattern.size() && pattern[i + 1] == '*');

            if(any && path) {
                i++;

                // `**/` is any number of directories, and none is a number:
                // `src/**/a.c` is `src/a.c` too.
                if(i + 1 < pattern.size() && pattern[i + 1] == '/' &&
                   (i < 2 || pattern[i - 2] == '/'))
                {
                    i++;

                    for(std::size_t k = 0; k <= text.size(); k++) {
                        next[k] = now[k];

                        for(std::size_t j = 0; j < k && !next[k]; j++)
                            if(now[j] && text[k - 1] == '/') next[k] = 1;
                    }

                    now = next;

                    continue;
                }
            }

            for(std::size_t k = 0; k <= text.size(); k++)
                next[k] = now[k] || (k && next[k - 1] && (any || text[k - 1] != '/'));
        }
        else
            for(std::size_t k = 1; k <= text.size(); k++) {
                const char p = pattern[i], c = text[k - 1];

                next[k] = now[k - 1] &&
                          (p == c || (nocase && lower(p) == lower(c)) ||
                           (p == '?' && (!path || c != '/')));
            }

        now = next;
    }

    return now[text.size()];
}

/** Whether `r` is about `target`, a path from the root. */
bool covers(const rule& r, const std::string& target) {
    std::string p = r.pattern;

    // See gate, on what is read widely and what is not.
    const bool careful = r.says != answer::allow;
    const bool directory = p.back() == '/';

    if(directory) p.pop_back();

    const bool anchored = p.find('/') != NONE;

    if(p.compare(0, 2, "./") == 0) p = p.substr(2);

    // The target and each directory it is in, from the root down.
    for(std::size_t end = 0; end != NONE && end <= target.size(); ) {
        end = target.find('/', end);

        const bool whole = end == NONE;

        if(!whole || !directory) {
            const std::string upto = target.substr(0, end);
            const std::size_t slash = upto.rfind('/');

            if((whole || careful || directory) &&
               match(p, anchored || slash == NONE ? upto : upto.substr(slash + 1), true, careful))
                return true;
        }

        if(!whole) end++;
    }

    // `deny = edit out/` is about a file called `out` as well: it may be one
    // that is to be made, and that is the careful way to read it.
    if(directory && careful) {
        const std::size_t slash = target.rfind('/');

        return match(p, anchored || slash == NONE ? target : target.substr(slash + 1), true, true);
    }

    return false;
}

std::string in_words(const rule& r) {
    return std::string("`") + spell(r.says) + " = " + spell(r.what) + " " + r.pattern + "`" +
           (r.where.empty() ? std::string() : ", " + r.where);
}

/** `text` in a regular expression, as itself. */
std::string literal(const std::string& text) {
    std::string out;

    for(const char c : text) {
        if(std::string(".^$*+?()[]{}|\\").find(c) != NONE) out += '\\';

        out += c;
    }

    return out;
}

/** A letter in a regular expression, for a rule that takes no notice of case. */
std::string either(char c, bool careful) {
    if(careful && ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z')))
        return std::string("[") + lower(c) + char(lower(c) - 'a' + 'A') + "]";

    return literal(std::string(1, c));
}

/** What covers() says, for paths under `root`, as a regular expression. */
std::string regex_for(const rule& r, const std::string& root) {
    std::string p = r.pattern;

    const bool careful = r.says != answer::allow;
    const bool directory = p.back() == '/';

    if(directory) p.pop_back();

    const bool anchored = p.find('/') != NONE;

    if(p.compare(0, 2, "./") == 0) p = p.substr(2);

    std::string out = "^" + literal(root == "/" ? "" : root) + "/" + (anchored ? "" : "(.*/)?");

    for(std::size_t i = 0; i < p.size(); i++) {
        const char c = p[i];

        if(c == '*' && i + 1 < p.size() && p[i + 1] == '*') {
            // As match() has it: any number of directories, or anything.
            const bool whole = i + 2 < p.size() && p[i + 2] == '/' && (i == 0 || p[i - 1] == '/');

            out += whole ? "(.*/)?" : ".*";
            i += whole ? 2 : 1;
        }
        else if(c == '*') out += "[^/]*";
        else if(c == '?') out += "[^/]";
        else out += either(c, careful);
    }

    return out + (careful ? "(/.*)?$" : directory ? "/.*$" : "$");
}

/**
 * Close what `r` is about, and have what is above that stay where it is (#636).
 *
 * As far as the pattern says which that is. A name is closed wherever it goes,
 * and to hold all that a star could be would be to hold what is no part of it:
 * one is taken for a name with a star in it, which most likely nothing has.
 */
void close_all_of(const rule& r, const std::string& root, std::vector<closure>& into) {
    into.push_back({ false, regex_for(r, root) });

    const std::string p = r.pattern.compare(0, 2, "./") == 0 ? r.pattern.substr(2) : r.pattern;

    for(const closure& c : keep_above(root, p.substr(0, p.find_last_not_of('/') + 1))) into.push_back(c);
}

/** Whether a shell would take all of `command` for one, with nothing in it that
 *  is another or goes to a file. By the characters and not by the quotes round
 *  them: to be wrong about those is to be asked once more. */
bool single(const std::string& command) {
    return command.find_first_of(";|&<>`$(){}\n\r\\") == NONE;
}

/** Whether `r`, which is about running, is about `command`. */
bool runs(const rule& r, const std::string& command) {
    if(r.says == answer::allow)
        return match(r.pattern, command, false, false) &&
               (r.pattern.find('*') == NONE || single(command));

    for(const std::string& part : parts_of(command))
        if(match(r.pattern, part, false, true)) return true;

    return false;
}

/** Whether `r`, which is about pages, is about the one at `url`. */
bool leads_to(const rule& r, const std::string& url) {
    const bool careful = r.says != answer::allow;

    const std::size_t from = url.find("://") == NONE ? 0 : url.find("://") + 3;
    const std::size_t end = std::min(url.find_first_of("/?", from), url.size());

    std::string host = url.substr(from, end - from);

    host = host.substr(0, host.find(':', host[0] == '[' ? host.find(']') : 0));

    const std::size_t slash = r.pattern.find('/');
    const std::string its = r.pattern.substr(0, slash);

    if(!match(its, host, false, true) && !(careful && match("*." + its, host, false, true))) return false;

    if(slash == NONE) return true;

    // From the start of where it is, and for what holds back all that is below.
    const std::string at = r.pattern.substr(slash), path = end < url.size() ? url.substr(end) : "/";

    return match(at, path, false, careful) || (careful && match(at + "*", path, false, true));
}

/** What is shown to anyone, see shown_to_anyone(). */
const char* const SHOWN[] = { ".env.example", ".env.sample", ".env.template", ".env.dist", "*.pub" };

/** Whether an `allow` was written with what `held` is about in mind. */
bool names(const rule& allow, const rule& held) {
    return allow.pattern == held.pattern ||
           (allow.pattern.find_first_of("*?") == NONE && allow.pattern.back() != '/');
}

/** What a project shows people so that they can make their own, and the half
 *  of a key that is given out. */
bool shown_to_anyone(const std::string& target) {
    const std::string name = target.substr(target.rfind('/') + 1);

    for(const char* const shown : SHOWN)
        if(match(shown, name, true, false)) return true;

    return false;
}

/** `$variable/juanaco`, or under `~/home` without it. */
void add_private(std::vector<std::string>& into, const char* variable, const char* home) {
    const char* const x = std::getenv(variable);
    const char* const h = std::getenv("HOME");

    std::string dir;

    if(x && x[0] == '/') dir = x;
    else if(h && *h) dir = std::string(h) + home;
    else return;

    dir += "/juanaco";

    into.push_back(dir);

    char real[PATH_MAX];

    if(::realpath(dir.c_str(), real) && dir != real) into.push_back(real);
}

}

const char* const BY_LEAVE = "auto";

const char* spell(leave l) {
    switch(l) {
    case leave::ask:       return "ask";
    case leave::edits:     return "edits";
    case leave::automatic: return "auto";
    }

    return "?";
}

const char* spell(act a) {
    switch(a) {
    case act::read: return "read";
    case act::edit: return "edit";
    case act::run:  return "run";
    case act::fetch: return "fetch";
    case act::outside: return "outside";
    }

    return "?";
}

const char* in_question(act a) {
    return a == act::outside ? "run OUTSIDE the sandbox:" : spell(a);
}

const char* spell(answer a) {
    switch(a) {
    case answer::allow: return "allow";
    case answer::ask:   return "ask";
    case answer::deny:  return "deny";
    }

    return "?";
}

std::string parse(answer says, const std::string& text, const std::string& where,
                  rule& into)
{
    const std::string name = spell(says);

    const std::size_t space = text.find_first_of(" \t");
    const std::string what = text.substr(0, space);

    const std::size_t from = space == NONE ? NONE : text.find_first_not_of(" \t", space);

    if((what != "read" && what != "edit" && what != "run" && what != "outside" && what != "fetch") || from == NONE)
        return name + " is read, edit, run, outside or fetch and then a pattern, not '" + text + "'";

    into.says = says;
    into.what = what == "read" ? act::read : what == "edit" ? act::edit : what == "run" ? act::run : what == "outside" ? act::outside : act::fetch;
    into.pattern = text.substr(from, text.find_last_not_of(" \t") - from + 1);
    into.where = where;

    if(into.what == act::run || into.what == act::outside) return "";

    if(into.what == act::fetch) {
        std::string& p = into.pattern;

        if(p.compare(0, 8, "https://") == 0) p = p.substr(8);

        if(p.empty() || p[0] == '/' || p.find("://") != NONE || p.find_first_of(" \t@:") < p.find('/'))
            return name + " fetch is a host, docs.python.org or *.python.org, and maybe where on it, not '" + text + "'";

        return "";
    }

    const std::string& p = into.pattern;

    if(p[0] == '/' || p[0] == '~')
        return name + " is about files in the project, so " + p + " would match none: a "
               "pattern is a name, or a path from the project's root";

    for(std::size_t at = 0; at != NONE; ) {
        const std::size_t end = p.find('/', at);

        if(p.substr(at, end == NONE ? NONE : end - at) == "..")
            return name + " is about files in the project, so " + p + " would match none: "
                   "it has a .. in it";

        // A path has one slash between names, and a lone `.` only in front.
        if((end == at) || (at && p.substr(at, end == NONE ? NONE : end - at) == "."))
            return name + " would match nothing: " + p + " is not how a path is written";

        at = end == NONE || end + 1 == p.size() ? NONE : end + 1;
    }

    if(p == "." || p == "./")
        return name + " " + what + " " + p + ": for everything, use **";

    return "";
}

bool matches(const std::string& pattern, const std::string& path) {
    rule r;

    return parse(answer::allow, "read " + pattern, "", r).empty() && covers(r, path);
}

const ruling& stricter(const ruling& a, const ruling& b) {
    return int(b.says) > int(a.says) || (b.says == a.says && a.why.empty()) ? b : a;
}

std::vector<std::string> own_directories() {
    std::vector<std::string> all;

    add_private(all, "XDG_CONFIG_HOME", "/.config");
    add_private(all, "XDG_DATA_HOME", "/.local/share");

    return all;
}

gate::gate() : m_private(own_directories()) {

    // Not `id_*`, which is half of anybody's id_map.cc.
    for(const char* const secret : { ".env", ".env.*", "*.pem", "*.key", "*.p12", "*.pfx",
                                     "*.jks", "*.keystore", "id_rsa*", "id_dsa*", "id_ecdsa*",
                                     "id_ed25519*", ".netrc", ".npmrc", ".pypirc",
                                     ".git-credentials", ".ssh/", ".aws/", ".gnupg/" })
        hold(act::read, secret, "it may hold a secret");

    for(const char* const instructions : { "AGENTS.md", "CLAUDE.md" })
        hold(act::edit, instructions, "it is instructions to every later session");

    // The project's skills (#532), and what else is there for another harness:
    // a hook is a command that nobody is asked about. **All of the directory**,
    // or one that was made ready elsewhere is moved to where it is.
    hold(act::edit, ".claude/", "it is instructions to later sessions, or runs in them");
}

void gate::hold(act what, const std::string& pattern, const std::string& why) {
    rule r;

    r.says = answer::ask;
    r.what = what;
    r.pattern = pattern;
    r.where = why;

    m_held.push_back(r);
}

ruling gate::judge(act what, const std::string& target, const std::string& full) const {
    const bool file = what == act::read || what == act::edit;

    if(file) {
        rule git;

        git.says = answer::deny;
        git.pattern = ".git";

        if(covers(git, target))
            return { answer::deny, "nothing in .git is a model's to touch" };

        for(const std::string& dir : m_private)
            if(full == dir || full.compare(0, dir.size() + 1, dir + "/") == 0)
                return { answer::deny, "it is juanaco's own" };
    }

    // The user's, the strictest that matches.
    const rule* said = 0;
    std::vector<const rule*> allowed;

    for(const rule& r : m_rules) {
        // What is not to be run is not to be run outside either.
        if(r.what != what && !(what == act::outside && r.what == act::run && r.says != answer::allow)) continue;

        if(!(file ? covers(r, target) : what == act::fetch ? leads_to(r, target) : runs(r, target))) continue;

        if(r.says == answer::allow) allowed.push_back(&r);

        if(!said || int(r.says) > int(said->says)) said = &r;
    }

    // Whatever is done without asking else: nothing holds it.
    if(what == act::outside) return { said ? said->says : answer::ask, said ? in_words(*said) : "", true };

    if(said && said->says != answer::allow) return { said->says, in_words(*said) };

    for(const rule& held : m_held) {
        if(held.what != what || !covers(held, target)) continue;

        bool harmless = what == act::read && shown_to_anyone(target);

        for(const rule* a : allowed) if(names(*a, held)) harmless = true;

        if(!harmless) return { answer::ask, held.where };
    }

    if(said) return { answer::allow, in_words(*said) };

    const leave now = *m_leave;

    if(what == act::read || (what == act::edit && now != leave::ask) ||
       (what == act::run && !m_build.empty() && target == m_build))
        return { answer::allow, "" };

    if(!file && now == leave::automatic) return { answer::allow, BY_LEAVE };

    return { answer::ask, "" };
}

closure close_path(const std::string& path) {
    return { false, "^" + literal(path) + "(/.*)?$" };
}

std::vector<closure> keep_above(const std::string& root, const std::string& path) {
    std::vector<closure> out;

    std::string at = "^" + literal(root == "/" ? "" : root) + "/";

    for(const char c : path) {
        if(c == '/') out.push_back({ false, at + "$", true });

        at += either(c, true);
    }

    return out;
}

std::vector<closure> gate::closed(act what, const std::string& root, const memory& known, bool ours) const {
    std::vector<closure> out;

    const auto close = [&](const rule& r) { close_all_of(r, root, out); };
    const auto open = [&](const std::string& pattern) {
        rule r;

        r.says = answer::allow;
        r.pattern = pattern;

        out.push_back({ true, regex_for(r, root) });
    };

    if(ours) {
        // The ones that an `allow` has by the very pattern first, since the
        // others may be about the same file; see judge().
        for(const bool same : { true, false })
            for(const rule& h : m_held) {
                if(h.what != what) continue;

                const bool written = std::any_of(m_rules.begin(), m_rules.end(), [&](const rule& r) {
                    return r.what == what && r.says == answer::allow && r.pattern == h.pattern;
                });

                if(written != same) continue;

                close(h);

                if(written) open(h.pattern);
            }

        if(what == act::read) for(const char* const shown : SHOWN) open(shown);

        for(const rule& r : m_rules)
            if(r.what == what && r.says == answer::allow && r.pattern.find_first_of("*?") == NONE &&
               r.pattern.back() != '/') open(r.pattern);
    }

    for(const rule& r : m_rules) if(r.what == what && r.says == answer::ask) close(r);

    // By the file, as it was agreed to.
    for(const std::string& g : known.granted) {
        const std::string one = std::string(spell(what)) + " ";

        if(g.compare(0, one.size(), one) == 0)
            out.push_back({ true, "^" + literal(root + "/" + g.substr(one.size())) + "$" });
    }

    for(const closure& c : denied(what, root)) out.push_back(c);

    return out;
}

std::vector<closure> gate::denied(act what, const std::string& root) const {
    std::vector<closure> out;

    for(const rule& r : m_rules)
        if(r.what == what && r.says == answer::deny) close_all_of(r, root, out);

    return out;
}

ruling gate::judge_call(const std::string& call) const {
    const rule* said = 0;

    for(const rule& r : m_rules)
        if(r.what == act::run && match(r.pattern, call, false, r.says != answer::allow) && (!said || int(r.says) > int(said->says)))
            said = &r;

    ruling out;

    out.says = said ? said->says : answer::ask;
    out.why = said ? in_words(*said) : "";
    out.out = true;

    return out;
}

bool gate::secret(const std::string& target, const std::string& full) const {
    for(const rule& held : m_held)
        if(held.what == act::read && covers(held, target)) return !shown_to_anyone(target);

    for(const rule& r : m_rules)
        if(r.what == act::read && r.says != answer::allow && covers(r, target)) return true;

    return judge(act::read, target, full).says == answer::deny;
}

std::vector<std::string> gate::allowed(act what) const {
    std::vector<std::string> out;

    for(const rule& r : m_rules) if(r.what == what && r.says == answer::allow) out.push_back(r.pattern);

    return out;
}

std::vector<std::string> gate::describe() const {
    std::vector<std::string> out{ "deny   read, edit  .git/, and juanaco's own config and sessions" };

    const auto line = [](answer says, const std::string& what, const std::string& rest) {
        std::string l = spell(says);

        l.resize(7, ' ');
        l += what;
        l.resize(l.size() < 19 ? 19 : l.size() + 1, ' ');

        return l + rest;
    };

    for(const answer says : { answer::deny, answer::ask })
        for(const rule& r : m_rules)
            if(r.says == says)
                out.push_back(line(says, spell(r.what), r.pattern + "   (" + r.where + ")"));

    // Our own, those with one reason on one line.
    for(std::size_t i = 0; i < m_held.size(); ) {
        std::string all;

        const rule& first = m_held[i];

        for(; i < m_held.size() && m_held[i].where == first.where && m_held[i].what == first.what; i++)
            all += (all.empty() ? "" : ", ") + m_held[i].pattern;

        out.push_back(line(answer::ask, spell(first.what), all + ": " + first.where));
    }

    for(const rule& r : m_rules)
        if(r.says == answer::allow)
            out.push_back(line(r.says, spell(r.what), r.pattern + "   (" + r.where + ")"));

    if(!m_build.empty()) out.push_back(line(answer::allow, "run", m_build + ": the build"));

    const leave now = *m_leave;

    out.push_back(std::string("and otherwise a read is allowed, an edit is ") +
                  (now == leave::ask ? "asked about" : now == leave::edits ? "allowed (yes)" : "allowed (auto)") +
                  ", and a command is " + (now == leave::automatic ? "allowed (auto), where it is confined" : "asked about") +
                  ", and a page " + (now == leave::automatic ? "allowed (auto), unless its address is long" : "by its site"));

    return out;
}

}
}
}
