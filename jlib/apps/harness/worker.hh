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
 *
 */

#ifndef JLIB_APPS_HARNESS_WORKER_HH
#define JLIB_APPS_HARNESS_WORKER_HH

/**
 * The thread that does the work: a request as it was when it was sent, the
 * whole of jcode run on it, and the one question it has to be answered.
 */

#include <jlib/apps/harness/jcode.hh>
#include <jlib/apps/harness/model.hh>
#include <jlib/apps/harness/settings.hh>

#include <jlib/sys/cutoff.hh>
#include <jlib/sys/relay.hh>

#include <condition_variable>
#include <mutex>
#include <string>
#include <vector>

namespace jlib {
namespace apps {
namespace juanaco {

/**
 * The one exchange that runs backwards: the worker asks, blocks, and is
 * answered by a keystroke only the UI thread can collect.
 *
 * ## Why not a second relay
 *
 * `sys::relay` carries items one way with a stop flag the other, and its own
 * header says so -- "nothing else" crosses. A relay pointing the other way
 * would work, but it would be a descriptor and a queue to carry a single
 * value that is only ever outstanding once, because the worker is blocked
 * until it arrives. A mutex, a condition variable and one slot say exactly
 * that and nothing more.
 *
 * ## The three ways this could hang a program, and what stops each
 *
 * **Escape at the dialog.** Not "no" to this file but an abandonment of the
 * rest -- so it is `abandon()`, which answers `stop` to this question and to
 * every later one without waiting, rather than an answer the worker then has
 * to be asked again for.
 *
 * **The window resizing mid-dialog.** Nothing to do with this class: the
 * question lives in `state`, and draw() repaints from state. See
 * state::question.
 *
 * **The program leaving while the worker is blocked.** The relay joins in its
 * destructor, so a worker waiting for ever on an answer nobody will give is a
 * hang on exit -- and the exit path's two-second grace would expire and
 * `_Exit` past it, which is the wrong way to leave a worker that is merely
 * waiting for a reply it can be given. So the exit path abandons first: the
 * worker wakes, writes nothing more, and finishes inside the grace, and is
 * joined properly.
 *
 * **What it relies on.** Exactly one question is ever outstanding, because
 * the worker is blocked on it; so one slot is enough and `wait()` consumes
 * it, which is what stops an answer to one question being read as the answer
 * to the next.
 */
class confirmer {
public:
    /** Worker side: block until the question just posted is answered. */
    jcode::consent wait() {
        std::unique_lock<std::mutex> lock(m_mutex);

        m_cv.wait(lock, [this] { return m_answered || m_abandoned; });

        if(m_abandoned) return jcode::consent::stop;

        m_answered = false;

        return m_answer;
    }

    /** UI side: the answer to the question that is on screen. */
    void answer(jcode::consent c) {
        {
            std::lock_guard<std::mutex> guard(m_mutex);

            m_answer = c;
            m_answered = true;
        }

        m_cv.notify_one();
    }

    /** UI side: stop, to this question and to every one after it. */
    void abandon() {
        {
            std::lock_guard<std::mutex> guard(m_mutex);

            m_abandoned = true;
        }

        m_cv.notify_one();
    }

    /** Whether abandon() was called, for the worker's last word. */
    bool abandoned() {
        std::lock_guard<std::mutex> guard(m_mutex);

        return m_abandoned;
    }

private:
    std::mutex m_mutex;
    std::condition_variable m_cv;

    jcode::consent m_answer = jcode::consent::no;

    bool m_answered = false;
    bool m_abandoned = false;
};

/**
 * Everything the worker reads, **copied rather than referred to**.
 *
 * That copy is the whole of the thread discipline here. The UI thread owns
 * `state` and goes on editing it -- typing `/mode whole` while a request is
 * in flight is an ordinary thing to do -- so a worker holding a reference
 * would be reading a field as it changed. Fixing the job at the moment the
 * request is sent is also what a user means by having set the mode first.
 */
struct job {
    std::string url;
    std::string model;
    std::string root;
    std::string build;      ///< empty when /mode build is off, or none given
    sandbox::settings box;  ///< where it runs (#520)
    fetch::when fetch = fetch::when::on;    ///< whether it may read pages (#518)
    std::vector<lend::loan> loans;          ///< what programs are lent (#580)
    bool commands = true;   ///< whether the model may run commands (#543)
    bool bypass = false;    ///< no sandbox and no questions (#635); see state::bypass
    std::shared_ptr<undo::history> undo;   ///< to take a snapshot in (#577)
    std::shared_ptr<outbox> queued;        ///< what is sent while it runs (#679)
    bool resumed = false;   ///< whether the session was opened again (#573)

    std::string instructions;       ///< see options::instructions
    bool instructions_named = false;

    std::string key;                ///< see options::key; empty for none
    header_fields headers;          ///< see options::headers

    std::size_t context = 8192;
    unsigned int tokens = 0;
    double timeout = 600;

    /** Ends the request wherever it has got to (#556), from the thread that has
     *  the keyboard. */
    std::shared_ptr<sys::cutoff> cut;

    double density = 1;             ///< see state::density
    bool skills = false;            ///< see options::skills
    std::vector<std::string> skill_dirs;   ///< the user's, see skill_dirs()
    bool compact = false;           ///< a note is wanted of it all, and nothing else (#600)

    bool native = false;            ///< see juanaco::native() (#548)
    bool cache = true;              ///< see options::cache
    unsigned int warm_every = 270;  ///< see options::warm_every

    unsigned int rounds = 0;        ///< 0 for no limit; see state::rounds
    unsigned int attempts = 3;

    bool priced = false;            ///< whether `costs` is known
    price costs;

    rules::gate gate;               ///< what the model may do; see gate_of()
    rules::memory memory;           ///< and what has been agreed to so far
    bool stream = true;

    jcode::format shape = jcode::format::whole;

    std::string request;
    std::vector<std::string> names;

    /** The conversation so far, as of the moment this was sent (#461). */
    std::vector<std::vector<ai::message> > earlier;
};

/** The rules `o` comes to (#519): the ones that are always there, the ones
 *  that were written, and what `yes` and the build's name mean to them. */
rules::gate gate_of(const options& o);

job compose(const options& o, const state& s, const std::string& request);

bool read_file(const std::string& root, const std::string& name,
               jcode::source& into);

/**
 * The project's instructions (#492), into `into`; false only when a file was
 * named and cannot be read.
 *
 * **`AGENTS.md`, then `CLAUDE.md`**, when none is named: the first is the
 * name several harnesses have converged on, and the second is what this
 * repository has, so juanaco pointed at jlib finds its rules without a copy.
 * Neither being there is not an error, and leaves `into` empty. **The root
 * only**, not every directory above it: walking up and merging is a policy
 * about monorepos, and nothing here needs it yet.
 */
bool find_instructions(const std::string& root, bool named,
                       const std::string& name, jcode::source& into);

/** The first `most` lines of something, for output that has no business
 *  filling a transcript. */
std::vector<std::string> first_lines(const std::string& text, std::size_t most);

/**
 * The whole of jcode, on a thread of its own.
 *
 * ## Why a thread rather than the reactor
 *
 * `net::http` is deliberately synchronous, and CLAUDE.md is explicit that
 * jlib's async machinery exists for things that are *not* a single connection
 * in their own thread. This is a single connection in its own thread. So is
 * the build, and so is the write.
 *
 * `sys::relay` is the established shape for exactly that -- jicuna uses it
 * for the same purpose -- and what it gives that a bare `std::thread` does
 * not is a **descriptor**: output arrives with a byte down a pipe, so the
 * curses loop can drain it between keystrokes without a condition variable
 * or a lock it has to remember to take.
 *
 * ## What crosses the boundary, and the one thing that runs the other way
 *
 * Items one way, a stop flag the other. What was sent meanwhile is taken from an
 * `outbox` between two rounds, with nobody waiting (#679). **The confirm is the
 * exception**:
 * asking before a write means the worker blocking on a keystroke the UI
 * thread owns, which is the one direction `relay` has no answer for. That is
 * `confirmer`, a single slot rather than a second relay, and its own header
 * says why and what it does about the three ways a blocked worker can hang a
 * program.
 *
 * `stop()` is also weaker than it looks. `wanted()` is read between items,
 * and a worker sitting in a ten-minute HTTP read is not between items. The
 * exchange checks it before each round, which bounds cancellation at a round
 * boundary rather than at a packet -- see the end of juanaco.cc for what that
 * costs on the way out.
 */
void work(sys::relay<event>& r, const job& j, confirmer& confirm);

void list_models(sys::relay<event>& r, const listing_request& ask, double timeout);

}
}
}

#endif // JLIB_APPS_HARNESS_WORKER_HH
