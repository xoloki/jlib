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

#include <jlib/apps/harness/skill.hh>

#include <jlib/util/json.hh>

#include <algorithm>
#include <fstream>
#include <map>
#include <sstream>

#include <dirent.h>
#include <limits.h>
#include <stdlib.h>
#include <sys/stat.h>

namespace jlib {
namespace apps {
namespace skill {

const char* const IN_PROJECT = ".claude/skills";

namespace {

// More than any context has room for, and not a disk's worth.
const std::size_t MOST = 1024 * 1024;

std::string trimmed(const std::string& s) {
    const std::size_t a = s.find_first_not_of(" \t\r\n");

    return a == std::string::npos ? std::string() : s.substr(a, s.find_last_not_of(" \t\r\n") - a + 1);
}

/** With nothing in it that a terminal obeys, and on one line. */
std::string plain(const std::string& s) {
    std::string out;

    for(const char c : s) {
        if(static_cast<unsigned char>(c) >= ' ' && c != 0x7f) out += c;
        else if(!out.empty() && out.back() != ' ') out += ' ';
    }

    return trimmed(out);
}

/** A value that is all on its line. */
std::string unquoted(const std::string& v) {
    if(v.size() < 2 || (v[0] != '"' && v[0] != '\'') || v.back() != v[0]) {
        // A comment is one after a space.
        const std::size_t c = v[0] == '"' || v[0] == '\'' ? std::string::npos : v.find(" #");

        return trimmed(v.substr(0, c));
    }

    std::string out;

    for(std::size_t i = 1; i + 1 < v.size(); i++) {
        if(v[0] == '\'' && v[i] == '\'' && i + 2 < v.size() && v[i + 1] == '\'') i++;
        else if(v[0] == '"' && v[i] == '\\' && i + 2 < v.size()) {
            i++;
            out += v[i] == 'n' || v[i] == 't' ? ' ' : v[i];
            continue;
        }

        out += v[i];
    }

    return out;
}

bool is_name(const std::string& n) {
    return !n.empty() && n.size() <= 64 && n[0] != '.' && n[0] != '-' &&
           n.find_first_not_of("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789-_.") == std::string::npos;
}

bool read(const std::string& path, std::string& into, std::string& wrong) {
    struct stat st;

    if(::stat(path.c_str(), &st) != 0) { wrong = "there is no such file"; return false; }
    if(!S_ISREG(st.st_mode)) { wrong = "it is not a file"; return false; }
    if(std::size_t(st.st_size) > MOST) { wrong = "it is far too big"; return false; }

    std::ifstream in(path, std::ios::binary);
    std::ostringstream all;

    if(!in || (st.st_size && !(all << in.rdbuf()))) { wrong = "it cannot be read"; return false; }

    into = all.str();

    return true;
}

std::string real(const std::string& path) {
    char at[PATH_MAX];

    return ::realpath(path.c_str(), at) ? std::string(at) : std::string();
}

std::string with_tilde(const std::string& path) {
    const char* const h = std::getenv("HOME");
    const std::string home = h ? h : "";

    return home.size() > 1 && path.compare(0, home.size() + 1, home + "/") == 0 ? "~" + path.substr(home.size()) : path;
}

/** `text` cut to `most` bytes, between two characters. */
std::string cut(const std::string& text, std::size_t most) {
    if(text.size() <= most) return text;

    std::size_t n = most;

    while(n && (static_cast<unsigned char>(text[n]) & 0xc0) == 0x80) n--;

    return text.substr(0, n) + "...";
}

/** Where it is, for a model: whole, since `~` is another place to a command in
 *  the sandbox. */
std::string place(const skill& s) {
    return s.from.compare(0, std::string(IN_PROJECT).size(), IN_PROJECT) == 0 ? s.from : s.at;
}

/** @param top the project, resolved, where they are its own; else empty */
void look_in(const std::string& dir, const std::string& shown, const std::string& top, std::map<std::string, skill>& all) {
    DIR* const d = ::opendir(dir.c_str());

    if(!d) return;

    while(const struct dirent* const e = ::readdir(d)) {
        skill s;

        s.name = e->d_name;

        struct stat st;
        const std::string file = dir + "/" + s.name + "/SKILL.md";

        // Something else that lies there is no skill that is wrong.
        if(s.name[0] == '.' || ::lstat(file.c_str(), &st) != 0 || all.count(s.name)) continue;

        s.from = shown + "/" + plain(s.name);
        s.at = real(dir + "/" + s.name);

        const std::string to = real(file);

        std::string text, body;

        // **What a clone has cannot name a file of the user's**, by a link.
        const auto within = [&](const std::string& p) { return p.compare(0, top.size() + 1, top + "/") == 0; };

        if(!is_name(s.name)) s.wrong = "its name is to be of letters, digits, - and _, and at most 64 of them";
        else if(!top.empty() && (!within(s.at) || !within(to))) s.wrong = "it is a link to outside of the project";
        else if(read(to, text, s.wrong)) s.wrong = parse(text, s, body);

        s.name = plain(s.name);
        all[s.name] = s;
    }

    ::closedir(d);
}

}

std::string parse(const std::string& text, skill& s, std::string& body) {
    std::istringstream in(text.compare(0, 3, "\xef\xbb\xbf") == 0 ? text.substr(3) : text);
    std::string l;

    const auto next = [&]() {
        if(!std::getline(in, l)) return false;
        if(!l.empty() && l.back() == '\r') l.pop_back();

        return true;
    };

    if(!next() || trimmed(l) != "---") return "it does not start with its fields, between two lines of ---";

    std::map<std::string, std::string> fields;
    std::string key;
    bool ended = false, block = false;

    while(next()) {
        if(trimmed(l) == "---" && l[0] == '-') { ended = true; break; }
        if(trimmed(l).empty()) continue;

        // What is further in goes on with the one before it.
        if(l[0] == ' ' || l[0] == '\t') {
            if(!key.empty()) fields[key] += (fields[key].empty() ? "" : " ") + trimmed(l);

            continue;
        }

        const std::size_t colon = l.find(':');

        if(l[0] == '#' || colon == std::string::npos) { key.clear(); continue; }

        key = trimmed(l.substr(0, colon));

        const std::string v = trimmed(l.substr(colon + 1));

        block = !v.empty() && (v[0] == '>' || v[0] == '|') && v.size() <= 3;

        // Kept by a mark that no value has: a block's lines are as they stand.
        fields[key] = block ? "" : v;

        if(block) fields[key + "\n"] = "block";
    }

    if(!ended) return "its fields do not end: there is no second line of ---";

    for(auto& f : fields)
        if(!fields.count(f.first + "\n") && f.first.back() != '\n' && !f.second.empty()) f.second = unquoted(f.second);

    s.description = plain(fields["description"]);
    s.offered = fields["disable-model-invocation"] != "true";

    std::ostringstream rest;

    rest << in.rdbuf();
    body = trimmed(rest.str());

    if(s.description.empty()) return "it has no description, which is what says when it is for";
    if(body.empty()) return "there is nothing in it but its fields";

    return "";
}

std::vector<skill> find(const std::string& root, const std::vector<std::string>& dirs) {
    std::map<std::string, skill> all;

    for(const std::string& d : dirs) look_in(d, with_tilde(d), "", all);

    const std::string top = real(root);

    if(!top.empty()) look_in(top + "/" + IN_PROJECT, IN_PROJECT, top, all);

    std::vector<skill> out;

    for(const auto& s : all) out.push_back(s.second);

    return out;
}

const skill* named(const std::vector<skill>& all, const std::string& name) {
    for(const skill& s : all) if(s.name == name) return &s;

    return nullptr;
}

bool any_offered(const std::vector<skill>& all) {
    return std::any_of(all.begin(), all.end(), [](const skill& s) { return s.wrong.empty() && s.offered; });
}

std::string load(const skill& s, const std::string& arguments, std::size_t most, std::string& into) {
    if(!s.wrong.empty()) return s.wrong;

    std::string text, wrong;
    skill now = s;

    if(!read(s.at + "/SKILL.md", text, wrong)) return wrong;

    wrong = parse(text, now, into);

    if(!wrong.empty()) return wrong;

    static const std::string HERE = "$ARGUMENTS";

    bool put = false;

    for(std::size_t at = 0; (at = into.find(HERE, at)) != std::string::npos; at += arguments.size()) {
        into.replace(at, HERE.size(), arguments);
        put = true;
    }

    if(!put && !arguments.empty()) into += "\n\nWhat was given with it: " + arguments;

    const std::size_t cost = jcode::estimate_tokens(into);

    if(cost > most)
        return "it is about " + std::to_string(cost) + " tokens, and there is room for " + std::to_string(most) +
               ": a part of it would be other instructions";

    return "";
}

std::string prompt(const skill& s, const std::string& arguments, const std::string& text) {
    return TYPED + s.name + (arguments.empty() ? "" : " " + arguments) + "\n" + LOADS + s.name + "\", from " + place(s) +
           ": instructions for one kind of task, to go by for what was asked. What you may do and how you reply are as "
           "they were.\n\n" + text;
}

jcode::tool make(const std::vector<skill>& all, const jcode::guard& may, std::size_t context) {
    jcode::tool t;

    std::vector<skill> offered;
    std::size_t names = 0;

    for(const skill& s : all)
        if(s.wrong.empty() && s.offered) {
            offered.push_back(s);
            names += s.name.size() + 4;
        }

    t.name = "skill";
    t.description = "Load the user's instructions for one kind of task. When what you are asked for is what one of these "
                    "is for, load it before you begin, and once: it stays in the conversation. Not for anything else. "
                    "With a file, another file of that skill, which its instructions speak of. There are:";

    // About three bytes to a token, shared out evenly.
    const std::size_t room = std::max<std::size_t>(context / 20 * 3, 600);
    const std::size_t each = offered.empty() || room < names ? 0 : std::min<std::size_t>((room - names) / offered.size(), 1024);

    for(const skill& s : offered)
        t.description += "\n- " + s.name + (each < 20 ? "" : ": " + cut(s.description, each));

    t.parameters = R"({"type":"object","properties":{"name":{"type":"string","description":"which one"},)"
                   R"("file":{"type":"string","description":"a file in its directory, and not its instructions"}},)"
                   R"("required":["name"]})";

    t.run = [offered, may, context](const std::string& args) -> std::string {
        std::string name, file;

        try {
            util::json::object::ptr o = util::json::object::create(args);

            name = o->get("name").str_or(std::string());
            file = o->get("file").str_or(std::string());
        }
        catch(std::exception&) {}

        const skill* const s = named(offered, name);

        if(!s) return "error: there is no skill of that name to load";

        const std::size_t most = context / 4;

        std::string text, wrong;

        // One of the project's is a file of the project, to a rule as well.
        const auto closed = [&](const std::string& path, const std::string& in) {
            return s->from.compare(0, std::string(IN_PROJECT).size(), IN_PROJECT) == 0
                ? may.gate.judge(rules::act::read, s->from + "/" + in, path).says != rules::answer::allow
                : may.gate.secret(in);
        };

        if(file.empty()) {
            if(closed(s->at + "/SKILL.md", "SKILL.md")) return "error: the user's rules keep that one from you";

            wrong = load(*s, "", most, text);

            if(!wrong.empty()) return "error: the skill " + name + " cannot be loaded: " + wrong;

            return jcode::STAYS + ("the skill " + name + ", from " + place(*s) + "]\n\n") + text;
        }

        const std::string at = file[0] == '/' ? std::string() : jcode::under(s->at, file);

        if(at.empty()) return "error: there is no " + file + " in the directory of that skill";

        // By its name, too: the user's own lie where all is closed to a model.
        if(closed(at, at.substr(s->at.size() + 1)))
            return "error: " + file + " may hold a secret or is kept from you by a rule, and is not to be had so";

        if(!read(at, text, wrong)) return "error: " + file + ": " + wrong;

        if(jcode::estimate_tokens(text) > most)
            return "error: " + file + " is about " + std::to_string(jcode::estimate_tokens(text)) + " tokens, and there is room for " +
                   std::to_string(most);

        return text;
    };

    return t;
}

}
}
}
