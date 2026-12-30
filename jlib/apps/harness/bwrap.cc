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

#include <jlib/apps/harness/bwrap.hh>

#include <algorithm>
#include <cerrno>
#include <cstddef>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <functional>
#include <memory>
#include <stdexcept>
#include <system_error>
#include <unordered_map>

#include <dirent.h>
#include <locale.h>
#include <regex.h>
#include <sys/stat.h>
#include <unistd.h>

#if defined(__APPLE__)
#include <xlocale.h>
#endif

#if defined(__linux__)
#include <linux/audit.h>
#include <linux/filter.h>
#include <linux/seccomp.h>
#include <sys/socket.h>
#include <sys/syscall.h>
#endif

namespace jlib {
namespace apps {
namespace sandbox {
namespace bwrap {

const char* const PROGRAM = "/usr/bin/bwrap";

namespace {

namespace fs = std::filesystem;

/** It takes 9000 words, those of the program among them. */
const std::size_t MOST_WORDS = 8000;

/** What git takes a program from, and would run outside of the sandbox. */
const char* const RUN_BY_GIT[] = { "hooks", "config", "config.worktree", "commondir", "gitdir", "remotes", "branches",
                                   "rebase-merge", "rebase-apply", "sequencer" };

/** What programs are made of, and is the same for everybody. */
const char* const SYSTEM[] = { "/usr", "/bin", "/sbin", "/lib", "/lib32", "/lib64", "/libx32", "/etc", "/opt", "/nix",
                               "/home/linuxbrew" };

bool within(const std::string& path, const std::string& dir) {
    return path == dir || dir == "/" || path.compare(0, dir.size() + 1, dir + "/") == 0;
}

std::string parent(const std::string& path) { return path.substr(0, std::max<std::size_t>(path.rfind('/'), 1)); }

/** Those above it, from the top and but for `/`. */
std::vector<std::string> above(const std::string& path) {
    std::vector<std::string> all;

    for(std::string p = parent(path); p != "/"; p = parent(p)) all.insert(all.begin(), p);

    return all;
}

bool is(const std::string& path, mode_t kind) {
    struct stat st;

    return ::lstat(path.c_str(), &st) == 0 && (kind == 0 || (st.st_mode & S_IFMT) == kind);
}

std::string goes_to(const std::string& link) {
    std::error_code failed;

    return fs::read_symlink(link, failed).string();
}

/** Bytes are what a name is made of, whatever language the user has. */
class plainly {
public:
    plainly() : m_c(::newlocale(LC_ALL_MASK, "C", locale_t(0))), m_was(::uselocale(m_c)) {}
    ~plainly() { ::uselocale(m_was); if(m_c) ::freelocale(m_c); }

    plainly(const plainly&) = delete;
    plainly& operator=(const plainly&) = delete;

private:
    locale_t m_c, m_was;
};

class expression {
public:
    explicit expression(const std::string& text) {
        const plainly here;

        if(::regcomp(&m_it, text.c_str(), REG_EXTENDED | REG_NOSUB) != 0) throw std::runtime_error("a rule for files that cannot be read: " + text);
    }

    ~expression() { ::regfree(&m_it); }

    expression(const expression&) = delete;
    expression& operator=(const expression&) = delete;

    bool matches(const std::string& path) const { return ::regexec(&m_it, path.c_str(), 0, 0, 0) == 0; }

private:
    regex_t m_it;
};

/** Some closures, of which the last that matches counts. */
class closures {
public:
    closures(const std::string& root, const std::vector<rules::closure>& all) : m_root(root == "/" ? 0 : root.size()) {
        std::string any, name;

        for(const rules::closure& c : all) {
            m_all.push_back({ c, std::make_unique<expression>(c.regex) });
            m_opens = m_opens || c.open;

            const std::string of = one_name(c.regex);

            if(of.empty()) any += (any.empty() ? "(" : "|(") + c.regex + ")";
            else name += (name.empty() ? "^(" : "|") + of;
        }

        if(!any.empty()) m_any = std::make_unique<expression>(any);
        if(!name.empty()) m_name = std::make_unique<expression>(name + ")$");
    }

    /**
     * Whether any of them could be about it, which almost every file is to be
     * told by. **It is asked of all that there is, before each command**, and
     * most of them are about a name wherever it is. There are far fewer names
     * than files, so each is looked at once.
     */
    bool any(const std::string& path) const {
        if(m_any && m_any->matches(path)) return true;
        if(!m_name) return false;

        for(std::size_t at = m_root + 1, end; at < path.size(); at = end + 1) {
            end = std::min(path.find('/', at), path.size());

            const auto [known, is_new] = m_names.try_emplace(path.substr(at, end - at), false);

            if(is_new) known->second = m_name->matches(known->first);
            if(known->second) return true;
        }

        return false;
    }

    /** 1 for open, 0 for closed, and -1 if nothing is said of it. */
    int says(const std::string& path) const {
        for(auto c = m_all.rbegin(); c != m_all.rend(); ++c)
            if(!c->first.stays && c->second->matches(path)) return c->first.open;

        return -1;
    }

    bool stays(const std::string& path) const {
        return std::any_of(m_all.begin(), m_all.end(), [&](const auto& c) { return c.first.stays && c.second->matches(path); });
    }

    bool opens() const { return m_opens; }

private:
    /** What of it is about one name, for one that is about that in any
     *  directory, or empty. */
    static std::string one_name(const std::string& regex) {
        const std::string anywhere = "/(.*/)?", below = "(/.*)?$";
        const std::size_t from = regex.find(anywhere);

        if(from == std::string::npos) return "";

        std::string it = regex.substr(from + anywhere.size());

        if(it.size() > below.size() && it.compare(it.size() - below.size(), below.size(), below) == 0) it.resize(it.size() - below.size());
        else if(!it.empty() && it.back() == '$') it.pop_back();

        std::string rest = it;

        // The one that is no part of a path.
        for(std::size_t at; (at = rest.find("[^/]")) != std::string::npos; ) rest.erase(at, 4);

        return rest.find('/') == std::string::npos && rest.find(".*") == std::string::npos ? it : "";
    }

    std::size_t m_root;
    std::vector<std::pair<rules::closure, std::unique_ptr<expression> > > m_all;
    std::unique_ptr<expression> m_any, m_name;
    mutable std::unordered_map<std::string, bool> m_names;
    bool m_opens = false;
};

/**
 * All that is in `dir`, by its path and what it is, and what is in that if `each`
 * says so. No link is followed, and `.git` is not looked into, wherever it is:
 * what is in the project's own is seen to by itself, and it can be large.
 */
void walk(const std::string& dir, const std::function<bool(const std::string&, mode_t)>& each) {
    const std::unique_ptr<DIR, int (*)(DIR*)> d(::opendir(dir.c_str()), ::closedir);

    if(!d) return;

    std::vector<std::string> further;

    while(const struct dirent* const e = ::readdir(d.get())) {
        const std::string name = e->d_name;

        if(name == "." || name == ".." || name == ".git") continue;

        const std::string path = dir + (dir == "/" ? "" : "/") + name;

        mode_t kind = DTTOIF(e->d_type);

        if(e->d_type == DT_UNKNOWN) {
            struct stat st;

            if(::lstat(path.c_str(), &st) != 0) continue;

            kind = st.st_mode & S_IFMT;
        }

        if(each(path, kind) && kind == S_IFDIR) further.push_back(path);
    }

    for(const std::string& f : further) walk(f, each);
}

/** What is closed of a file, or of what something has been mounted on. */
struct shut { bool reading, writing; };

/** Close what is closed in `dir`, which has `now` mounted on it, and say in
 *  `covered` where there is a directory with nothing in it. */
void close_in(const std::string& dir, const shut& now, const closures& unread, const closures& unwritten, const manner& how,
              std::vector<std::string>& words, std::vector<std::string>& covered) {
    const bool reads_only = how.reads_only, confined = how.box.on || reads_only;

    // By hand and not with walk() for all of it: what is mounted on one that is
    // further up decides what has to be on those in it.
    std::vector<std::pair<std::string, shut> > further;

    walk(dir, [&](const std::string& path, mode_t kind) {
        shut it{ false, reads_only };
        bool stays = false;

        // Somebody else listens on it, outside.
        if(kind == S_IFSOCK && confined) it = { true, true };
        else if(unread.any(path) || unwritten.any(path)) {
            const int r = unread.says(path), w = unwritten.says(path);

            it.reading = r == 0;
            it.writing = reads_only || w == 0 || (w < 0 && r == 0);
            stays = !reads_only && kind == S_IFDIR && (unread.stays(path) || unwritten.stays(path));
        }

        // Nothing can be mounted on one, and what it goes to has a name too.
        if(kind == S_IFLNK) return false;

        const bool other = it.reading != now.reading || it.writing != now.writing;

        if(other || (stays && !it.writing)) {
            if(!it.reading) words.insert(words.end(), { it.writing ? "--ro-bind-try" : "--bind-try", path, path });
            // One of which nothing can be said but that it is there.
            else if(kind == S_IFDIR) { words.insert(words.end(), { "--perms", "0111", "--tmpfs", path }); covered.push_back(path); }
            else words.insert(words.end(), { "--ro-bind", "/dev/null", path });
        }

        if(words.size() > MOST_WORDS)
            throw std::runtime_error("more files are closed here than a sandbox can be made with: a rule for the directory that they are in takes one");

        // All that is in one that cannot be read is out of reach with it.
        if(kind == S_IFDIR && (!it.reading || unread.opens() || unwritten.opens())) further.push_back({ path, it });

        return false;
    });

    for(const auto& [path, it] : further) close_in(path, it, unread, unwritten, how, words, covered);
}

/** What git would run something from, in the repository at `git`: each place for
 *  it, whether or not it is there. */
std::vector<std::string> run_by_git(const std::string& git) {
    std::vector<std::string> all;

    const auto in = [&](const std::string& dir) { for(const char* const n : RUN_BY_GIT) all.push_back(dir + "/" + n); };

    in(git);

    // Of a submodule, whose name can have a slash in it, and of a work tree.
    for(const char* const more : { "/modules", "/worktrees" })
        walk(git + more, [&](const std::string& path, mode_t kind) {
            const std::string name = path.substr(path.rfind('/') + 1);

            if(kind != S_IFDIR || name == "objects" || name == "refs" || name == "logs" ||
               std::find(std::begin(RUN_BY_GIT), std::end(RUN_BY_GIT), name) != std::end(RUN_BY_GIT)) return false;

            in(path);

            return true;
        });

    return all;
}

/** The project's own, and what it is a part of. */
std::vector<std::string> repositories(const places& at) {
    std::vector<std::string> all = at.repository;

    all.push_back(at.root + "/.git");

    return all;
}

std::vector<std::string> entries(const std::string& dir) {
    std::vector<std::string> all;
    std::error_code failed;

    for(fs::directory_iterator i(dir, failed), end; !failed && i != end; i.increment(failed)) all.push_back(i->path().string());

    std::sort(all.begin(), all.end());

    return all;
}

/** To where there is nothing yet, on another disk as well. @return whether it did */
bool move(const std::string& from, const std::string& to) {
    if(::rename(from.c_str(), to.c_str()) == 0) return true;

    std::error_code failed;

    fs::copy(from, to, fs::copy_options::recursive | fs::copy_options::copy_symlinks, failed);

    if(!failed) fs::remove_all(from, failed);

    return !failed;
}

void add(std::vector<std::string>& to, const std::vector<std::string>& more) { to.insert(to.end(), more.begin(), more.end()); }

}

std::vector<std::string> confining(const places& at, const manner& how) {
    const bool lent = !how.lent.empty();
    const bool network = lent || (!how.reads_only && how.box.reach == network::all);

    std::vector<std::string> w{ "--unshare-user", "--unshare-pid", "--unshare-ipc", "--unshare-uts", "--unshare-cgroup-try",
                                "--disable-userns", "--die-with-parent", "--cap-drop", "ALL" };

    if(!network) w.push_back("--unshare-net");
    if(how.apart) w.push_back("--new-session");

    if(how.reads_only) for(const char* const d : SYSTEM) add(w, { "--ro-bind-try", d, d });
    else add(w, { "--ro-bind", "/", "/" });

    add(w, { "--dev", "/dev", "--proc", "/proc", "--tmpfs", "/run" });

    // The terminal of the session that it is in, which is somebody's.
    if(!how.apart) add(w, { "--ro-bind", "/dev/null", "/dev/tty" });

    // Where names are looked up is said in a file that this can be a link to.
    if(network) for(const char* const d : { "/run/systemd/resolve", "/run/resolvconf", "/run/NetworkManager/resolv.conf" })
        add(w, { "--ro-bind-try", d, d });

    // **Its own, or it could reach what others have put there**: a socket of X11
    // or of an ssh agent. Kept from one command to the next.
    if(how.reads_only || at.tmp.empty()) add(w, { "--tmpfs", "/tmp" });
    else add(w, { "--bind", at.tmp, "/tmp" });

    // What is open, the wide before what is in it, or that would be covered.
    std::map<std::string, bool> open;

    const auto may = [&](const std::string& path, bool write) { open[path] = open[path] || write; };

    // Before there is anything else in it.
    std::vector<std::string> readable = how.box.read;

    for(const std::string& r : at.repository) may(r, false);
    for(const std::string& r : how.box.read) may(r, false);
    for(const std::string& p : how.box.write) may(p, !how.reads_only);

    may(at.root, !how.reads_only);

    if(!at.scratch.empty()) may(at.scratch, true);
    if(lent && !at.lent.empty()) may(at.lent, true);

    const auto opened = [&](const std::string& path, bool write) {
        return std::any_of(open.begin(), open.end(), [&](const auto& o) { return (o.second || !write) && within(path, o.first); });
    };

    // Moved somewhere else the project would have another name, and what is
    // mounted on is not moved.
    for(const std::string& a : above(at.root)) if(opened(a, true)) may(a, true);

    std::vector<std::string> covered{ "/run" };

    if(how.reads_only || at.tmp.empty()) covered.push_back("/tmp");

    for(const std::string& h : at.homes)
        if(!opened(h, false) && is(h, S_IFDIR)) { add(w, { "--tmpfs", h }); covered.push_back(h); }

    if(!how.reads_only) for(const auto& [dir, other] : at.instead) may(dir, false);

    for(const auto& [path, write] : open) {
        // To mount what may only be read would close what may be written.
        if(!write && opened(path, true)) continue;

        const auto other = at.instead.find(path);

        if(!how.reads_only && other != at.instead.end()) {
            add(w, { "--bind", other->second, path });

            // What could be read there still can, if that is any of it.
            const bool seen = std::any_of(readable.begin(), readable.end(), [&](const std::string& r) { return within(path, r); }) ||
                              std::none_of(covered.begin(), covered.end(), [&](const std::string& c) { return within(path, c); });

            if(seen && !within(path, "/tmp"))
                for(const std::string& e : entries(path)) if(!is(e, S_IFLNK)) add(w, { "--ro-bind-try", e, e });

            continue;
        }

        add(w, { write ? "--bind-try" : "--ro-bind-try", path, path });
    }

    close_in(at.root, { false, how.reads_only }, closures(at.root, how.unread), closures(at.root, how.reads_only ? std::vector<rules::closure>() : how.unwritten),
             how, w, covered);

    const bool commits = how.commits && !how.reads_only;

    for(const std::string& git : repositories(at)) {
        if(!is(git, 0)) continue;

        add(w, { commits ? "--bind" : "--ro-bind", git, git });

        if(commits) for(const std::string& p : run_by_git(git)) if(is(p, S_IFDIR) || is(p, S_IFREG)) add(w, { "--ro-bind", p, p });
    }

    for(const std::string& o : at.own) if(opened(o, false) && is(o, S_IFDIR)) { add(w, { "--tmpfs", o }); covered.push_back(o); }

    // **Or what it writes there seems to be written**, and is gone when it is.
    for(const std::string& c : covered) add(w, { "--remount-ro", c });

    if(how.reads_only) add(w, { "--remount-ro", "/" });

    if(w.size() > MOST_WORDS) throw std::runtime_error("more is opened and closed here than a sandbox can be made with");

    return w;
}

std::vector<std::string> closing(const places& at, const manner& how) {
    std::vector<std::string> w{ "--unshare-user", "--die-with-parent", "--cap-drop", "ALL", "--dev-bind", "/", "/" }, covered;

    close_in(at.root, { false, false }, closures(at.root, how.unread), closures(at.root, how.unwritten), how, w, covered);

    for(const std::string& c : covered) add(w, { "--remount-ro", c });

    return w;
}

watch::watch(const places& at, const manner& how) : m_at(at), m_how(how), m_before(closed()) {}

std::map<std::string, std::string> watch::closed() const {
    std::map<std::string, std::string> all;

    if(m_how.reads_only) return all;

    const auto there = [&](const std::string& path) { all[path] = goes_to(path); };
    const closures unwritten(m_at.root, m_how.unwritten);

    walk(m_at.root, [&](const std::string& path, mode_t) {
        if(!unwritten.any(path)) return true;

        const bool shut = unwritten.says(path) == 0;

        // One that is to stay where it is, to know whether it was there.
        if(shut || unwritten.stays(path)) there(path);

        return !shut;
    });

    // One that is not confined is the user's, and so is the `.git` that it makes.
    if(!m_how.box.on) return all;

    for(const std::string& git : repositories(m_at)) {
        if(is(git, 0)) there(git);

        if(m_how.commits) for(const std::string& p : run_by_git(git)) if(is(p, 0)) there(p);
    }

    return all;
}

std::vector<std::string> watch::set_right(const std::string& into) const {
    std::vector<std::string> said;

    const closures unwritten(m_at.root, m_how.unwritten);

    // What is in one that was moved went with it.
    std::vector<std::string> gone;

    for(const auto& [path, to] : closed()) {
        const auto before = m_before.find(path);

        if((before != m_before.end() && before->second == to) ||
           std::any_of(gone.begin(), gone.end(), [&](const std::string& g) { return within(path, g); })) continue;

        // It is there to be moved, or not to be, by what is in it.
        if(unwritten.any(path) && unwritten.says(path) != 0) continue;

        gone.push_back(path);

        const std::string name = within(path, m_at.root) ? path.substr(m_at.root.size() + (m_at.root == "/" ? 0 : 1)) : path;
        std::string aside = into + "/" + (name[0] == '/' ? name.substr(1) : name);

        std::error_code failed;

        fs::create_directories(parent(aside), failed);

        // Another that was moved there in the same second.
        for(int n = 2; is(aside, 0); n++) aside = into + "/" + std::to_string(n) + "/" + name;

        fs::create_directories(parent(aside), failed);

        move(path, aside);

        if(is(path, 0)) {
            said.push_back(name + " was made by it, which it may not, and COULD NOT BE MOVED AWAY: look at it before anything else is run");
            continue;
        }

        said.push_back(name + " was made by it, which it may not, and is now " + aside);

        for(std::string dir = parent(path); dir != m_at.root && within(dir, m_at.root) && unwritten.stays(dir) && !m_before.count(dir); dir = parent(dir))
            if(::rmdir(dir.c_str()) != 0) break;
    }

    // And a link that is gone, or was: nothing could be mounted on it.
    for(const auto& [path, to] : m_before) {
        if(to.empty() || is(path, 0)) continue;

        std::error_code failed;

        fs::create_symlink(to, path, failed);
        said.push_back(path.substr(within(path, m_at.root) ? m_at.root.size() + 1 : 0) + " was taken away by it, which it may not, and is " +
                       (failed ? "GONE" : "there again"));
    }

    return said;
}

made_elsewhere::made_elsewhere(const places& at, const manner& how, const std::function<std::string()>& dir) {
    if(how.reads_only) return;

    std::vector<std::string> open = how.box.write;

    open.push_back(at.root);

    std::string top;

    for(const std::string& p : how.box.write) {
        const std::string in = parent(p);

        if(is(p, 0) || !is(in, S_IFDIR)) continue;

        // It can be made there, by whoever may write all of that.
        if(std::any_of(open.begin(), open.end(), [&](const std::string& o) { return o != p && is(o, 0) && within(in, o); })) continue;

        if(top.empty()) top = dir();

        const auto [other, is_new] = m_instead.try_emplace(in, top + "/" + std::to_string(m_instead.size()));

        if(is_new) {
            if(::mkdir(other->second.c_str(), 0700) != 0) throw std::runtime_error("no directory could be made to write " + p + " in");

            for(const std::string& e : entries(in)) m_there.insert(e);
        }

        m_agreed.insert(p);
    }
}

std::vector<std::string> made_elsewhere::set_right() const {
    std::vector<std::string> said;

    for(const auto& [dir, other] : m_instead)
        for(const std::string& e : entries(other)) {
            const std::string to = dir + (dir == "/" ? "" : "/") + e.substr(other.size() + 1);

            // What something else was mounted on.
            if(m_there.count(to)) continue;

            if(!m_agreed.count(to)) said.push_back(to + " was written by it, which it may not, and is gone");
            else if(is(to, 0)) said.push_back(to + " was made by somebody else meanwhile, and what it wrote there is gone");
            else if(!move(e, to)) said.push_back(to + " could not be written");
        }

    return said;
}

#if defined(__linux__) && (defined(__x86_64__) || defined(__aarch64__))

std::string filter(bool network) {
#if defined(__x86_64__)
    const unsigned here = AUDIT_ARCH_X86_64;
#else
    const unsigned here = AUDIT_ARCH_AARCH64;
#endif

    const auto say = [](unsigned short code, unsigned k) { return sock_filter{ code, 0, 0, k }; };
    const auto refuse = [&](int with) { return say(BPF_RET | BPF_K, SECCOMP_RET_ERRNO | unsigned(with)); };
    const auto load = [&](std::size_t at) { return say(BPF_LD | BPF_W | BPF_ABS, unsigned(at)); };
    // The next one only if it is `k`, and the next one only if it is not.
    const auto when = [](unsigned k) { return sock_filter{ BPF_JMP | BPF_JEQ | BPF_K, 0, 1, k }; };
    const auto unless = [](unsigned k) { return sock_filter{ BPF_JMP | BPF_JEQ | BPF_K, 1, 0, k }; };

    std::vector<sock_filter> p;

    // The calls of another processor that this one can be have other numbers.
    p.push_back(load(offsetof(seccomp_data, arch)));
    p.push_back(unless(here));
    p.push_back(refuse(ENOSYS));

    p.push_back(load(offsetof(seccomp_data, nr)));

#if defined(__x86_64__)
    p.push_back(sock_filter{ BPF_JMP | BPF_JGE | BPF_K, 0, 1, 0x40000000 });
    p.push_back(refuse(ENOSYS));
#endif

    for(const long nr : { long(SYS_keyctl), long(SYS_add_key), long(SYS_request_key) }) {
        p.push_back(when(unsigned(nr)));
        p.push_back(refuse(EPERM));
    }

    // With which sockets could be had that are not asked for by a call.
    p.push_back(when(unsigned(SYS_io_uring_setup)));
    p.push_back(refuse(ENOSYS));

    p.push_back(unless(unsigned(SYS_socket)));
    p.push_back(say(BPF_RET | BPF_K, SECCOMP_RET_ALLOW));

    // The kinds that there are. It is an int, and the first half of what is there.
    p.push_back(load(offsetof(seccomp_data, args)));

    std::vector<unsigned> kinds{ AF_UNIX, AF_NETLINK };

    if(network) { kinds.push_back(AF_INET); kinds.push_back(AF_INET6); }

    for(const unsigned k : kinds) {
        p.push_back(when(k));
        p.push_back(say(BPF_RET | BPF_K, SECCOMP_RET_ALLOW));
    }

    p.push_back(refuse(EACCES));

    return std::string(reinterpret_cast<const char*>(p.data()), p.size() * sizeof(sock_filter));
}

#else

std::string filter(bool) { return ""; }

#endif

}
}
}
}
