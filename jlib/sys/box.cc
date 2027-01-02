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

#include <jlib/sys/box.hh>

#include <algorithm>
#include <atomic>
#include <cerrno>
#include <csignal>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <new>
#include <stdexcept>
#include <vector>

#include <fcntl.h>
#include <poll.h>
#include <spawn.h>
#include <sys/resource.h>
#include <sys/socket.h>
#include <sys/wait.h>
#include <unistd.h>

#if defined(__APPLE__)

#include <libproc.h>
#include <mach/mach.h>
#include <mach-o/dyld.h>

// <sandbox.h> has had these marked as deprecated since 10.8, and documents only
// the profiles that have names. The one meant for this, pure-computation, kills
// the process at its first read of anything, so it is of no use to one that is
// to be given something. Browsers call it as it is called here.
extern "C" {
int sandbox_init(const char* profile, std::uint64_t flags, char** error);
void sandbox_free_error(char* error);
}

#define JLIB_BOX 1

// Before 2.34 glibc cannot be told to close everything else in what it starts.
#elif defined(__linux__) && defined(__GLIBC__) && __GLIBC_PREREQ(2, 34) && \
    (defined(__x86_64__) || defined(__aarch64__))

#include <linux/audit.h>
#include <linux/filter.h>
#include <linux/seccomp.h>
#include <sys/prctl.h>
#include <sys/syscall.h>

#include <cstddef>
#include <fstream>

#define JLIB_BOX 1

#endif

namespace jlib {
namespace sys {
namespace box {

namespace {

// Said by a program to itself, as the first of its arguments.
const char* const IN_A_BOX = "--jlib-sys-box";

// How an answer begins: which of these it is, and how long the rest is.
enum kind : char { ANSWER = 'a', FAILED = 'f', NO_BOX = 'n' };

const std::size_t HEADER = 1 + sizeof(std::uint64_t);

// What was thrown in there is a stranger's as much as an answer is, and is
// likely to be shown to somebody, on a terminal.
const std::size_t LONGEST_MESSAGE = 200;

// Without it a box would be the whole program over again, which would come to
// where it asks for a box.
std::atomic<bool> served{false};

std::string because(const std::string& what) {
    return what + ": " + std::strerror(errno);
}

#ifdef JLIB_BOX

using clock = std::chrono::steady_clock;

std::string plain(const std::string& message) {
    std::string s = message.substr(0, LONGEST_MESSAGE);

    for(char& c : s) if(c < ' ' || c > '~') c = '?';

    return s;
}

/* Inside. */

bool write_all(const char* p, std::size_t n) {
    while(n > 0) {
        const ssize_t did = ::write(STDOUT_FILENO, p, n);

        if(did < 0 && errno == EINTR) continue;
        if(did <= 0) return false;

        p += did;
        n -= did;
    }

    return true;
}

[[noreturn]] void say(kind what, const std::string& s) {
    char header[HEADER];
    const std::uint64_t n = s.size();

    header[0] = what;
    std::memcpy(header + 1, &n, sizeof n);

    // And not exit(): what the program does when it ends is not for here.
    ::_exit(write_all(header, sizeof header) && write_all(s.data(), s.size()) ? 0 : 1);
}

#if defined(__SANITIZE_ADDRESS__)
#define JLIB_BOX_IS_OPEN 1
#elif defined(__has_feature)
#if __has_feature(address_sanitizer)
#define JLIB_BOX_IS_OPEN 1
#endif
#endif

void hold_to(int what, const char* name, rlim_t most) {
    struct rlimit r;

    r.rlim_cur = r.rlim_max = most;

    if(::setrlimit(what, &r) != 0) throw std::runtime_error(because(std::string("setrlimit ") + name));
}

#if defined(__APPLE__)

[[maybe_unused]] std::uint64_t memory_now() {
    mach_task_basic_info_data_t info;
    mach_msg_type_number_t n = MACH_TASK_BASIC_INFO_COUNT;

    if(::task_info(mach_task_self(), MACH_TASK_BASIC_INFO,
                   reinterpret_cast<task_info_t>(&info), &n) != KERN_SUCCESS) {
        throw std::runtime_error("cannot tell how much memory there is already");
    }

    return info.virtual_size;
}

[[maybe_unused]] void confine() {
    char* why = nullptr;

    if(::sandbox_init("(version 1)(deny default)", 0, &why) != 0) {
        const std::string s = why ? why : "no reason given";

        if(why) ::sandbox_free_error(why);

        throw std::runtime_error("sandbox_init: " + s);
    }
}

#else

[[maybe_unused]] std::uint64_t memory_now() {
    std::ifstream f("/proc/self/statm");
    std::uint64_t pages = 0;

    if(!(f >> pages)) throw std::runtime_error("cannot tell how much memory there is already");

    return pages * ::sysconf(_SC_PAGESIZE);
}

[[maybe_unused]] void confine() {
#if defined(__x86_64__)
    const std::uint32_t arch = AUDIT_ARCH_X86_64;
#else
    const std::uint32_t arch = AUDIT_ARCH_AARCH64;
#endif

    // All that is needed by who computes, and reads and writes what is open.
    // Not one of them takes a path, an address or another process.
    static const std::uint32_t allowed[] = {
        __NR_read, __NR_write, __NR_exit, __NR_exit_group,
        __NR_brk, __NR_mmap, __NR_munmap, __NR_mremap, __NR_mprotect, __NR_madvise,
        __NR_futex, __NR_rt_sigreturn, __NR_rt_sigprocmask,
        __NR_clock_gettime, __NR_getrandom,
    };

    std::vector<sock_filter> f;

    const auto load = [&](std::size_t at) {
        f.push_back(BPF_STMT(BPF_LD | BPF_W | BPF_ABS, static_cast<std::uint32_t>(at)));
    };
    const auto give = [&](std::uint32_t what) {
        f.push_back(BPF_STMT(BPF_RET | BPF_K, what));
    };

    // The numbers are another architecture's if it is called as one of those.
    load(offsetof(seccomp_data, arch));
    f.push_back(BPF_JUMP(BPF_JMP | BPF_JEQ | BPF_K, arch, 1, 0));
    give(SECCOMP_RET_KILL_PROCESS);
    load(offsetof(seccomp_data, nr));

    for(const std::uint32_t nr : allowed) {
        f.push_back(BPF_JUMP(BPF_JMP | BPF_JEQ | BPF_K, nr, 0, 1));
        give(SECCOMP_RET_ALLOW);
    }

    // Refused and not killed, as on macOS: a library that asks for something it
    // can do without goes on without it.
    give(SECCOMP_RET_ERRNO | EPERM);

    const sock_fprog program = { static_cast<unsigned short>(f.size()), f.data() };

    if(::prctl(PR_SET_NO_NEW_PRIVS, 1, 0, 0, 0) != 0) throw std::runtime_error(because("no_new_privs"));

    // Of every thread, if something has started one: it is for one otherwise.
    if(::syscall(__NR_seccomp, SECCOMP_SET_MODE_FILTER, SECCOMP_FILTER_FLAG_TSYNC, &program) != 0) {
        throw std::runtime_error(because("seccomp"));
    }
}

#endif

/**
 * What it was given, which is `size` bytes.
 *
 * **It is not told by the other end being closed.** macOS now and then does not
 * wake one that is waiting for that, when it is closed just as it begins to
 * wait: with eight boxes at once some one in five hundred had read all that
 * there was and slept until its time was up.
 */
std::string read_all(std::size_t size) {
    std::string s;
    char some[65536];

    while(s.size() < size) {
        const ssize_t n = ::read(STDIN_FILENO, some, std::min(sizeof some, size - s.size()));

        if(n < 0 && errno == EINTR) continue;
        if(n < 0) throw std::runtime_error(because("reading what it was given"));
        if(n == 0) throw std::runtime_error("it was not given all that it was to have");

        s.append(some, n);
    }

    return s;
}

[[noreturn]] void inside(int argc, char** argv, const std::map<std::string, work>& works) {
    const work* what = nullptr;

    try {
        if(argc != 6) throw std::runtime_error("started with something other than run()");

        const auto found = works.find(argv[2]);

        if(found == works.end()) throw std::runtime_error(std::string("serve() was not given ") + argv[2]);

        what = &found->second;

        const std::uint64_t memory = std::strtoull(argv[3], nullptr, 10);
        const std::uint64_t seconds = std::strtoull(argv[4], nullptr, 10);

        // No core on the disk. And it ends by itself if whoever would have ended
        // it is gone.
        hold_to(RLIMIT_CORE, "core", 0);
        hold_to(RLIMIT_CPU, "cpu", seconds);

#ifdef JLIB_BOX_IS_OPEN
        // **With AddressSanitizer there are no walls.** It wants terabytes for
        // itself, and files, and calls that a box has not got, and could not say
        // what it found. What is done in here is still in a process of its own,
        // and looked at better than anywhere else. No build for anybody's use.
        (void)memory;
#else
        hold_to(RLIMIT_AS, "as", memory_now() + memory);

        confine();
#endif
    }
    catch(const std::exception& e) { say(NO_BOX, plain(e.what())); }

    // And only now is there anything of a stranger's in here.
    try { say(ANSWER, (*what)(read_all(std::strtoull(argv[5], nullptr, 10)))); }
    catch(const std::bad_alloc&) { say(FAILED, "it needed more memory than it may have"); }
    catch(const std::exception& e) { say(FAILED, plain(e.what())); }
    catch(...) { say(FAILED, "it threw something that is no exception"); }
}

/* Outside. */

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

/** Has a cutoff end this one too, for as long as it is open. */
class ended_by {
public:
    ended_by(cutoff* cut, int fd) : m_cut(cut), m_fd(fd) { if(m_cut) m_cut->add(m_fd); }
    ~ended_by() { if(m_cut) m_cut->remove(m_fd); }

    ended_by(const ended_by&) = delete;
    ended_by& operator=(const ended_by&) = delete;

private:
    cutoff* m_cut;
    int m_fd;
};

/** A process that is not there any more when this is not. */
class child {
public:
    explicit child(pid_t pid) : m_pid(pid) {}
    ~child() { end(); }

    child(const child&) = delete;
    child& operator=(const child&) = delete;

    /** End it, if it has not. @return how it ended, or 0 if that is not known */
    int end() {
        if(m_pid <= 0) return 0;

        // Whether or not it has ended: it may have closed its output and gone
        // on. One that has keeps its number until it is waited for.
        ::kill(m_pid, SIGKILL);

        int status = 0;
        pid_t got;

        while((got = ::waitpid(m_pid, &status, 0)) < 0 && errno == EINTR) {}

        m_pid = -1;

        return got < 0 ? 0 : status;
    }

    pid_t get() const { return m_pid; }

private:
    pid_t m_pid;
};

std::string this_program() {
#if defined(__APPLE__)
    std::uint32_t n = 0;

    ::_NSGetExecutablePath(nullptr, &n);

    std::string path(n, '\0');

    if(::_NSGetExecutablePath(path.data(), &n) != 0) throw unavailable("cannot tell what program this is");

    return path.c_str();
#else
    return "/proc/self/exe";
#endif
}

/** Throws unavailable for what is not 0, which is how these say it. */
void need(int failed, const char* what) {
    if(failed) throw unavailable(std::string(what) + ": " + std::strerror(failed));
}

pid_t start(const std::string& name, const limits& most, std::size_t size, int theirs) {
    const std::string path = this_program();
    const auto seconds = std::chrono::ceil<std::chrono::seconds>(most.time).count() + 1;

    std::vector<std::string> words = { path, IN_A_BOX, name, std::to_string(most.memory),
                                       std::to_string(seconds), std::to_string(size) };
    std::vector<std::string> settings;

    // Nothing of the environment, where people keep keys, but for where the
    // libraries are: a program that has not been installed does not start
    // without it. And where a sanitizer is to write what it finds, or nobody
    // would hear of it: there is no other way out for it in there.
    for(const char* const kept : { "DYLD_LIBRARY_PATH", "LD_LIBRARY_PATH",
#ifdef JLIB_BOX_IS_OPEN
                                   "ASAN_OPTIONS", "UBSAN_OPTIONS", "PATH",
#endif
                                 }) {
        if(const char* const v = std::getenv(kept)) settings.push_back(std::string(kept) + "=" + v);
    }

    const auto pointers = [](std::vector<std::string>& from) {
        std::vector<char*> to;

        for(std::string& s : from) to.push_back(s.data());

        to.push_back(nullptr);

        return to;
    };

    std::vector<char*> argv = pointers(words), environment = pointers(settings);

    struct files {
        posix_spawn_file_actions_t it;
        files() { need(::posix_spawn_file_actions_init(&it), "posix_spawn_file_actions_init"); }
        ~files() { ::posix_spawn_file_actions_destroy(&it); }
    } open;

    struct attributes {
        posix_spawnattr_t it;
        attributes() { need(::posix_spawnattr_init(&it), "posix_spawnattr_init"); }
        ~attributes() { ::posix_spawnattr_destroy(&it); }
    } how;

    need(::posix_spawn_file_actions_adddup2(&open.it, theirs, STDIN_FILENO), "its input");
    need(::posix_spawn_file_actions_adddup2(&open.it, theirs, STDOUT_FILENO), "its output");
    need(::posix_spawn_file_actions_addopen(&open.it, STDERR_FILENO, "/dev/null", O_WRONLY, 0), "its errors");

    // A session of its own has no terminal. And everything else is closed,
    // whatever anybody forgot to say about it: the program may have connections
    // open to where somebody is logged in.
    short flags = POSIX_SPAWN_SETSID | POSIX_SPAWN_SETSIGMASK | POSIX_SPAWN_SETSIGDEF;

#if defined(__APPLE__)
    flags |= POSIX_SPAWN_CLOEXEC_DEFAULT;
#else
    need(::posix_spawn_file_actions_addclosefrom_np(&open.it, STDERR_FILENO + 1), "closing the rest");
#endif

    sigset_t none, all;

    sigemptyset(&none);
    sigfillset(&all);

    need(::posix_spawnattr_setsigmask(&how.it, &none), "its signals");
    need(::posix_spawnattr_setsigdefault(&how.it, &all), "its signals");
    need(::posix_spawnattr_setflags(&how.it, flags), "a session of its own");

    pid_t pid = -1;

    need(::posix_spawn(&pid, path.c_str(), &open.it, &how.it, argv.data(), environment.data()),
         "starting this program again");

    return pid;
}

#if defined(__APPLE__)

// The limit there is on how much of the address space is taken, of which it has
// 400 GB at the start that are set aside and not used. Who has taken it over can
// give those back, and have that much memory instead. So what it really uses is
// looked at from out here, with room for what the program has of its own.
const long long LOOK_AGAIN = 50;
const std::uint64_t ROOM = std::uint64_t(128) << 20;

bool too_large(pid_t pid, std::uint64_t memory) {
    struct rusage_info_v0 r;

    return ::proc_pid_rusage(pid, RUSAGE_INFO_V0, reinterpret_cast<rusage_info_t*>(&r)) == 0 &&
        r.ri_phys_footprint > ROOM && r.ri_phys_footprint - ROOM > memory;
}

#else

const long long LOOK_AGAIN = 60000;

bool too_large(pid_t, std::uint64_t) { return false; }

#endif

/** All that it sends, until it has said it all, or will say no more. */
std::string talk(int fd, pid_t pid, const std::string& input, const limits& most, clock::time_point until) {
    std::string came;
    std::size_t sent = 0;
    bool sending = true;
    char some[65536];

    while(true) {
        if(sending && sent == input.size()) {
            ::shutdown(fd, SHUT_WR);
            sending = false;
        }

        const auto left = std::chrono::ceil<std::chrono::milliseconds>(until - clock::now()).count();

        if(left <= 0) throw error("it took longer than it may");
        if(too_large(pid, most.memory)) throw error("it used more memory than it may have");

        struct pollfd p = { fd, static_cast<short>(POLLIN | (sending ? POLLOUT : 0)), 0 };

        const int ready = ::poll(&p, 1, static_cast<int>(std::min<long long>(left, LOOK_AGAIN)));

        if(ready < 0 && errno != EINTR) throw error(because("poll"));
        if(ready <= 0) continue;

        if(sending && (p.revents & (POLLOUT | POLLERR | POLLHUP))) {
            const sigpipe_guard guard;
            const ssize_t n = ::write(fd, input.data() + sent, input.size() - sent);

            if(n > 0) sent += n;

            // It has gone, or wants no more. What it said of that is to be read.
            else if(n < 0 && errno != EAGAIN && errno != EINTR) sending = false;
        }

        if(p.revents & (POLLIN | POLLERR | POLLHUP)) {
            const ssize_t n = ::read(fd, some, sizeof some);

            if(n < 0 && (errno == EAGAIN || errno == EINTR)) continue;
            if(n <= 0) return came;

            came.append(some, n);

            if(came.size() < HEADER) continue;

            std::uint64_t size;
            std::memcpy(&size, came.data() + 1, sizeof size);

            if(size > (came[0] == ANSWER ? most.output : LONGEST_MESSAGE)) {
                throw error("it sent back more than it may");
            }

            if(came.size() - HEADER >= size) return came.substr(0, HEADER + size);
        }
    }
}

#endif // JLIB_BOX

}

#ifdef JLIB_BOX

void serve(int argc, char** argv, const std::map<std::string, work>& works) {
    if(argc > 1 && std::strcmp(argv[1], IN_A_BOX) == 0) inside(argc, argv, works);

    served = true;
}

std::string run(const std::string& name, const std::string& input, const limits& most, cutoff* cut) {
    if(!served) throw unavailable("box::serve() is not the first thing that this program does");

    const clock::time_point until = clock::now() + most.time;

    int both[2];

    if(::socketpair(AF_UNIX, SOCK_STREAM, 0, both) != 0) throw unavailable(because("socketpair"));

    descriptor ours(both[0]), theirs(both[1]);

    for(const int fd : both) ::fcntl(fd, F_SETFD, FD_CLOEXEC);

    ::fcntl(ours.get(), F_SETFL, O_NONBLOCK);
    nosigpipe(ours.get());

    const ended_by cutting(cut, ours.get());
    const auto stopped = [&] { return cut && cut->is_cut(); };

    if(stopped()) throw error("it was stopped");

    child process(start(name, most, input.size(), theirs.get()));

    theirs.close();

    const std::string came = talk(ours.get(), process.get(), input, most, until);
    const int status = process.end();

    if(stopped()) throw error("it was stopped");

    if(came.size() >= HEADER) {
        const std::string rest = came.substr(HEADER);
        std::uint64_t size;

        std::memcpy(&size, came.data() + 1, sizeof size);

        if(rest.size() == size) {
            switch(came[0]) {
            case ANSWER: return rest;
            case FAILED: throw error(plain(rest));
            case NO_BOX: throw unavailable(plain(rest));
            }

            // All of something, and none of these. How it ended is no answer to
            // that: it may well have been by our own hand, just now.
            throw error("it ended without an answer");
        }
    }

    if(WIFSIGNALED(status)) {
        throw error(std::string("it crashed: ") + ::strsignal(WTERMSIG(status)));
    }

    throw error("it ended without an answer");
}

#else

void serve(int, char**, const std::map<std::string, work>&) { served = true; }

std::string run(const std::string&, const std::string&, const limits&, cutoff*) {
    throw unavailable("nothing is known of how to make one on this system");
}

#endif

}
}
}
