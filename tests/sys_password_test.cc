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

// A password is asked for only once the terminal has stopped showing what is
// typed. The other way round, one that is typed at once is on the screen, and
// is then lost.
//
// Whoever types at once is played by std::cerr: it types the password in the
// very moment that the prompt is written.

#include <jlib/sys/password.hh>

#include <cstdlib>
#include <iostream>
#include <streambuf>
#include <string>

#include <fcntl.h>
#include <poll.h>
#include <termios.h>
#include <unistd.h>

static bool failed = false;

static void ok(const std::string& what, bool good, const std::string& detail = "") {
    std::cout << (good ? "  ok   " : "  FAIL ") << what;
    if(!good && !detail.empty()) std::cout << ": " << detail;
    std::cout << std::endl;
    failed = failed || !good;
}

static bool echoes() {
    struct termios t;
    return ::tcgetattr(STDIN_FILENO, &t) == 0 && (t.c_lflag & ECHO);
}

/** What std::cerr writes to, with somebody who answers it at once. */
class hasty : public std::streambuf {
public:
    hasty(int fd, std::string types) : m_fd(fd), m_types(std::move(types)), m_was(std::cerr.rdbuf(this)) {}
    ~hasty() override { std::cerr.rdbuf(m_was); }

    std::string said;

protected:
    int overflow(int c) override {
        const char one = char(c);
        return xsputn(&one, 1) == 1 ? c : EOF;
    }

    std::streamsize xsputn(const char* s, std::streamsize n) override {
        said.append(s, std::size_t(n));

        if(!m_types.empty()) {
            // If it is shown there is no going on: that would wait for a line
            // that is lost, or for a screen that nobody reads.
            ok("that has stopped when it is asked for", !echoes());
            if(failed || ::write(m_fd, m_types.data(), m_types.size()) != ssize_t(m_types.size())) ::_exit(1);
            m_types.clear();
        }

        return n;
    }

private:
    int m_fd;
    std::string m_types;
    std::streambuf* m_was;
};

/** What the terminal has shown. */
static std::string screen(int fd) {
    std::string all;
    char some[256];
    struct pollfd p = { fd, POLLIN, 0 };

    while(::poll(&p, 1, 200) == 1) {
        const ssize_t n = ::read(fd, some, sizeof(some));
        if(n <= 0) break;
        all.append(some, std::size_t(n));
    }

    return all;
}

int main() {
    // Before there is a terminal to wait at, for ever if it comes to that.
    ::alarm(30);

    std::cout << "out of a pipe:\n";
    {
        int p[2];
        if(::pipe(p) != 0 || ::write(p[1], "from a pipe\n", 12) != 12 || ::dup2(p[0], STDIN_FILENO) < 0) return 1;
        ::close(p[0]);
        ::close(p[1]);

        hasty h(-1, "");
        const std::string s = jlib::sys::password("password: ");
        ok("it is a line of it", s == "from a pipe", s);
        ok("and nothing is asked", h.said.empty(), h.said);
    }

    std::cout << "at a terminal:\n";

    const int master = ::posix_openpt(O_RDWR | O_NOCTTY);
    if(master < 0 || ::grantpt(master) != 0 || ::unlockpt(master) != 0) {
        std::cout << "  no terminal to be had\n";
        return 77;
    }

    const int slave = ::open(::ptsname(master), O_RDWR | O_NOCTTY);
    if(slave < 0 || ::dup2(slave, STDIN_FILENO) < 0) return 1;

    ok("one that shows what is typed", echoes());

    {
        hasty h(master, "s3cret\n");
        const std::string s = jlib::sys::password("password: ");

        ok("so one that is typed at once is read", s == "s3cret", s);
        ok("and the line is ended, as Enter was not shown", h.said == "password: \n", h.said);
    }

    const std::string seen = screen(master);
    ok("it is not on the screen", seen.find("s3cret") == std::string::npos, seen);
    ok("and after it what is typed is shown again", echoes());

    std::cout << (failed ? "\nFAILED" : "\nPASSED") << std::endl;
    return failed ? 1 : 0;
}
