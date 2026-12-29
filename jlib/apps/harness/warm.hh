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

#ifndef JLIB_APPS_HARNESS_WARM_HH
#define JLIB_APPS_HARNESS_WARM_HH

/**
 * @file warm.hh
 *
 * Keeping what a server has in its cache for longer than it keeps it (#548).
 *
 * Anthropic's keeps it for five minutes from when it was last read. A build takes
 * longer than that, and so does somebody who is asked whether a file may be
 * written and has gone for coffee. To read it again costs a twentieth of what it
 * costs to send, and to write it again a quarter more than that.
 *
 * So the same request is made once more before the five minutes are over, with
 * nothing to be answered: `max_tokens` of 0, which is what they have it for.
 */

#include <jlib/sys/cutoff.hh>
#include <jlib/util/http.hh>

#include <chrono>
#include <condition_variable>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <thread>

namespace jlib {
namespace apps {
namespace warm {

/** The one on the wall. **A laptop that sleeps stops the other**, and by that one
 *  an hour of sleep would be no time at all, and what is long gone still there. */
typedef std::chrono::system_clock clock;

/** How long it is kept, from the start of the request that last read it. */
const std::chrono::seconds KEPT(300);

struct plan {
    std::string url;
    util::http::fields send;

    /** The request, asking for no answer. */
    std::string body;

    /** When the one before it was begun, which had the server keep it. */
    clock::time_point last;

    std::chrono::milliseconds every{270 * 1000};

    /** How many times, and then it is let go. */
    unsigned int most = 0;

    /** Whether some of it is new to the server the first time. */
    bool adds = false;

    double timeout = 60;
};

/** What one of them came to. */
struct came {
    unsigned long long fresh = 0, written = 0, read = 0;

    /** Why it did not, or empty; then it was the last. */
    std::string failed;
};

/**
 * How often it can be read for what it costs to write once: past that it is
 * cheaper to let it go, and have it written again when somebody does come back.
 *
 * @param keep what it costs to write, and `kept` to read; 0 is not known
 */
unsigned int worth(double keep, double kept);

/**
 * Keeps one beginning, for as long as this is there.
 *
 * **It ends by itself** after `most`; when one fails; when the time has been let
 * pass, the machine having slept; and when one wrote more than it read. That last
 * one means that it is not kept at all, whatever the reason, and each further one
 * would pay for all of it again.
 */
class keeper {
public:
    /** @param told what each came to, on a thread of its own */
    keeper(const plan& p, std::function<void(const came&)> told);

    /** Ends it at once, in the middle of a request as well. */
    ~keeper();

    keeper(const keeper&) = delete;
    keeper& operator=(const keeper&) = delete;

    /** When it was last read, as far as is known. */
    clock::time_point last() const;

private:
    void run();

    plan m_plan;
    std::function<void(const came&)> m_told;
    std::shared_ptr<sys::cutoff> m_cut = std::make_shared<sys::cutoff>();

    mutable std::mutex m_lock;
    std::condition_variable m_wake;
    bool m_over = false;

    std::thread m_thread;   ///< last, so that all else is there when it begins
};

}
}
}

#endif // JLIB_APPS_HARNESS_WARM_HH
