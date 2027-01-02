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
#include <jlib/apps/harness/sandbox.hh>

#include <algorithm>
#include <cerrno>
#include <chrono>
#include <csignal>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <filesystem>
#include <fstream>
#include <memory>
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

#if defined(__linux__)
#include <sys/mman.h>
#endif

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

/**
 * Where macOS has this user's programs keep what they will want again, each in
 * a directory with no other user's: closed, like a home directory.
 *
 * **What is in there is believed.** `/usr/bin/git`, `cc` and `make` go by a file
 * there that says where the real ones are, so that whoever can write to it
 * chooses what the user runs next, with nothing to hold it. There are more of
 * that kind than anybody has a list of. And to read, there are address books.
 */
std::set<std::string> personal() {
    std::set<std::string> all;

#if defined(__APPLE__)
    for(const int which : { _CS_DARWIN_USER_TEMP_DIR, _CS_DARWIN_USER_CACHE_DIR }) {
        char at[PATH_MAX];

        if(::confstr(which, at, sizeof(at)) == 0) continue;

        std::string dir = real(at);

        while(dir.size() > 1 && dir.back() == '/') dir.pop_back();

        // The one that both are in, where they are where they are expected.
        const std::size_t up = dir.rfind('/');

        if(dir.compare(0, 21, "/private/var/folders/") == 0 && up > 21) dir.resize(up);

        if(dir != "/" && dir != real("/tmp")) all.insert(dir);
    }
#endif

    return all;
}

/** What programs are made of, and is the same for everybody. */
const char* const SYSTEM[] = { "/usr", "/bin", "/sbin", "/System", "/Library", "/opt", "/nix", "/Applications",
                               "/dev", "/private/etc", "/private/var/db", "/private/var/select" };

/**
 * Whether an entry of the environment is none that anybody keeps to themselves.
 *
 * A key in the environment is a key that `env` prints, and what one that nobody
 * was asked about prints is sent to a model.
 */
bool harmless(const std::string& e) {
    const std::string name = e.substr(0, e.find('='));

    if(name.compare(0, 3, "LC_") == 0) return true;

    for(const char* const known : { "PATH", "HOME", "USER", "LOGNAME", "SHELL", "LANG", "TERM", "TZ",
                                    "PWD", "SDKROOT", "DEVELOPER_DIR" })
        if(name == known) return true;

    return false;
}

/** Where one that is lent something has its home: apart from the scratch
 *  directory, and closed to all others by its name. */
const char* const LENT = "/juanaco-lent-";

/** A directory in /tmp that is gone when this program is. */
struct passing {
    std::string at;

    explicit passing(const std::string& name) : at(real("/tmp") + name + "XXXXXX") { if(!::mkdtemp(at.data())) at.clear(); }
    ~passing() { std::error_code ignored; if(!at.empty()) std::filesystem::remove_all(at, ignored); }
};

}

void hide_environment() {
    std::size_t n = 0;

    while(environ[n]) n++;

    // For as long as the program runs, as what it takes the place of was. Not by
    // setenv(), which does not promise to put a value anywhere but where it was.
    char** const ours = new char*[n + 1];

    for(std::size_t i = 0; i < n; i++) {
        const std::size_t size = std::strlen(environ[i]) + 1;

        ours[i] = new char[size];
        std::memcpy(ours[i], environ[i], size);
    }

    ours[n] = nullptr;

    char** const was = environ;

    environ = ours;

    for(std::size_t i = 0; i < n; i++) {
        const std::string name = std::string(was[i]).substr(0, std::string(was[i]).find('='));

        // Those of the loader it may look at again, where they are.
        if(harmless(was[i]) || name.compare(0, 5, "DYLD_") == 0 || name.compare(0, 3, "LD_") == 0) continue;

        // Or the compiler leaves it out, as nobody reads it after this.
        for(volatile char* p = was[i] + std::min(name.size() + 1, std::strlen(was[i])); *p; p++) *p = 0;
    }
}

namespace {

const std::string& lent_home() {
    static const passing it(LENT);

    return it.at;
}

class descriptor {
public:
    explicit descriptor(int fd = -1) : m_fd(fd) {}
    ~descriptor() { close(); }

    descriptor(const descriptor&) = delete;
    descriptor& operator=(const descriptor&) = delete;

    void close() { if(m_fd >= 0) ::close(m_fd); m_fd = -1; }
    void is(int fd) { close(); m_fd = fd; }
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
std::vector<std::string> surroundings(bool confined, const manner& how) {
    std::vector<std::string> all;

    const settings& s = how.box;

    const auto among = [](const std::vector<std::string>& names, const std::string& e) {
        return std::find(names.begin(), names.end(), e.substr(0, e.find('='))) != names.end();
    };

    for(char** e = environ; *e; e++)
        if(among(how.lent, *e) || ((!how.reads_only || harmless(*e)) && !among(how.kept_back, *e))) all.push_back(*e);

    const auto set = [&](const std::string& name, const std::string& value) {
        all.erase(std::remove_if(all.begin(), all.end(), [&](const std::string& e) {
            return e.compare(0, name.size() + 1, name + "=") == 0;
        }), all.end());

        all.push_back(name + "=" + value);
    };

    if(confined || how.shares_scratch) set("TMPDIR", scratch());

    if(!how.front.empty()) {
        const char* const path = std::getenv("PATH");

        set("PATH", how.front + ":" + (path ? path : "/usr/bin:/bin"));
    }

    if(!how.lent.empty()) {
        set("TMPDIR", lent_home());

        for(const char* const n : { "XDG_CONFIG_HOME", "XDG_STATE_HOME", "XDG_DATA_HOME", "XDG_CACHE_HOME" }) set(n, lent_home());

        // Of gh's own, that it asks nobody and looks for no newer one of itself.
        set("GH_CONFIG_DIR", lent_home() + "/gh");
        set("GH_PROMPT_DISABLED", "1");
        set("GH_NO_UPDATE_NOTIFIER", "1");
    }

    if(!confined || home().empty()) return all;

    // git does not go on when it cannot read this: it stops, whatever it was
    // asked for.
    const std::string config = real(home() + "/.gitconfig");

    for(const std::vector<std::string>* const open : { &s.read, &s.write })
        for(const std::string& p : *open) if(within(config, real(p))) return all;

    set("GIT_CONFIG_GLOBAL", "/dev/null");

    // Two more that are in there, about which it complains each time.
    if(!std::getenv("GIT_CONFIG_COUNT")) {
        set("GIT_CONFIG_COUNT", "2");
        set("GIT_CONFIG_KEY_0", "core.excludesFile");
        set("GIT_CONFIG_VALUE_0", "/dev/null");
        set("GIT_CONFIG_KEY_1", "core.attributesFile");
        set("GIT_CONFIG_VALUE_1", "/dev/null");
    }

    return all;
}

/** Two that bwrap is given, by the numbers that it is told. */
struct handed {
    descriptor filter, info;

    [[maybe_unused]] static const int FILTER = 3, INFO = 4;
};

pid_t start(std::vector<std::string> words, bool confined, const manner& how, int in, int out, const handed* with_it) {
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

    if(in < 0) need(::posix_spawn_file_actions_addopen(&open.it, STDIN_FILENO, "/dev/null", O_RDONLY, 0), "its input");
    else need(::posix_spawn_file_actions_adddup2(&open.it, in, STDIN_FILENO), "its input");

    need(::posix_spawn_file_actions_adddup2(&open.it, out, STDOUT_FILENO), "its output");
    need(::posix_spawn_file_actions_adddup2(&open.it, out, STDERR_FILENO), "its errors");

#if defined(__linux__)
    if(with_it) {
        need(::posix_spawn_file_actions_adddup2(&open.it, with_it->filter.get(), handed::FILTER), "what it may not call");
        need(::posix_spawn_file_actions_adddup2(&open.it, with_it->info.get(), handed::INFO), "who it is");
    }

    // All of ours are closed by themselves; this is for what a library has open.
#if defined(__GLIBC_PREREQ)
#if __GLIBC_PREREQ(2, 34)
    need(::posix_spawn_file_actions_addclosefrom_np(&open.it, with_it ? handed::INFO + 1 : 3), "what else is open");
#endif
#endif
#else
    (void)with_it;
#endif

    // The name that it has got since is not in the macOS before 26.
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wdeprecated-declarations"
    if(!how.where.empty())
        need(::posix_spawn_file_actions_addchdir_np(&open.it, how.where.c_str()), how.where.c_str());
#pragma GCC diagnostic pop

    short flags = POSIX_SPAWN_SETSIGMASK | POSIX_SPAWN_SETSIGDEF;

    if(how.apart) flags |= POSIX_SPAWN_SETSID;

#if defined(__APPLE__)
    flags |= POSIX_SPAWN_CLOEXEC_DEFAULT;

    // **No port to launchd**, which is how everything outside is reached. The
    // profile has no say in what is asked of launchd itself: with a port, a
    // build could turn off the user's own agents, and for good.
    //
    // But for one that is given the network: no name can be looked up without.
    if(confined && how.lent.empty() && (how.reads_only || how.box.reach != network::all))
        need(::posix_spawnattr_setspecialport_np(&with.it, MACH_PORT_NULL, TASK_BOOTSTRAP_PORT),
             "taking launchd away");
#endif

    sigset_t none, all;

    sigemptyset(&none);
    sigfillset(&all);

    need(::posix_spawnattr_setsigmask(&with.it, &none), "its signals");
    need(::posix_spawnattr_setsigdefault(&with.it, &all), "its signals");
    need(::posix_spawnattr_setflags(&with.it, flags), "a session of its own");

    std::vector<std::string> settings = surroundings(confined, how);
    std::vector<char*> argv = pointers(words), environment = pointers(settings);

    pid_t pid = -1;

    need(::posix_spawnp(&pid, argv[0], &open.it, &with.it, argv.data(), environment.data()),
         words[0].c_str());

    return pid;
}

outcome run_as(const std::vector<std::string>& words, bool confined, const manner& how, const handed* with_it = nullptr) {
    int both[2];

    if(::pipe(both) != 0) need(errno, "pipe");

    descriptor in(both[0]), out(both[1]);

    for(const int fd : both) ::fcntl(fd, F_SETFD, FD_CLOEXEC);

    ::fcntl(in.get(), F_SETFL, O_NONBLOCK);

    // A file that has no name any more, so that it can be of any length and need
    // not be written while the other end is read.
    descriptor given;

    if(!how.input.empty()) {
        std::string name = real("/tmp") + "/juanaco-in-XXXXXX";

        given.is(::mkstemp(name.data()));

        if(given.get() < 0) need(errno, "its input");

        ::unlink(name.c_str());
        ::fcntl(given.get(), F_SETFD, FD_CLOEXEC);

        for(std::size_t at = 0; at < how.input.size(); ) {
            const ssize_t n = ::write(given.get(), how.input.data() + at, how.input.size() - at);

            if(n < 0 && errno != EINTR) need(errno, "its input");
            if(n > 0) at += std::size_t(n);
        }

        ::lseek(given.get(), 0, SEEK_SET);
    }

    const pid_t pid = start(words, confined, how, given.get(), out.get(), with_it);

    out.close();

    outcome o;
    bool ended = false, stopped = false, open = true;
    char some[65536];

    auto from = std::chrono::steady_clock::now();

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

        if(n > 0) {
            o.output.append(some, std::min(std::size_t(n), MOST_OUTPUT - o.output.size()));

            if(how.heard) how.heard(std::string(some, std::size_t(n)));
        }

        if(n == 0) open = false;

        if(ended) break;

        if(how.meanwhile) {
            const auto began = std::chrono::steady_clock::now();

            how.meanwhile();

            from += std::chrono::steady_clock::now() - began;
        }

        if(how.wanted && !how.wanted()) {
            stopped = true;

            // It is not said to have ended until it has, and what it started
            // is ended below, as it is after any other end.
            ::kill(pid, SIGKILL);
        }
        else if(how.most.count() && std::chrono::steady_clock::now() - from > how.most) {
            o.late = true;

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

#if defined(__linux__)

/** What is /tmp to one that writes: there as long as this program is, so that
 *  what one command put there is there for the next. */
const std::string& own_tmp() {
    static const passing it("/juanaco-tmp-");

    return it.at;
}

/**
 * Until nothing is left of what `info` tells of. bwrap has waited for all of it
 * when it ends by itself; when it is killed, that all else dies with it is up to
 * the kernel and takes a moment.
 */
void until_gone(int info) {
    char said[512];

    const ssize_t n = ::read(info, said, sizeof(said));
    const std::string all(said, n > 0 ? std::size_t(n) : 0), name = "\"child-pid\":";
    const std::size_t at = all.find(name);

    if(at == std::string::npos) return;

    const std::string stat = "/proc/" + std::to_string(std::atol(all.c_str() + at + name.size())) + "/stat";

    for(int i = 0; i < 1000; i++) {
        std::string line;

        if(!std::getline(std::ifstream(stat), line)) return;

        // Dead and not yet waited for, which takes all in there with it.
        const std::size_t end = line.rfind(") ");

        if(end != std::string::npos && (line[end + 2] == 'Z' || line[end + 2] == 'X')) return;

        std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }

    throw std::runtime_error("something that was run in the sandbox does not end");
}

/** @param words what bwrap is told of what there is
 *  @param network whether it may have any; see bwrap::filter() */
outcome run_with_bwrap(const std::vector<std::string>& words, const std::vector<std::string>& argv, bool filtered, bool network,
                       const manner& how) {
    // Out of the way of the numbers that they are to have.
    const auto high = [](int fd) {
        const int up = fd < 0 ? -1 : ::fcntl(fd, F_DUPFD_CLOEXEC, 10);
        const int failed = errno;

        if(fd >= 0) ::close(fd);
        if(up < 0) need(failed ? failed : EBADF, "what the sandbox is told");

        return up;
    };

    int both[2];

    if(::pipe2(both, O_CLOEXEC | O_NONBLOCK) != 0) need(errno, "pipe");

    handed with_it;
    descriptor told(high(both[0]));

    with_it.info.is(high(both[1]));
    with_it.filter.is(high(::memfd_create("juanaco-filter", MFD_CLOEXEC)));

    std::vector<std::string> all{ bwrap::PROGRAM, "--info-fd", std::to_string(handed::INFO) };

    if(filtered) {
        const std::string filter = bwrap::filter(network);

        if(::write(with_it.filter.get(), filter.data(), filter.size()) != ssize_t(filter.size()) ||
           ::lseek(with_it.filter.get(), 0, SEEK_SET) != 0) need(errno, "what the sandbox may not call");

        all.insert(all.end(), { "--seccomp", std::to_string(handed::FILTER) });
    }

    all.insert(all.end(), words.begin(), words.end());
    all.push_back("--");
    all.insert(all.end(), argv.begin(), argv.end());

    outcome o;

    try { o = run_as(all, true, how, &with_it); }
    catch(std::exception&) {
        // Why it was stopped is the thing to say, and not this.
        try { until_gone(told.get()); } catch(std::exception&) {}

        throw;
    }

    until_gone(told.get());

    return o;
}

/** Where a file is moved that a command may not make: juanaco's own, which is
 *  closed to a model, and which the user is told. */
std::string kept_out() {
    const std::vector<std::string> own = rules::own_directories();
    const std::time_t now = std::time(nullptr);

    struct tm t;
    char when[32];

    ::localtime_r(&now, &t);
    std::strftime(when, sizeof(when), "%Y%m%d-%H%M%S", &t);

    return (own.empty() ? lent_home() : own.back()) + "/taken/" + when;
}

outcome run_on_linux(const std::vector<std::string>& argv, const std::string& root, const manner& how, bool confined) {
    bwrap::places at;

    at.root = real(root);
    at.homes = homes();
    at.scratch = scratch();
    at.tmp = how.reads_only ? "" : own_tmp();
    at.lent = how.lent.empty() ? "" : lent_home();

    for(const std::string& r : repository(at.root)) at.repository.push_back(real(r));
    for(const std::string& o : rules::own_directories()) at.own.push_back(real(o));

    manner its = how;

    for(std::vector<std::string>* const paths : { &its.box.read, &its.box.write }) for(std::string& p : *paths) p = real(p);

    // Nothing can be mounted on one that is not there, and whoever may write all
    // of the home directory could make it.
    for(const std::string& o : at.own)
        for(const std::string& w : its.box.write)
            if(within(o, w)) { std::error_code failed; std::filesystem::create_directories(o, failed); }

    std::unique_ptr<passing> elsewhere;

    const bwrap::made_elsewhere made(at, confined ? its : manner(), [&] {
        elsewhere = std::make_unique<passing>("/juanaco-new-");

        return elsewhere->at;
    });

    at.instead = made.instead();

    const std::vector<std::string> words = confined ? bwrap::confining(at, its) : bwrap::closing(at, its);
    const bool network = !how.lent.empty() || (!how.reads_only && how.box.reach != network::none);

    if(how.reads_only) return run_with_bwrap(words, argv, confined, network, how);

    const bwrap::watch watch(at, its);

    // Also after one that was stopped, or that could not be.
    const auto then = [&]() {
        std::string said;

        for(const std::string& l : watch.set_right(kept_out())) said += "\njuanaco: " + l;
        for(const std::string& l : made.set_right()) said += "\njuanaco: " + l;

        return said;
    };

    outcome o;

    try { o = run_with_bwrap(words, argv, confined, network, how); }
    catch(std::exception& e) {
        const std::string said = then();

        if(said.empty()) throw;

        throw std::runtime_error(e.what() + said);
    }

    const std::string said = then();

    if(said.empty()) return o;

    // On macOS it is refused, and this is as near to that as there is.
    if(o.status == 0) o.status = 1;

    o.output += said + "\n";

    if(how.heard) how.heard(said + "\n");

    return o;
}

/** Why bwrap can do nothing here, by what it says. */
std::string why_not() {
    if(bwrap::filter(false).empty()) return "it is not made for this kind of processor";
    if(::access(bwrap::PROGRAM, X_OK) != 0) return std::string("there is no ") + bwrap::PROGRAM + ", which is in the package bubblewrap";

    const outcome o = run_with_bwrap({ "--unshare-user", "--unshare-pid", "--unshare-net", "--disable-userns", "--die-with-parent",
                                       "--ro-bind", "/", "/", "--dev", "/dev", "--proc", "/proc" }, { "/bin/true" }, true, false, manner());

    if(o.status == 0) return "";

    const auto says = [&](const char* what) { return o.output.find(what) != std::string::npos; };

    if(says("nknown option")) return "bwrap is older than 0.8, and lets what it runs out of what it was put in";

    std::string on;

    if((says("not permitted") || says("ermission denied")) &&
       std::getline(std::ifstream("/proc/sys/kernel/apparmor_restrict_unprivileged_userns"), on) && on == "1")
        return "AppArmor lets a program make one only if it has a profile, and there is none for where this one is; "
               "see docs/juanaco.md, On Linux";

    return o.output.substr(0, o.output.find('\n'));
}

#endif

}

const std::string& scratch() {
    static const passing it("/juanaco-");

    return it.at;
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

profile profile_for(const std::string& root, const manner& how, const std::string& own) {
    const settings& s = how.box;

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

    std::vector<std::string> readable = repository(root), writable;

    if(how.reads_only) {
        line("(allow file-read* (literal \"/\"))");

        for(const char* const d : SYSTEM) line("(allow file-read* (subpath \"" + std::string(d) + "\"))");

        // Three of the ones at the top are links.
        for(const char* const l : { "/etc", "/tmp", "/var" })
            line("(allow file-read-metadata (literal \"" + std::string(l) + "\"))");

        if(!own.empty()) writable.push_back(own);
        if(!how.lent.empty()) writable.push_back(lent_home());

        // Two that take no notice of TMPDIR: bash with what is between `<<X` and
        // X, and diff with what comes from a pipe. By the names that they give
        // their files, so that nobody else's are open.
        line("(allow file-read-metadata file-write* (literal \"/private/var/tmp\"))");
        line("(allow file-read* file-write* (regex #\"^/private/var/tmp/sh-thd-[0-9]+$\" "
             "#\"^/private/tmp/diff\\.[A-Za-z0-9]+$\"))");
    }
    else {
        line("(allow file-read*)");

        // Where a program puts what it does not look for again. $TMPDIR is in it.
        writable = { real("/tmp") };
    }

    for(const std::string& h : homes()) line("(deny file-read* (subpath " + name(h) + "))");
    for(const std::string& d : personal()) line("(deny file-read* file-write* (subpath " + name(d) + "))");

    for(const std::string& r : s.read) readable.push_back(real(r));
    for(const std::string& w : s.write) (how.reads_only ? readable : writable).push_back(real(w));

    (how.reads_only ? readable : writable).push_back(root);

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
    if(how.apart) line("(allow file-read* file-write* file-ioctl (literal \"/dev/tty\"))");

    // What the rules keep from a model, by what is in it and not by whether it
    // is there. Not to be renamed either, or it could be read by the new name.
    for(const rules::closure& c : how.unread)
        if(c.stays) { if(!how.reads_only) line("(deny file-write-unlink (regex " + name(c.regex) + "))"); }
        else line(std::string(c.open ? "(allow" : "(deny") + " file-read-data" + (how.reads_only ? "" : " file-write*") +
             " (regex " + name(c.regex) + "))");

    if(!how.reads_only)
        for(const rules::closure& c : how.unwritten)
            line(std::string(c.open ? "(allow" : "(deny") + (c.stays ? " file-write-unlink" : " file-write*") + " (regex " + name(c.regex) + "))");

    for(const std::string& dir : rules::own_directories())
        line("(deny file-read* file-write* (subpath " + name(dir) + "))");

    if(!how.commits || how.reads_only) line("(deny file-write* (subpath " + name(root + "/.git") + "))");
    else {
        std::vector<std::string> kept = repository(root);

        for(const std::string& g : kept) line("(allow file-write* (subpath " + name(g) + "))");

        kept.push_back(root + "/.git");

        for(const std::string& g : kept) {
            // Of a submodule and of a work tree as well.
            const std::string in = rules::close_path(g).regex;
            const std::string dir = in.substr(0, in.size() - std::string("(/.*)?$").size());

            line("(deny file-write* (regex " + name(dir + "/((modules|worktrees)/.+/)?(hooks|config|config\\.worktree|"
                 "commondir|gitdir|remotes|branches|rebase-merge|rebase-apply|sequencer)(/.*)?$") + "))");
            // Nor taken away, for one with another config to be put there.
            line("(deny file-write* (literal " + name(g) + "))");
        }
    }

    // Moved somewhere else it would have another name, and so would what is
    // above it.
    line("(deny file-write* (literal " + name(root) + "))");

    for(const std::string& a : above(root)) line("(deny file-write* (literal " + name(a) + "))");

    // The home of one that is lent something, from all that are not.
    if(how.lent.empty())
        line("(deny file-read* file-write* (regex " + name("^" + real("/tmp") + LENT + "[^/]*(/.*)?$") + "))");

    if(how.reads_only && how.lent.empty()) return p;

    if(!how.lent.empty())
        line("(allow mach-lookup (global-name \"com.apple.trustd.agent\") (global-name \"com.apple.trustd\"))");

    if(how.lent.empty() && s.reach == network::loopback) {
        line("(allow network-bind network-inbound (local ip \"localhost:*\"))");
        line("(allow network-outbound (remote ip \"localhost:*\"))");
    }
    else if(!how.lent.empty() || s.reach == network::all) {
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
#elif defined(__linux__)
        try { why = why_not(); }
        catch(std::exception& e) { why = e.what(); }

        if(why.empty() && scratch().empty()) why = "no directory could be made in /tmp";
#else
        why = "there is one only on macOS and Linux";
#endif
    });

    return why;
}

namespace {

/** Whether it is not confined, and some files are closed to it even so. */
bool only_closes(const manner& how) {
    return !how.box.on && !how.reads_only && how.closed_all_the_same && missing().empty() &&
           !(how.unread.empty() && how.unwritten.empty());
}

/** What that takes: everything, but for those. */
profile profile_closing(const manner& how) {
    profile p;

    p.text = "(version 1)\n(allow default)\n";

    const auto close = [&p](const char* what, const std::vector<rules::closure>& all) {
        for(const rules::closure& c : all) {
            const std::string n = "P" + std::to_string(p.parameters.size());

            p.parameters.push_back(n + "=" + c.regex);
            p.text += std::string(c.open ? "(allow " : "(deny ") + (c.stays ? "file-write-unlink" : what) + " (regex (param \"" + n + "\")))\n";
        }
    };

    // Not to be renamed either, or it could be read by the new name.
    close("file-read-data file-write*", how.unread);
    close("file-write*", how.unwritten);

    return p;
}

}

outcome run(const std::vector<std::string>& argv, const std::string& root, const manner& how) {
    if(argv.empty()) throw std::runtime_error("nothing to run");

    // One that nobody was asked about is not to run where nothing holds it.
    const bool confined = how.box.on || how.reads_only;

    if(!confined && !only_closes(how)) return run_as(argv, false, how);

    if(!missing().empty()) throw std::runtime_error("no sandbox: " + missing());

#if defined(__linux__)
    return run_on_linux(argv, root, how, confined);
#endif

    const profile p = confined ? profile_for(real(root), how, how.reads_only ? scratch() : "") : profile_closing(how);

    std::vector<std::string> words{ CONFINER, "-p", p.text };

    for(const std::string& d : p.parameters) { words.push_back("-D"); words.push_back(d); }

    words.insert(words.end(), argv.begin(), argv.end());

    return run_as(words, confined, how);
}

void find_compiler(const std::string& root, const manner& how) {
#if !defined(__APPLE__)
    return;
#endif

    if(!(how.box.on || how.reads_only) || !missing().empty()) return;

    static std::mutex one;
    static bool tried = false;

    // Held while it looks, so that another waits for the answer.
    const std::lock_guard<std::mutex> lock(one);

    if(tried) return;

    tried = true;

    manner looks;

    looks.box = how.box;
    looks.reads_only = true;
    looks.kept_back = how.kept_back;
    looks.unread = how.unread;
    looks.unwritten = how.unwritten;
    looks.wanted = how.wanted;
    looks.most = std::chrono::seconds(20);

    // xcode-select first: with no Xcode, xcrun would offer to install it.
    try { run({ "/bin/sh", "-c", "/usr/bin/xcode-select -p && /usr/bin/xcrun -f cc" }, root, looks); }
    // What comes next says it better, if it matters to that at all.
    catch(std::exception&) {}
}

namespace {

/** What it looks like when something is refused. */
#if defined(__APPLE__)
const std::string REFUSED = "was \"not permitted\"";
const std::string ITS_TMP = "in /tmp", ITS_LOOPBACK = "can connect only to this machine",
                  REACHES = "connects to this machine only";
#else
const std::string REFUSED = "was denied, is \"read-only\", or is not there though the user has it";
const std::string ITS_TMP = "in a /tmp of its own", ITS_LOOPBACK = "can connect only to this machine, and there only to servers that it started itself",
                  REACHES = "connects only to servers that it started itself";
#endif

}

std::string explain(const manner& how) {
    const settings& s = how.box;

    if(!s.on && !how.reads_only)
        return only_closes(how) ? "[The user's rules close some files of the project to this. If something " + REFUSED +
                                  ", that is why, and it is not to be gone round. For that it runs where "
                                  "sudo and ps cannot, nor a program that makes a sandbox of its own.]"
                                : "";

    if(how.reads_only)
        return "[This ran in a sandbox in which it can only read the project and the system's programs, and "
               "write in $TMPDIR. It has no network, and files that may hold secrets are closed. If something " + REFUSED +
               ", that is why. What has to write in the project is to be asked for with "
               "\"writes\": true, and a path outside of it is to be named in \"also_reads\". What cannot work in "
               "a sandbox at all is to be asked for with \"outside\".]";

    return std::string("[This ran in a sandbox: it can write only in the project, in $TMPDIR "
                       "and " + ITS_TMP + ", but not in .git (a git command that the user agrees to can, but for hooks, "
                       "config and rebases), cannot read the user's home directory or files that may "
                       "hold secrets, and ") +
           (s.reach == network::none ? "has no network"
            : s.reach == network::loopback ? ITS_LOOPBACK
                                           : "can use the network") +
           ". If something " + REFUSED + " or a host was not found, that is why: no change to "
           "the code will help, so " +
           (how.shares_scratch ? "name the paths that it needs in \"also_reads\" or \"also_writes\", or, if it cannot "
                                 "work in a sandbox at all, ask for it with \"outside\", or " : "") +
           "say what it needs.]";
}

std::vector<std::string> describe(const settings& s) {
    if(!s.on) return { "a build or a command is not confined (sandbox = off): it can do anything that you can" };

    if(!missing().empty())
        return { "nothing is confined, so a build or a command is asked about each time: " + missing() };

    std::vector<std::string> all{
        "a build, or a command that writes, is confined: it writes in the project, but not in .git, and in /tmp",
        std::string("  and ") + (s.reach == network::none ? "has no network"
                                 : s.reach == network::loopback ? REACHES: "has the network") +
            ", and does not read your home directory outside of the project" };

    for(const std::string& r : s.read) all.push_back("  it may read " + r);
    for(const std::string& w : s.write) all.push_back("  it may write " + w);

    return all;
}

}
}
}
