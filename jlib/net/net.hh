/* -*- mode: C++ c-basic-offset: 4 -*-
 *
 * Copyright (c) 1999 Joey Yandle <xoloki@gmail.com>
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
 *
 */

#ifndef JLIB_NET_HH
#define JLIB_NET_HH

#include <string>
#include <iostream>
#include <map>
#include <list>
#include <vector>
#include <exception>

#include <jlib/util/URL.hh>
#include <jlib/util/Headers.hh>
#include <jlib/net/Email.hh>

#include <jlib/sys/socketstream.hh>

namespace jlib {
    /**
     * Namespace jlib::net
     *
     */
	namespace net {
        class exception : public std::exception {
        public:
            exception(const std::string& msg = "") {
                m_msg = (msg != "" ? ("jlib::net::exception: "+msg) : "jlib::net::exception");
            }
            virtual ~exception() {}
            virtual const char* what() const noexcept { return m_msg.c_str(); }
        protected:
            std::string m_msg;
        };
        
        
        /**
         * Undo what is done to a body that ends in a "." on a line by itself:
         * RFC 1939 3 and RFC 5321 4.5.2 have a line that begins with one begin
         * with two. on_the_wire() does it, in smtp.hh.
         *
         * The terminating "." is not part of the body and is not expected
         * here; Pop3::read_body() takes it off.
         *
         * By value deliberately: data is modified and returned.
         */
        std::string dot_unstuff(std::string data);

        /**
         * Are these two the same person?
         *
         * Both sides are parsed and compared without regard to case.  Anything
         * that cannot be read is not the same as anything -- see the note in
         * net.cc for what that used to answer instead.
         */
        bool same_address(const std::string& p_addr1, const std::string& p_addr2);

        /**
         * The address out of "Joe Yandle <joe@x.com> (at home)".
         *
         * mailbox::parse(s, lenient()).addr().str(), and kept because that is
         * a mouthful for the commonest thing a caller wants.  Throws
         * address::exception on anything it cannot read; it does not return
         * an empty string.
         *
         * extract_addresses() and split_addresses() are gone.  jlib::net's
         * mailbox::parse_list does both, and does them against the RFC's
         * grammar: addr().str() for the values, source() for the text each one
         * was written as.  See jlib/net/address.hh.
         */
        std::string extract_address(const std::string& p_addr);

        bool is_reserved(const std::string& ip);

        /**
         * The host and port of a URL's "?proxy=" parameter.
         *
         * @return false when there is no proxy parameter, leaving host and
         *         port untouched
         * @throw exception when there is one and it cannot be read.  Silently
         *        connecting direct is the one behaviour that must not happen:
         *        a caller has asked to go through a proxy, possibly because it
         *        is the only route out, and telling them nothing is worse than
         *        failing.
         *
         * One function because there were nearly two.  Imap4::connect had
         *
         *     std::vector<std::string> pvec = util::tokenize(m_url["proxy"], ":");
         *     phost = pvec[0];
         *     pport = util::int_value(pvec[1]);
         *
         * which indexes pvec[1] with no size check, so "?proxy=host" with no
         * port read off the end of the vector.  Pop3::connect did not read the
         * parameter at all -- it was accepted by the URL parser, stored, and
         * ignored, so pop3s://host/?proxy=p:3128 connected direct.
         */
        bool proxy_of(const jlib::util::URL& url, std::string& host, unsigned int& port);

    }
}

#endif //JLIB_NET_HH
