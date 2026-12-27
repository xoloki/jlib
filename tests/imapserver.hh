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

#ifndef JLIB_TESTS_IMAPSERVER_HH
#define JLIB_TESTS_IMAPSERVER_HH

// As much of an IMAP server as jicama talks to, over TLS and in this process,
// for a machine that has no dovecot and for what dovecot does not do when asked:
// be slow, hang up, or have another mail come while somebody is reading.
//
// It is no judge of what jicama sends. net_imap_live_test has a real one.

#include <jlib/sys/listener.hh>
#include <jlib/sys/server.hh>
#include <jlib/sys/socketstream.hh>
#include <jlib/sys/tls.hh>

#include <atomic>
#include <chrono>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include <sys/socket.h>

namespace imapserver {

struct mail {
    unsigned long uid;
    bool seen;
    std::string date;       ///< "27-Dec-2026 10:14:08 +0000"
    std::string raw;
};

class server {
public:
    server(const std::string& cert, const std::string& key) {
        m_server.reset(new jlib::sys::server(jlib::sys::listener(0, "127.0.0.1"),
            [this](jlib::sys::socketstream& s, const jlib::sys::peer&) { serve(s); }, jlib::sys::tls_context::server(cert, key)));
        m_server->on_error([](const std::exception&, const jlib::sys::peer&) {});
        m_thread = std::thread([this] { m_server->run(); });
    }

    ~server() {
        leaving = true;
        m_server->stop();
        m_thread.join();
    }

    std::string url() const { return "imaps://joe@localhost:" + std::to_string(m_server->port()) + "/"; }

    void put(const std::string& folder, mail m) { std::lock_guard<std::mutex> l(m_lock); m_all[folder].push_back(std::move(m)); }

    std::vector<std::string> said() const { std::lock_guard<std::mutex> l(m_lock); return m_said; }

    std::string password = "app pass";
    std::atomic<bool> hang_up{false};       ///< at the next command, once
    std::atomic<bool> stall{false};         ///< at each fetch of a whole mail, for as long as it is so
    std::atomic<bool> leaving{false};
    std::atomic<unsigned long> validity{7};
    std::atomic<int> connections{0};
    std::atomic<int> abandoned{0};          ///< and closed from the other end in the middle of a stall

private:
    void serve(jlib::sys::socketstream& s) {
        connections++;
        s << "* OK ready\r\n" << std::flush;

        std::string line, open;

        while(!leaving && std::getline(s, line)) {
            while(!line.empty() && line.back() == '\r') line.pop_back();

            const std::size_t space = line.find(' ');
            const std::string tag = line.substr(0, space), what = space == std::string::npos ? "" : line.substr(space + 1);
            const auto is = [&what](const std::string& w) { return what.compare(0, w.size(), w) == 0; };

            { std::lock_guard<std::mutex> l(m_lock); m_said.push_back(what); }

            if(hang_up.exchange(false)) return;

            std::string out;
            bool fine = true;

            if(is("CAPABILITY")) out = "* CAPABILITY IMAP4rev1\r\n";
            else if(is("LOGIN")) fine = arguments(what.substr(6)) == std::vector<std::string>{ "joe", password };
            else if(is("LIST")) {
                std::lock_guard<std::mutex> l(m_lock);
                for(const auto& [name, all] : m_all) out += "* LIST (\\HasNoChildren) \"/\" \"" + name + "\"\r\n";
            }
            else if(is("EXAMINE")) {
                open = arguments(what.substr(8)).at(0);
                std::lock_guard<std::mutex> l(m_lock);
                out = "* " + std::to_string(m_all[open].size()) + " EXISTS\r\n* OK [UIDVALIDITY " + std::to_string(validity) + "] fine\r\n";
            }
            else if(is("UID SEARCH")) {
                std::lock_guard<std::mutex> l(m_lock);
                const std::string words = is("UID SEARCH UNSEEN") ? "" : arguments(what.substr(11)).at(1);
                out = "* SEARCH";
                for(const mail& m : m_all[open]) if(words.empty() ? !m.seen : m.raw.find(words) != std::string::npos) out += " " + std::to_string(m.uid);
                out += "\r\n";
            }
            else if(is("FETCH") || is("UID FETCH")) {
                const bool whole = what.find("BODY.PEEK[])") != std::string::npos;

                while(whole && stall && !leaving) {
                    std::this_thread::sleep_for(std::chrono::milliseconds(20));

                    char c;
                    if(::recv(s.get_socket(), &c, 1, MSG_PEEK | MSG_DONTWAIT) == 0) { abandoned++; return; }
                }

                std::lock_guard<std::mutex> l(m_lock);
                const std::vector<mail>& all = m_all[open];
                const std::string set = what.substr(is("UID") ? 10 : 6, what.find(" (") - (is("UID") ? 10 : 6));

                for(std::size_t i = 0; i < all.size(); i++) {
                    if(!in(set, is("UID") ? all[i].uid : i + 1)) continue;

                    const std::string text = whole ? all[i].raw : all[i].raw.substr(0, all[i].raw.find("\r\n\r\n") + 4);

                    out += "* " + std::to_string(i + 1) + " FETCH (UID " + std::to_string(all[i].uid) + " FLAGS (" + (all[i].seen ? "\\Seen" : "") +
                        ") INTERNALDATE \"" + all[i].date + "\" BODY[" + (whole ? "" : "HEADER.FIELDS (FROM SUBJECT)") + "] {" +
                        std::to_string(text.size()) + "}\r\n" + text + ")\r\n";
                }
            }

            s << out << tag << (fine ? " OK done\r\n" : " NO [AUTHENTICATIONFAILED] wrong\r\n") << std::flush;
            if(is("LOGOUT")) return;
        }
    }

    /** Words, with quotes round them or without. */
    static std::vector<std::string> arguments(const std::string& s) {
        std::vector<std::string> all;

        for(std::size_t i = 0; i < s.size(); i++) {
            std::string one;

            if(s[i] == '"') for(i++; i < s.size() && s[i] != '"'; i++) { if(s[i] == '\\') i++; one += s[i]; }
            else for(; i < s.size() && s[i] != ' '; i++) one += s[i];

            all.push_back(one);
            while(i + 1 < s.size() && s[i + 1] == ' ') i++;
        }

        return all;
    }

    /** Whether a number is in "3,5:9,12:*". */
    static bool in(const std::string& set, unsigned long n) {
        for(std::size_t at = 0; at < set.size(); ) {
            const std::string one = set.substr(at, set.find(',', at) - at);
            const std::size_t colon = one.find(':');
            const unsigned long from = std::stoul(one), to = colon == std::string::npos ? from : one.substr(colon + 1) == "*" ? ~0ul : std::stoul(one.substr(colon + 1));

            if(n >= from && n <= to) return true;
            at += one.size() + 1;
        }

        return false;
    }

    mutable std::mutex m_lock;
    std::map<std::string, std::vector<mail> > m_all;
    std::vector<std::string> m_said;
    std::unique_ptr<jlib::sys::server> m_server;
    std::thread m_thread;
};

}

#endif // JLIB_TESTS_IMAPSERVER_HH
