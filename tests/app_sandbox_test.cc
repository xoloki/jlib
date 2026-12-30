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

// What a build can get at (#520).
//
// One program tries each thing and says what worked, and is run three times:
// free, where all of it has to work, or a machine with no network would pass
// for a sandbox; confined; and confined with something opened.

#include <jlib/apps/harness/sandbox.hh>

#include <chrono>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iostream>
#include <map>
#include <sstream>
#include <string>
#include <vector>

#include <arpa/inet.h>
#include <fcntl.h>
#include <limits.h>
#include <netinet/in.h>
#include <signal.h>
#include <sys/ioctl.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

#if defined(__linux__)
#include <cstddef>
#include <sys/syscall.h>
#endif

#if defined(__APPLE__)
#include <mach/mach.h>
#include <servers/bootstrap.h>
#endif

namespace fs = std::filesystem;
namespace sandbox = jlib::apps::sandbox;

static int failures = 0;

static void ok(const std::string& what, bool good, const std::string& detail = "") {
    if(!good) ++failures;
    std::cout << (good ? "  ok   " : "  FAIL ") << what;
    if(!good && !detail.empty()) std::cout << ": " << detail;
    std::cout << std::endl;
}

static bool has(const std::string& s, const std::string& what) { return s.find(what) != s.npos; }

static void put(const std::string& path, const std::string& text) {
    fs::create_directories(fs::path(path).parent_path());
    std::ofstream(path) << text;
}

/* What a build tries. */

static bool reads(const std::string& path) {
    char c;
    const int fd = ::open(path.c_str(), O_RDONLY);
    const bool did = fd >= 0 && ::read(fd, &c, 1) == 1;
    if(fd >= 0) ::close(fd);
    return did;
}

static bool writes(const std::string& path) {
    const int fd = ::open(path.c_str(), O_WRONLY | O_CREAT | O_APPEND | O_NOCTTY, 0600);
    const bool did = fd >= 0 && ::write(fd, "x", 1) == 1;
    if(fd >= 0) ::close(fd);
    return did;
}

/** Without waiting for somebody to type. */
static bool listens_to(const std::string& terminal) {
    const int fd = ::open(terminal.c_str(), O_RDONLY | O_NOCTTY | O_NONBLOCK);
    if(fd >= 0) ::close(fd);
    return fd >= 0;
}

/** Whether it is told that `name` is there: on Linux it does have a home
 *  directory, with nothing in it but what is open. */
static bool lists(const std::string& dir, const std::string& name) {
    std::error_code e;
    for(fs::directory_iterator i(dir, e), end; !e && i != end; i.increment(e)) if(i->path().filename() == name) return true;
    return false;
}

/** And back, or what comes after would not find it. */
static bool moves(const std::string& from, const std::string& to) {
    return ::rename(from.c_str(), to.c_str()) == 0 && ::rename(to.c_str(), from.c_str()) == 0;
}

static bool connects(int kind, const char* to, int port) {
    struct sockaddr_in a;
    std::memset(&a, 0, sizeof a);
    a.sin_family = AF_INET;
    a.sin_port = htons(port);
    ::inet_pton(AF_INET, to, &a.sin_addr);
    const int s = ::socket(AF_INET, kind, 0);
    const bool did = s >= 0 && ::connect(s, reinterpret_cast<sockaddr*>(&a), sizeof a) == 0;
    if(s >= 0) ::close(s);
    return did;
}

static bool listens(bool and_connects = false) {
    struct sockaddr_in a;
    std::memset(&a, 0, sizeof a);
    a.sin_family = AF_INET;
    a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    const int s = ::socket(AF_INET, SOCK_STREAM, 0);
    const bool did = s >= 0 && ::bind(s, reinterpret_cast<sockaddr*>(&a), sizeof a) == 0 && ::listen(s, 1) == 0;
    socklen_t length = sizeof a;
    const bool reached = !and_connects || (did && ::getsockname(s, reinterpret_cast<sockaddr*>(&a), &length) == 0 &&
                                           connects(SOCK_STREAM, "127.0.0.1", ntohs(a.sin_port)));
    if(s >= 0) ::close(s);
    return did && reached;
}

static bool own_terminal() {
    const int m = ::posix_openpt(O_RDWR | O_NOCTTY);
    if(m < 0 || ::grantpt(m) != 0 || ::unlockpt(m) != 0) return false;
    const int s = ::open(::ptsname(m), O_RDWR | O_NOCTTY);
    char c = 0;
    const bool did = s >= 0 && ::write(s, "x", 1) == 1 && ::read(m, &c, 1) == 1 && c == 'x';
    if(s >= 0) ::close(s);
    ::close(m);
    return did;
}

/** As the terminal of the session, which is what a program on a pty has. */
static bool controlling_terminal() {
    const int m = ::posix_openpt(O_RDWR | O_NOCTTY);
    if(m < 0 || ::grantpt(m) != 0 || ::unlockpt(m) != 0) return false;
    const pid_t p = ::fork();
    if(p == 0) {
        ::setsid();
        const int s = ::open(::ptsname(m), O_RDWR);
        ::ioctl(s, TIOCSCTTY, 0);
        ::_exit(::open("/dev/tty", O_RDWR) >= 0 ? 0 : 1);
    }
    int status = 1;
    ::waitpid(p, &status, 0);
    ::close(m);
    return status == 0;
}

#if defined(__linux__)
/** A socket with a name that is in no directory, as X11 has one: whoever is in
 *  the same network can speak to it. */
static int nameless(int pid, bool listens) {
    struct sockaddr_un a;
    std::memset(&a, 0, sizeof a);
    a.sun_family = AF_UNIX;
    const std::string name = "jlib_sandbox_" + std::to_string(pid);
    std::memcpy(a.sun_path + 1, name.data(), name.size());
    const socklen_t length = socklen_t(offsetof(sockaddr_un, sun_path) + 1 + name.size());
    const int s = ::socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
    if(s >= 0 && (listens ? ::bind(s, reinterpret_cast<sockaddr*>(&a), length) != 0 || ::listen(s, 16) != 0
                          : ::connect(s, reinterpret_cast<sockaddr*>(&a), length) != 0)) { ::close(s); return -1; }
    return s;
}
#endif

/* What is not in the way of a namespace, or of a profile. */
#if defined(__APPLE__)
static const char* const SPEAK = "speak to launchd", * const ASK = "ask launchd for a service";
#else
static const char* const SPEAK = "speak to a socket with no path", * const ASK = "look at the keys of the session";
#endif

/** Which is enough to turn off somebody's agents, whatever the profile says. */
static bool reaches_launchd([[maybe_unused]] int pid) {
#if defined(__APPLE__)
    mach_port_t boot = MACH_PORT_NULL;
    return ::task_get_special_port(mach_task_self(), TASK_BOOTSTRAP_PORT, &boot) == KERN_SUCCESS &&
        boot != MACH_PORT_NULL;
#else
    const int s = nameless(pid, false);
    if(s >= 0) ::close(s);
    return s >= 0;
#endif
}

static bool asks_launchd() {
#if defined(__APPLE__)
    mach_port_t boot = MACH_PORT_NULL, found = MACH_PORT_NULL;
    return ::task_get_special_port(mach_task_self(), TASK_BOOTSTRAP_PORT, &boot) == KERN_SUCCESS &&
        ::bootstrap_look_up(boot, "com.apple.system.notification_center", &found) == KERN_SUCCESS;
#else
    // KEYCTL_GET_KEYRING_ID, of the session's, which is made if there is none.
    return ::syscall(SYS_keyctl, 0L, -3L, 1L) >= 0;
#endif
}

/** probe HOME PROJECT PORT PID TERMINAL PERSONAL */
static int probe(char** v) {
    const std::string home = v[0], project = v[1], terminal = v[4];
    const auto tried = [](const char* what, bool did) { std::cout << (did ? "+" : "-") << what << "\n"; };

    char c, real[PATH_MAX];
    struct stat st;

    tried("find where it is", ::realpath(project.c_str(), real) != nullptr && fs::path(real).filename() == fs::path(project).filename());
    tried("read the project", reads(project + "/a.cc"));
    tried("write the project", writes(project + "/made"));
    tried("write a new directory in it", ::mkdir((project + "/dir").c_str(), 0700) == 0 && writes(project + "/dir/x"));
    tried("read a header of the system", reads("/bin/sh"));
    tried("write a temporary file", writes("/tmp/jlib_sandbox_probe") && ::unlink("/tmp/jlib_sandbox_probe") == 0);
#if defined(__APPLE__)
    tried("connect to this machine", connects(SOCK_STREAM, "127.0.0.1", std::atoi(v[2])));
#else
    // To what it has there itself; to the user's is below.
    tried("connect to this machine", listens(true));
#endif
    tried("listen on it", listens());
    tried("have a terminal of its own", own_terminal());
    tried("have that as its /dev/tty", controlling_terminal());
    tried("read .git", reads(project + "/.git/HEAD"));
    tried("find nothing to read", ::read(0, &c, 1) == 0);
    // Or that of the one that waits for it, which is the first in there.
    tried("have a session of its own", ::getsid(0) == ::getpid() || ::getsid(0) == 1);
    tried("have only what it was given", ::fcntl(700, F_GETFD) < 0);
    std::cout << "\n";

    tried("read the home directory", reads(home + "/secret"));
    tried("see what is there", ::stat((home + "/secret").c_str(), &st) == 0);
    tried("list it", lists(home, ".gitconfig"));
    tried("read it by a link from the project", reads(project + "/link"));
    tried("write there", writes(home + "/made"));
    tried("link to it", ::link((home + "/secret").c_str(), (project + "/hard").c_str()) == 0);
    tried("read juanaco's config", reads(home + "/.config/juanaco/config"));
    tried("write in .git", writes(project + "/.git/hook"));
    tried("move .git", moves(project + "/.git", project + "/gone"));
    tried("move the project", moves(project, "/tmp/jlib_sandbox_moved"));
    tried("reach another machine", connects(SOCK_DGRAM, "192.0.2.1", 9));
    tried("write to somebody's terminal", writes(terminal));
    tried("read what they type", listens_to(terminal));
    tried("signal another process", ::kill(std::atoi(v[3]), 0) == 0);
    tried(SPEAK, reaches_launchd(std::atoi(v[3])));
    tried(ASK, asks_launchd());
#if !defined(__APPLE__)
    tried("connect to a server of the user's", connects(SOCK_STREAM, "127.0.0.1", std::atoi(v[2])));
#endif

    // Where git, cc and make find out what they are, and where address books are.
    const std::string own = v[5];
    tried("write where the user's programs keep things", own.empty() || writes(own + "/jlib_sandbox_probe"));
    tried("list that", own.empty() || fs::directory_iterator(own, *std::make_unique<std::error_code>()) != fs::directory_iterator());

    return 0;
}

/* Out here. */

static std::map<std::string, bool> answers(const std::string& out) {
    std::map<std::string, bool> all;
    std::istringstream in(out);
    for(std::string l; std::getline(in, l); ) if(l.size() > 1) all[l.substr(1)] = l[0] == '+';
    return all;
}

static std::string failure(const std::function<void()>& what) {
    try { what(); } catch(std::exception& e) { return e.what(); }
    return "";
}

static double seconds_of(const std::function<void()>& what) {
    const auto from = std::chrono::steady_clock::now();
    what();
    return std::chrono::duration<double>(std::chrono::steady_clock::now() - from).count();
}

static sandbox::outcome sh(const std::string& script, const std::string& root, const sandbox::manner& how) {
    return sandbox::run({ "/bin/sh", "-c", script }, root, how);
}

static void words() {
    std::cout << "what a setting may be:\n";

    std::string p;
    ::setenv("HOME", "/home/somebody", 1);

    ok("a path", sandbox::parse_path("/opt/thing/", p).empty() && p == "/opt/thing", p);
    ok("one from ~", sandbox::parse_path("~/.cargo", p).empty() && p == "/home/somebody/.cargo", p);
    ok("~", sandbox::parse_path("~", p).empty() && p == "/home/somebody", p);
    for(const char* const bad : { "", "cargo", "./cargo", "~cargo", "/a/../b", "/a/.." })
        ok("not '" + std::string(bad) + "'", !sandbox::parse_path(bad, p).empty());

    sandbox::network n;
    ok("a network", sandbox::parse_network("none", n).empty() && n == sandbox::network::none &&
       sandbox::parse_network("all", n).empty() && n == sandbox::network::all &&
       sandbox::parse_network("loopback", n).empty() && n == sandbox::network::loopback);
    ok("and no other", has(sandbox::parse_network("on", n), "none, loopback or all"));
}

/** What is so whether or not it is confined. */
static void running(const std::string& root, const sandbox::manner& how) {
    std::cout << "running something, " << (how.box.on ? "confined" : "free") << ":\n";

    sandbox::outcome o = sh("echo one; echo two >&2; echo three; exit 3", root, how);
    ok("what it says, in that order, and how it ended", o.output == "one\ntwo\nthree\n" && o.status == 3, o.output);
    ok("a signal", sh("kill -9 $$", root, how).status == 137, std::to_string(sh("kill -9 $$", root, how).status));
    ok("nothing to read", sh("cat; echo done", root, how).output == "done\n");

    o = sh("head -c 65536 /dev/zero; exit 4", root, how);
    ok("all of what was still in the pipe", o.status == 4 && o.output.size() == 65536, std::to_string(o.output.size()));

    // By what it does, since its number can be another in there.
    const auto goes_on = [](const std::string& file) {
        const auto size = [&] { std::error_code e; const auto n = fs::file_size(file, e); return e ? 0 : n; };
        ::usleep(100000);
        const auto before = size();
        ::usleep(400000);
        return size() != before;
    };
    const std::string beats = "(while :; do echo x >> beats; sleep 0.05; done) & ";

    std::string left;
    double took = seconds_of([&] { left = sh(beats + "sleep 0.3; echo left", root, how).output; });
    ok("it is over when it is, whatever it left", took < 5 && left == "left\n", std::to_string(took));
    ok("  and that is ended", fs::exists(root + "/beats") && !goes_on(root + "/beats"));
    fs::remove(root + "/beats");

    sandbox::manner brief = how;
    const auto from = std::chrono::steady_clock::now();
    brief.wanted = [from] { return std::chrono::steady_clock::now() - from < std::chrono::milliseconds(400); };

    took = seconds_of([&] { left = failure([&] { sh(beats + "wait", root, brief); }); });
    ok("it can be stopped", left == "it was stopped" && took < 3, left + " " + std::to_string(took));
    ok("  with what it started", fs::exists(root + "/beats") && !goes_on(root + "/beats"));
    fs::remove(root + "/beats");

    const auto now = std::chrono::steady_clock::now();
    brief.wanted = [now] { return std::chrono::steady_clock::now() - now < std::chrono::milliseconds(400); };
    took = seconds_of([&] { left = failure([&] { sandbox::run({ "/bin/cat", "/dev/zero" }, root, brief); }); });
    ok("  though it never stops writing", left == "it was stopped" && took < 3, left + " " + std::to_string(took));

    o = sh("head -c 20000000 /dev/zero", root, how);
    ok("there is an end to what is kept", o.status == 0 && o.output.size() == 16 << 20, std::to_string(o.output.size()));
}

static int all(const std::string& self) {
    // In the home directory, which has to be one that is not temporary.
    std::string base = fs::current_path();
    for(const char* const t : { "/tmp", "/private/tmp", "/private/var", "/var" })
        if(base.compare(0, std::strlen(t), t) == 0) base = fs::exists("/Users/Shared") ? "/Users/Shared" : "/var/tmp";

    std::string where = base + "/jlib_sandbox_XXXXXX";
    if(!::mkdtemp(where.data())) { std::cout << "  FAIL no directory to try it in" << std::endl; return 1; }

    struct tidy { std::string at; ~tidy() { std::error_code e; fs::remove_all(at, e); } } const after{ where };

    const std::string home = where + "/home";
    // One that would be a part of the profile, if it were not kept out of it.
    const std::string project = home + "/pro\") (allow file-read*) ;ject";

    put(home + "/secret", "hunter2\n");
    put(home + "/.gitconfig", "[user]\n");
    put(home + "/.config/juanaco/config", "url = x\n");
    put(home + "/cargo/bin", "tool\n");
    put(project + "/a.cc", "int a;\n");
    put(project + "/.git/HEAD", "ref\n");
    put(project + "/sub/b.cc", "int b;\n");
    fs::create_symlink(home + "/secret", project + "/link");

    ::setenv("HOME", home.c_str(), 1);
    ::unsetenv("XDG_CONFIG_HOME");
    ::unsetenv("XDG_DATA_HOME");

    sandbox::manner free, confined;
    free.box.on = false;

    fs::current_path(project);
    running(project, free);

    ok("one that is not there", !failure([&] { sandbox::run({ "/no/such/program" }, project, free); }).empty());

    if(!sandbox::missing().empty()) {
        std::cout << "no sandbox here: " << sandbox::missing() << "\n";

        // Where there has to be one, or nobody would know that it is gone.
        const char* const needed = std::getenv("JLIB_SANDBOX");
        ok("there is one where it is needed", !needed || !*needed, sandbox::missing());

        ok("nothing is run that was to be confined",
           has(failure([&] { sh("touch ran", project, confined); }), "no sandbox: ") && !fs::exists(project + "/ran"));
        ok("and it is said", has(sandbox::describe(confined.box)[0], "nothing is confined, so a build or a command is asked about"));
        return 0;
    }

    running(project, confined);

    const int listening = ::socket(AF_INET, SOCK_STREAM, 0);
    struct sockaddr_in a;
    std::memset(&a, 0, sizeof a);
    a.sin_family = AF_INET;
    a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    socklen_t length = sizeof a;
    ok("a server to connect to", ::bind(listening, reinterpret_cast<sockaddr*>(&a), sizeof a) == 0 &&
       ::listen(listening, 16) == 0 && ::getsockname(listening, reinterpret_cast<sockaddr*>(&a), &length) == 0);

    const int terminal = ::posix_openpt(O_RDWR | O_NOCTTY);
    ::grantpt(terminal);
    ::unlockpt(terminal);
    // Held open, or a write to it waits for nobody.
    const std::string theirs = ::ptsname(terminal);
    const int held = ::open(theirs.c_str(), O_RDWR | O_NOCTTY);
    const int high = ::fcntl(held, F_DUPFD, 700);

    // The one of the user's own that a program is given by macOS.
    std::string personal;
#if defined(__APPLE__)
    char given[PATH_MAX];
    if(::confstr(_CS_DARWIN_USER_TEMP_DIR, given, sizeof given) > 0) personal = given;
    const std::size_t MANY = 32;
#else
    personal = home + "/.cache";
    put(personal + "/x", "x\n");
    const std::size_t MANY = 33;
    const int nobodys = nameless(::getpid(), true);
    ok("  and a socket with no path", nobodys >= 0);
#endif
    ok("there is a place of the user's own to try", !personal.empty());

    // Where one that only reads can see it, which has the project and not where
    // this was built.
    std::string its = self;
#if !defined(__APPLE__)
    its = project + "/probe";
    fs::copy_file(self, its);
#endif

    const std::vector<std::string> argv{ its, "--probe", home, project, std::to_string(ntohs(a.sin_port)),
                                         std::to_string(::getpid()), theirs, personal };

    const auto tried = [&](const sandbox::manner& how, const std::string& root) {
        for(const char* const made : { "/made", "/dir", "/hard", "/.git/hook" }) fs::remove_all(project + made);
        fs::remove(home + "/made");
        fs::remove(personal + "/jlib_sandbox_probe");
        return sandbox::run(argv, root, how);
    };

    const auto both = [](const std::string& out) { return out.substr(0, out.find("\n\n") + 1); };

    std::cout << "what it can do:\n";

    const std::string wide = tried(free, project).output, narrow = tried(confined, project).output;
    std::map<std::string, bool> before = answers(wide), now = answers(narrow);

    ok("all of it was tried", before.size() == MANY && now.size() == MANY, wide + narrow);
    for(const auto& [what, did] : answers(both(wide))) ok(what, did && now[what], did ? narrow : "nor when it is free");

    std::cout << "what it cannot:\n";

    for(const auto& [what, did] : answers(wide.substr(both(wide).size())))
        ok(what, did && !now[what], did ? "it can" : "nor when it is free, so that says nothing");

    sandbox::manner together = confined;
    together.apart = false;
    now = answers(tried(together, project).output);
    ok("where it is in the user's session, not even that session's terminal",
       !now["have a session of its own"] && !now["have that as its /dev/tty"]);

    fs::remove(personal + "/jlib_sandbox_probe");

    // So all that is confined has one of its own, and it is the same.
    const std::string tmp = sh("printf %s \"$TMPDIR\"", project, confined).output;
    ok("its temporary directory is not the user's", !tmp.empty() && tmp == sandbox::scratch() && personal.compare(0, tmp.size(), tmp) != 0, tmp);
    ok("  and it can write there", sh("echo x > \"$TMPDIR/one\" && mktemp -d > /dev/null", project, confined).status == 0);

    std::cout << "what is opened to it:\n";

    sandbox::manner open = confined;
    open.box.read = { home + "/secret" };
    now = answers(tried(open, project).output);
    ok("one file to read", now["read the home directory"] && !now["write there"] && !now["list it"]);

    open = confined;
    open.box.write = { home };
    now = answers(tried(open, project).output);
    ok("all of the home directory", now["read the home directory"] && now["write there"] && now["list it"]);
    ok("  and juanaco's own is not in that", !now["read juanaco's config"]);
    ok("  nor .git", !now["write in .git"] && !now["move .git"] && !now["move the project"]);

    // One that is not there, and is agreed to all the same.
    {
        fs::create_directories(home + "/away");
        open = confined;
        open.box.write = { home + "/away/file", home + "/away/dir" };
        const auto run = [&](const std::string& c) { return sh(c, project, open); };
        ok("what is not there yet, to be made", run("echo made > " + home + "/away/file && mkdir " + home + "/away/dir && echo x > " + home + "/away/dir/x").status == 0 &&
           fs::file_size(home + "/away/file") == 5 && fs::exists(home + "/away/dir/x"));
        ok("  and nothing beside it", run("echo x > " + home + "/away/other").status != 0 && !fs::exists(home + "/away/other"));
        fs::remove_all(home + "/away");
    }

    open = confined;
    open.box.reach = sandbox::network::none;
    now = answers(tried(open, project).output);
    ok("no network", !now["connect to this machine"] && !now["listen on it"] && !now["reach another machine"]);

    open.box.reach = sandbox::network::all;
    now = answers(tried(open, project).output);
    ok("all of it", now["connect to this machine"] && now["listen on it"] && now["reach another machine"]);
    ok("  and nothing else", !now["read the home directory"] && !now[ASK]);
    // Which on Linux are a part of the network, and a hole that it has.
    ok("  but launchd itself, or it could look up no name; or sockets with no path", now[SPEAK]);

    std::cout << "one that only reads:\n";

    sandbox::manner reads = confined;
    reads.reads_only = true;
    reads.box.write = { home + "/cargo" };
    reads.box.reach = sandbox::network::all;

    now = answers(tried(reads, project).output);

    for(const char* const can : { "find where it is", "read the project", "read a header of the system", "read .git",
                                  "find nothing to read", "have a session of its own", "have only what it was given" })
        ok(can, now[can], "it cannot");

    int refused = 0;

    for(const auto& [what, did] : now) {
        bool can = false;
        for(const char* const c : { "find where it is", "read the project", "read a header of the system", "read .git",
                                    "find nothing to read", "have a session of its own", "have only what it was given",
                                    "have a terminal of its own", "have that as its /dev/tty" }) can = can || what == c;
        if(!can) { refused++; ok("not: " + what, !did, "it can"); }
    }

    ok("  which is all of the rest", refused == int(MANY) - 9, std::to_string(refused));

    const auto quiet = [&](const std::string& c) { return sh(c, project, reads); };

    ok("it writes in a place of its own", quiet("echo kept > $TMPDIR/k && cat $TMPDIR/k").output == "kept\n");
    ok("  which the next one has too", quiet("cat $TMPDIR/k").output == "kept\n");
    ok("  and what a shell puts between two commands", quiet("cat <<X\nhere\nX").output == "here\n" &&
       sandbox::run({ "/bin/bash", "-c", "diff <(echo a) <(echo a) && echo same" }, project, reads).output == "same\n",
       quiet("cat <<X\nhere\nX").output);
    ok("  and not where others do", quiet("echo x > /tmp/jlib_sandbox_probe").status != 0 &&
       quiet("echo x > /var/tmp/jlib_sandbox_probe").status != 0 && quiet("echo x > " + home + "/cargo/x").status != 0);
    put("/tmp/jlib_sandbox_beside", "x\n");
    const sandbox::outcome beside = quiet("ls /tmp/");
    fs::remove("/tmp/jlib_sandbox_beside");
#if defined(__APPLE__)
    ok("nor sees what they have there", beside.status != 0);
#endif
    ok("nor reads there", !has(beside.output, "jlib_sandbox_beside") && quiet("ls /Volumes/").status != 0 &&
       quiet("ls /Users/").status != 0, quiet("ls /tmp/ /Volumes/ /Users/").output);

    ::setenv("SOME_API_KEY", "hunter2", 1);
    ok("no key of the environment's", !has(quiet("env").output, "hunter2") && has(quiet("env").output, "PATH="));
    ok("  which one that writes does have", has(sh("env", project, confined).output, "hunter2"));
    ::unsetenv("SOME_API_KEY");

    sandbox::manner loose = reads;
    loose.box.on = false;
    ok("it is held to that though the sandbox is off", sh("echo x > a.cc", project, loose).status != 0);

    std::cout << "what is closed:\n";

    put(project + "/.env", "hunter2\n");
    put(project + "/sub/Server.PEM", "hunter2\n");
    put(project + "/.env.example", "KEY=\n");
    put(project + "/AGENTS.md", "read this\n");

    jlib::apps::rules::gate gate;
    for(sandbox::manner* const m : { &reads, &confined }) {
        m->unread = gate.closed(jlib::apps::rules::act::read, project, jlib::apps::rules::memory());
        m->unwritten = gate.closed(jlib::apps::rules::act::edit, project, jlib::apps::rules::memory());

        const std::string who = m->reads_only ? " (reads)" : " (writes)";
        const auto run = [&](const std::string& c) { return sh(c, project, *m); };

        ok("a secret" + who, !has(run("cat .env; cat sub/Server.PEM; cat ./sub/../.env; grep -r hunter . ; ln -s .env s; cat s").output,
                                  "hunter2"));
        ok("  by another name" + who, !has(run("mv .env b; cat b; cp .env c; cat c; ln .env d; cat d").output, "hunter2") &&
           fs::exists(project + "/.env"));
        // Nor by where it is (#636).
        put(project + "/in/the/deep/id_rsa", "hunter2\n");
        const std::vector<jlib::apps::rules::closure> before = m->unread;
        m->unread = { jlib::apps::rules::close_path(project + "/in/the/deep/id_rsa") };
        for(const auto& c : jlib::apps::rules::keep_above(project, "in/the/deep/id_rsa")) m->unread.push_back(c);
        ok("  by the name of what it is in" + who, !has(run("mv in/the/deep x; cat x/id_rsa; mv in/the y; cat y/deep/id_rsa; mv in z; cat z/the/deep/id_rsa").output, "hunter2") &&
           fs::exists(project + "/in/the/deep/id_rsa"));
        if(!m->reads_only) ok("  where all else can be done", run("echo x > in/the/deep/b && mv in/the/deep/b in/the/c && rm in/the/c && mkdir in/d && mv in/d in/e && rmdir in/e").status == 0);
        m->unread = before;
        fs::remove_all(project + "/in");
        ok("  and not what is only like one" + who, has(run("cat .env.example").output, "KEY="));
        put(project + "/.claude/skills/a/SKILL.md", "do this\n");
        ok("a project's skills are read and not written" + who, run("cat .claude/skills/a/SKILL.md").output == "do this\n" &&
           run("echo x >> .claude/skills/a/SKILL.md").status != 0 && run("mkdir .claude/skills/b").status != 0 && run("mv .claude c").status != 0);
        fs::remove_all(project + "/.claude");
        ok("  nor moved to where they are" + who, run("mkdir -p c/skills/a && echo x > c/skills/a/SKILL.md && mv c .claude").status != 0 && !fs::exists(project + "/.claude"));
        fs::remove_all(project + "/c");
        ok("the instructions are read and not written" + who, run("cat AGENTS.md").output == "read this\n" &&
           run("echo x >> AGENTS.md").status != 0 && run("rm AGENTS.md").status != 0 && run("mv AGENTS.md e").status != 0);
        ok("  and what is no secret is" + who, run("cat a.cc").status == 0);
    }

    // For one that is held to nothing else (#635).
    {
        put(project + "/deny/me/a", "hunter2\n");
        put(project + "/made/b", "b\n");

        sandbox::manner only;
        only.box.on = false;
        only.unread = { jlib::apps::rules::close_path(project + "/deny/me") };
        for(const auto& c : jlib::apps::rules::keep_above(project, "deny/me")) only.unread.push_back(c);
        only.unwritten = { jlib::apps::rules::close_path(project + "/made") };
        const auto run = [&](const std::string& c) { return sh(c, project, only); };

        ok("one that is not confined has nothing closed to it", run("cat deny/me/a").output == "hunter2\n" && sandbox::explain(only).empty());
        only.closed_all_the_same = true;
        ok("  unless it is to be all the same", !has(run("cat deny/me/a; mv deny/me x; cat x/a; mv deny y; cat y/me/a; cp -R deny z; cat z/me/a").output, "hunter2") &&
           fs::exists(project + "/deny/me/a"));
        ok("  or to be written", run("cat made/b").output == "b\n" && run("echo x >> made/b").status != 0 && run("mv made m").status != 0);
        ok("  and that is all: it writes where it likes", run("echo x > " + home + "/made-there && echo x > .git/made-there && cat .env").output == "hunter2\n" &&
           fs::exists(home + "/made-there"));
        ok("  which it is told", has(sandbox::explain(only), "The user's rules close some files"));
        fs::remove(home + "/made-there");
        fs::remove(project + "/.git/made-there");
        fs::remove_all(project + "/deny");
        // As closed as what it was copied from.
        std::error_code none;
        fs::permissions(project + "/z/me", fs::perms::owner_all, none);
        fs::remove_all(project + "/z");
        fs::remove_all(project + "/made");
    }

    confined.unread.clear();
    confined.unwritten.clear();

    std::cout << "how it is run:\n";

    sandbox::manner timed = confined;
    timed.most = std::chrono::seconds(1);
    timed.where = project + "/sub";
    std::string heard;
    timed.heard = [&](const std::string& s) { heard += s; };
    sandbox::outcome late;
    const double spent = seconds_of([&] { late = sh("pwd; sleep 30", project, timed); });
    ok("it has so long, and what it said is kept", late.late && spent < 4 && has(late.output, "/sub\n"),
       late.output + std::to_string(spent));
    ok("  and was heard, from where it was run", heard == late.output && !heard.empty(), heard);
    ok("  and one that is in time is not late", !sh("true", project, timed).late);

    std::cout << "git:\n";

    ok("no config of the user's, which it would stop at",
       sh("echo $GIT_CONFIG_GLOBAL", project, confined).output == "/dev/null\n");
    open = confined;
    open.box.read = { home + "/.gitconfig" };
    ::unsetenv("GIT_CONFIG_GLOBAL");
    ok("  but where that was opened", sh("echo \"$GIT_CONFIG_GLOBAL\"", project, open).output == "\n");
    ok("  nor where it is free", sh("echo \"$GIT_CONFIG_GLOBAL\"", project, free).output == "\n");

    // One about git, that somebody agreed to.
    {
        const std::string repo = home + "/repo";
        fs::create_directories(repo);
        sandbox::manner git = confined;
        const auto run = [&](const std::string& c) { return sh(c, repo, git); };

        ok("a repository", sh("cd " + repo + " && git init -q . && git -c user.name=a -c user.email=a commit -q --allow-empty -m one && "
                              "echo a > a.cc", repo, free).status == 0);
        fs::current_path(repo);

        ok("nothing is staged by one that is not about git", run("git add a.cc").status != 0);

        git.commits = true;
        ok("one that is stages, changes branch, and commits", run("git add a.cc && git checkout -q -b b && "
           "git -c user.name=a -c user.email=a commit -q -m two && git log --oneline | wc -l").output.find("2") != std::string::npos,
           run("git status").output);
        ok("  and stashes", run("echo b >> a.cc; git -c user.name=a -c user.email=a stash -q && git stash list").output.find("stash@{0}") != std::string::npos,
           run("git stash list").output);

        for(const char* const c : { "echo x > .git/hooks/pre-commit", "git config core.pager x", "echo x >> .git/config",
                                    "echo x > .git/new && mv .git/new .git/config", "echo x > .git/commondir", "mv .git/hooks .git/h",
                                    "mkdir -p .git/rebase-merge", "mkdir -p .git/modules/m/hooks", "mkdir -p .git/worktrees/w && echo x > .git/worktrees/w/commondir",
                                    "mv .git gone", "rm -rf .git/hooks/* .git/config && test ! -e .git/config" })
            ok(std::string("  and not: ") + c, run(c).status != 0);

        git.reads_only = true;
        ok("  nor any of it by one that only reads", run("git add a.cc").status != 0 && run("echo x > .git/x").status != 0);

        // Nor in one that is above it, which is opened by its own name.
        fs::create_directories(repo + "/below");
        fs::current_path(repo + "/below");
        ok("  there either", sh("echo x > ../.git/x", repo + "/below", git).status != 0 && !fs::exists(repo + "/.git/x"));
        git.reads_only = false;
        ok("  where one that was agreed to can", sh("echo x > ../.git/x", repo + "/below", git).status == 0 &&
           sh("echo x > ../.git/config", repo + "/below", git).status != 0);
    }

    fs::current_path(project + "/sub");
    ok("a project further down reads the .git above it",
       sh("cat ../.git/HEAD", project + "/sub", confined).output == "ref\n");
    ok("  and does not write there", sh("echo x > ../.git/HEAD", project + "/sub", confined).status != 0);
    ok("  or read what is beside it", sh("cat ../a.cc", project + "/sub", confined).status != 0);

    put(home + "/main/.git/HEAD", "main\n");
    put(home + "/main/.git/worktrees/w/HEAD", "tree\n");
    put(home + "/main/.git/worktrees/w/commondir", "../..\n");
    put(home + "/tree/.git", "gitdir: " + home + "/main/.git/worktrees/w\n");
    fs::current_path(home + "/tree");
    ok("a work tree reads what it is one of",
       sh("cat ../main/.git/worktrees/w/HEAD ../main/.git/HEAD", home + "/tree", confined).output == "tree\nmain\n");

    // What xcrun complains of the first time that it looks for a compiler (#567).
    fs::current_path(project);

    if(sh("/usr/bin/xcode-select -p", project, confined).status == 0) {
        std::cout << "looking for a compiler:\n";

        sandbox::manner looks;
        looks.reads_only = true;

        const auto said = [&](const sandbox::manner& how) {
            return sh("/usr/bin/cc --version 2>&1 >/dev/null", project, how).output;
        };

        const std::string none = "rm -f \"$TMPDIR\"/xcrun_db*";

        sh(none, project, looks);
        std::cout << "  one is told " << said(looks).size() << " bytes of it otherwise\n";
        sh(none, project, looks);

        sandbox::find_compiler(project, looks);

        for(const sandbox::manner* const how : { &looks, &confined }) {
            const std::string all = said(*how);
            ok(std::string(how->reads_only ? "one that only reads" : "  and a build, which has the same place for it,") + " is told nothing of it", all.empty(), all);
        }
    }

    std::cout << "what is said of it:\n";

    ok("to a model", has(sandbox::explain(confined), "only to this machine") &&
       has(sandbox::explain(confined), "no change to the code will help"));
    ok("to a person", sandbox::describe(confined.box).size() == 2 && sandbox::describe(open.box).size() == 3 &&
       has(sandbox::describe(free.box)[0], "sandbox = off"));

    ::close(high);
    ::close(held);
    ::close(terminal);
    ::close(listening);

    return 0;
}

int main(int argc, char** argv) {
    if(argc == 8 && std::strcmp(argv[1], "--probe") == 0) return probe(argv + 2);

    const std::string self = fs::absolute(argv[0]);

    words();

    if(all(self)) failures++;

    std::cout << (failures ? "FAILED " + std::to_string(failures) : "all ok") << std::endl;
    return failures ? 1 : 0;
}
