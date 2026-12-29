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

#include <jlib/apps/harness/warm.hh>

#include <jlib/ai/anthropic.hh>
#include <jlib/net/http.hh>
#include <jlib/util/URL.hh>

#include <algorithm>

namespace jlib {
namespace apps {
namespace warm {

unsigned int worth(double keep, double kept) {
    // Of the dearer kind to read, where it is not known which.
    if(!(keep > 0) || !(kept > 0)) return 12;

    return unsigned(std::clamp(keep / kept, 1.0, 100.0));
}

keeper::keeper(const plan& p, std::function<void(const came&)> told)
    : m_plan(p), m_told(std::move(told)), m_thread([this] { run(); }) {}

keeper::~keeper() {
    {
        std::lock_guard<std::mutex> hold(m_lock);

        m_over = true;
    }

    m_wake.notify_all();
    m_cut->cut();
    m_thread.join();
}

clock::time_point keeper::last() const {
    std::lock_guard<std::mutex> hold(m_lock);

    return m_plan.last;
}

void keeper::run() {
    for(unsigned int n = 0; n < m_plan.most; n++) {
        const clock::time_point due = last() + m_plan.every;

        {
            std::unique_lock<std::mutex> hold(m_lock);

            if(m_wake.wait_until(hold, due, [this] { return m_over; })) return;
        }

        const clock::time_point begun = clock::now();

        // It is gone, and to ask for it now would be to pay for all of it.
        if(begun - last() >= KEPT) return;

        came c;

        try {
            net::http::options o;

            o.timeout = m_plan.timeout;
            o.cut = m_cut;

            const util::http::Response r = net::http::request("POST", util::URL(m_plan.url), m_plan.send, m_plan.body, o);

            if(!r.ok()) {
                ai::openai::failure f;

                c.failed = ai::openai::failure::parse(r.body(), f) && !f.message.empty() ? f.message : r.reason();
            }
            else {
                const ai::openai::answer a = ai::anthropic::parse(r.body());

                c.read = a.cache_read;
                c.written = a.cache_written;
                c.fresh = a.prompt_tokens - a.cache_read - a.cache_written;
            }
        }
        catch(std::exception& e) { c.failed = e.what(); }

        // Somebody wants the next thing, and not to hear of this.
        if(m_cut->is_cut()) return;

        m_told(c);

        if(!c.failed.empty() || (c.written > c.read && !(m_plan.adds && !n))) return;

        std::lock_guard<std::mutex> hold(m_lock);

        m_plan.last = begun;
    }
}

}
}
}
