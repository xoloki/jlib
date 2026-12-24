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

#ifndef JLIB_NET_WEB_HH
#define JLIB_NET_WEB_HH

#include <jlib/net/cookies.hh>
#include <jlib/net/http.hh>
#include <jlib/sys/address.hh>
#include <jlib/util/css.hh>
#include <jlib/util/page.hh>

#include <cstddef>
#include <exception>
#include <memory>
#include <string>

namespace jlib {
namespace net {

/**
 * A page from the web, ready to be read (#398).
 *
 *     const web::page p = web::read("https://example.com/");
 *
 *     if(!p.refused.empty()) std::cerr << p.refused << "\n";
 *     else std::cout << util::page::text(util::page::lines(p.content, 80));
 *
 * It fetches the page, and the stylesheets that say which of it is shown;
 * makes it UTF-8; and reads it. What comes back has everything util::page does.
 *
 * ## The address is somebody else's
 *
 * A URL typed in is one thing. The ones after it, a redirect or a stylesheet,
 * are the page's idea, and a page can ask for `http://192.168.1.1/`. So once
 * something has come from a public address, everything it leads to has to be at
 * one as well. A page on this machine may lead anywhere.
 *
 * What may be connected to at all is `options::allow`, which is asked about the
 * address and not the name. sys::address::is_public is what to put there for a
 * URL that is not from whoever is asking.
 *
 * A `?proxy=` in a URL, which means something to the rest of jlib::net, means
 * nothing here.
 *
 * ## What it does not do
 *
 * No scripts, so a page that is made by one comes back with nothing in it:
 * page::scripts says that is what has happened. No cookies, unless it is given
 * somewhere to keep them: options::jar. No cache.
 */
namespace web {

/** There was no page: no such host, no answer, nothing that can be read. */
class error : public std::exception {
public:
    error(const std::string& msg = "") { m_msg = "web error: " + msg; }
    virtual ~error() {}
    virtual const char* what() const noexcept { return m_msg.c_str(); }
protected:
    std::string m_msg;
};

struct options {
    /**
     * Seconds for a connection, and for each read. A server that goes on
     * sending is not hurried, however slowly it does.
     */
    double timeout = 20;

    /** The most of a page to read, and of a page's stylesheets together. */
    std::size_t most = 16 << 20;

    unsigned int redirects = 10;

    /** Whether to have nothing to do with http, a redirect to it included. */
    bool https_only = false;

    /** Which addresses may be connected to. Any, if there is nothing here. */
    sys::address_check allow = sys::address_check();

    /**
     * Which are outside, and so may not lead to one that is not. For a network
     * that has public addresses on the inside of it.
     */
    sys::address_check outside = [](const sys::address& a) { return a.is_public(); };

    /** Whether to fetch stylesheets, which is most of the requests. */
    bool styles = true;

    std::string user_agent = http::default_user_agent();

    /** "en, de;q=0.5", if a page is to be had in more than one language. */
    std::string languages;

    /**
     * Where to keep cookies, and to have them from. None are kept if there is
     * nothing here, and none are sent. A page's stylesheets never have any.
     */
    std::shared_ptr<cookies> jar;

    /**
     * The page whose link or form this is, for the sake of cookies that are not
     * for requests from another site, and for a site to be told where a form it
     * is sent was. Empty if somebody typed it.
     */
    std::string from;

    /** What the page will be shown on. */
    util::css::medium medium = util::css::medium();

    /** Only the main part: util::page::options::main. */
    bool main = false;
};

struct page {
    std::string url;            ///< where it was in the end
    int status = 0;             ///< what HTTP said; 0 for a page not from there
    std::string type;           ///< "text/html"

    util::page::content content;

    /**
     * Why this is not the page that was asked for, or empty if it is.
     *
     * A site that would rather have a browser answers with a page about that,
     * and as often as not says 200. Whoever reads it as the page is misled, a
     * model above all. So: a status that is a refusal, or a page that says it is
     * a bot check, which is told by what the common ones say.
     */
    std::string refused;

    /** There is next to nothing in it, and it has scripts that would add to it. */
    bool scripts = false;
};

/**
 * Fetch a page and read it.
 *
 * An answer that is an error, 404 say, is still a page, and usually says
 * something: see page::status.
 *
 * @throws error if there is nothing to be read
 */
page read(const std::string& url, const options& o = options());

/**
 * Send a form to a page, with POST, and read what comes back: see
 * util::page::submit().
 *
 * Once, and to where it was meant for. A redirect after it is followed with a
 * GET, as a browser does; but for one that says to send it all again, which is
 * done for the same site and for no other. And if the connection fails there is
 * no telling whether it arrived, so it is not sent a second time.
 *
 * @param body application/x-www-form-urlencoded
 */
page send(const std::string& url, const std::string& body, const options& o = options());

/**
 * Read a page that is here already, a file.
 *
 * Where it leads is not held to anything but `options::allow`, because nothing
 * was connected to that would say where the page is from.
 *
 * @param type  its Content-Type, or empty to go by what is in it
 * @param where its URL, for its links, and for its stylesheets if it is one
 *              that can be fetched from
 */
page read(const std::string& bytes, const std::string& type, const std::string& where,
          const options& o = options());

}
}
}

#endif // JLIB_NET_WEB_HH
