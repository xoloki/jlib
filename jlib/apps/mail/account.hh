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

#ifndef JLIB_APPS_MAIL_ACCOUNT_HH
#define JLIB_APPS_MAIL_ACCOUNT_HH

#include <jlib/apps/mail/sender.hh>

#include <jlib/net/Imap4.hh>
#include <jlib/util/URL.hh>

#include <cstddef>
#include <ctime>
#include <map>
#include <memory>
#include <string>
#include <vector>

namespace jlib {
namespace apps {
namespace mail {

/**
 * Where somebody's mail is, from what they would say it is.
 *
 *     joe@gmail.com
 *     imaps://joe@mail.example.com/
 *     imap://joe@mail.example.com/?tls=starttls
 *
 * An address does if it is at one of those that are known here, Gmail and
 * iCloud. **Only over TLS**: any other URL is refused, as is one with a
 * password in it, since anybody on the machine can read a command line.
 */
util::URL server_of(const std::string& account);

/** Where the mail of somebody is sent from. */
struct outgoing {
    util::URL where;            ///< for net::smtp
    std::string user;           ///< with the same password as for reading
    std::string address;        ///< that it is from
    bool keeps_a_copy = false;  ///< whether the server puts one with what was sent, by itself
};

/**
 * That of an account, as server_of() has where it is read. For a URL it says
 * so itself, since nobody can know:
 *
 *     imaps://joe@mail.example.com/?send=mail.example.com&from=joe@example.com
 *
 * With `:587` after the server it is STARTTLS there, and else TLS.
 */
outgoing outgoing_of(const std::string& account);

/**
 * Whose word is taken for where a mail is from: that of who has the mail of the
 * account. For a URL it says so itself, by what the server calls itself in the
 * Authentication-Results headers that it writes, or else there is nobody:
 *
 *     imaps://joe@mail.example.com/?checks=mx.example.com
 */
checker checker_of(const std::string& account);

/** One that a list of them has. */
struct entry {
    unsigned long uid = 0;
    bool seen = false;
    std::string date;           ///< when the server got it, and not when the mail says: "2026-12-27 10:14"
    std::time_t when = 0;       ///< the same, or 0 if the server says nothing of the kind
    std::string head;           ///< its From and its Subject, as they came
};

/**
 * Reading what is at one server, over one connection.
 *
 * All of it is by UID. The number that a mail has in its folder moves when
 * another program deletes one before it, and then it is another mail's.
 *
 * **Reading changes nothing**: a folder is opened by EXAMINE, and what is
 * fetched is not marked as read. What does is mark() and move(), in a folder
 * that was opened for it, and nothing here erases a mail.
 */
class account {
public:
    /** @param cut for another thread to end it with */
    explicit account(const util::URL& where, const std::shared_ptr<sys::cutoff>& cut = nullptr);
    ~account();

    void open(const std::string& password);

    /** There is nobody at the other end to say goodbye to. */
    void abandon();

    /** Those that can have mail in them, as the server spells them. */
    std::vector<std::string> folders();

    /**
     * Open one, and say how many there are in it.
     * @param to_change for mark() and move(), which the server refuses if not
     */
    std::size_t enter(const std::string& folder, bool to_change = false);

    /** How many there were in it then. */
    std::size_t size() const { return m_there; }

    /** What a UID in the folder is good for: if this is another than it was, all of them are. */
    unsigned long validity() const { return m_validity; }

    /** The last so many, the newest at the end. */
    std::vector<entry> last(std::size_t how_many);

    /**
     * So many more, which come before some that are known.
     * @param known the first of those, by UID; some, since any may be gone by
     *              now. If all of them are, that is an error
     */
    std::vector<entry> before(const std::vector<unsigned long>& known, std::size_t how_many);

    /** How many in the folder nobody has read. */
    std::size_t unread();

    /** Those that have some words in them, the newest at the end. */
    std::vector<entry> with(const std::string& words, std::size_t how_many);

    /** All of one, as it came. */
    std::string raw(unsigned long uid);

    // -- What changes something

    /**
     * Whether the server is still there. It throws if not.
     * @param in_a_moment for a connection that can be done without: one that
     *        takes its time is good enough to read from and to write to
     */
    void ask(bool in_a_moment = false);

    /** Mark one as read, or as not. */
    void mark_seen(unsigned long uid, bool seen);

    enum class use { trash, archive, sent };

    /**
     * The folder that the account has for something: which one the server says
     * it is, whatever it is called.
     */
    std::string place_for(use what);

    /** Mark one as answered. */
    void mark_answered(unsigned long uid);

    /** Put a mail that was sent with the others that were, as one that is read. */
    void keep(const std::string& folder, const std::string& mail);

    /** Where a mail has gone. */
    struct moved {
        unsigned long validity = 0;
        unsigned long uid = 0;      ///< or 0, if the server does not say
    };

    /**
     * Put one in another folder, with all that it is marked as.
     *
     * By MOVE, or on a server without it by a copy, and then taking away this
     * one and no other. A server that can only take away all that are marked as
     * deleted, by whatever program, is not asked to: that is an error, and
     * nothing has changed.
     */
    moved move(unsigned long uid, const std::string& to);

    /** A folder's name as somebody would write it: a server has "&AOk-" for an e with an accent. */
    static std::string spelled(const std::string& folder);

private:
    std::vector<entry> entries(const std::vector<net::imap::response>& said) const;

    net::Imap4 m_imap;
    std::string m_user;
    std::unique_ptr<sys::socketstream> m_sock;
    std::map<use, std::string> m_places;
    std::size_t m_there = 0;
    unsigned long m_validity = 0;
};

}
}
}

#endif // JLIB_APPS_MAIL_ACCOUNT_HH
