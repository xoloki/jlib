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

// jhttpd, run as an init system runs it, and told to read its config again
// (#555).
//
// What a reload changes was tested by function and not by reloading, and so a
// server that refused nearly everybody from the first night on passed.

#include "certificate.hh"

#include <jlib/sys/socketstream.hh>
#include <jlib/sys/sslstream.hh>
#include <jlib/sys/sys.hh>

#include <fcntl.h>
#include <signal.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iostream>
#include <iterator>
#include <map>
#include <string>
#include <vector>

namespace fs = std::filesystem;
namespace sys = jlib::sys;

static int failures = 0;

static void ok(const std::string& what, bool good, const std::string& detail = "") {
    if(!good) ++failures;
    std::cout << (good ? "  ok   " : "  FAIL ") << what;
    if(!good && !detail.empty()) std::cout << ": " << detail;
    std::cout << "\n";
}

static std::string jhttpd;

// It will not serve as root unless it is told that it may, and in a container
// everybody is root.

static std::string slurp(const fs::path& p) {
    std::ifstream in(p, std::ios::binary);
    return std::string(std::istreambuf_iterator<char>(in), {});
}

static void spill(const fs::path& p, const std::string& s) { std::ofstream(p, std::ios::binary) << s; }

static std::size_t count(const std::string& s, const std::string& what) {
    std::size_t n = 0;
    for(std::size_t at = 0; (at = s.find(what, at)) != std::string::npos; at += what.size()) n++;
    return n;
}

static bool until(const std::function<bool()>& is, double seconds = 10) {
    for(int i = 0; i < int(seconds * 50); i++) {
        if(is()) return true;
        ::usleep(20000);
    }

    return is();
}

/** One of them, in a directory of its own, which is where it is started. */
class running {
public:
    running(const std::string& config, const std::vector<std::string>& flags = {},
            const std::function<void(const fs::path&)>& first = {}) {
        char name[] = "/tmp/jhttpd-run-XXXXXX";
        dir = ::mkdtemp(name);
        fs::create_directories(dir / "www");
        spill(dir / "www" / "index.html", "hello\n");
        spill(dir / "conf", config);
        if(first) first(dir);

        std::vector<std::string> all = { jhttpd, "--config", "conf" };
        all.insert(all.end(), flags.begin(), flags.end());
        if(::geteuid() == 0) all.push_back("--allow-root");

        pid = ::fork();

        if(pid == 0) {
            if(::chdir(dir.c_str()) != 0) ::_exit(126);

            const int out = ::open("said", O_WRONLY | O_CREAT | O_TRUNC, 0600);
            ::dup2(out, 1);
            ::dup2(out, 2);

            std::vector<char*> argv;
            for(std::string& s : all) argv.push_back(s.data());
            argv.push_back(nullptr);

            ::execv(argv[0], argv.data());
            ::_exit(127);
        }

        // What it says last, which with a certificate is how long that has.
        const bool dated = config.find("ssl_certificate ") != std::string::npos;

        up = until([&] { return port() != 0 && (!dated || count(log(), "certificate expires in") + count(log(), "certificate EXPIRED") > 0); });
    }

    ~running() {
        if(pid > 0) {
            ::kill(pid, SIGTERM);
            if(!until([this] { return ::waitpid(pid, nullptr, WNOHANG) == pid; }, 5)) {
                ::kill(pid, SIGKILL);
                ::waitpid(pid, nullptr, 0);
            }
        }

        std::error_code e;
        fs::remove_all(dir, e);
    }

    std::string log() const { return slurp(dir / "error.log"); }
    std::string said() const { return slurp(dir / "said"); }

    /** As the log has it, there being no way to know one that is free. */
    unsigned int port() const {
        const std::string s = log(), what = "listening on 127.0.0.1:";
        const std::size_t at = s.find(what);
        return at == std::string::npos ? 0 : unsigned(std::atoi(s.c_str() + at + what.size()));
    }

    /** Send the signal, and wait for the log to say that it is done with it. */
    bool reload() {
        // A certificate that is "not reloaded" is said before that. What needs a
        // restart is said after it, and that is not waited for: there may be none.
        const auto done = [this] { return count(log(), "] reloaded ") + count(log(), "] reload refused"); };
        const std::size_t before = done();

        ::kill(pid, SIGHUP);
        return until([&] { return done() > before; }) && (::usleep(50000), true);
    }

    std::map<std::string, int> ask(int times) const {
        std::map<std::string, int> all;

        for(int i = 0; i < times; i++) {
            try {
                sys::socketstream s("127.0.0.1", port());
                s << "GET / HTTP/1.1\r\nHost: localhost\r\nConnection: close\r\n\r\n" << std::flush;
                std::string line;
                std::getline(s, line);
                all[line.substr(0, 12)]++;
            }
            catch(std::exception& e) { all[e.what()]++; }
        }

        return all;
    }

    fs::path dir;
    pid_t pid = -1;
    bool up = false;
};

static std::string shown(const std::map<std::string, int>& m) {
    std::string s;
    for(const auto& [what, n] : m) s += what + " x" + std::to_string(n) + "  ";
    return s;
}

static const std::string BASE = "async;\nerror_log error.log;\nhttp {\n  listen 127.0.0.1:0;\n  access_log access.log;\n  root www;\n";

static void the_rate() {
    std::cout << "a rate, and a reload with nothing changed:\n";

    const std::map<std::string, int> all = { { "HTTP/1.1 200", 20 } };

    {
        running r(BASE + "  request_rate 50;\n}\n");
        if(!r.up) return ok("it starts", false, r.said() + r.log());

        std::map<std::string, int> got = r.ask(20);
        ok("twenty are answered", got == all, shown(got));
        ok("it is told to reload", r.reload(), r.log());
        got = r.ask(20);
        ok("and twenty more are", got == all, shown(got));
        ok("nothing has changed, and it says so", r.said().find("rate limit now") == std::string::npos && r.log().find("needs a restart") == std::string::npos, r.said() + r.log());

        spill(r.dir / "conf", BASE + "  request_rate 1;\n  request_burst 3;\n}\n");
        r.reload();
        got = r.ask(10);
        ok("one that is changed is", got["HTTP/1.1 200"] >= 3 && got["HTTP/1.1 429"] >= 5, shown(got));
    }

    running r(BASE + "}\n", { "--rate", "1", "--burst", "4" });
    r.reload();
    const std::map<std::string, int> got = r.ask(12);
    ok("one by a flag is still over the file after it", got.count("HTTP/1.1 429") && got.at("HTTP/1.1 429") >= 6, shown(got));
}

/** Whether a page long enough to pack comes packed, to one who asks. */
static void packs(const std::string& directive, bool want) {
    running r(BASE + directive + "}\n", {}, [](const fs::path& d) { spill(d / "www" / "index.html", std::string(1000, 'a')); });
    if(!r.up) return ok("it starts", false, r.said() + r.log());

    std::string head;

    try {
        sys::socketstream s("127.0.0.1", r.port());
        s << "HEAD / HTTP/1.1\r\nHost: localhost\r\nAccept-Encoding: gzip\r\nConnection: close\r\n\r\n" << std::flush;
        for(std::string line; std::getline(s, line) && line != "\r"; ) head += line + "\n";
    }
    catch(std::exception& e) { head = e.what(); }

    ok(want ? "a page is packed" : "and not with gzip off",
       head.find("200") != std::string::npos && (head.find("Content-Encoding: gzip") != std::string::npos) == want, head);
}

static bool serves(const running& r, const fs::path& cert) {
    // Nobody vouches for it but itself, so this is that one and no other.
    ::setenv("SSL_CERT_FILE", cert.c_str(), 1);

    bool is = false;

    try {
        sys::sslstream s("localhost", r.port());
        s << "GET / HTTP/1.1\r\nHost: localhost\r\nConnection: close\r\n\r\n" << std::flush;
        std::string line;
        std::getline(s, line);
        is = line.find("200") != std::string::npos;
    }
    catch(std::exception&) {}

    ::unsetenv("SSL_CERT_FILE");

    return is;
}

static void the_certificate() {
    std::cout << "a certificate that is made anew:\n";

    const std::string conf = "async;\nerror_log error.log;\nhttp {\n  listen 127.0.0.1:0 ssl;\n  access_log access.log;\n  root www;\n"
                             "  ssl_certificate cert.pem;\n  ssl_certificate_key key.pem;\n}\n";
    const long DAY = 24 * 60 * 60;

    running r(conf, {}, [&](const fs::path& d) { make_cert(d / "cert.pem", d / "key.pem", "localhost", "DNS:localhost", 40 * DAY + 600); });
    if(!r.up) return ok("it starts", false, r.said() + r.log());

    fs::copy_file(r.dir / "cert.pem", r.dir / "first.pem");
    ok("it is served", serves(r, r.dir / "first.pem"));
    ok("and how long it has is in the log", r.log().find("[core:notice]") != std::string::npos && r.log().find("certificate expires in 40 day(s)") != std::string::npos, r.log());

    make_cert(r.dir / "cert.pem", r.dir / "key.pem", "localhost", "DNS:localhost", 90 * DAY + 600, true);
    fs::copy_file(r.dir / "cert.pem", r.dir / "second.pem");
    r.reload();
    ok("a new one is served after a reload, of the other kind of key", serves(r, r.dir / "second.pem") && !serves(r, r.dir / "first.pem"), r.log());
    ok("and that is what the log has now", r.log().find("certificate expires in 90 day(s)") != std::string::npos, r.log());

    // As a key is that only root can read, for a server that is not root.
    const std::string key = slurp(r.dir / "key.pem");
    spill(r.dir / "key.pem", "no key\n");
    const std::size_t before = r.log().size();
    r.reload();
    std::string since = r.log().substr(before);
    ok("one that cannot be read is an error, in the log", since.find("[core:error]") != std::string::npos && since.find("certificate not reloaded") != std::string::npos, since);
    ok("which says how long the old one has all the same", since.find("certificate expires in 90 day(s)") != std::string::npos, since);
    ok("and does not say that all is well", since.find("reloaded " + (fs::canonical(r.dir) / "conf").string() + ", but not the certificate") != std::string::npos ||
       since.find("/conf, but not the certificate") != std::string::npos, since);
    ok("the old one is served", serves(r, r.dir / "second.pem"));

    // Where root may read the key and this may not, which is each night on a
    // server that dropped to another user. Nobody is shut out who is root.
    if(::geteuid() != 0) for(const auto& [days, level] : { std::make_pair(40, "notice"), std::make_pair(20, "warn"), std::make_pair(5, "error") }) {
        const long lasts = days * DAY + 600;
        running c(conf, {}, [&](const fs::path& d) { make_cert(d / "cert.pem", d / "key.pem", "localhost", "DNS:localhost", lasts); });
        fs::permissions(c.dir / "key.pem", fs::perms::none);

        const std::size_t from = c.log().size();
        c.reload();
        const std::string said = c.log().substr(from), as = std::string("[core:") + level + "]";

        ok("one that only root may read, with " + std::to_string(days) + " days left, is " + level,
           count(said, as) == (days == 40 ? 3 : 2) && said.find("a renewed one takes a restart") != std::string::npos &&
           said.find("but not the certificate") != std::string::npos, said);
    }

    running old(conf, {}, [&](const fs::path& d) { make_cert(d / "cert.pem", d / "key.pem", "localhost", "DNS:localhost", -10 * DAY - 600); });
    ok("one that has expired is an error from the start", old.log().find("certificate EXPIRED 10 day(s) ago") != std::string::npos, old.log());
}

/** It says that it listens some time before it is all there. */
static void a_signal_at_once() {
    std::cout << "a signal as soon as it listens:\n";

    const std::string conf = "pid pid;\n" + BASE + "}\n";
    int stopped = 0, reloaded = 0;

    for(int i = 0; i < 10; i++) {
        running r(conf);
        ::kill(r.pid, SIGTERM);
        if(until([&] { return ::waitpid(r.pid, nullptr, WNOHANG) == r.pid; }, 5)) { stopped++; r.pid = -1; }
    }

    ok("it stops, ten times of ten", stopped == 10, std::to_string(stopped));

    for(int i = 0; i < 10; i++) {
        running r(conf);
        reloaded += r.reload();
    }

    ok("or reads its config again", reloaded == 10, std::to_string(reloaded));
}

static void somewhere_else() {
    std::cout << "a daemon, which is somewhere else by then:\n";

    char name[] = "/tmp/jhttpd-run-XXXXXX";
    const fs::path dir = ::mkdtemp(name);
    fs::create_directories(dir / "www");
    spill(dir / "www" / "index.html", "hello\n");
    spill(dir / "conf", "daemon;\npid pid;\n" + BASE + "  request_rate 50;\n}\n");

    std::string out, err;
    sys::run({ "/bin/sh", "-c", "cd \"$1\" && exec \"$0\" --config conf $2 < /dev/null > /dev/null 2>&1", jhttpd, dir.string(),
               ::geteuid() == 0 ? "--allow-root" : "" }, out, err);

    const pid_t pid = pid_t(std::atoi(slurp(dir / "pid").c_str()));
    const auto log = [&] { return slurp(dir / "error.log"); };

    ok("it starts", pid > 1 && until([&] { return count(log(), "listening on") > 0; }), log());

    if(pid > 1) {
        ::kill(pid, SIGHUP);
        ok("its config is found again, by a name that was from there", until([&] { return count(log(), "reload") > 0; }) && log().find("reload refused") == std::string::npos, log());
        ::usleep(100000);
        ok("and nothing in it has moved", log().find("needs a restart") == std::string::npos, log());
        ::kill(pid, SIGTERM);
        until([&] { return ::kill(pid, 0) != 0; }, 5);
        if(::kill(pid, 0) == 0) ::kill(pid, SIGKILL);
    }

    std::error_code e;
    fs::remove_all(dir, e);
}

static void what_is_said() {
    std::cout << "what is not a number, and what is no certificate:\n";

    const auto run = [](std::vector<std::string> all) {
        all.insert(all.begin(), jhttpd);
        std::string out, err;
        const int status = sys::run(all, out, err);
        return std::to_string(status) + " " + out + err;
    };

    for(const std::vector<std::string>& bad : std::vector<std::vector<std::string>>{
            { "--rate", "fifty" }, { "--rate", "" }, { "--rate", "nan" }, { "--burst", "-1" }, { "--port", "70000" }, { "--threads", "2x" }, { "--max-connections", "inf" } })
        ok(bad[0] + " " + bad[1], run({ bad[0], bad[1], "--test" }).find("2 jhttpd: " + bad[0] + " wants a number") == 0, run({ bad[0], bad[1], "--test" }));

    char name[] = "/tmp/jhttpd-run-XXXXXX";
    const fs::path dir = ::mkdtemp(name);
    make_cert(dir / "cert.pem", dir / "key.pem");
    spill(dir / "other.pem", "no certificate\n");

    const auto conf = [&](const std::string& in) { spill(dir / "conf", "http {\n" + in + "}\n"); return run({ "--config", (dir / "conf").string(), "--test" }); };
    const std::string at = dir.string(), whole = "listen 0 ssl;\nroot " + at + ";\nssl_certificate " + at + "/cert.pem;\nssl_certificate_key " + at + "/key.pem;\n";

    ok("a port that is too much, in the file", conf("listen 65616;\nroot " + at + ";\n").find("wants a port") != std::string::npos, conf("listen 65616;\nroot " + at + ";\n"));
    ok("--test is content with a good one", conf(whole)[0] == '0', conf(whole));

    const std::string site = whole + "server {\n server_name a.example;\n root " + at + ";\n ssl_certificate " + at + "/other.pem;\n ssl_certificate_key " + at + "/key.pem;\n}\n";
    ok("and not with that of a site which is none", conf(site)[0] == '1' && conf(site).find("FAIL  certificate " + at + "/other.pem") != std::string::npos, conf(site));

    std::error_code e;
    fs::remove_all(dir, e);
}

int main() {
    std::cout << std::unitbuf;

    for(const char* const n : { "../jlib/apps/jhttpd", "./jlib/apps/jhttpd" }) if(jhttpd.empty() && std::ifstream(n)) jhttpd = fs::absolute(n).string();

    if(jhttpd.empty()) {
        std::cerr << "no jhttpd built here\n";
        return 77;
    }

    what_is_said();
    the_rate();
    std::cout << "compression:\n";
    packs("", true);
    packs("  gzip off;\n", false);
    the_certificate();
    a_signal_at_once();
    somewhere_else();

    std::cout << "\n" << (failures ? "FAILED" : "PASSED") << "\n";

    return failures ? 1 : 0;
}
