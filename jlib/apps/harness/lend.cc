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

#include <jlib/apps/harness/lend.hh>

#include <algorithm>
#include <cerrno>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <set>

#include <dirent.h>
#include <fcntl.h>
#include <limits.h>
#include <sys/stat.h>
#include <unistd.h>

namespace jlib {
namespace apps {
namespace lend {

namespace {

// Of what a call may have in it, and what may be handed to it. A long body of an
// issue is well under it.
const std::size_t LONGEST = 1 << 20;

/** Where `program` is, by juanaco's own PATH, or empty. */
std::string find(const std::string& program) {
    const char* const path = std::getenv("PATH");
    std::string all = path ? path : "";

    for(std::size_t at = 0; at <= all.size(); ) {
        const std::size_t end = std::min(all.find(':', at), all.size());
        const std::string dir = all.substr(at, end - at);
        const std::string one = dir + "/" + program;
        struct stat st;

        // Not from where it happens to be run.
        if(!dir.empty() && dir[0] == '/' && ::stat(one.c_str(), &st) == 0 && S_ISREG(st.st_mode) &&
           ::access(one.c_str(), X_OK) == 0) return one;

        at = end + 1;
    }

    return "";
}

class descriptor {
public:
    explicit descriptor(int fd = -1) : m_fd(fd) {}
    ~descriptor() { if(m_fd >= 0) ::close(m_fd); }

    descriptor(const descriptor&) = delete;
    descriptor& operator=(const descriptor&) = delete;

    int get() const { return m_fd; }

private:
    int m_fd;
};

/** All of a file in `dir`, if it is one and no link, and not too long. */
bool take(int dir, const char* name, std::string& into) {
    const descriptor f(::openat(dir, name, O_RDONLY | O_NOFOLLOW | O_NONBLOCK | O_CLOEXEC));
    struct stat st;

    if(f.get() < 0 || ::fstat(f.get(), &st) != 0 || !S_ISREG(st.st_mode) || std::size_t(st.st_size) > LONGEST) return false;

    char some[65536];

    for(ssize_t n; (n = ::read(f.get(), some, sizeof(some))) > 0; ) {
        into.append(some, std::size_t(n));

        if(into.size() > LONGEST) return false;
    }

    return true;
}

/** A new file in `dir`: over nothing, and through no link. */
bool leave(int dir, const char* name, const std::string& text, mode_t mode = 0600) {
    const descriptor f(::openat(dir, name, O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW | O_CLOEXEC, mode));

    if(f.get() < 0) return false;

    for(std::size_t at = 0; at < text.size(); ) {
        const ssize_t n = ::write(f.get(), text.data() + at, text.size() - at);

        if(n < 0 && errno == EINTR) continue;
        if(n <= 0) return false;

        at += std::size_t(n);
    }

    return true;
}

/** What stands in for it. What it is given to read is only taken where it was
 *  asked to: in a loop that is what the loop reads. */
std::string stand_in(const std::string& calls, const std::string& program) {
    return "#!/bin/sh\n"
           "# In place of " + program + ", which juanaco runs, outside of here.\n"
           "d=$(mktemp -d '" + calls + "/XXXXXX') || exit 126\n"
           "for a in \"$@\"; do [ \"$a\" = - ] && { cat > \"$d/in\"; break; }; done\n"
           "printf '%s\\0' '" + program + "' \"$PWD\" \"$@\" > \"$d/new\" && mv \"$d/new\" \"$d/call\" || exit 126\n"
           "while [ ! -e \"$d/status\" ]; do sleep 0.05; done\n"
           "cat \"$d/err\" >&2\n"
           "cat \"$d/out\"\n"
           "exit \"$(cat \"$d/status\")\"\n";
}

}

std::string parse(const std::string& text, loan& into) {
    std::vector<std::string> w;

    for(std::size_t at = 0; at < text.size(); ) {
        const std::size_t end = std::min(text.find_first_of(" \t", at), text.size());

        if(end > at) w.push_back(text.substr(at, end - at));

        at = end + 1;
    }

    const auto odd = [](const std::string& s, const char* also) {
        return std::any_of(s.begin(), s.end(), [&](unsigned char c) {
            return !std::isalnum(c) && !std::strchr(also, c);
        });
    };

    if(w.size() < 2) return "is a program and what it is lent of the environment, gh GH_TOKEN, not '" + text + "'";

    if(odd(w[0], "_-.") || w[0][0] == '.' || w[0][0] == '-') return "is a program by its name, and not where it is: '" + w[0] + "'";

    into.program = w[0];
    into.names.assign(w.begin() + 1, w.end());

    for(const std::string& n : into.names)
        if(odd(n, "_") || std::isdigit(static_cast<unsigned char>(n[0])))
            return "is a program and then names, as GH_TOKEN is, and not what they are: '" + n.substr(0, n.find('=')) + "'";

    return "";
}

std::string spell(const std::vector<std::string>& call) {
    std::string out;

    for(const std::string& w : call) {
        const bool plain = !w.empty() && std::all_of(w.begin(), w.end(), [](unsigned char c) {
            return std::isalnum(c) || (c && std::strchr("_-./:=@,+%", c)) || c >= 0x80;
        });

        out += out.empty() ? "" : " ";

        if(plain) { out += w; continue; }

        out += '\'';

        for(const char c : w) out += c == '\'' ? std::string("'\\''") : std::string(1, c);

        out += '\'';
    }

    return out;
}

struct desk::inner {
    std::vector<loan> loans;
    std::vector<std::string> real;      ///< where each is
    std::string root, at;
    sandbox::manner like;
    judge may;
    std::unique_ptr<descriptor> calls;
    std::set<std::string> seen;

    void answer(const std::string& name);
};

desk::desk(const std::vector<loan>& loans, const std::string& root, const sandbox::manner& like, const judge& may)
    : m(new inner)
{
    m->root = root;
    m->like = like;
    m->may = may;

    for(const loan& l : loans) {
        const std::string real = find(l.program);
        const bool has = std::any_of(l.names.begin(), l.names.end(), [](const std::string& n) { return std::getenv(n.c_str()); });

        if(!real.empty() && has) { m->loans.push_back(l); m->real.push_back(real); }
    }

    if(m->loans.empty() || sandbox::scratch().empty()) return;

    // By what it is and not by what it is called from here on, there being
    // others who can write in the scratch directory.
    m->at = sandbox::scratch() + "/lend-XXXXXX";

    if(!::mkdtemp(m->at.data())) return;

    const descriptor top(::open(m->at.c_str(), O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC));

    if(top.get() < 0 || ::mkdirat(top.get(), "bin", 0700) != 0 || ::mkdirat(top.get(), "calls", 0700) != 0) return;

    const descriptor bin(::openat(top.get(), "bin", O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC));

    m->calls.reset(new descriptor(::openat(top.get(), "calls", O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC)));

    if(bin.get() < 0 || m->calls->get() < 0) return;

    for(const loan& l : m->loans)
        if(!leave(bin.get(), l.program.c_str(), stand_in(m->at + "/calls", l.program), 0700)) return;

    m_bin = m->at + "/bin";
}

desk::~desk() {
    std::error_code ignored;

    if(!m->at.empty()) std::filesystem::remove_all(m->at, ignored);
}

void desk::serve() {
    if(m_bin.empty()) return;

    std::vector<std::string> now;

    // Another descriptor each time, since reading a directory moves it.
    const int again = ::openat(m->calls->get(), ".", O_RDONLY | O_DIRECTORY | O_CLOEXEC);
    DIR* const d = again < 0 ? 0 : ::fdopendir(again);

    if(!d) { if(again >= 0) ::close(again); return; }

    while(const struct dirent* const e = ::readdir(d)) {
        const std::string name = e->d_name;

        if(name[0] != '.' && !m->seen.count(name)) now.push_back(name);
    }

    ::closedir(d);

    std::sort(now.begin(), now.end());

    for(const std::string& n : now) m->answer(n);
}

void desk::inner::answer(const std::string& name) {
    const descriptor dir(::openat(calls->get(), name.c_str(), O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC));

    if(dir.get() < 0) { seen.insert(name); return; }

    struct stat st;

    // Not yet all there.
    if(::fstatat(dir.get(), "call", &st, AT_SYMLINK_NOFOLLOW) != 0) return;

    seen.insert(name);

    const auto say = [&](int status, const std::string& out, const std::string& err) {
        leave(dir.get(), "out", out);
        leave(dir.get(), "err", err);

        // Last, and all at once: it is what is waited for.
        if(leave(dir.get(), "ended", std::to_string(status))) ::renameat(dir.get(), "ended", dir.get(), "status");
    };

    std::string text;

    if(!take(dir.get(), "call", text)) return say(126, "", "juanaco: that call could not be read\n");

    std::vector<std::string> words;

    for(std::size_t at = 0; at < text.size(); ) {
        const std::size_t end = std::min(text.find('\0', at), text.size());

        words.push_back(text.substr(at, end - at));
        at = end + 1;
    }

    const auto of = std::find_if(loans.begin(), loans.end(), [&](const loan& l) { return !words.empty() && l.program == words[0]; });

    if(words.size() < 2 || of == loans.end()) return say(126, "", "juanaco: that is not lent here\n");

    const std::string where = words[1];

    words.erase(words.begin() + 1);

    std::string given;

    const bool reads = std::find(words.begin(), words.end(), "-") != words.end();

    if(reads && !take(dir.get(), "in", given)) return say(126, "", "juanaco: what it was to read could not be read\n");

    const std::string no = may(words);

    if(!no.empty()) return say(1, "", no + "\n");

    sandbox::manner how = like;

    how.reads_only = true;
    how.lent = of->names;
    how.input = given;
    how.heard = nullptr;
    how.meanwhile = nullptr;
    how.front.clear();
    how.shares_scratch = false;
    how.most = std::chrono::seconds(120);

    // Where it was called from, if that is somewhere that it could be.
    char at[PATH_MAX];

    how.where = root;

    if(::realpath(where.c_str(), at))
        for(const std::string& top : { root, sandbox::scratch() })
            if(std::string(at) == top || std::string(at).compare(0, top.size() + 1, top + "/") == 0) how.where = at;

    std::vector<std::string> argv = words;

    argv[0] = real[std::size_t(of - loans.begin())];

    try {
        sandbox::outcome o = sandbox::run(argv, root, how);

        // **What was lent is not to be told**, and it has commands that would.
        for(const std::string& n : of->names) {
            const char* const v = std::getenv(n.c_str());
            const std::string value = v ? v : "";

            if(value.size() < 6) continue;

            for(std::size_t k = 0; (k = o.output.find(value, k)) != std::string::npos; ) o.output.replace(k, value.size(), "[" + n + "]");
        }

        say(o.late ? 124 : o.status, o.status ? "" : o.output, o.status ? o.output : "");
    }
    catch(std::exception& e) { say(126, "", std::string("juanaco: ") + e.what() + "\n"); }
}

std::vector<std::string> missing(const std::vector<loan>& loans) {
    std::vector<std::string> out;

    for(const loan& l : loans) {
        if(find(l.program).empty()) { out.push_back(l.program + " is not to be lent anything, not being there"); continue; }

        for(const std::string& n : l.names)
            if(!std::getenv(n.c_str())) out.push_back(l.program + " is to be lent " + n + ", which juanaco has not got in its environment");
    }

    return out;
}

std::vector<std::string> wide(const std::vector<loan>& loans) {
    std::vector<std::string> out;

    for(const loan& l : loans)
        for(const std::string& n : l.names) {
            const char* const v = std::getenv(n.c_str());
            const std::string begins = std::string(v ? v : "").substr(0, 4);

            // What `gh auth login` gets, and a token of the older kind.
            if(begins != "gho_" && begins != "ghp_") continue;

            out.push_back(n + ", which is lent to " + l.program + ", is not limited to repositories that you chose" +
                          (begins == "gho_" ? ": it is what gh itself is logged in with" : "") +
                          ". Take what is lent as known to the model: github.com/settings/personal-access-tokens makes one that can do little");
        }

    return out;
}

}
}
}
