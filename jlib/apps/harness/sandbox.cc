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

#include <jlib/apps/harness/sandbox.hh>
#include <jlib/apps/harness/rules.hh>

#include <algorithm>
#include <cerrno>
#include <chrono>
#include <csignal>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <mutex>
#include <set>
#include <stdexcept>
#include <thread>

#include <fcntl.h>
#include <limits.h>
#include <poll.h>
#include <pwd.h>
#include <spawn.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

#if defined(__APPLE__)
#include <mach/mach.h>
#endif

extern char** environ;

namespace jlib {
namespace apps {
namespace sandbox {

namespace {

const char* const CONFINER = "/usr/bin/sandbox-exec";

// Far more than anybody reads, and a bound on what never stops writing.
const std::size_t MOST_OUTPUT = 16 << 20;

/** As the filesystem has it, or as it is if there is nothing there yet. */
std::string real(const std::string& path) {
    char at[PATH_MAX];

    return ::realpath(path.c_str(), at) ? std::string(at) : path;
}

std::string home() {
    const char* const h = std::getenv("HOME");

    return h && h[0] == '/' ? h : "";
}

/** The home directory, by both of the ways to find it: what is in the
 *  environment can be anything, and the keys are where they are. */
std::set<std::string> homes() {
    std::set<std::string> all;

    if(!home().empty()) all.insert(real(home()));

    if(const struct passwd* const p = ::getpwuid(::getuid()))
        if(p->pw_dir && p->pw_dir[0] == '/') all.insert(real(p->pw_dir));

    // That would be to read nothing at all.
    all.erase("/");

    return all;
}

/** Whether `path` is `dir` or in it. */
bool within(const std::string& path, const std::string& dir) {
    return path == dir || dir == "/" || path.compare(0, dir.size() + 1, dir + "/") == 0;
}

/** Those above it, but for `/`. */
std::vector<std::string> above(std::string path) {
    std::vector<std::string> all;

    for(std::size_t at; (at = path.rfind('/')) != std::string::npos && at > 0; ) {
        path.resize(at);
        all.push_back(path);
    }

    return all;
}

/**
 * Where git keeps what the project is a part of, if that is not in the project:
 * a root that is further down, or a work tree. A build asks git which version
 * it is building.
 *
 * Only from a `.git` that is there, which no build can write, and not by asking
 * git: that takes a directory with the right files in it for a repository, and
 * one of those files says where the rest is.
 */
std::vector<std::string> repository(const std::string& root) {
    std::vector<std::string> places = above(root), all;

    places.insert(places.begin(), root);

    for(const std::string& p : places) {
        const std::string git = p + "/.git";
        struct stat st;

        if(::lstat(git.c_str(), &st) != 0) continue;

        if(S_ISDIR(st.st_mode)) {
            if(p != root) all.push_back(real(git));

            break;
        }

        std::string line;

        if(!S_ISREG(st.st_mode) || !std::getline(std::ifstream(git), line) ||
           line.compare(0, 8, "gitdir: ") != 0) break;

        const auto from = [](const std::string& dir, const std::string& name) {
            return real(name[0] == '/' ? name : dir + "/" + name);
        };

        const std::string own = from(p, line.substr(8));

        all.push_back(own);

        if(std::getline(std::ifstream(own + "/commondir"), line) && !line.empty())
            all.push_back(from(own, line));

        break;
    }

    return all;
}

/** Where this user's temporary files go. */
std::vector<std::string> temporary() {
    std::vector<std::string> all{ real("/tmp") };

#if defined(__APPLE__)
    for(const int which : { _CS_DARWIN_USER_TEMP_DIR, _CS_DARWIN_USER_CACHE_DIR }) {
        char at[PATH_MAX];

        if(::confstr(which, at, sizeof(at)) > 0) all.push_back(real(at));
    }
#endif

    for(std::string& t : all) while(t.size() > 1 && t.back() == '/') t.pop_back();

    return all;
}

class descriptor {
public:
    explicit descriptor(int fd = -1) : m_fd(fd) {}
    ~descriptor() { close(); }

    descriptor(const descriptor&) = delete;
    descriptor& operator=(const descriptor&) = delete;

    void close() { if(m_fd >= 0) ::close(m_fd); m_fd = -1; }
    int get() const { return m_fd; }

private:
    int m_fd;
};

void need(int failed, const char* what) {
    if(failed) throw std::runtime_error(std::string(what) + ": " + std::strerror(failed));
}

std::vector<char*> pointers(std::vector<std::string>& from) {
    std::vector<char*> to;

    for(std::string& s : from) to.push_back(s.data());

    to.push_back(nullptr);

    return to;
}

/** The environment, but for what would only be refused. */
std::vector<std::string> surroundings(bool confined, const settings& s) {
    std::vector<std::string> all;

    for(char** e = environ; *e; e++) all.push_back(*e);

    if(!confined || home().empty()) return all;

    // git does not go on when it cannot read this: it stops, whatever it was
    // asked for.
    const std::string config = real(home() + "/.gitconfig");

    for(const std::vector<std::string>* const open : { &s.read, &s.write })
        for(const std::string& p : *open) if(within(config, real(p))) return all;

    all.erase(std::remove_if(all.begin(), all.end(), [](const std::string& e) {
        return e.compare(0, 18, "GIT_CONFIG_GLOBAL=") == 0;
    }), all.end());

    all.push_back("GIT_CONFIG_GLOBAL=/dev/null");

    return all;
}

pid_t start(std::vector<std::string> words, bool confined, const manner& how, int out) {
    struct files {
        posix_spawn_file_actions_t it;
        files() { need(::posix_spawn_file_actions_init(&it), "posix_spawn_file_actions_init"); }
        ~files() { ::posix_spawn_file_actions_destroy(&it); }
    } open;

    struct attributes {
        posix_spawnattr_t it;
        attributes() { need(::posix_spawnattr_init(&it), "posix_spawnattr_init"); }
        ~attributes() { ::posix_spawnattr_destroy(&it); }
    } with;

    need(::posix_spawn_file_actions_addopen(&open.it, STDIN_FILENO, "/dev/null", O_RDONLY, 0), "its input");
    need(::posix_spawn_file_actions_adddup2(&open.it, out, STDOUT_FILENO), "its output");
    need(::posix_spawn_file_actions_adddup2(&open.it, out, STDERR_FILENO), "its errors");

    short flags = POSIX_SPAWN_SETSIGMASK | POSIX_SPAWN_SETSIGDEF;

    if(how.apart) flags |= POSIX_SPAWN_SETSID;

#if defined(__APPLE__)
    flags |= POSIX_SPAWN_CLOEXEC_DEFAULT;

    // **No port to launchd**, which is how everything outside is reached. The
    // profile has no say in what is asked of launchd itself: with a port, a
    // build could turn off the user's own agents, and for good.
    //
    // But for one that is given the network: no name can be looked up without.
    if(confined && how.box.reach != network::all)
        need(::posix_spawnattr_setspecialport_np(&with.it, MACH_PORT_NULL, TASK_BOOTSTRAP_PORT),
             "taking launchd away");
#endif

    sigset_t none, all;

    sigemptyset(&none);
    sigfillset(&all);

    need(::posix_spawnattr_setsigmask(&with.it, &none), "its signals");
    need(::posix_spawnattr_setsigdefault(&with.it, &all), "its signals");
    need(::posix_spawnattr_setflags(&with.it, flags), "a session of its own");

    std::vector<std::string> settings = surroundings(confined, how.box);
    std::vector<char*> argv = pointers(words), environment = pointers(settings);

    pid_t pid = -1;

    need(::posix_spawnp(&pid, argv[0], &open.it, &with.it, argv.data(), environment.data()),
         words[0].c_str());

    return pid;
}

outcome run_as(const std::vector<std::string>& words, bool confined, const manner& how) {
    int both[2];

    if(::pipe(both) != 0) need(errno, "pipe");

    descriptor in(both[0]), out(both[1]);

    for(const int fd : both) ::fcntl(fd, F_SETFD, FD_CLOEXEC);

    ::fcntl(in.get(), F_SETFL, O_NONBLOCK);

    const pid_t pid = start(words, confined, how, out.get());

    out.close();

    outcome o;
    bool ended = false, stopped = false, open = true;
    char some[65536];

    // **Until it has ended, and not until the pipe is closed**: what it left
    // running has the other end too.
    while(true) {
        struct pollfd p = { in.get(), POLLIN, 0 };

        // Once it has said all that it will, there is only its end to wait for.
        if(open) ::poll(&p, 1, ended ? 0 : 50);
        else std::this_thread::sleep_for(std::chrono::milliseconds(ended ? 0 : 5));

        ssize_t n = -1;

        // **One read and round again**, so that one that never stops writing can
        // be stopped. It is as much as a pipe holds, so the one after the end
        // has all that is left.
        if(open) n = ::read(in.get(), some, sizeof(some));

        if(n > 0) o.output.append(some, std::min(std::size_t(n), MOST_OUTPUT - o.output.size()));

        if(n == 0) open = false;

        if(ended) break;

        if(how.wanted && !how.wanted()) {
            stopped = true;

            // It is not said to have ended until it has, and what it started
            // is ended below, as it is after any other end.
            ::kill(pid, SIGKILL);
        }

        // Seen and not yet waited for, so that the number is still its own when
        // what it left behind is ended with it. Read once more after that.
        siginfo_t info;

        info.si_pid = 0;

        const int seen = ::waitid(P_PID, id_t(pid), &info, WEXITED | WNOHANG | WNOWAIT);

        if(seen == 0 && info.si_pid == pid) {
            ended = true;

            if(how.apart) ::kill(-pid, SIGKILL);
        }
        // Somebody else has waited for it.
        else if(seen < 0 && errno == ECHILD) ended = true;
    }

    int status = 0;

    while(::waitpid(pid, &status, 0) < 0 && errno == EINTR) {}

    if(stopped) throw std::runtime_error("it was stopped");

    o.status = WIFSIGNALED(status) ? 128 + WTERMSIG(status) : WEXITSTATUS(status);

    return o;
}

}

std::string parse_path(const std::string& text, std::string& into) {
    std::string p = text;

    if(p[0] == '~' && (p.size() == 1 || p[1] == '/') && !home().empty()) p = home() + p.substr(1);

    if(p.empty() || p[0] != '/') return "is an absolute path, or one from ~, not '" + text + "'";

    if((p + "/").find("/../") != std::string::npos) return "is a path with no .. in it, not '" + text + "'";

    while(p.size() > 1 && p.back() == '/') p.pop_back();

    into = p;

    return "";
}

std::string parse_network(const std::string& text, network& into) {
    if(text == "none") into = network::none;
    else if(text == "loopback") into = network::loopback;
    else if(text == "all") into = network::all;
    else return "is none, loopback or all, not '" + text + "'";

    return "";
}

profile profile_for(const std::string& root, const settings& s, bool apart) {
    profile p;
    std::set<std::string> passed;

    // A path is a parameter and never a part of the text, where one with a
    // quote in it could say something else.
    const auto name = [&](const std::string& path) {
        const std::string n = "P" + std::to_string(p.parameters.size());

        p.parameters.push_back(n + "=" + path);

        return "(param \"" + n + "\")";
    };

    const auto line = [&](const std::string& l) { p.text += l + "\n"; };

    // **The last one that matches counts**, so this goes from the widest to
    // what nothing may open again.
    line("(version 1)");
    line("(deny default)");

    line("(allow process-fork process-exec)");
    line("(allow signal process-info* (target same-sandbox))");
    line("(allow sysctl-read)");
    line("(allow ipc-posix-sem ipc-posix-shm*)");

    line("(allow file-read*)");

    for(const std::string& h : homes()) line("(deny file-read* (subpath " + name(h) + "))");

    std::vector<std::string> readable = repository(root), writable = temporary();

    for(const std::string& r : s.read) readable.push_back(real(r));
    for(const std::string& w : s.write) writable.push_back(real(w));

    writable.push_back(root);

    // That the ones above are there, or no path could be followed to these.
    // Not what else is in them.
    for(const std::vector<std::string>* const open : { &readable, &writable })
        for(const std::string& o : *open)
            for(const std::string& a : above(o)) passed.insert(a);

    for(const std::string& a : passed) line("(allow file-read-metadata (literal " + name(a) + "))");

    for(const std::string& r : readable) line("(allow file-read* (subpath " + name(r) + "))");
    for(const std::string& w : writable) line("(allow file-read* file-write* (subpath " + name(w) + "))");

    for(const char* const d : { "/dev/null", "/dev/zero" })
        line("(allow file-write* (literal \"" + std::string(d) + "\"))");

    // Terminals of its own making, and not the ones that people sit at.
    line("(deny file-read* file-write* (literal \"/dev/tty\") (regex #\"^/dev/ttys[0-9]+$\"))");
    line("(allow pseudo-tty)");
    line("(allow file-read* file-write* file-ioctl (literal \"/dev/ptmx\"))");
    line("(allow file-read* file-write* file-ioctl (require-all (regex #\"^/dev/ttys[0-9]+$\") "
         "(extension \"com.apple.sandbox.pty\")))");

    // Which is whichever the session has: with one of its own, none but these.
    if(apart) line("(allow file-read* file-write* file-ioctl (literal \"/dev/tty\"))");

    for(const std::string& own : rules::own_directories())
        line("(deny file-read* file-write* (subpath " + name(own) + "))");

    line("(deny file-write* (subpath " + name(root + "/.git") + "))");

    // Moved somewhere else it would have another name, and so would what is
    // above it.
    line("(deny file-write* (literal " + name(root) + "))");

    for(const std::string& a : above(root)) line("(deny file-write* (literal " + name(a) + "))");

    if(s.reach == network::loopback) {
        line("(allow network-bind network-inbound (local ip \"localhost:*\"))");
        line("(allow network-outbound (remote ip \"localhost:*\"))");
    }
    else if(s.reach == network::all) {
        line("(allow network-bind network-inbound (local ip))");
        line("(allow network-outbound (remote ip))");
        // Who looks up names for everybody.
        line("(allow network-outbound (literal \"/private/var/run/mDNSResponder\"))");
        line("(allow system-socket)");
        // The other two have no launchd to ask.
        line("(allow mach-lookup (global-name \"com.apple.bsd.dirhelper\") "
             "(global-name \"com.apple.system.opendirectoryd.libinfo\"))");
    }

    return p;
}

const std::string& missing() {
    static std::once_flag once;
    static std::string why;

    std::call_once(once, [] {
#if defined(__APPLE__)
        try {
            manner how;

            const outcome o = run_as({ CONFINER, "-p", "(version 1)(allow default)", "/usr/bin/true" }, true, how);

            if(o.status != 0)
                why = o.output.find("sandbox_apply") != std::string::npos
                    ? "this is in a sandbox itself, and macOS has none inside of another"
                    : "sandbox-exec: " + o.output.substr(0, o.output.find('\n'));
        }
        catch(std::exception& e) { why = e.what(); }
#else
        why = "there is one only on macOS so far";
#endif
    });

    return why;
}

outcome run(const std::vector<std::string>& argv, const std::string& root, const manner& how) {
    if(argv.empty()) throw std::runtime_error("nothing to run");

    if(!how.box.on) return run_as(argv, false, how);

    if(!missing().empty()) throw std::runtime_error("no sandbox: " + missing());

    const profile p = profile_for(real(root), how.box, how.apart);

    std::vector<std::string> words{ CONFINER, "-p", p.text };

    for(const std::string& d : p.parameters) { words.push_back("-D"); words.push_back(d); }

    words.insert(words.end(), argv.begin(), argv.end());

    return run_as(words, true, how);
}

std::string explain(const settings& s) {
    return std::string("[This ran in a sandbox: it can write only in the project and the temporary "
                       "directories, cannot read the user's home directory, and ") +
           (s.reach == network::none ? "has no network"
            : s.reach == network::loopback ? "can connect only to this machine"
                                           : "can use the network") +
           ". If something was \"not permitted\" or a host was not found, that is why: no change to "
           "the code will help, so say what it needs.]";
}

std::vector<std::string> describe(const settings& s) {
    if(!s.on) return { "a build is not confined (sandbox = off): it can do anything that you can" };

    if(!missing().empty())
        return { "a build is not confined, and is asked about each time: " + missing() };

    std::vector<std::string> all{
        "a build is confined: it writes in the project, but not in .git, and in the temporary directories",
        std::string("  and ") + (s.reach == network::none ? "has no network"
                                 : s.reach == network::loopback ? "connects to this machine only"
                                                                : "has the network") +
            ", and does not read your home directory outside of the project" };

    for(const std::string& r : s.read) all.push_back("  it may read " + r);
    for(const std::string& w : s.write) all.push_back("  it may write " + w);

    return all;
}

}
}
}
