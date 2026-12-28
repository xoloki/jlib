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

#ifndef JLIB_NET_SMTP_HH
#define JLIB_NET_SMTP_HH

#include <jlib/sys/cutoff.hh>
#include <jlib/sys/socketstream.hh>
#include <jlib/util/URL.hh>

#include <cstddef>
#include <istream>
#include <map>
#include <memory>
#include <stdexcept>
#include <string>
#include <vector>

namespace jlib {
namespace net {

/**
 * Handing a mail to a server that sends it on: RFC 5321, and of what goes with
 * that 3207 (STARTTLS), 4954 (AUTH), 1870 (SIZE) and 6152 (8BITMIME).
 *
 *     smtp s(util::URL("smtps://smtp.gmail.com/"));
 *
 *     s.open("joe@gmail.com", password);
 *     s.send("joe@gmail.com", { "ann@example.com" }, mail);
 *     s.quit();
 *
 * ## Where
 *
 * `smtps://` is TLS from the first byte, on port 465. `smtp://` with
 * `?tls=starttls` begins without and changes over, on 587, and if the server
 * does not offer to, that is an error. `smtp://` alone is not encrypted, on 25,
 * and **no password goes over that**: open() without one is for a server that
 * wants none, on this machine say.
 *
 * ## All of them or nobody
 *
 * If a server refuses one of those that a mail is for, it is sent to none of
 * them. Whoever wrote it can take that one out, or put it right. If it went to
 * the others they would have to know who has it already.
 *
 * ## What nobody can know
 *
 * Between the last byte of a mail and the answer to it, the server may have
 * taken it and gone. That is `maybe_sent` and not a failure, since whoever is
 * told that it was not sent sends it again.
 *
 * One thread at a time. Another may end it with a cutoff.
 */
class smtp {
public:
    /** Something that did not work, in words. The mail was not sent. */
    class exception : public std::runtime_error {
    public:
        explicit exception(const std::string& msg) : std::runtime_error("smtp exception: " + msg) {}
    };

    /** An answer: a number that says what kind it is, and some text. */
    struct reply {
        int code = 0;
        std::vector<std::string> lines;     ///< each without its number

        bool fine() const { return code >= 200 && code < 300; }

        /** In one line, for somebody to read. It is a stranger's all the same. */
        std::string text() const;
    };

    /** The server said no, and this is how. */
    class refused : public exception {
    public:
        refused(const std::string& what, const reply& r) : exception(what + ": " + std::to_string(r.code) + " " + r.text()), said(r) {}

        const reply said;
    };

    /** Nobody knows whether it was sent. See above. */
    class maybe_sent : public std::runtime_error {
    public:
        explicit maybe_sent(const std::string& why)
            : std::runtime_error("the server went away before it said whether it has the mail, so it may have been sent: " + why) {}
    };

    /** @throws exception if the URL is for something else */
    explicit smtp(const util::URL& where);

    smtp(const smtp&) = delete;
    smtp& operator=(const smtp&) = delete;

    /** Seconds that the server may say nothing, 60. After a mail it has the ten minutes that RFC 5321 gives it. */
    void set_timeout(double seconds) { m_timeout = seconds; }

    /** For another thread to end it with. To be set before open(). */
    void set_cutoff(const std::shared_ptr<sys::cutoff>& cut) { m_cut = cut; }

    /**
     * Connect, and say who it is.
     * @param user or empty, for a server that does not ask
     */
    void open(const std::string& user = "", const std::string& password = "");

    /** Whether the server has said that it can do something: "SIZE". */
    bool offers(const std::string& keyword) const;

    /**
     * Send a mail.
     *
     * @param from who hears of it if it cannot be delivered
     * @param to   all of those that it is for, which is not what its header says:
     *             who is in none of them is a Bcc
     * @param mail all of it, headers and text, with whatever line ends it has
     *
     * @throws refused    if the server does not want it, or one of those that it is for
     * @throws maybe_sent see above
     */
    void send(const std::string& from, const std::vector<std::string>& to, const std::string& mail);

    /** Say goodbye. It is no matter if that does not work. */
    void quit();

    /**
     * One answer, of however many lines, from whoever says it.
     * @throws exception if it is none, or has no end
     */
    static reply read(std::istream& from);

private:
    reply command(const std::string& line, const std::string& shown = "");
    void hello();
    void sign_in(const std::string& user, const std::string& password);

    util::URL m_url;
    bool m_tls = false, m_starttls = false;
    double m_timeout = 60;
    std::shared_ptr<sys::cutoff> m_cut;
    std::unique_ptr<sys::socketstream> m_sock;
    std::map<std::string, std::string> m_offers;    ///< by keyword in capitals, what comes after it
};

/**
 * A mail as it goes over the wire: each line ended by CR LF, whatever it was
 * ended by, and a "." at the beginning of one doubled (4.5.2).
 *
 * A CR or an LF that is alone ends a line too. A server that thinks otherwise
 * than the next one can be made to see two mails in one.
 */
std::string on_the_wire(const std::string& mail);

}
}

#endif // JLIB_NET_SMTP_HH
