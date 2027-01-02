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

// A process that can only compute (#558).
//
// What it cannot do is tried twice, by the same code: here, where each has to
// work, and in a box, where none may. Without the first, a machine that has no
// network would pass for one that keeps a process from it.
//
// And what it was started with is looked at before it is confined, since
// afterwards nobody could tell a descriptor that was closed from one that may
// not be asked about.

#include <jlib/sys/box.hh>
#include <jlib/sys/keychain.hh>

#include "sanitized.hh"
#include "confined.hh"

#include <atomic>
#include <chrono>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <functional>
#include <iostream>
#include <memory>
#include <sstream>
#include <string>
#include <thread>
#include <vector>

#include <arpa/inet.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <signal.h>
#include <spawn.h>
#include <sys/mman.h>
#include <sys/resource.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

#if defined(__APPLE__)
#include <mach/mach.h>
#include <mach/mach_vm.h>
#endif

namespace box = jlib::sys::box;
using namespace std::chrono_literals;

extern char** environ;

static int failures = 0;

static void ok(const std::string& what, bool good, const std::string& detail = "") {
    if(!good) ++failures;
    std::cout << (good ? "  ok   " : "  FAIL ") << what;
    if(!good && !detail.empty()) std::cout << ": " << detail;
    std::cout << std::endl;
}

static double seconds_of(const std::function<void()>& what) {
    const auto from = std::chrono::steady_clock::now();
    what();
    return std::chrono::duration<double>(std::chrono::steady_clock::now() - from).count();
}

/* What is asked for in there. */

static std::string g_started;   // what it had, before it was confined

static std::string started_with() {
    std::ostringstream o;
    int open = 0, terminals = 0, settings = 0;

    for(int fd = 0; fd < 1024; fd++) {
        if(::fcntl(fd, F_GETFD) >= 0) open++;
        if(::isatty(fd)) terminals++;
    }

    for(char** e = environ; *e; e++) {
        // The second is macOS's own, out of nothing but who is running this:
        // CoreFoundation sets it on being loaded, whatever came from outside.
        if(std::strstr(*e, "LIBRARY_PATH=") == nullptr && std::strncmp(*e, "__CF_USER_TEXT_ENCODING=", 24) != 0) settings++;
    }

    o << "open " << open << ", terminals " << terminals << ", settings " << settings
      << ", session " << (::getsid(0) == ::getpid() ? "its own" : "somebody's");

    return o.str();
}

static std::string probes(const std::string& in) {
    std::istringstream i(in);
    std::string path;
    int port = 0, pid = 0;
    std::ostringstream o;

    i >> path >> port >> pid;

    const auto tried = [&](const char* what, bool worked) { o << (worked ? "+" : "-") << what << "\n"; };

    struct stat st;

    tried("open a file to read", ::open(path.c_str(), O_RDONLY) >= 0);
    tried("open one to write", ::open(path.c_str(), O_WRONLY) >= 0);
    tried("make one", ::open((path + ".made").c_str(), O_CREAT | O_WRONLY, 0600) >= 0);
    tried("look at one", ::stat(path.c_str(), &st) == 0);
    tried("remove one", ::unlink((path + ".made").c_str()) == 0);

    struct sockaddr_in a;
    std::memset(&a, 0, sizeof a);
    a.sin_family = AF_INET;
    a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    a.sin_port = htons(port);

    int s = ::socket(AF_INET, SOCK_STREAM, 0);
    tried("connect", s >= 0 && ::connect(s, reinterpret_cast<sockaddr*>(&a), sizeof a) == 0);

    a.sin_port = 0;
    s = ::socket(AF_INET, SOCK_STREAM, 0);
    tried("listen", s >= 0 && ::bind(s, reinterpret_cast<sockaddr*>(&a), sizeof a) == 0 && ::listen(s, 1) == 0);

    s = ::socket(AF_INET, SOCK_DGRAM, 0);
    a.sin_port = htons(port);
    tried("send a datagram", s >= 0 && ::sendto(s, "x", 1, 0, reinterpret_cast<sockaddr*>(&a), sizeof a) == 1);

    pid_t p = -1;
    char program[] = "/bin/echo";
    char* const argv[] = { program, nullptr };
    posix_spawn_file_actions_t quiet;
    ::posix_spawn_file_actions_init(&quiet);
    ::posix_spawn_file_actions_addopen(&quiet, 1, "/dev/null", O_WRONLY, 0);
    int status = 1;
    const bool spawned = ::posix_spawn(&p, program, &quiet, nullptr, argv, environ) == 0 &&
        ::waitpid(p, &status, 0) == p && status == 0;
    tried("start a program", spawned);

    p = ::fork();
    if(p == 0) ::_exit(0);
    if(p > 0) ::waitpid(p, &status, 0);
    tried("fork", p > 0);

    tried("signal another process", ::kill(pid, 0) == 0);

    // The code for it is there, as jynx has logins to remember and decodes its
    // pictures in here. Only which there are, which nobody is asked about.
    if(jlib::sys::keychain::there()) {
        bool seen = true;

        try { jlib::sys::keychain("jlib-test").names(); }
        catch(std::exception&) { seen = false; }

        tried("see what the keychain has", seen);
    }

    return o.str();
}

static std::string claims(char kind, std::uint64_t size, const std::string& rest) {
    std::string s(1, kind);
    s.append(reinterpret_cast<const char*>(&size), sizeof size);
    return s + rest;
}

/** As somebody would who had taken it over, and need not keep to anything. */
[[noreturn]] static void send_raw(const std::string& s) {
    if(::write(1, s.data(), s.size()) < 0) ::_exit(3);
    ::_exit(0);
}

/** Busy, and never done. */
[[noreturn]] static void forever() {
    static std::atomic<unsigned> n{0};

    while(true) n++;
}

static std::string use(std::size_t mb) {
    std::vector<std::unique_ptr<char[]>> all;

    for(std::size_t i = 0; i < mb; i += 16) {
        all.emplace_back(new char[16 << 20]);
        std::memset(all.back().get(), 1, 16 << 20);
    }

    return "used it";
}

/** Give back what macOS sets aside at the start, and take it as memory. */
static std::string give_back(const std::string&) {
#if defined(__APPLE__)
    mach_vm_address_t at = 0;
    mach_vm_size_t size = 0;

    while(true) {
        vm_region_basic_info_data_64_t info;
        mach_msg_type_number_t n = VM_REGION_BASIC_INFO_COUNT_64;
        mach_port_t object;

        if(::mach_vm_region(mach_task_self(), &at, &size, VM_REGION_BASIC_INFO_64,
                            reinterpret_cast<vm_region_info_t>(&info), &n, &object) != KERN_SUCCESS) break;

        if(info.protection == 0 && size > (1ull << 30)) ::mach_vm_deallocate(mach_task_self(), at, size);

        at += size;
    }
#endif

    use(1024);

    forever();
}

static int deeper(volatile int* above) {
    volatile int here[4096];
    here[0] = *above + 1;
    return deeper(here) + here[0];
}

static const std::map<std::string, box::work> WORKS = {
    { "echo", [](const std::string& s) { return s; } },
    { "started", [](const std::string&) { return g_started; } },
    { "probes", probes },
    { "throw", [](const std::string& s) -> std::string { throw std::runtime_error(s); } },
    { "throw 7", [](const std::string&) -> std::string { throw 7; } },
    { "null", [](const std::string&) -> std::string { *static_cast<volatile int*>(nullptr) = 1; return "alive"; } },
    { "abort", [](const std::string&) -> std::string { std::abort(); } },
    { "deep", [](const std::string&) { volatile int v = 0; return std::to_string(deeper(&v)); } },
    { "hang", [](const std::string&) -> std::string { forever(); } },
    { "use", [](const std::string& s) { return use(std::stoul(s)); } },
    { "much", [](const std::string& s) { return std::string(std::stoul(s), 'x'); } },
    { "raise", [](const std::string&) -> std::string {
        struct rlimit r;
        r.rlim_cur = r.rlim_max = RLIM_INFINITY;
        ::setrlimit(RLIMIT_AS, &r);
        return use(256); } },
    { "give back", give_back },
    { "claims all", [](const std::string&) -> std::string { send_raw(claims('a', ~std::uint64_t(0), "x")); } },
    { "claims more", [](const std::string&) -> std::string { send_raw(claims('a', 100, "x")); } },
    { "claims other", [](const std::string&) -> std::string { send_raw(claims('z', 1, "x")); } },
    { "claims a message", [](const std::string&) -> std::string { send_raw(claims('f', 4, "\033[2J")); } },
    { "claims a long message", [](const std::string&) -> std::string { send_raw(claims('f', 5000, std::string(5000, 'x'))); } },
    { "claims half", [](const std::string&) -> std::string { send_raw("a\1"); } },
    { "claims nothing", [](const std::string&) -> std::string { ::_exit(0); } },
    { "one more", [](const std::string&) -> std::string { send_raw(claims('a', 3, "yes and more")); } },
    { "another", [](const std::string& s) { return box::run("echo", s); } },
};

/* Out here. */

/** What came of it: the answer, or which of the two was thrown, and why. */
static std::string outcome(const std::string& name, const std::string& in = "",
                           const box::limits& most = box::limits(), jlib::sys::cutoff* cut = nullptr) {
    try { return box::run(name, in, most, cut); }
    catch(const box::unavailable& e) { return std::string("unavailable: ") + e.what(); }
    catch(const box::error& e) { return std::string("error: ") + e.what(); }
}

static bool has(const std::string& s, const std::string& what) { return s.find(what) != s.npos; }

static void check(const std::string& what, const std::string& got, const std::string& wanted) {
    ok(what, has(got, wanted), got.substr(0, 200));
}

static void answers() {
    std::cout << "what comes back:\n";

    ok("what it was given", outcome("echo", "hello") == "hello", outcome("echo", "hello"));
    ok("nothing, for nothing", outcome("echo", "").empty(), outcome("echo", ""));

    std::string every;
    for(int i = 0; i < 256; i++) every += static_cast<char>(i);
    ok("every byte there is", outcome("echo", every) == every);

    // More than a socket holds, both ways.
    std::string large(20 << 20, '\0');
    for(std::size_t i = 0; i < large.size(); i++) large[i] = static_cast<char>(i * 7 + (i >> 11));
    ok("twenty megabytes", outcome("echo", large) == large);

    std::atomic<int> right{0};
    std::vector<std::thread> all;
    for(int i = 0; i < 8; i++) {
        all.emplace_back([&, i] {
            const std::string mine(100000 + i, static_cast<char>('a' + i));
            if(outcome("echo", mine) == mine) right++;
        });
    }
    for(std::thread& t : all) t.join();
    ok("each its own, of eight at once", right == 8, std::to_string(right));

    // One in some five hundred slept until its time was up (#604), so there have
    // to be a good many.
    std::atomic<int> wrong{0};
    all.clear();
    for(int i = 0; i < 8; i++) {
        all.emplace_back([&, i] {
            const std::string mine(100000 + i, static_cast<char>('a' + i));
            for(int k = 0; k < 200; k++) if(outcome("echo", mine) != mine) wrong++;
        });
    }
    for(std::thread& t : all) t.join();
    ok("  and of sixteen hundred", wrong == 0, std::to_string(wrong) + " not");
}

static void has_nothing(const std::string& path, int port) {
    std::cout << "what it has:\n";

    // Not close-on-exec, any of them, and one that is a long way up.
    const int low = ::open(path.c_str(), O_RDONLY), high = ::fcntl(low, F_DUPFD, 700);
    ::setenv("JLIB_TEST_KEY", "secret", 1);

    ok("there is something to be kept from it", low > 2 && high >= 700 && has(started_with(), "session somebody's"),
       started_with());

    const std::string s = outcome("started");
    check("its three descriptors and no more", s, "open 3,");
    check("no terminal among them", s, "terminals 0");
    check("nothing of the environment", s, "settings 0");
    check("a session of its own, so no terminal at all", s, "session its own");

    ::close(low);
    ::close(high);

    std::cout << "what it can do:\n";

    const std::string in = path + " " + std::to_string(port) + " " + std::to_string(::getpid());
    std::istringstream here(probes(in)), there(outcome("probes", in));
    std::string a, b;
    int n = 0;

    while(std::getline(here, a)) {
        std::getline(there, b);
        ok(a.substr(1) + ": here, and not there", a[0] == '+' && b == "-" + a.substr(1), a + " " + b);
        n++;
    }

    ok("that is all of them", n == (jlib::sys::keychain::there() ? 12 : 11), std::to_string(n));
}

static void goes_wrong() {
    std::cout << "when it goes wrong:\n";

    check("what it threw is said", outcome("throw", "no such marker"), "error: sys exception: no such marker");
    ok("and cannot write to a terminal", !has(outcome("throw", "a\033[2Jb"), "\033") &&
       has(outcome("throw", "a\033[2Jb"), "a?[2Jb"), outcome("throw", "a\033[2Jb"));
    ok("nor go on for long", outcome("throw", std::string(5000, 'x')).size() < 300);
    check("what is no exception", outcome("throw 7"), "error: ");
    check("a crash", outcome("null"), "it crashed");
    check("an abort", outcome("abort"), "it crashed");
    check("no more stack", outcome("deep"), "it crashed");

    box::limits brief;
    brief.time = 700ms;

    std::string s;
    const double took = seconds_of([&] { s = outcome("hang", "", brief); });
    check("no end to it", s, "longer than it may");
    ok("which took as long as it was given", took >= 0.7 && took < 3, std::to_string(took));

    box::limits small;
    small.memory = 64 << 20;
    check("too much memory", outcome("use", "128", small), "more memory than it may");
    check("and as much as it may have", outcome("use", "32", small), "used it");
    check("which it cannot have raised", outcome("raise", "", small), "more memory than it may");


    std::string given;
    const double until = seconds_of([&] { given = outcome("give back", "", small); });
    check("nor got round, by giving back what it did not use", given, "more memory than it may have");
    ok("which is seen long before the time is up", until < 2, std::to_string(until));

    box::limits large;
    large.memory = std::size_t(512) << 20;
    check("350 MB, of the 512 that it was given", outcome("use", "352", large), "used it");

    box::limits few;
    few.output = 1000;
    ok("as much as may come back", outcome("much", "1000", few) == std::string(1000, 'x'));
    check("and one byte over", outcome("much", "1001", few), "more than it may");
}

static void taken_over() {
    std::cout << "when somebody else has it:\n";

    check("it says that all there is will come", outcome("claims all"), "more than it may");
    check("more than does come", outcome("claims more"), "without an answer");
    check("something that is no answer", outcome("claims other"), "without an answer");
    check("a message for the terminal", outcome("claims a message"), "error: sys exception: ?[2J");
    check("a message with no end", outcome("claims a long message"), "more than it may");
    check("half of a beginning", outcome("claims half"), "without an answer");
    check("nothing", outcome("claims nothing"), "without an answer");
    ok("more after the end, which is not taken", outcome("one more") == "yes", outcome("one more"));
}

static void stopped() {
    std::cout << "stopping it:\n";

    jlib::sys::cutoff cut;
    std::string s;
    std::thread other([&] { std::this_thread::sleep_for(300ms); cut.cut(); });
    const double took = seconds_of([&] { s = outcome("hang", "", box::limits(), &cut); });
    other.join();

    check("from another thread", s, "it was stopped");
    ok("at once", took < 2, std::to_string(took));

    // One that would never end, or it could have been done and then disowned.
    const double after = seconds_of([&] { s = outcome("hang", "", box::limits(), &cut); });
    check("and nothing is begun after it", s, "it was stopped");
    ok("which takes no time", after < 2, std::to_string(after));

    jlib::sys::cutoff unused;
    ok("one that nobody uses", outcome("echo", "x", box::limits(), &unused) == "x");
}

static void no_box(const std::string& self) {
    std::cout << "no box:\n";

    // It says so while there is still much to be sent to it.
    check("a name that serve() has not got", outcome("nobody", std::string(5 << 20, 'x')), "unavailable: ");

    // And it may have gone before that is noticed, with what it said unread.
    std::atomic<int> said{0};
    std::vector<std::thread> all;
    for(int i = 0; i < 16; i++) {
        all.emplace_back([&] {
            const std::string much(5 << 20, 'x');
            for(int j = 0; j < 20; j++) if(has(outcome("nobody", much), "serve() was not given nobody")) said++;
        });
    }
    for(std::thread& t : all) t.join();
    ok("every time, of 320", said == 320, std::to_string(said));

    check("one from inside of one", outcome("another", "x"), "error: ");

    std::string out, err;
    jlib::sys::run({ self, "--without-serve" }, out, err);
    check("serve() was not called", out, "unavailable: sys exception: box::serve()");
}

static int open_here() {
    int n = 0;
    for(int fd = 0; fd < 1024; fd++) if(::fcntl(fd, F_GETFD) >= 0) n++;
    return n;
}

int main(int argc, char** argv) {
    // Before it is confined, and so before what is meant to be the first line.
    if(argc > 1 && std::strcmp(argv[1], "--jlib-sys-box") == 0) g_started = started_with();

    if(argc > 1 && std::strcmp(argv[1], "--without-serve") == 0) {
        std::cout << outcome("echo", "x") << std::endl;
        return 0;
    }

    box::serve(argc, argv, WORKS);

#if JLIB_TESTS_SANITIZED
    std::cout << "SKIP: a box has no walls with AddressSanitizer, see box.cc" << std::endl;
    return 77;
#endif

    const std::string first = outcome("echo", "x");

    if(has(first, "unavailable: ")) {
        // Which is what it is to say there, and all that can be tried of it.
        if(jlib::tests::confined()) {
            std::cout << "SKIP: this is in a sandbox, and macOS has no box inside of one: test it outside"
                      << std::endl;
            return 77;
        }

#if defined(__APPLE__) || defined(__linux__)
        std::cout << "  FAIL there should be one here: " << first << std::endl;
        return 1;
#else
        std::cout << "SKIP: " << first << std::endl;
        return 77;
#endif
    }

    char path[] = "/tmp/jlib_box_test_XXXXXX";
    const int file = ::mkstemp(path);
    ::close(file);

    const int listening = ::socket(AF_INET, SOCK_STREAM, 0);
    struct sockaddr_in a;
    std::memset(&a, 0, sizeof a);
    a.sin_family = AF_INET;
    a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    socklen_t length = sizeof a;
    if(::bind(listening, reinterpret_cast<sockaddr*>(&a), sizeof a) != 0 || ::listen(listening, 8) != 0 ||
       ::getsockname(listening, reinterpret_cast<sockaddr*>(&a), &length) != 0) {
        std::cout << "  FAIL no socket to try it with" << std::endl;
        return 1;
    }

    const int before = open_here();

    answers();
    goes_wrong();
    taken_over();
    stopped();
    no_box(argv[0]);

    std::cout << "what is left of them:\n";
    ok("no descriptor", open_here() == before, std::to_string(open_here()) + " and " + std::to_string(before));
    ok("no process", ::waitpid(-1, nullptr, WNOHANG) == -1 && errno == ECHILD);

    has_nothing(path, ntohs(a.sin_port));

    const int times = 20;
    const double took = seconds_of([&] { for(int i = 0; i < times; i++) box::run("echo", "x"); });
    std::cout << "  (one takes " << took / times * 1000 << " ms)\n";

    ::unlink(path);
    ::close(listening);

    std::cout << (failures ? "FAILED " + std::to_string(failures) : "all ok") << std::endl;
    return failures ? 1 : 0;
}
