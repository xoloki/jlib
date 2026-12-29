/* -*- mode: C++ c-basic-offset: 4  -*-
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

#ifndef JLIB_AI_ANTHROPIC_HH
#define JLIB_AI_ANTHROPIC_HH

/**
 * @file anthropic.hh
 *
 * Anthropic's own protocol, the client's half: `POST /v1/messages` (#548).
 *
 * ## Why, when they answer openai.hh's as well
 *
 * **For the cache.** A prompt that uses tools sends the whole conversation again
 * in every round. Read from a cache it costs a twentieth, and the
 * OpenAI-compatible endpoint has none.
 *
 * ## What it shares with openai.hh
 *
 * All that a caller sees: turns go in as ai::message and a reply comes back as
 * openai::answer, so that a loop need not know which of the two it speaks. The
 * stream is unframed by openai::event_reader, being the same underneath.
 *
 * ## The one thing that is new
 *
 * **What a model thought has to go back as it came**, for as long as the tools
 * that it asked for are being run. It comes encrypted, and is tied to all that was
 * sent before it: change a word of that and the next request is refused. So a
 * reply is kept as the server gave it, in message::blocks, and is written back
 * from there. See request::messages for what that asks of a caller.
 *
 * Read from their documentation on 2026-12-28.
 */

#include <jlib/ai/openai.hh>
#include <jlib/util/json.hh>

#include <cstddef>
#include <string>
#include <vector>

namespace jlib {
namespace ai {
namespace anthropic {

/** What a request says it was written for, in `anthropic-version`. */
extern const char* const VERSION;

/** A body to POST. */
struct request {
    std::string model;

    /**
     * The turns, as openai::request has them: "system", "user", "assistant" and
     * "tool", one of the last for each call.
     *
     * **Where one has `blocks`, nothing before it may have changed since it
     * came**: no turn, and neither the system one nor `tools`. Who changes
     * something takes them out of every turn first. Then there is nothing to
     * refuse, and a model that has lost its thoughts and not its words.
     */
    std::vector<message> messages;

    /** The tools, as openai::request::tools has them. */
    std::string tools;

    /** The most that it may write, what it thinks with it. The protocol has to
     *  have a number. **With 0 it writes nothing**, and what is marked is kept, or
     *  kept for longer; not for a stream. */
    unsigned int max_tokens = 32000;

    bool stream = false;

    /**
     * Whether what is sent is to be kept for the next request, for five
     * minutes. What it costs to write is a quarter more than to send, and to
     * read a twentieth, or a tenth for some models.
     *
     * It is looked for from the end of a request that was kept, so there are up
     * to four: the system turn, the last turn, and those in `marks`.
     */
    bool cache = true;

    /** Turns in `messages` whose end is one that the *next* prompt may have in
     *  common with this one. The last two count. */
    std::vector<std::size_t> marks;

    /** Whether the last turn is one that a next request has as well. */
    bool ends_same = true;

    /** How much of the system turn is the same in the next request, if that is
     *  not all of it: so many bytes from its start. */
    std::size_t lasting = 0;

    std::string str() const;
};

/**
 * A reply, as it comes.
 *
 * Each event goes in as openai::event_reader gives it. **One that is not known
 * is nothing to it**, which their documentation asks for: there will be more.
 */
class reader {
public:
    /**
     * @return what it adds to the text, for somebody who is watching
     * @throws util::json::exception if it is not an object
     */
    std::string take(const std::string& event);

    /** Whether the reply has ended, and was not merely cut off. */
    bool done() const { return m_done; }

    /**
     * What it came to, with `blocks`.
     *
     * A call that was cut off in the middle is not in it, `why` being
     * finish::length then: half of a command is another command.
     *
     * @throws std::runtime_error if the server said in the middle that it could
     *         not go on, if the stream ended before the reply had, or if the
     *         model would not answer, which is a reply like any other to the
     *         protocol
     */
    openai::answer answer() const;

private:
    struct block {
        std::string type;
        std::string text;           ///< or what it thought
        std::string signature;
        std::string id, name;
        std::string input;          ///< JSON, in pieces until it has ended
        std::string whole;          ///< one that is not known, as it came
        bool ended = false;
    };

    block& at(std::size_t index);
    void begin(const util::json::object::ptr& from, block& into);
    void count(const util::json::object::ptr& usage);

    friend openai::answer parse(const std::string& body);

    std::vector<block> m_blocks;
    std::string m_id, m_model, m_stop, m_declined, m_failed;

    unsigned int m_fresh = 0, m_written = 0, m_read = 0, m_out = 0;
    bool m_done = false;
};

/** A whole reply, to a request that did not ask for a stream. Throws as
 *  reader::answer() does. */
openai::answer parse(const std::string& body);

}
}
}

#endif // JLIB_AI_ANTHROPIC_HH
