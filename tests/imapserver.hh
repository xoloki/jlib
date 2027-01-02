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

#include <algorithm>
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
    bool deleted = false;
    bool answered = false;
};

class server {
public:
    server(const std::string& cert, const std::string& key) {
        // Several at once: jicama reads on one connection and writes on another.
        jlib::sys::server::policy most;
        most.threads = 8;

        m_server.reset(new jlib::sys::server(jlib::sys::listener(0, "127.0.0.1"),
            [this](jlib::sys::socketstream& s, const jlib::sys::peer&) { serve(s); }, jlib::sys::tls_context::server(cert, key), most));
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

    /** What is in a folder: UIDs, with a "*" after those not read. */
    std::string in(const std::string& folder) const {
        std::lock_guard<std::mutex> l(m_lock);
        const auto i = m_all.find(folder);
        std::string s;
        if(i != m_all.end()) for(const mail& m : i->second) s += (s.empty() ? "" : " ") + std::to_string(m.uid) + (m.seen ? "" : "*");
        return s;
    }

    /** All of one, or nothing. */
    mail one(const std::string& folder, unsigned long uid) const {
        std::lock_guard<std::mutex> l(m_lock);
        const auto i = m_all.find(folder);
        if(i != m_all.end()) for(const mail& m : i->second) if(m.uid == uid || (!uid && &m == &i->second.back())) return m;
        return { 0, false, "", "" };
    }

    std::size_t size() const {
        std::lock_guard<std::mutex> l(m_lock);
        std::size_t n = 0;
        for(const auto& f : m_all) n += f.second.size();
        return n;
    }

    /** What becomes of the next command that has this in it: "NO", "HANG UP", or "WAIT" until it is something else. */
    void when(const std::string& command, const std::string& what) { std::lock_guard<std::mutex> l(m_lock); m_at = command; m_do = what; }

    /** What LIST says a folder is for: "\\Trash". */
    void purpose(const std::string& folder, const std::string& flag) { std::lock_guard<std::mutex> l(m_lock); m_for[folder] = flag; m_all[folder]; }

    /** Those that there are now say nothing any more, as if the machine had slept. Another one is as ever. */
    void fall_silent() { m_silent = connections.load(); }

    void can(const std::string& capabilities) { std::lock_guard<std::mutex> l(m_lock); m_can = capabilities; }

    /** Another program takes one away. */
    void take(const std::string& folder, unsigned long uid) {
        std::lock_guard<std::mutex> l(m_lock);
        std::vector<mail>& all = m_all[folder];
        all.erase(std::remove_if(all.begin(), all.end(), [uid](const mail& m) { return m.uid == uid; }), all.end());
    }

    std::vector<std::string> said() const { std::lock_guard<std::mutex> l(m_lock); return m_said; }

    std::string password = "app pass";
    std::atomic<bool> hang_up{false};       ///< at the next command, once
    std::atomic<bool> stall{false};         ///< at each fetch of a whole mail, for as long as it is so
    std::atomic<bool> leaving{false};
    std::atomic<unsigned long> validity{7};
    std::atomic<int> noop_takes{0};         ///< milliseconds
    std::atomic<int> connections{0};
    std::atomic<int> abandoned{0};          ///< and closed from the other end in the middle of a stall

private:
    void serve(jlib::sys::socketstream& s) {
        const int mine = ++connections;
        s << "* OK ready\r\n" << std::flush;

        std::string line, open;
        bool writable = false, known = false;

        while(!leaving && std::getline(s, line)) {
            while(!line.empty() && line.back() == '\r') line.pop_back();

            const std::size_t space = line.find(' ');
            const std::string tag = line.substr(0, space), what = space == std::string::npos ? "" : line.substr(space + 1);
            const auto is = [&what](const std::string& w) { return what.compare(0, w.size(), w) == 0; };

            { std::lock_guard<std::mutex> l(m_lock); m_said.push_back(what); }

            if(hang_up.exchange(false)) return;

            const auto due = [this, &what](const char* d) {
                std::lock_guard<std::mutex> l(m_lock);
                return !m_at.empty() && what.find(m_at) != std::string::npos && m_do == d;
            };

            while(mine <= m_silent && !leaving) std::this_thread::sleep_for(std::chrono::milliseconds(20));
            if(is("NOOP")) for(int i = 0; i < noop_takes / 20 && !leaving; i++) std::this_thread::sleep_for(std::chrono::milliseconds(20));
            while(due("WAIT") && !leaving) std::this_thread::sleep_for(std::chrono::milliseconds(20));
            if(due("HANG UP")) { when("", ""); return; }
            if(due("NO")) { when("", ""); s << tag << " NO not today\r\n" << std::flush; continue; }

            std::string out;
            bool fine = true;

            // As Gmail does: what it can do is for those that it knows.
            if(is("CAPABILITY")) { std::lock_guard<std::mutex> l(m_lock); out = "* CAPABILITY IMAP4rev1" + (known ? m_can : "") + "\r\n"; }
            else if(is("LOGIN")) known = fine = arguments(what.substr(6)) == std::vector<std::string>{ "joe", password };
            else if(is("LIST")) {
                std::lock_guard<std::mutex> l(m_lock);
                for(const auto& [name, all] : m_all) {
                    const auto f = m_for.find(name);
                    out += "* LIST (\\HasNoChildren" + (f == m_for.end() ? "" : " " + f->second) + ") \"/\" \"" + name + "\"\r\n";
                }
            }
            else if(is("EXAMINE") || is("SELECT")) {
                writable = is("SELECT");
                open = arguments(what.substr(writable ? 7 : 8)).at(0);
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

                    if(what.find("(UID)") != std::string::npos) { out += "* " + std::to_string(i + 1) + " FETCH (UID " + std::to_string(all[i].uid) + ")\r\n"; continue; }

                    const std::string text = whole ? all[i].raw : all[i].raw.substr(0, all[i].raw.find("\r\n\r\n") + 4);

                    out += "* " + std::to_string(i + 1) + " FETCH (UID " + std::to_string(all[i].uid) + " FLAGS (" + (all[i].seen ? "\\Seen" : "") +
                        ") INTERNALDATE \"" + all[i].date + "\" BODY[" + (whole ? "" : "HEADER.FIELDS (FROM SUBJECT)") + "] {" +
                        std::to_string(text.size()) + "}\r\n" + text + ")\r\n";
                }
            }

            else if(is("APPEND")) {
                const std::vector<std::string> a = arguments(what);
                std::string raw(std::stoul(what.substr(what.rfind('{') + 1)), '\0');

                s << "+ go ahead\r\n" << std::flush;
                s.read(raw.data(), std::streamsize(raw.size()));
                std::getline(s, line);

                std::lock_guard<std::mutex> l(m_lock);
                m_all[a.at(1)].push_back({ ++m_last, what.find("\\Seen") != std::string::npos, "28-Dec-2026 12:00:00 +0000", raw });
            }
            else if(is("UID STORE") || is("UID MOVE") || is("UID COPY") || is("UID EXPUNGE")) {
                std::lock_guard<std::mutex> l(m_lock);
                const std::vector<std::string> a = arguments(what);
                std::vector<mail>& all = m_all[open];
                const unsigned long uid = std::stoul(a.at(2));
                const auto i = std::find_if(all.begin(), all.end(), [uid](const mail& m) { return m.uid == uid; });

                fine = writable || is("UID COPY");

                if(fine && i != all.end()) {
                    const std::size_t number = std::size_t(i - all.begin()) + 1;

                    if(is("UID STORE")) {
                        const bool on = a.at(3)[0] == '+';
                        if(what.find("\\Seen") != std::string::npos) i->seen = on;
                        if(what.find("\\Deleted") != std::string::npos) i->deleted = on;
                        if(what.find("\\Answered") != std::string::npos) i->answered = on;
                    }
                    else if(is("UID EXPUNGE")) {
                        if(i->deleted) { all.erase(i); out = "* " + std::to_string(number) + " EXPUNGE\r\n"; }
                    }
                    else {
                        mail m = *i;
                        m.uid = ++m_last;
                        m.deleted = false;
                        if(m_can.find("UIDPLUS") != std::string::npos)
                            out = "* OK [COPYUID " + std::to_string(validity) + " " + a.at(2) + " " + std::to_string(m.uid) + "] done\r\n";
                        if(is("UID MOVE")) { all.erase(i); out += "* " + std::to_string(number) + " EXPUNGE\r\n"; }
                        m_all[a.at(3)].push_back(m);
                    }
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
    std::map<std::string, std::string> m_for;
    std::vector<std::string> m_said;
    std::atomic<int> m_silent{0};
    std::string m_can = " MOVE UIDPLUS SPECIAL-USE", m_at, m_do;
    unsigned long m_last = 5000;
    std::unique_ptr<jlib::sys::server> m_server;
    std::thread m_thread;
};

}

#endif // JLIB_TESTS_IMAPSERVER_HH
