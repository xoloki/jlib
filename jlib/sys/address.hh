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

#ifndef JLIB_SYS_ADDRESS_HH
#define JLIB_SYS_ADDRESS_HH

#include <arpa/inet.h>
#include <netdb.h>
#include <netinet/in.h>
#include <sys/socket.h>

#include <cstring>
#include <functional>
#include <initializer_list>
#include <string>

namespace jlib {
namespace sys {

/** An IP address: what a name turned out to be. */
class address {
public:
    explicit address(const struct sockaddr* sa) {
        if(sa->sa_family == AF_INET) {
            m_v4 = true;
            std::memcpy(m_bytes, &reinterpret_cast<const struct sockaddr_in*>(sa)->sin_addr, 4);
        }
        else if(sa->sa_family == AF_INET6) {
            std::memcpy(m_bytes, &reinterpret_cast<const struct sockaddr_in6*>(sa)->sin6_addr, 16);
        }
    }

    /** From how it is written. One that is not an address is `::`. */
    explicit address(const std::string& s) {
        m_v4 = ::inet_pton(AF_INET, s.c_str(), m_bytes) == 1;

        if(!m_v4 && ::inet_pton(AF_INET6, s.c_str(), m_bytes) != 1)
            std::memset(m_bytes, 0, sizeof m_bytes);
    }

    std::string text() const {
        char s[INET6_ADDRSTRLEN];

        return ::inet_ntop(m_v4 ? AF_INET : AF_INET6, m_bytes, s, sizeof s) ? s : "";
    }

    /**
     * Whether it is somewhere on the internet, and not on this machine, on
     * this network, or nowhere.
     *
     * By the IANA registries of special-purpose addresses, RFC 6890, and for
     * IPv6 by what is in use rather than by what is not: everything given out
     * so far is in 2000::/3. An IPv6 address with an IPv4 one inside it goes
     * by that, or `::ffff:127.0.0.1` would be a way to say 127.0.0.1.
     */
    bool is_public() const {
        if(m_v4) return public_v4(m_bytes);

        static const unsigned char MAPPED[12] = { 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0xff, 0xff };
        static const unsigned char NAT64[12] = { 0, 0x64, 0xff, 0x9b };
        static const unsigned char TO4[2] = { 0x20, 0x02 };

        if(std::memcmp(m_bytes, MAPPED, 12) == 0 || std::memcmp(m_bytes, NAT64, 12) == 0)
            return public_v4(m_bytes + 12);

        if(std::memcmp(m_bytes, TO4, 2) == 0) return public_v4(m_bytes + 2);

        return in({ 0x20 }, 3) &&
            !in({ 0x20, 0x01, 0x00 }, 23) &&            // protocols, Teredo among them
            !in({ 0x20, 0x01, 0x0d, 0xb8 }, 32) &&      // for examples
            !in({ 0x3f, 0xff, 0x00 }, 20);              // for more of them
    }

private:
    static bool within(const unsigned char* a, const unsigned char* net, int bits) {
        for(int i = 0; bits > 0; i++, bits -= 8) {
            const unsigned char mask = bits >= 8 ? 0xff : (unsigned char)(0xff << (8 - bits));

            if((a[i] ^ net[i]) & mask) return false;
        }

        return true;
    }

    bool in(std::initializer_list<unsigned char> net, int bits) const {
        return within(m_bytes, net.begin(), bits);
    }

    static bool public_v4(const unsigned char* a) {
        static const struct { unsigned char net[4]; int bits; } NOT[] = {
            { { 0, 0, 0, 0 }, 8 },          // this network
            { { 10, 0, 0, 0 }, 8 },         // private
            { { 100, 64, 0, 0 }, 10 },      // behind a carrier's translator
            { { 127, 0, 0, 0 }, 8 },        // loopback
            { { 169, 254, 0, 0 }, 16 },     // link-local, and a cloud's metadata
            { { 172, 16, 0, 0 }, 12 },      // private
            { { 192, 0, 0, 0 }, 24 },       // protocols
            { { 192, 0, 2, 0 }, 24 },       // for examples
            { { 192, 88, 99, 0 }, 24 },     // 6to4 relays, retired
            { { 192, 168, 0, 0 }, 16 },     // private
            { { 198, 18, 0, 0 }, 15 },      // for measuring
            { { 198, 51, 100, 0 }, 24 },    // for examples
            { { 203, 0, 113, 0 }, 24 },     // for examples
            { { 224, 0, 0, 0 }, 4 },        // multicast
            { { 240, 0, 0, 0 }, 4 }         // reserved, and broadcast
        };

        for(const auto& n : NOT) if(within(a, n.net, n.bits)) return false;

        return true;
    }

    unsigned char m_bytes[16] = {};
    bool m_v4 = false;
};

/**
 * Whether an address may be connected to.
 *
 * Asked of what a name resolved to, about to be connected to, by whatever is
 * about to do it. Resolving a name to look at it and then connecting to the
 * name is not a check: it is resolved again, and whoever answers for it may
 * say something else the second time.
 */
typedef std::function<bool(const address&)> address_check;

}
}

#endif // JLIB_SYS_ADDRESS_HH
