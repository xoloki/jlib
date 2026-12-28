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

#include <jlib/net/net.hh>
#include <jlib/net/address.hh>

#include <jlib/sys/sys.hh>
#include <jlib/sys/socketstream.hh>
#include <jlib/sys/sslstream.hh>

#include <jlib/util/util.hh>

#include <sstream>
#include <algorithm>

#include <cctype>

#include <arpa/inet.h>


#ifdef HAVE_CONFIG_H
#include <config.h>
#endif


namespace jlib {
    namespace net {

        std::string dot_unstuff(std::string data) {
            std::string::size_type p = 0;

            while(p < data.size()) {
                if(data[p] == '.') {
                    data.erase(p, 1);
                }

                const std::string::size_type nl = data.find("\r\n", p);
                if(nl == data.npos) break;

                p = nl + 2;
            }

            return data;
        }

        bool same_address(const std::string& p_addr1, const std::string& p_addr2) {
            // An address that could not be read is not the same as anything,
            // and that includes another address that could not be read.
            //
            // This used to extract both sides, uppercase them, and compare.
            // extract_address returned "" for anything with no @ in it, so
            // both sides came back empty and equal: same_address("Joe Yandle",
            // "Bob Smith") was true, and so was same_address("", "garbage").
            // A function whose whole job is "is this the same person" answered
            // yes for two different people whenever it failed to read either
            // of them, silently, which in a mail client is a misfiled message
            // or a reply sent to the wrong recipient.
            try {
                const std::string a = mailbox::parse(p_addr1, lenient()).addr().str();
                const std::string b = mailbox::parse(p_addr2, lenient()).addr().str();

                // Case folding across the whole address, local part included.
                // RFC 5321 2.4 reserves the local part's case for the
                // receiving host, but that binds relays; jlib is a user agent,
                // every major provider folds, and a client that thought
                // Joe@x.com and joe@x.com were two people would be wrong about
                // every one of them.
                return util::iequals(a, b);
            }
            catch(address::exception&) {
                return false;
            }
        }

        std::string extract_address(const std::string& p_addr) {
            // The convenient spelling of
            // mailbox::parse(s, lenient()).addr().str(), which is what most
            // callers want and all this ever tried to be.
            //
            // It throws now.  Returning "" to mean "I could not read that" is
            // what let same_address decide two strangers were the same person,
            // and a silent empty string in a To: header is a message that goes
            // nowhere with no indication of why.
            return mailbox::parse(p_addr, lenient()).addr().str();
        }

        long get_ip_val(const std::string& addr) {
            return inet_addr(addr.c_str());
        }

        bool is_reserved(const std::string& ip) {
            long twf_ip   = htonl(0x0a000000);
            long twf_mask = htonl(0xff000000);
            long twy_ip   = htonl(0xac100000);
            long twy_mask = htonl(0xfff00000);
            long sxt_ip   = htonl(0xc0a80000);
            long sxt_mask = htonl(0xffff0000);
            
            long loop_ip   = htonl(0x7f000000);
            long loop_mask = htonl(0xff000000);

            long pass_ip = get_ip_val(ip);
            
            return ((pass_ip & twf_mask) == (twf_ip & twf_mask) ||
                    (pass_ip & twy_mask) == (twy_ip & twy_mask) ||
                    (pass_ip & loop_mask) == (loop_ip & loop_mask) ||
                    (pass_ip & sxt_mask) == (sxt_ip & sxt_mask) );
        }




        bool proxy_of(const util::URL& url, std::string& host, unsigned int& port) {
            const std::string p = url["proxy"];

            if(p.empty()) return false;

            // Rightmost colon, not the first: an IPv6 literal proxy is written
            // [::1]:3128 and tokenize on ":" would hand back "[" as the host.
            const std::string::size_type colon = p.rfind(':');

            if(colon == std::string::npos || colon == 0 || colon + 1 == p.length()) {
                throw exception("the proxy parameter \"" + p + "\" is not "
                                "host:port");
            }

            const std::string h = p.substr(0, colon);
            const std::string s = p.substr(colon + 1);

            for(char c : s) {
                if(c < '0' || c > '9')
                    throw exception("the proxy parameter \"" + p + "\" has a "
                                    "port that is not a number");
            }

            const unsigned long n = std::stoul(s);

            if(n == 0 || n > 65535)
                throw exception("the proxy parameter \"" + p + "\" has a port "
                                "outside 1-65535");

            // The brackets delimit an IPv6 literal; they are not part of the
            // address and getaddrinfo does not want them.
            host = (h.length() > 2 && h.front() == '[' && h.back() == ']')
                   ? h.substr(1, h.length() - 2) : h;
            port = static_cast<unsigned int>(n);

            return true;
        }


    }
}

