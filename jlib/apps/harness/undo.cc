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

#include <jlib/apps/harness/undo.hh>

#include <jlib/sys/sys.hh>

#include <algorithm>
#include <cerrno>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <set>
#include <sstream>
#include <stdexcept>

#include <dirent.h>
#include <fcntl.h>
#include <limits.h>
#include <sys/stat.h>
#include <unistd.h>

#if defined(__APPLE__)
#include <sys/clonefile.h>
#endif

namespace fs = std::filesystem;

namespace jlib {
namespace apps {
namespace undo {

/** A snapshot, and what there was on both sides of the prompt. */
struct history::entry {
    std::string at;
    listing before, after;
    std::string staged;     ///< what was in git's index afterwards
    bool ended = false;
};

namespace {

const char* const GIT = ".git/";

bool in_git(const std::string& name) { return name.compare(0, 5, GIT) == 0; }

/** That `git status` writes in, so it says nothing by itself. */
bool is_index(const std::string& name) { return name == ".git/index" || name == ".git/index.lock"; }

void walk(const std::string& top, const std::string& in, listing& into) {
    DIR* const d = ::opendir((top + "/" + in).c_str());

    if(!d) return;

    std::vector<std::string> inner;

    while(const struct dirent* const e = ::readdir(d)) {
        const std::string name = e->d_name;

        if(name == "." || name == "..") continue;

        struct stat st;
        const std::string path = in + name;

        if(::lstat((top + "/" + path).c_str(), &st) != 0) continue;

        stamp s;

        s.mode = st.st_mode;

        // When something was last put in a directory is no change to it.
        if(S_ISDIR(st.st_mode)) {
            into[path + "/"] = s;
            inner.push_back(path + "/");

            continue;
        }

        s.size = std::uint64_t(st.st_size);
#if defined(__APPLE__)
        s.changed = std::int64_t(st.st_mtimespec.tv_sec) * 1000000000 + st.st_mtimespec.tv_nsec;
#else
        s.changed = std::int64_t(st.st_mtim.tv_sec) * 1000000000 + st.st_mtim.tv_nsec;
#endif
        into[path] = s;
    }

    ::closedir(d);

    for(const std::string& i : inner) walk(top, i, into);
}

listing list(const std::string& top) {
    listing l;

    walk(top, "", l);

    return l;
}

/** The names that are not the same in both. */
std::set<std::string> differ(const listing& a, const listing& b) {
    std::set<std::string> out;

    for(const auto& [name, s] : a) {
        const auto i = b.find(name);

        if(i == b.end() || !(i->second == s)) out.insert(name);
    }

    for(const auto& [name, s] : b) if(!a.count(name)) out.insert(name);

    return out;
}

void save(const std::string& path, const listing& l) {
    std::ofstream out(path + ".new", std::ios::binary);

    // A name can have a line break in it and not a NUL.
    for(const auto& [name, s] : l) out << s.size << ' ' << s.changed << ' ' << s.mode << ' ' << name << '\0';

    out.close();

    if(!out || std::rename((path + ".new").c_str(), path.c_str()) != 0) throw std::runtime_error("cannot write " + path);
}

bool load(const std::string& path, listing& l) {
    std::ifstream in(path, std::ios::binary);

    if(!in) return false;

    for(std::string one; std::getline(in, one, '\0'); ) {
        std::istringstream f(one);
        stamp s;

        if(!(f >> s.size >> s.changed >> s.mode) || f.get() != ' ') return false;

        l[one.substr(std::size_t(f.tellg()))] = s;
    }

    return true;
}

/** What is staged, by what it is. Nothing of the project's own is run for it. */
std::string staged_in(const std::string& root) {
    std::string out, err;

    try {
        if(sys::run({ "git", "-C", root, "-c", "core.fsmonitor=false", "ls-files", "-s", "-z" }, out, err) != 0) return "";
    }
    catch(std::exception&) { return ""; }

    return out;
}

/** Make `to` of `from`, a file or all of a directory. @return why not, or empty */
std::string clone(const std::string& from, const std::string& to) {
#if defined(__APPLE__)
    if(::clonefile(from.c_str(), to.c_str(), CLONE_NOFOLLOW) == 0) return "";

    if(errno == EXDEV) return "the project is on another disk than juanaco's own directory";
    if(errno == ENOTSUP) return "the disk that it is on cannot make them";

    return std::strerror(errno);
#else
    (void)from;
    (void)to;

    return "there are only some on macOS so far";
#endif
}

std::string parent_of(const std::string& name) {
    const std::size_t slash = name.rfind('/', name.size() < 2 ? 0 : name.size() - 2);

    return slash == std::string::npos ? "" : name.substr(0, slash);
}

/**
 * Whether the directory that `name` is in is where it says.
 *
 * **This runs outside of the sandbox**, and a model could have put a link to
 * somewhere else in place of a directory: what is written through that is not in
 * the project.
 */
bool in_place(const std::string& root, const std::string& name) {
    const std::string dir = parent_of(name);
    char at[PATH_MAX];

    return ::realpath((root + (dir.empty() ? "" : "/" + dir)).c_str(), at) &&
        std::string(at) == root + (dir.empty() ? "" : "/" + dir);
}

std::string numbered(unsigned n) {
    char text[16];

    std::snprintf(text, sizeof(text), "%06u", n);

    return text;
}

void remove(const std::string& path) {
    std::error_code ignored;

    fs::remove_all(path, ignored);
}

}

std::string spell(const plan& p) {
    std::size_t counts[3] = { 0, 0, 0 };

    for(const change& c : p.files) if(c.name.back() != '/') counts[int(c.what)]++;

    std::string out;

    const auto add = [&](std::size_t n, const char* what) {
        if(n) out += (out.empty() ? "" : ", ") + std::to_string(n) + " " + what;
    };

    add(counts[0], "changed");
    add(counts[1], "made");
    add(counts[2], "deleted");

    if(p.git) out += (out.empty() ? "" : ", ") + std::string("and what git has");

    return out.empty() ? "nothing" : out;
}

history::history(const std::string& dir, const std::string& root) : m_dir(dir) {
    char at[PATH_MAX];

    m_root = ::realpath(root.c_str(), at) ? at : "";
}

std::vector<history::entry> history::entries(const std::string& in) const {
    std::vector<std::string> names;
    std::error_code failed;

    for(const fs::directory_entry& e : fs::directory_iterator(in, failed)) {
        const std::string name = e.path().filename();

        if(name.find_first_not_of("0123456789") == std::string::npos) names.push_back(name);
    }

    std::sort(names.begin(), names.end());

    std::vector<entry> out;

    for(const std::string& n : names) {
        entry e;

        e.at = in + "/" + n;

        if(!load(e.at + "/before", e.before)) continue;

        // Not there when juanaco did not live to see the end of the prompt.
        e.ended = load(e.at + "/after", e.after);

        std::ifstream f(e.at + "/staged", std::ios::binary);
        std::ostringstream all;

        all << f.rdbuf();
        e.staged = all.str();

        out.push_back(e);
    }

    return out;
}

std::string history::make(const std::string& at) const {
    std::error_code failed;

    fs::create_directories(at, failed);

    if(failed) return "cannot make " + at + ": " + failed.message();

    ::chmod(m_dir.c_str(), 0700);

    const std::string why = clone(m_root, at + "/tree");

    if(why.empty()) {
        try { save(at + "/before", known(list(at + "/tree"))); return ""; }
        catch(std::exception& e) { remove(at); return e.what(); }
    }

    remove(at);

    return why;
}

void history::settle(const std::string& at) const {
    std::ofstream(at + "/staged", std::ios::binary) << staged_in(m_root);

    save(at + "/after", here());
}

/**
 * **What was put back has the time of when it was, and is what it was before
 * all the same.** So that is written down, the new stamp and the old, and every
 * listing is made with the old one: else the next undo would take the file for
 * somebody else's.
 */
listing history::known(listing l) const {
    listing now, then;

    if(!load(m_dir + "/times.now", now) || !load(m_dir + "/times.then", then)) return l;

    for(const auto& [name, s] : now) {
        const auto i = l.find(name), t = then.find(name);

        if(i != l.end() && t != then.end() && i->second == s) i->second = t->second;
    }

    return l;
}

listing history::here() const { return known(list(m_root)); }

std::string history::begin() {
    if(m_now.empty()) m_missing = start();

    return m_missing;
}

std::string history::start() {
    if(m_root.empty()) return "there is no project";

    if((m_dir + "/").compare(0, m_root.size() + 1, m_root == "/" ? "/" : m_root + "/") == 0)
        return "the project has juanaco's own directory in it";

    // What was undone cannot be done again once something else is.
    remove(m_dir + "/undone");

    const std::vector<entry> all = entries(m_dir);

    unsigned next = 1;

    if(!all.empty()) next = unsigned(std::stoul(all.back().at.substr(all.back().at.rfind('/') + 1))) + 1;

    const std::string at = m_dir + "/" + numbered(next);
    const std::string why = make(at);

    if(!why.empty()) return why;

    m_now = at;

    for(std::size_t i = 0; i + (MOST - 1) < all.size(); i++) remove(all[i].at);

    return "";
}

void history::end() {
    if(m_now.empty()) return;

    const std::string at = m_now;

    m_now.clear();

    try { settle(at); }
    catch(std::exception&) { return; }

    listing before, after;

    if(!load(at + "/before", before) || !load(at + "/after", after)) return;

    for(const std::string& n : differ(before, after)) if(!is_index(n)) return;

    // The index alone: by what is in it. Asked of the snapshot, which is a
    // repository as much as this is.
    std::ifstream f(at + "/staged", std::ios::binary);
    std::ostringstream now;

    now << f.rdbuf();

    if(staged_in(at + "/tree") == now.str()) remove(at);
}

unsigned history::size() const { return unsigned(entries(m_dir).size()); }

plan history::compare(const std::vector<entry>& of) const {
    plan p;

    if(of.empty()) return p;

    p.prompts = unsigned(of.size());

    const listing now = here();

    // What the prompts changed, and what was changed between them and since.
    std::set<std::string> theirs, others;
    bool staged_since = false;

    for(std::size_t i = 0; i < of.size(); i++) {
        const listing& next = i + 1 < of.size() ? of[i + 1].before : now;
        const listing& after = of[i].ended ? of[i].after : next;

        for(const std::string& n : differ(of[i].before, after)) theirs.insert(n);
        for(const std::string& n : differ(after, next)) others.insert(n);

        if(of[i].ended && i + 1 == of.size()) staged_since = staged_in(m_root) != of[i].staged;
    }

    const listing& was = of.front().before;
    bool git = false, since = staged_since;

    for(const std::string& n : others) if(in_git(n) && !is_index(n)) since = true;

    // Which any `git status` writes in.
    const bool restaged = staged_in(of.front().at + "/tree") != staged_in(m_root);

    for(const std::string& n : theirs) {
        if(is_index(n) && !restaged) continue;

        const auto then = was.find(n), here = now.find(n);

        // Changed and changed back.
        if(then == was.end() && here == now.end()) continue;
        if(then != was.end() && here != now.end() && then->second == here->second) continue;

        // One thing, of which a part put back is a broken one.
        if(in_git(n)) { git = true; continue; }

        if(others.count(n)) { if(n.back() != '/') p.kept.push_back(n); continue; }

        p.files.push_back({ n, then == was.end() ? kind::made : here == now.end() ? kind::gone : kind::changed });
    }

    p.git = git && !since;
    p.git_kept = git && since;

    return p;
}

void history::put_back(plan& p, const entry& to) const {
    std::vector<change> all = p.files;

    if(p.git) {
        const listing now = here();

        for(const std::string& n : differ(to.before, now))
            if(in_git(n)) all.push_back({ n, !to.before.count(n) ? kind::made : !now.count(n) ? kind::gone : kind::changed });
    }

    const auto wrong = [&](const std::string& name, const std::string& why) { p.failed.push_back(name + ": " + why); };

    // What was made goes first, a file before the directory that it is in: one
    // may be a link where a directory was.
    std::sort(all.begin(), all.end(), [](const change& a, const change& b) { return a.name < b.name; });

    for(auto c = all.rbegin(); c != all.rend(); ++c) {
        if(c->what != kind::made) continue;

        const std::string path = m_root + "/" + c->name;

        if(!in_place(m_root, c->name)) { wrong(c->name, "it is not in the project"); continue; }

        if(c->name.back() == '/') {
            // Somebody else has something in it, and that is no failure.
            if(::rmdir(path.c_str()) != 0 && errno != ENOTEMPTY && errno != ENOENT) wrong(c->name, std::strerror(errno));
        }
        else if(::unlink(path.c_str()) != 0 && errno != ENOENT) wrong(c->name, std::strerror(errno));
    }

    listing back;

    // And then from the top down.
    for(const change& c : all) {
        if(c.what == kind::made) continue;

        const std::string path = m_root + "/" + c.name;
        const stamp s = to.before.at(c.name);

        if(!in_place(m_root, c.name)) { wrong(c.name, "it would not be in the project"); continue; }

        if(c.name.back() == '/') {
            const std::string dir = path.substr(0, path.size() - 1);
            struct stat st;

            if(::mkdir(dir.c_str(), 0700) != 0 && errno != EEXIST) { wrong(c.name, std::strerror(errno)); continue; }
            if(::lstat(dir.c_str(), &st) != 0 || !S_ISDIR(st.st_mode)) { wrong(c.name, "something else is there"); continue; }

            ::chmod(dir.c_str(), s.mode & 07777);

            continue;
        }

        // Beside it and renamed over it, so that whoever has it open has all of
        // one or all of the other.
        const std::string beside = m_root + "/" + (parent_of(c.name).empty() ? "" : parent_of(c.name) + "/") + ".juanaco-undo";

        ::unlink(beside.c_str());

        const std::string why = clone(to.at + "/tree/" + c.name, beside);

        if(!why.empty()) { wrong(c.name, why); continue; }

        // **As if it were written now**, which it is: with the time that it had,
        // `make` would take what was built from the other one for newer.
        if(S_ISREG(s.mode) && !in_git(c.name)) ::utimensat(AT_FDCWD, beside.c_str(), nullptr, AT_SYMLINK_NOFOLLOW);

        if(std::rename(beside.c_str(), path.c_str()) != 0) {
            wrong(c.name, std::strerror(errno));
            ::unlink(beside.c_str());

            continue;
        }

        back[c.name] = s;
    }

    // Those from before that are still what they were, and these.
    listing now = list(m_root), old_now, old_then, all_now, all_then;

    if(load(m_dir + "/times.now", old_now) && load(m_dir + "/times.then", old_then))
        for(const auto& [name, s] : old_now) {
            const auto i = now.find(name);

            if(i != now.end() && i->second == s && old_then.count(name)) { all_now[name] = s; all_then[name] = old_then[name]; }
        }

    for(const auto& [name, s] : back)
        if(const auto i = now.find(name); i != now.end()) { all_now[name] = i->second; all_then[name] = s; }

    try { save(m_dir + "/times.now", all_now); save(m_dir + "/times.then", all_then); }
    catch(std::exception& e) { p.failed.push_back(e.what()); }
}

plan history::look(unsigned n) const {
    std::vector<entry> all = entries(m_dir);

    if(all.size() > n) all.erase(all.begin(), all.end() - n);

    return compare(all);
}

plan history::back(unsigned n) {
    std::vector<entry> all = entries(m_dir);

    if(all.size() > n) all.erase(all.begin(), all.end() - n);

    plan p = compare(all);

    if(p.empty()) return p;

    // As it is now, to come back to.
    std::error_code failed;
    unsigned next = 1;

    for(const fs::directory_entry& e : fs::directory_iterator(m_dir + "/undone", failed)) {
        (void)e;
        next++;
    }

    const std::string group = m_dir + "/undone/" + numbered(next);
    const std::string why = make(group + "/now/000001");

    if(!why.empty()) throw std::runtime_error("nothing was undone, since it could not have been done again: " + why);

    put_back(p, all.front());
    settle(group + "/now/000001");

    for(const entry& e : all) fs::rename(e.at, group + e.at.substr(e.at.rfind('/')), failed);

    return p;
}

bool history::undone() const {
    std::error_code failed;

    return fs::exists(m_dir + "/undone", failed) && !fs::is_empty(m_dir + "/undone", failed);
}

namespace {

/** The last of the groups that back() made. */
std::string last_in(const std::string& dir) {
    std::string last;
    std::error_code failed;

    for(const fs::directory_entry& e : fs::directory_iterator(dir, failed)) last = std::max(last, e.path().string());

    return last;
}

}

plan history::look_again() const { return compare(entries(last_in(m_dir + "/undone") + "/now")); }

plan history::again() {
    const std::string group = last_in(m_dir + "/undone");
    const std::vector<entry> to = entries(group + "/now");

    plan p = compare(to);

    if(to.empty()) return p;

    put_back(p, to.front());

    // What was undone can be undone again.
    std::error_code failed;

    for(const entry& e : entries(group)) fs::rename(e.at, m_dir + e.at.substr(e.at.rfind('/')), failed);

    remove(group);

    if(last_in(m_dir + "/undone").empty()) remove(m_dir + "/undone");

    return p;
}

}
}
}
