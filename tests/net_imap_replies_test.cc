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

// What a server may answer a command with, and when a client is to stop waiting.
//
// A reply was told by how its line begins, and which beginning was waited for
// depended on the command: for IDLE only a "+", so that a server that refused
// it was waited for until it hung up. And APPEND took a "+" anywhere in a line
// to mean go ahead, a refusal's own words among them.

#include <jlib/net/Imap4.hh>
#include <jlib/net/imap_response.hh>

#include <jlib/sys/listener.hh>
#include <jlib/sys/socketstream.hh>

#include <jlib/util/URL.hh>
#include <jlib/util/util.hh>

#include <unistd.h>

#include <atomic>
#include <chrono>
#include <functional>
#include <iostream>
#include <memory>
#include <sstream>
#include <string>
#include <thread>
#include <vector>

namespace util = jlib::util;
namespace imap = jlib::net::imap;

static int failures = 0;

static void ok(const std::string& what, bool good, const std::string& detail = "") {
    if(!good) ++failures;
    std::cout << (good ? "  ok   " : "  FAIL ") << what;
    if(!detail.empty()) std::cout << ": " << detail;
    std::cout << "\n";
}

// A server that follows a script.
//
// The script is a list of lines to expect and lines to send: each entry sends
// its reply and then reads one line, which is recorded.  Everything the client
// sends ends up in sent(), including the "*" of a cancel, which is what most
// of the assertions here look at.
class scripted_server {
public:
    /** @param leaves whether it hangs up when it has said them all */
    explicit scripted_server(std::vector<std::string> replies, bool leaves = false,
                             const std::string& hello = "* OK [CAPABILITY IMAP4rev1 AUTH=PLAIN] ready")
        : m_listener(),
          m_replies(std::move(replies)),
          m_leaves(leaves),
          m_hello(hello)
    {
        m_thread = std::thread([this] { run(); });
    }

    ~scripted_server() {
        m_listener.close();

        if(m_thread.joinable()) m_thread.join();
    }

    unsigned short port() const { return m_listener.port(); }

    // Safe to call after join(); every section joins by letting the client's
    // socket close, which ends the server loop.
    const std::vector<std::string>& sent() {
        if(m_thread.joinable()) m_thread.join();

        return m_sent;
    }

private:
    void run() {
        try {
            std::unique_ptr<jlib::sys::socketstream> peer = m_listener.accept_stream(10);

            if(!peer) return;

            *peer << m_hello << "\r\n" << std::flush;

            for(const std::string& reply : m_replies) {
                std::string line;

                if(!std::getline(*peer, line)) return;

                while(!line.empty() && line.back() == '\r') line.pop_back();

                m_sent.push_back(line);

                *peer << reply << std::flush;
            }

            if(m_leaves) return;

            // Anything after the script is still recorded, so a section can
            // assert that the *next* command got its own response.
            for(;;) {
                std::string line;

                if(!std::getline(*peer, line)) return;

                while(!line.empty() && line.back() == '\r') line.pop_back();

                m_sent.push_back(line);

                const std::string tag = util::tokenize(line).empty()
                                        ? std::string("*") : util::tokenize(line)[0];

                *peer << tag << " OK done\r\n" << std::flush;
            }
        }
        catch(std::exception&) {
        }
    }

    jlib::sys::listener m_listener;
    std::vector<std::string> m_replies;
    bool m_leaves;
    std::string m_hello;
    std::vector<std::string> m_sent;
    std::thread m_thread;
};

// With a deadline, or a client that waits for what never comes hangs the suite
// and not only this. net_imap_sasl_test says more.
static std::unique_ptr<jlib::sys::socketstream> connect_to(jlib::net::Imap4& imap) {
    std::unique_ptr<jlib::sys::socketstream> sock(imap.connect());

    sock->set_timeout(3);

    return sock;
}

static jlib::util::URL url_for(unsigned short port) {
    jlib::util::URL u("imap://joe@127.0.0.1:" + std::to_string(port) + "/INBOX");

    u.set_pass("secret");

    return u;
}

/** What it throws, or empty, and how long it took. */
struct outcome {
    std::string error;
    double seconds = 0;
};

template<typename F>
static outcome trying(F f) {
    outcome o;
    const auto from = std::chrono::steady_clock::now();

    try { f(); }
    catch(std::exception& e) { o.error = e.what(); if(o.error.empty()) o.error = "(said nothing)"; }

    o.seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - from).count();

    return o;
}

static bool has(const std::string& s, const std::string& what) { return s.find(what) != std::string::npos; }

typedef std::function<void(jlib::net::Imap4&, jlib::sys::socketstream&)> command;

/** A command that is refused says why, at once, and the next one gets its own answer. */
static void refused(const std::string& what, const std::string& reply, const command& run) {
    scripted_server server({ reply });
    jlib::net::Imap4 imap(url_for(server.port()));

    {
        std::unique_ptr<jlib::sys::socketstream> sock = connect_to(imap);

        const outcome o = trying([&] { run(imap, *sock); });

        ok(what + " says why", has(o.error, "not today"), o.error);
        ok(what + " is not waited for", o.seconds < 2, std::to_string(o.seconds) + "s");

        const outcome next = trying([&] { imap.noop(*sock); });

        ok(what + " leaves the connection usable", next.error.empty(), next.error);
        sock->close();
    }

    const std::vector<std::string>& sent = server.sent();

    ok(what + " has nothing sent after it but the next command", sent.size() == 2 && sent[1] == "A00002 NOOP",
       sent.size() > 1 ? sent[1] : "");
}

static void refusals() {
    std::cout << "\na command that is refused:\n";

    const command idle = [](jlib::net::Imap4& i, jlib::sys::socketstream& s) { i.idle(s); };
    const command idle_send = [](jlib::net::Imap4& i, jlib::sys::socketstream& s) { i.idle_send(s); };
    const command append = [](jlib::net::Imap4& i, jlib::sys::socketstream& s) {
        i.append(s, "Sent", "Subject: x\r\n\r\nA99999 DELETE INBOX\r\n", "");
    };

    refused("NOOP, with NO", "A00001 NO not today\r\n", [](jlib::net::Imap4& i, jlib::sys::socketstream& s) { i.noop(s); });
    refused("IDLE, with NO", "A00001 NO not today\r\n", idle);
    refused("IDLE, with BAD", "A00001 BAD not today\r\n", idle);
    refused("idle_send, with BAD", "A00001 BAD not today\r\n", idle_send);
    refused("APPEND, with NO", "A00001 NO not today\r\n", append);
    refused("APPEND, with a + in its words", "A00001 NO not today, storage+ is full\r\n", append);
}

static void a_plus_elsewhere() {
    std::cout << "\nAPPEND waits for the go-ahead, past what else there is to say:\n";

    scripted_server server({ "* 3 EXISTS\r\n* OK a+b\r\n+ go ahead\r\n" });
    jlib::net::Imap4 imap(url_for(server.port()));

    {
        std::unique_ptr<jlib::sys::socketstream> sock = connect_to(imap);
        const outcome o = trying([&] { imap.append(*sock, "Sent", "Subject: x", ""); });

        // The script's server answers any line, with its first word for a tag.
        ok("it got as far as the message", !has(o.error, "EXISTS"), o.error);
        sock->close();
    }

    const std::vector<std::string>& sent = server.sent();

    ok("and sent it", sent.size() >= 2 && sent[1] == "Subject: x", sent.size() > 1 ? sent[1] : "");
}

static void goodbye() {
    std::cout << "\na server that says goodbye:\n";

    scripted_server server({ "* BYE not today\r\n" }, true);
    jlib::net::Imap4 imap(url_for(server.port()));

    std::unique_ptr<jlib::sys::socketstream> sock = connect_to(imap);
    const outcome o = trying([&] { imap.noop(*sock); });

    ok("is quoted", has(o.error, "not today"), o.error);
    sock->close();
}

/** What a server may say in the middle of an answer, that is of no interest or not known here. */
static void other_words() {
    std::cout << "\nan answer with something else in it:\n";

    for(const std::string& also : { "* VANISHED 1:3", "* 3 EXISTS ", "* ESEARCH (TAG \"A1\") UID", "* OK", "* X {3}\r\nA00", "A99999 OK of another",
                                   "+ go on" }) {
        scripted_server server({ also + "\r\n* 12 FETCH (UID 9 BODY[HEADER] {4}\r\nabcd)\r\nA00001 OK done\r\n" });
        jlib::net::Imap4 imap(url_for(server.port()));
        std::unique_ptr<jlib::sys::socketstream> sock = connect_to(imap);

        std::string got;
        const outcome o = trying([&] {
            for(const jlib::net::imap::response& r : imap.command(*sock, "FETCH 12 (UID BODY.PEEK[HEADER])"))
                if(r.section()) got = *r.section();
        });

        ok("still has the answer, after " + also.substr(0, also.find('\r')), o.error.empty() && got == "abcd", o.error);

        // Which used to take the end of this one for its own.
        std::size_t others = 0;
        const outcome next = trying([&] { others = imap.command(*sock, "NOOP").size(); });

        ok("and the next command has its own", next.error.empty() && !others, next.error + std::to_string(others));
        sock->close();
    }

    scripted_server server({ "what?\r\nA00001 OK\r\n" });
    jlib::net::Imap4 imap(url_for(server.port()));
    std::unique_ptr<jlib::sys::socketstream> sock = connect_to(imap);

    ok("but what is no reply at all is an error", has(trying([&] { imap.noop(*sock); }).error, "not a reply"));
    sock->close();
}

/** An answer with no words to it, which is short of what the RFC asks for. */
static void no_words() {
    std::cout << "\nan answer with no words to it:\n";

    for(const std::string& how : { "OK", "NO" }) {
        scripted_server server({ "A00001 " + how + "\r\n" });
        jlib::net::Imap4 imap(url_for(server.port()));
        std::unique_ptr<jlib::sys::socketstream> sock = connect_to(imap);

        const std::string e = trying([&] { imap.command(*sock, "NOOP"); }).error;

        ok(how, how == "OK" ? e.empty() : has(e, "NO"), e);
        sock->close();
    }
}

static void greetings() {
    std::cout << "\nwhat a server begins with:\n";

    const auto greeted = [](const std::string& with) {
        scripted_server server({}, false, with);
        jlib::net::Imap4 imap(url_for(server.port()));

        return trying([&] { connect_to(imap)->close(); }).error;
    };

    ok("OK", greeted("* OK hello").empty());
    ok("OK and nothing else", greeted("* OK").empty());
    ok("not BYE, which is quoted", has(greeted("* BYE too many of you"), "too many of you"));
    ok("not PREAUTH", has(greeted("* PREAUTH come in"), "PREAUTH"));
    ok("not another protocol", !greeted("220 mail.example.com ESMTP").empty());
    ok("nor what only begins as it should", !greeted("* OKAY").empty());
}

/** As they come off the wire, and before any command. */
static void cut_off() {
    std::cout << "\ncut off, and too much:\n";

    const auto read = [](const std::string& s) {
        std::istringstream is(s);
        try { return imap::read(is); }
        catch(const imap::error&) { return std::string("an error"); }
    };

    ok("a reply is read to the end of its line", read("* SEARCH 2 84 88\r\n") == "* SEARCH 2 84 88\r\n");
    ok("without that it is the beginning of one, and not mail 8", read("* SEARCH 2 84 8") == "an error");
    ok("nor is it if it looks done", read("a001 OK done") == "an error" && read("a001 OK done\r") == "an error");

    for(const std::string& s : { std::string("* 99999999999999999999999 EXISTS\r\n"), std::string("* SEARCH 1 99999999999999999999999\r\n"),
                                 std::string("a001 OK [UIDVALIDITY 99999999999999999999999] done\r\n") }) {
        bool ours = false;

        try { imap::response::parse(s); }
        catch(const imap::error&) { ours = true; }
        catch(const std::exception&) {}

        ok("a number that is none is an error of ours: " + s.substr(0, 20), ours && !imap::response::valid(s));
    }
}

/** Takes whoever comes, and says nothing, or what it is told to and then nothing. */
class silent_server {
public:
    explicit silent_server(const std::string& first = "", bool leaves = false) : m_listener(0, "127.0.0.1") {
        m_thread = std::thread([this, first, leaves] {
            std::vector<int> all;

            while(!m_end) {
                const int fd = m_listener.accept(0.05);
                if(fd < 0) continue;
                if(!first.empty() && ::write(fd, first.data(), first.size()) < 0) {}
                if(leaves) ::close(fd);
                else all.push_back(fd);
            }

            for(const int fd : all) ::close(fd);
        });
    }

    ~silent_server() { m_end = true; m_thread.join(); }

    std::string port() const { return std::to_string(m_listener.port()); }

private:
    jlib::sys::listener m_listener;
    std::atomic<bool> m_end{false};
    std::thread m_thread;
};

/** What comes of it: what kind of error, and what it says. */
static std::string comes_to(const std::function<void()>& f) {
    try { f(); }
    catch(jlib::net::Imap4::lost& e) { return std::string("lost: ") + e.what(); }
    catch(jlib::net::Imap4::exception& e) { return std::string("refused: ") + e.what(); }
    catch(std::exception& e) { return std::string("other: ") + e.what(); }

    return "connected";
}

static void a_server_that_says_nothing() {
    std::cout << "\na server that says nothing (#166):\n";

    silent_server s;
    const std::string at = "127.0.0.1:" + s.port();

    ok("it is not waited for forever, unless somebody asks for that", jlib::net::Imap4(util::URL("imap://joe@" + at + "/")).get_timeout() > 0);

    // Each of the ways to connect. Those by a proxy took no limit at all.
    const std::pair<std::string, std::string> each[] = {
        { "imap://joe@" + at + "/", "lost: the server has said nothing for 0.3 seconds" },
        { "imap://joe@" + at + "/?tls=starttls", "lost: the server has said nothing for 0.3 seconds" },
        { "imaps://joe@" + at + "/", "other: socket exception: SSL_connect failed: the other end has said nothing for 0.3 seconds" },
        { "imap://joe@mail.example:143/?proxy=" + at, "other: socket exception: the proxy" },
        { "imap://joe@mail.example:143/?tls=starttls&proxy=" + at, "other: socket exception: the proxy" },
        { "imaps://joe@mail.example:993/?proxy=" + at, "other: socket exception: the proxy" },
    };

    for(const auto& [url, says] : each) {
        const auto from = std::chrono::steady_clock::now();
        const std::string got = comes_to([&url = url] {
            jlib::net::Imap4 imap((util::URL(url)));
            imap.set_timeout(0.3);
            std::unique_ptr<jlib::sys::socketstream> sock(imap.connect());
        });
        const double took = std::chrono::duration<double>(std::chrono::steady_clock::now() - from).count();

        ok(url, got.find(says) == 0 && took >= 0.25 && took < 20, got + ", after " + std::to_string(took));
    }

    // And by another thread, through a proxy as well.
    for(const std::string url : { "imap://joe@" + at + "/", "imap://joe@mail.example:143/?proxy=" + at }) {
        const auto cut = std::make_shared<jlib::sys::cutoff>();
        std::thread t([&] { std::this_thread::sleep_for(std::chrono::milliseconds(200)); cut->cut(); });
        const auto from = std::chrono::steady_clock::now();
        const std::string got = comes_to([&] {
            jlib::net::Imap4 imap((util::URL(url)));
            imap.set_cutoff(cut);
            std::unique_ptr<jlib::sys::socketstream> sock(imap.connect());
        });
        t.join();
        ok("cut off: " + url, got != "connected" && std::chrono::steady_clock::now() - from < std::chrono::seconds(60), got);
    }
}

static void a_server_that_goes() {
    std::cout << "\na server that goes, or falls silent, later:\n";

    // No refusal, which is how jicama tells a wrong password.
    for(const bool leaves : { true, false }) {
        silent_server s("* OK ready\r\n", leaves);

        const std::string got = comes_to([&] {
            jlib::net::Imap4 imap(util::URL("imap://joe@127.0.0.1:" + s.port() + "/"));
            imap.set_timeout(0.3);
            std::unique_ptr<jlib::sys::socketstream> sock(imap.connect());
            imap.login(*sock, "joe", "secret");
        });

        ok(leaves ? "one that hangs up has not refused the password" : "nor has one that says nothing to it",
           got == (leaves ? "lost: the server hung up" : "lost: the server has said nothing for 0.3 seconds"), got);
    }

    // The limit is for silence, and not for how long all of it takes.
    jlib::sys::listener l(0, "127.0.0.1");
    std::thread slow([&l] {
        const int fd = l.accept(10);
        for(const char c : std::string("* OK I am slow today\r\n")) {
            if(::write(fd, &c, 1) != 1) break;
            std::this_thread::sleep_for(std::chrono::milliseconds(110));
        }
        ::close(fd);
    });

    const std::string got = comes_to([&] {
        jlib::net::Imap4 imap(util::URL("imap://joe@127.0.0.1:" + std::to_string(l.port()) + "/"));
        imap.set_timeout(2);
        std::unique_ptr<jlib::sys::socketstream> sock(imap.connect());
    });
    slow.join();
    ok("one that takes longer than that, and says something all the while, is heard", got == "connected", got);
}

int main() {
    refusals();
    a_plus_elsewhere();
    goodbye();
    other_words();
    no_words();
    greetings();
    cut_off();

    a_server_that_says_nothing();
    a_server_that_goes();

    std::cout << (failures ? "\nFAILED\n" : "\nPASSED\n");

    return failures ? 1 : 0;
}
