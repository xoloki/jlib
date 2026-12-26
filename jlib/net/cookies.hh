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

#ifndef JLIB_NET_COOKIES_HH
#define JLIB_NET_COOKIES_HH

#include <jlib/util/http.hh>

#include <cstddef>
#include <ctime>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

namespace jlib {
namespace net {

/**
 * What sites have asked to be told again (#398): RFC 6265, as the draft that is
 * to replace it has it, 6265bis, which is what browsers do.
 *
 * In memory, and nowhere else but for a site that somebody has said to
 * remember. One may be used by several threads.
 *
 * ## Who may have one
 *
 * A cookie goes back to the host that set it, or if that says so to everything
 * in a domain that it is in. Not to all of `co.uk`: a browser has a list, of
 * some ten thousand names under which anybody can have one of their own.
 *
 * jlib: this has a guess, site(), and not the list. `co.uk` and its like are
 * known by their shape and the largest of the others by name. Where it is wrong
 * somebody could set a cookie for a neighbour, and could not read one.
 *
 * ## From one time to the next
 *
 * Only for a `keeper`, and only what remember() was asked for (#596): the
 * cookies of one site, as they are and as they come to be after that.
 *
 * - They are taken out when that site is gone to over https and not before.
 * - Of those that came over https, and they go back only over https, whatever
 *   they say themselves.
 * - Until each one's own time, and all of them until thirty days have gone by
 *   without a visit. One that is for a session, by what it says, is kept as well:
 *   that session is what somebody has asked to go on.
 * - What the site changes is changed there, and when it has taken all of them
 *   back it is not remembered any more.
 * - What comes out is read as if the site had sent it, and none of it can be for
 *   another.
 */
class cookies {
public:
    /** What a request is, as far as it matters to which cookies go with it. */
    struct asking {
        bool post = false;

        /**
         * The page that led to it, a link's or a form's. Empty for one that
         * somebody typed, or for the site itself. A cookie may say that it is
         * not for requests that come from another site.
         */
        std::string from;
    };

    /** Where a site's cookies are while nobody is there. Any of these may throw. */
    class keeper {
    public:
        virtual ~keeper() {}

        /** Which there are. This is not to ask anybody anything. */
        virtual std::vector<std::string> sites() = 0;

        /** What was put for one. The user may be asked, however long that takes. */
        virtual std::string get(const std::string& site) = 0;
        virtual void put(const std::string& site, const std::string& what) = 0;
        virtual void forget(const std::string& site) = 0;
    };

    /** Before anything else is asked of this. */
    void keep_with(std::shared_ptr<keeper> k) { m_keeper = std::move(k); }

    bool keeps() const { return m_keeper != nullptr; }

    /**
     * Remember a site from now on, by a page of it.
     *
     * @return how many cookies that is. If 0 there was nothing to remember, and
     *         it is not: no cookie that came over https
     * @throws what the keeper does, or if the user is being asked something
     */
    std::size_t remember(const std::string& url, std::time_t now = std::time(nullptr));

    /** Which sites are. @throws what the keeper does */
    std::vector<std::string> remembered() const;

    /** Forget one, here and there, and so be logged out of it. @throws what the keeper does */
    void forget(const std::string& site);

    /** What has gone wrong with a keeper since this was last asked, for somebody to be told, or empty. */
    std::string trouble();

    /** Take what a response from a URL has to give. */
    void take(const std::string& url, const util::http::fields& sent, std::time_t now = std::time(nullptr));

    /** What to say in `Cookie`, or empty. */
    std::string give(const std::string& url, const asking& what, std::time_t now = std::time(nullptr));

    /**
     * Forget all that is in memory. A site that is remembered still is, and
     * forget() is for that. @return how many there were
     */
    std::size_t clear();

    std::size_t size() const;

    /**
     * The part of a host that is one owner's: `example.co.uk` of
     * `www.example.co.uk`. The host itself if it is an address, or has no
     * dots.
     */
    static std::string site(const std::string& host);

    /** 5.1.1, which reads what no grammar would. @return whether it is one */
    static bool date(const std::string& s, std::time_t& out);

private:
    struct cookie {
        enum class same { none, lax, strict };

        std::string name, value;
        std::string domain;             ///< or the host
        std::string path;
        bool host_only = true;
        bool secure = false;
        same site = same::lax;
        bool safely = false;            ///< whether it came over https
        bool lasts = false;             ///< whether it has a time to go at
        std::time_t until = 0;
        unsigned long made = 0;         ///< which it was, of all there have been
        unsigned long used = 0;
    };

    void take_one(const std::string& scheme, const std::string& host, const std::string& path,
                  const std::string& s, std::time_t now);
    void make_room();

    /** What is known of a site and the keeper. */
    struct kept {
        bool here = false;              ///< it is remembered, and what is in m_all is that
        std::string last;               ///< what was put there
        std::time_t when = 0;
    };

    void bring(const std::string& site, std::time_t now);
    void bind(const std::string& site);
    bool read(const std::string& site, const std::string& what, std::time_t now);
    std::string written(const std::string& site, std::time_t now, std::size_t* many = nullptr) const;
    void keep(const std::string& site, std::time_t now);

    mutable std::mutex m_lock;
    std::vector<cookie> m_all;
    unsigned long m_count = 0;

    std::shared_ptr<keeper> m_keeper;
    std::mutex m_keeping;               ///< held while the keeper is at work, and before m_lock
    std::map<std::string, kept> m_kept; ///< those that have been asked about
    unsigned long m_cleared = 0;        ///< so that what was asked for before is not let in after
    std::map<std::string, unsigned long> m_forgotten;   ///< the same, of one site
    std::string m_trouble;
};

}
}

#endif // JLIB_NET_COOKIES_HH
