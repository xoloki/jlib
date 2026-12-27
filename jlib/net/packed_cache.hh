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

#ifndef JLIB_NET_PACKED_CACHE_HH
#define JLIB_NET_PACKED_CACHE_HH

#include <array>
#include <cstddef>
#include <list>
#include <map>
#include <memory>
#include <mutex>
#include <set>
#include <string>

namespace jlib {
namespace net {
namespace http {

/**
 * Compressed bodies, kept so that a file is packed once for each change.
 *
 * Nobody waits.  Asked for one that is being packed, or for a new one while
 * as many as are allowed are being packed, it answers with nothing and the
 * caller sends the plain thing.  So however many ask, and for however many
 * files, packing takes no more than that many threads.
 *
 * Not installed: it is http_server's, and a header only so it can be tested.
 */
class packed_cache {
public:
    /** Whatever changes when the bytes may have. */
    typedef std::array<long long, 7> key;
    typedef std::shared_ptr<const std::string> value;

    /**
     * @param budget  the most to keep, in bytes; the longest unused goes first
     * @param at_once the most packings under way at one time
     */
    packed_cache(std::size_t budget, std::size_t at_once)
        : m_budget(budget), m_at_once(at_once) {}

    /**
     * What is kept for `k`, or else what `pack()` makes of it.
     *
     * @return empty if this is no time to pack, or if `pack` returned empty
     */
    template<class Pack>
    value get(const key& k, Pack&& pack);

private:
    /** What an entry costs beside its bytes, so that empty ones cost. */
    static const std::size_t OVERHEAD = 256;

    struct entry {
        value packed;
        std::list<key>::iterator used;
    };

    void keep(const key& k, const value& v);

    std::mutex m_mutex;
    std::map<key, entry> m_entries;
    /** Most lately used first. */
    std::list<key> m_order;
    std::set<key> m_packing;
    std::size_t m_size = 0;
    std::size_t m_budget;
    std::size_t m_at_once;
};

inline void packed_cache::keep(const key& k, const value& v) {
    const std::size_t cost = v->size() + OVERHEAD;

    if(cost > m_budget) return;

    while(m_size + cost > m_budget) {
        const auto old = m_entries.find(m_order.back());

        m_size -= old->second.packed->size() + OVERHEAD;
        m_entries.erase(old);
        m_order.pop_back();
    }

    m_order.push_front(k);

    // Or the list would name what the map has not got.
    try {
        m_entries[k] = entry{ v, m_order.begin() };
    }
    catch(...) {
        m_order.pop_front();
        throw;
    }

    m_size += cost;
}

template<class Pack>
packed_cache::value packed_cache::get(const key& k, Pack&& pack) {
    {
        std::lock_guard<std::mutex> lock(m_mutex);

        const auto found = m_entries.find(k);

        if(found != m_entries.end()) {
            m_order.splice(m_order.begin(), m_order, found->second.used);

            return found->second.packed;
        }

        if(m_packing.count(k) || m_packing.size() >= m_at_once) return value();

        m_packing.insert(k);
    }

    // Given back however this ends, or a throw would leave one fewer for ever.
    struct turn {
        packed_cache& cache;
        const key& k;

        ~turn() {
            std::lock_guard<std::mutex> lock(cache.m_mutex);

            cache.m_packing.erase(k);
        }
    } mine{ *this, k };

    const value made = pack();

    if(made) {
        std::lock_guard<std::mutex> lock(m_mutex);

        keep(k, made);
    }

    return made;
}

}
}
}

#endif
