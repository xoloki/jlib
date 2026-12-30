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

#ifndef JLIB_TESTS_SMTPSERVER_HH
#define JLIB_TESTS_SMTPSERVER_HH

// As much of an SMTP server as a program that sends mail talks to: without TLS,
// with it from the start, or changing over in the middle. It keeps what it is
// given, and at any command it can be told to say something else, or to go.
//
// What it is strict about is what a client gets wrong: a command that is not
// just as RFC 5321 has it is a 501, and one out of its order a 503.

#include "unstuff.hh"

#include <jlib/net/net.hh>
#include <jlib/sys/listener.hh>
#include <jlib/sys/sslstream.hh>
#include <jlib/sys/tls.hh>
#include <jlib/util/util.hh>

#include <atomic>
#include <chrono>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace smtpserver {

struct delivered {
    std::string from;
    std::vector<std::string> to;
    std::string mail;           ///< as it was before it went on the wire
};

class server {
public:
    enum class encryption { none, from_the_start, later };

    explicit server(encryption how = encryption::none, const std::string& cert = "", const std::string& key = "")
        : m_how(how), m_listener(0, "127.0.0.1")
    {
        if(!cert.empty()) m_ctx = jlib::sys::tls_context::server(cert, key);
        m_thread = std::thread([this] { run(); });
    }

    ~server() {
        m_leaving = true;
        m_thread.join();
    }

    unsigned short port() const { return m_listener.port(); }

    std::string url() const {
        return std::string(m_how == encryption::from_the_start ? "smtps" : "smtp") + "://localhost:" + std::to_string(port()) + "/" +
            (m_how == encryption::later ? "?tls=starttls" : "");
    }

    /** Say this to what begins like that, instead of what it would. Without a line end at its end it is said as it is, and "" is to go. */
    void to(const std::string& command, const std::string& says) { std::lock_guard<std::mutex> l(m_lock); m_instead[command] = says; }
    void as_usual() { std::lock_guard<std::mutex> l(m_lock); m_instead.clear(); }

    std::vector<delivered> mails() const { std::lock_guard<std::mutex> l(m_lock); return m_mails; }
    std::vector<std::string> said() const { std::lock_guard<std::mutex> l(m_lock); return m_said; }

    // To be set before it is called.
    std::string offers = "PIPELINING\nSIZE 1000000\n8BITMIME";
    std::string offers_encrypted = "AUTH PLAIN LOGIN";      ///< and these only then
    std::string user = "joe@example.com", password = "app pass";

private:
    typedef jlib::sys::socketstream stream;

    void run() {
        while(!m_leaving) {
            const int fd = m_listener.accept(0.05);
            if(fd < 0) continue;

            try {
                std::unique_ptr<stream> s;

                if(m_how == encryption::none) s.reset(new stream(jlib::sys::adopt, fd));
                else s.reset(new jlib::sys::tlsstream(jlib::sys::tls_server, m_ctx, jlib::sys::adopt, fd, "", 0, 10, m_how == encryption::later));

                s->set_timeout(10);
                serve(*s);
            }
            catch(std::exception&) {}
        }
    }

    /** @return false if it is to go */
    bool say(stream& s, const std::string& command, const std::string& usual) {
        std::string what = usual;

        {
            std::lock_guard<std::mutex> l(m_lock);
            for(const auto& [c, says] : m_instead) if(command.compare(0, c.size(), c) == 0) what = says;
        }

        if(what.empty()) return false;

        // Of several lines, each with the number and all but the last with a "-".
        std::string out;
        const std::string code = what.substr(0, 3);

        if(what.back() == '\n') out = what;
        else {
            std::vector<std::string> lines;
            std::string rest = what.size() > 4 ? what.substr(4) : "";
            for(std::size_t nl; (nl = rest.find('\n')) != std::string::npos; rest.erase(0, nl + 1)) lines.push_back(rest.substr(0, nl));
            lines.push_back(rest);
            for(std::size_t i = 0; i < lines.size(); i++) out += code + (i + 1 < lines.size() ? "-" : " ") + lines[i] + "\r\n";
        }

        m_fine = out[0] == '2' || out[0] == '3';
        s << out << std::flush;

        return true;
    }

    void serve(stream& s) {
        bool encrypted = m_how == encryption::from_the_start, known = false, hello = false;
        delivered now;

        if(!say(s, "(hello)", "220 mail.example.com ready")) return;

        for(std::string line; std::getline(s, line); ) {
            if(line.empty() || line.back() != '\r') { s << "500 a line ends in CR LF\r\n" << std::flush; return; }
            line.pop_back();

            { std::lock_guard<std::mutex> l(m_lock); m_said.push_back((encrypted ? "" : "clear: ") + line); }

            const auto is = [&line](const std::string& w) { return line.compare(0, w.size(), w) == 0; };
            const auto path = [&line](const std::string& w) {
                const std::size_t end = line.find('>');
                return line[w.size()] == '<' && end != std::string::npos ? line.substr(w.size() + 1, end - w.size() - 1) : std::string();
            };

            std::string answer = "500 what?";

            if(is("EHLO ")) {
                hello = true;
                now = delivered();
                answer = "250 mail.example.com at your service\n" + offers + (m_how == encryption::later && !encrypted ? "\nSTARTTLS" : "") +
                    (encrypted && !offers_encrypted.empty() ? "\n" + offers_encrypted : "");
            }
            else if(line == "STARTTLS" && m_how == encryption::later && !encrypted) {
                if(!say(s, line, "220 go ahead")) return;
                if(!m_fine) continue;
                static_cast<jlib::sys::tlsstream&>(s).start();
                encrypted = true;
                hello = false;
                continue;
            }
            else if(is("AUTH PLAIN ")) {
                known = jlib::util::base64::decode(line.substr(11)) == std::string(1, '\0') + user + std::string(1, '\0') + password;
                answer = known ? "235 welcome" : "535 5.7.8 not you";
            }
            else if(line == "AUTH LOGIN") {
                std::string a, b;
                if(!say(s, line, "334 VXNlcm5hbWU6")) return;
                if(!m_fine) continue;
                std::getline(s, a);
                if(!say(s, "(user)", "334 UGFzc3dvcmQ6")) return;
                if(!m_fine) continue;
                std::getline(s, b);
                known = jlib::util::base64::decode(a) == user && jlib::util::base64::decode(b) == password;
                answer = known ? "235 welcome" : "535 5.7.8 not you";
                line = "(password)";
            }
            else if(is("MAIL FROM:")) {
                if(!hello || !now.from.empty()) answer = "503 not now";
                else if(m_how != encryption::none && !known) answer = "530 who are you?";
                else if(path("MAIL FROM:").empty()) answer = "501 not an address";
                else { now.from = path("MAIL FROM:"); answer = "250 fine"; }
            }
            else if(is("RCPT TO:")) {
                if(now.from.empty()) answer = "503 not now";
                else if(path("RCPT TO:").empty()) answer = "501 not an address";
                else answer = "250 fine";
            }
            else if(line == "DATA") answer = now.to.empty() ? "503 for whom?" : "354 go ahead";
            else if(line == "RSET") { now = delivered(); answer = "250 forgotten"; }
            else if(line == "QUIT") { say(s, line, "221 goodbye"); return; }

            if(!say(s, line, answer)) return;
            if(is("RCPT TO:") && m_fine) now.to.push_back(path("RCPT TO:"));

            if(line == "DATA" && m_fine) {
                std::string text, one;
                bool whole = false;

                while(std::getline(s, one)) {
                    if(one == ".\r") { whole = true; break; }
                    if(one.empty() || one.back() != '\r') { s << "500 a line ends in CR LF\r\n" << std::flush; return; }
                    text += one + "\n";
                }

                if(!whole) return;

                now.mail = jlib::tests::dot_unstuff(text);

                bool goes;
                { std::lock_guard<std::mutex> l(m_lock); const auto i = m_instead.find("(mail)"); goes = i == m_instead.end() || i->second.empty() || i->second[0] == '2'; if(goes) m_mails.push_back(now); }
                now = delivered();
                if(!say(s, "(mail)", "250 2.0.0 taken")) return;
            }
        }
    }

    const encryption m_how;
    jlib::sys::listener m_listener;
    jlib::sys::tls_context m_ctx;
    std::atomic<bool> m_leaving{false};
    bool m_fine = false;

    mutable std::mutex m_lock;
    std::map<std::string, std::string> m_instead;
    std::vector<delivered> m_mails;
    std::vector<std::string> m_said;
    std::thread m_thread;
};

}

#endif // JLIB_TESTS_SMTPSERVER_HH
