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

#ifndef JLIB_AI_OPENAI_HH
#define JLIB_AI_OPENAI_HH

#include <jlib/ai/chat.hh>

#include <cstdint>
#include <string>
#include <vector>

namespace jlib {
namespace ai {

/**
 * OpenAI's chat-completions wire format, as JSON and nothing else.
 *
 * No HTTP here and no model: these turn a request body into a struct and a
 * reply into the bytes that go on the wire.  That is deliberate -- the format
 * is somebody else's and every field is a chance to be subtly wrong, so it is
 * worth testing without a socket or a GGUF in the way.
 *
 * ## What it is for
 *
 * `aider` and the other coding harnesses speak this.  aider in particular is
 * the target because its **`whole` edit format needs no tool calling**: the
 * model answers with a filename and a fenced block of the whole file, which
 * is prose.  That is still the shortest path to a working harness, and it is
 * the one #242 took.
 *
 * `tools` and `tool_calls` are here as of #311, because the models already
 * speak them: Qwen 2.5's own chat template renders a tool list and asks for
 * `<tool_call>` blocks back, and jlib was discarding a protocol both ends
 * already knew.
 *
 * ## What is deliberately not modelled
 *
 * `logprobs`, `n` above one, images, and the `response_format` schemas.  A
 * request carrying them is not refused -- they are ignored -- because a
 * harness that sends `"n": 1` alongside things this does not read should still
 * work, and because refusing an unknown field is how a server becomes brittle
 * against a client that gained one.
 *
 * The cost of ignoring rather than refusing: a caller asking for `"n": 3` is
 * silently given one choice.  **`tool_choice` is carried but not obeyed** for
 * the same reason it was the exception before: silence there looks like a
 * model that would not call, so a server should read it and refuse what it
 * cannot do rather than answer as if it had complied.
 */
namespace openai {

/**
 * One call, as the protocol spells it on the wire.
 *
 * `arguments` is the raw JSON text of the object rather than a parsed
 * structure, for the same reason `request::tools` is: its shape belongs to
 * whoever wrote the tool. A client that knows the tool parses it; this does
 * not, and cannot.
 *
 * **Streaming delivers this in pieces.** A chunk carries an `index`, and the
 * name arrives once while `arguments` accumulates across chunks -- so a
 * reader has to append rather than assign. See delta, and gather().
 */
struct call {
    std::string id;
    std::string name;
    std::string arguments;

    /**
     * Which call a streamed piece belongs to, or -1 when the chunk did not
     * say -- which is how jserve sends a call, whole (#499).
     */
    int index = -1;
};

/**
 * Put a stream's call pieces back together (#499): each of `pieces`, from one
 * delta, onto `into`, the calls so far.
 *
 * A piece whose `index` matches a call already there is **appended** to it:
 * its `arguments` added on, and its id and name taken if the call had none.
 * Anything else is a new call -- including a whole one with no index, as
 * jserve sends, which is why a jserve reply comes out the same as it did when
 * each chunk's calls were taken whole. A piece with no name that joins
 * nothing is dropped: it is the tail of a call whose head never arrived.
 *
 * Before #499 the readers took each chunk's calls whole and delta::parse
 * dropped any piece without a name, so against a server that streams a call
 * as OpenAI does, the call ran with the arguments of its first piece --
 * usually none.
 */
void gather(std::vector<call>& into, const std::vector<call>& pieces);

/**
 * The calls in a model's own output, by the `<tool_call>` convention.
 *
 * A model does not emit JSON tool calls: it emits **text**, in whatever markup
 * its template asked for. Qwen 2.5's asks for
 *
 *     <tool_call>
 *     {"name": <function-name>, "arguments": <args-json-object>}
 *     </tool_call>
 *
 * and this reads that. It is the convention ChatML-derived templates share,
 * and it is the one jlib's own models use.
 *
 * **It is not universal, and nothing here can make it so.** Llama 3.1 emits a
 * bare JSON object after `<|python_tag|>`; Mistral uses `[TOOL_CALLS]`. Those
 * are per-architecture constants the file does not state -- the same shape of
 * problem as the RoPE layout, which #180 is the worked example of getting
 * wrong. A model whose template asks for something else will produce text this
 * does not recognise, and the calls come back empty rather than mangled.
 *
 * @param text what the model generated
 * @param[out] left the text with the call blocks removed, which is what a
 *        client should be shown as content
 */
std::vector<call> calls_in(const std::string& text, std::string& left);

/**
 * Streamed model text, split into content and calls as it arrives.
 *
 * **The problem this solves is that `<tool_call>` arrives a token at a time.**
 * A server streaming tokens through cannot know whether it is inside a call
 * until it has seen enough of the marker to tell, and the two naive answers
 * are both wrong: send everything and the client receives an opening marker it
 * has to strip, or buffer the whole reply and lose the streaming that jserve
 * is asynchronous for (#218).
 *
 * So it holds back exactly the ambiguous tail -- the longest suffix of what it
 * has that could still be the start of a marker -- and releases everything
 * else immediately. That is the same answer as a partial UTF-8 sequence at a
 * chunk boundary (#249), for the same reason.
 *
 * The cost is bounded and small: at most the length of `<tool_call>` minus one
 * is ever held for want of knowing, and a reply that contains no `<` streams
 * with nothing held at all.
 *
 * Blocks that cannot be read -- unterminated, not JSON, no name -- come back
 * out as **content**, as they do from calls_in(), so nothing the model said is
 * lost by a marker it got wrong.
 */
class call_stream {
public:
    /**
     * Take the next piece of generated text.
     *
     * @return what is now safe to send as content, which may be empty
     */
    std::string feed(const std::string& text);

    /**
     * No more text is coming.
     *
     * @return whatever was being held, as content -- an unterminated block
     *         included, because a reply cut short mid-call is what a client
     *         needs in order to know it was cut short
     */
    std::string flush();

    /** The calls completed so far, and forget them. */
    std::vector<call> take();

    /** Whether any call has been seen, which decides the finish reason. */
    bool saw_a_call() const { return m_saw; }

private:
    std::string m_pending;
    std::vector<call> m_calls;
    bool m_saw = false;
};

/** A parsed POST /v1/chat/completions body. */
struct request {
    std::string model;
    std::vector<message> messages;

    /** Server-sent events rather than one JSON object. */
    bool stream = false;

    /**
     * Ask for one last chunk carrying the token counts.
     *
     * `stream_options: { include_usage: true }`, which is the protocol's own
     * answer to the streaming path having no usage block. Without it a client
     * that streams -- which is every interactive one -- cannot know what a
     * reply cost or how full the context is, and #450's whole point is that
     * the second number is the early warning for a KV cache that pages
     * rather than failing (#437).
     *
     * **Opt-in, and that is load-bearing rather than polite.** The chunk it
     * produces has an *empty* `choices` array, and a client that never asked
     * for one may not survive it -- delta::parse refused exactly that shape
     * until it learned to read this one. So a server sends it only to a
     * client that said it could take it, which is also what OpenAI does.
     *
     * Ignored unless `stream` is set: a whole reply has its usage already.
     */
    bool include_usage = false;

    /**
     * Absent means "whatever the server would have chosen", which is not the
     * same as zero -- zero is greedy and is a thing a caller can ask for.
     */
    bool has_temperature = false;
    float temperature = 0;

    /** 0 is absent; the server decides what a reply may cost. */
    unsigned int max_tokens = 0;

    /** Extra strings that end a reply, beyond the model's own end token. */
    std::vector<std::string> stop;

    /**
     * Whether the caller asked for tools.
     *
     * True for either spelling -- `tools`, and the older `functions` that
     * some clients still send.
     */
    bool wants_tools = false;

    /**
     * The tool definitions, as the caller wrote them: a JSON array, or empty.
     *
     * **Not modelled, on purpose.** A tool's `parameters` is a JSON Schema
     * belonging to whoever wrote the tool, so there is no struct that can
     * hold one without losing something. The text goes to `chat::format`,
     * which renders it through the model's own template.
     *
     * The older `functions` spelling is lifted into the same field, wrapped
     * so it has the shape `tools` has -- a client sending the old name gets
     * the same prompt as one sending the new.
     */
    std::string tools;

    /**
     * `tool_choice`, if the caller sent one: "auto", "none", "required", or a
     * JSON object naming a function.
     *
     * Carried rather than obeyed. A server that ignores it answers a
     * "required" with prose and looks like a model that would not call --
     * which is the failure this whole field exists to let a caller refuse
     * loudly instead of diagnose.
     */
    std::string tool_choice;

    /**
     * @throws util::json::exception if the body is not an object, or
     *         `messages` is missing or not an array of objects
     *
     * Lenient about everything else.  A message's `content` may be a string
     * or an array of parts, because the newer clients send the latter; the
     * text parts are joined and anything else in it is dropped.
     */
    static request parse(const std::string& body);

    /**
     * The body to POST, which is the mirror of parse().
     *
     * Absent rather than defaulted wherever the protocol distinguishes the
     * two: no `temperature` unless one was set, no `max_tokens` at zero, no
     * `stop` when the list is empty.  A server reads an absent field as "you
     * decide" and a present one as an instruction, and sending 0.0 because
     * that is what the struct was initialised to is how a client silently
     * asks for greedy sampling.
     *
     * `stream` is written only when true, for the same reason -- and it is
     * why util::json grew a boolean: json-c stores 1 for an int and no
     * OpenAI-compatible server reads 1 as true.
     *
     * `wants_tools` is **not** written.  It is a flag saying a request asked
     * for tools, not a description of which ones, and this namespace models
     * neither.
     */
    std::string str() const;
};

/** What ends a reply, as the protocol spells it. */
/**
 * Why a reply ended.
 *
 * `tool_calls` is the protocol's own spelling and means the model stopped
 * because it asked for a call rather than because it ran out of things to say
 * -- a client that treats it as `stop` will answer the user with an empty
 * turn.
 */
enum class finish { stop, length, tool_calls };

const char* spell(finish f);

/** One `chat.completion.chunk`'s delta. */
struct delta {
    /** The first chunk of a reply carries the role and no content. */
    bool role = false;

    std::string content;

    /**
     * The call pieces this chunk carries, if any -- **pieces, not calls**.
     *
     * The protocol delivers a call in pieces, each with an `index` saying
     * which call it belongs to, the name once and `arguments` accumulating,
     * so a piece may have no name. jserve sends a whole call in one chunk
     * instead -- by the time a call has been read out of the model's text it
     * is already complete, so there is nothing left to dribble. gather() is
     * how a reader puts either back together (#499).
     */
    std::vector<call> calls;

    /** Set on the last chunk, which carries no content. */
    bool done = false;
    finish why = finish::stop;

    /**
     * Token counts, from the chunk `include_usage` asked for.
     *
     * That chunk has an empty `choices` array and nothing else of use, so a
     * delta read from it is empty apart from these -- `has_usage` is how a
     * caller tells it from a chunk that merely carried no text.
     */
    bool has_usage = false;
    unsigned int prompt_tokens = 0;
    unsigned int completion_tokens = 0;

    /**
     * Read one `chat.completion.chunk`.
     *
     * @throws util::json::exception if it is not an object with a choices
     *         array
     *
     * **An absent `finish_reason` means not finished**, which is how the
     * protocol spells null -- json-c stores a JSON null as no value at all,
     * so the two are indistinguishable from here and both mean the same
     * thing.  A chunk that carries one is the last.
     */
    static delta parse(const std::string& json);
};

/**
 * A whole `chat.completion`, for a request that did not ask to stream.
 *
 * @param created seconds since the epoch, taken by the caller so a test can
 *        be deterministic
 *
 * @throws util::json::exception if `content` stops in the middle of a UTF-8
 *         character.  See chunk() below, which is where that happens -- but a
 *         whole reply ends mid-character too when a generation stops between
 *         two byte-fallback tokens.
 */
std::string completion(const std::string& id, const std::string& model,
                       std::int64_t created, const std::string& content,
                       finish why, unsigned int prompt_tokens,
                       unsigned int completion_tokens,
                       const std::vector<call>& calls = std::vector<call>());

/**
 * One `chat.completion.chunk`, for a request that did.
 *
 * @throws util::json::exception if the delta's content stops in the middle of
 *         a UTF-8 character.
 *
 * **A fragment of a stream still has to be a whole string.**  There is no
 * escape for half a character -- `\uXXXX` needs a codepoint and half of one
 * does not have it -- so the byte goes out raw, and a JSON text that is not
 * valid UTF-8 is not valid JSON.  The client decodes the event as text before
 * parsing it, so the failure surfaces as an exception in *its* code with
 * nothing pointing back here.
 *
 * A real thing that happened rather than a precaution: a byte-fallback
 * vocabulary returns one byte per token, jserve sent one event per token, and
 * three emoji made twelve unparseable events (#249).  Whoever decides chunk
 * boundaries has to hold a character until it is whole -- `util::utf8_stream`
 * is that -- and this refuses so the next caller finds out here rather than
 * from a stranger's traceback.
 */
std::string chunk(const std::string& id, const std::string& model,
                  std::int64_t created, const delta& d);

/**
 * One server-sent event, framed.
 *
 * `data: ` and the two newlines that end an event.  Here rather than in the
 * caller because forgetting the second newline produces a stream that looks
 * right and never delivers.
 */
std::string event(const std::string& json);

/** The event that ends a stream: `data: [DONE]`. */
std::string done();

/**
 * The last chunk of a stream that asked for `include_usage`.
 *
 * A `chat.completion.chunk` with an empty `choices` array and a `usage`
 * object, sent after the chunk that finished and before `[DONE]`.
 */
std::string usage(const std::string& id, const std::string& model,
                  std::int64_t created, unsigned int prompt_tokens,
                  unsigned int completion_tokens);

/**
 * One model a server offers, and the most context it will take.
 *
 * **`context_length` is not in the OpenAI schema**, which lists names and
 * nothing a client could size a request by. It is the GGUF's own key for the
 * number, and jserve already holds it, so it is added rather than invented: a
 * client that does not know the field ignores it, and one that does no longer
 * has to be told on its command line what the server could have said. Other
 * servers spell it `max_model_len` or `max_context_length`; this reads only
 * its own spelling and says so.
 *
 * Zero means the server did not say, which is a different thing from a model
 * with no context, and the writer omits the field rather than writing a 0.
 */
struct listing {
    std::string id;
    unsigned int context = 0;

    /** The most that it writes in one reply, or 0 where that is not said. Only
     *  Anthropic does. */
    unsigned int output = 0;

    /**
     * A `GET /v1/models` body, read.
     *
     * @throws util::json::exception if it is not an object with a `data`
     *         array. Lenient about each entry: one with no `id` is skipped,
     *         because a list a client cannot name a model from is not a list
     *         worth failing over half of.
     */
    static std::vector<listing> parse(const std::string& body);
};

/** A `GET /v1/models` body. */
std::string models(const std::vector<std::string>& names,
                   std::int64_t created);

/** The same, saying how much context each model takes where it is known. */
std::string models(const std::vector<listing>& offered, std::int64_t created);

/** An `id`, which the protocol wants unique per completion. */
std::string new_id();

/**
 * A whole `chat.completion`, read.
 *
 * The mirror of completion() above, and the reply to a request that did not
 * ask to stream.
 */
struct answer {
    std::string id;
    std::string model;
    std::string content;

    /**
     * What the model asked to call, if anything.
     *
     * A reply is one or the other in practice -- content, or calls -- but the
     * protocol permits both and some models emit a sentence before the call,
     * so this does not assume.
     */
    std::vector<call> calls;

    finish why = finish::stop;

    unsigned int prompt_tokens = 0;
    unsigned int completion_tokens = 0;

    /** Of `prompt_tokens`, those that were read from a cache and those that were
     *  written to one (#548). Neither, in this protocol. */
    unsigned int cache_read = 0;
    unsigned int cache_written = 0;

    /** See message::blocks. Empty, in this protocol. */
    std::string blocks;

    /**
     * @throws util::json::exception if the body is not an object, or has no
     *         choices array
     *
     * Lenient about the rest: a reply with no usage block is a reply, and
     * several servers omit it.  `content` may be absent on a choice that was
     * a tool call, and comes back empty rather than throwing.
     */
    static answer parse(const std::string& body);
};

/**
 * What a refusal says, when the status was not 2xx.
 *
 * Separate from answer because it is a different shape, and a caller that
 * treats a 400 body as a completion gets an exception where the useful thing
 * is the message the server wrote.
 */
struct failure {
    std::string message;
    std::string type;

    /**
     * @return whether `body` is an error object, in which case f holds it
     *
     * Does not throw.  A body that is neither a completion nor an error --
     * a proxy's HTML, an empty response -- is not an error *object*, and
     * saying so is more use to a caller than an exception about JSON.
     */
    static bool parse(const std::string& body, failure& f);
};

/**
 * Server-sent events, unframed as they arrive.
 *
 * The mirror of event() above, and incremental because that is what a stream
 * is: a read returns whatever bytes have arrived, which may be half an event,
 * or three of them, and the split falls wherever the network put it.
 *
 * ## What it handles, and why each one is here
 *
 * - **A payload split across reads.** The whole reason this holds state.
 * - **Both line endings.** The SSE grammar allows CRLF, LF and CR; jserve
 *   writes LF and a server behind a proxy may not.
 * - **Comment lines.** A line beginning with `:` is a comment, which is what
 *   a heartbeat is -- and an endpoint that sends one during a long generation
 *   is doing the right thing, so treating it as data would be reading a
 *   keep-alive as a token.
 * - **More than one `data:` line in an event**, joined with a newline, as the
 *   SSE grammar says. Nothing in the OpenAI protocol sends multi-line data,
 *   which is exactly why a client that assumed one line would look correct
 *   until it met something else.
 * - **`event:`, `id:` and `retry:`**, which are skipped: the protocol carries
 *   its meaning in the payload.
 *
 * `[DONE]` is **not** SSE, it is OpenAI's sentinel, and it is reported
 * through done() rather than returned as a payload -- a caller that had to
 * string-compare each payload against it would be one forgotten check away
 * from parsing it as JSON.
 */
class event_reader {
public:
    /** The complete event payloads in what has arrived so far. */
    std::vector<std::string> feed(const std::string& bytes);

    /** Whether the stream said `[DONE]`.  It may arrive mid-feed. */
    bool done() const { return m_done; }

    /**
     * The last prefill progress the stream reported (#451), from a
     * `: prefill DONE TOTAL` comment -- see prefill() below. False until one
     * has arrived; every other comment is still a heartbeat and nothing more.
     */
    bool prefill(std::size_t& done, std::size_t& total) const {
        done = m_prefill_done;
        total = m_prefill_total;

        return m_prefill_total != 0;
    }

    /** Bytes held because an event is incomplete.  For a test to look at. */
    std::size_t pending() const { return m_held.size(); }

private:
    std::string m_held;
    bool m_done = false;

    std::size_t m_prefill_done = 0;
    std::size_t m_prefill_total = 0;
};

/**
 * How far prefill has got, as an SSE **comment** (#451): `: prefill 512 4096`.
 *
 * Prefill is most of the wait on a long prompt and nothing else is on the
 * wire for it. #451 weighed an empty-delta chunk (alive, but not how far), a
 * named field in a chunk (how far, but an extension a strict client may
 * refuse) and a second endpoint to poll. A comment is neither risk: the SSE
 * grammar says every client ignores a line beginning with `:`, so the OpenAI
 * clients and aider skip it by definition, and a client that knows the shape
 * -- event_reader -- reads the numbers. A blank line ends it, which dispatches
 * nothing.
 */
std::string prefill(std::size_t done, std::size_t total);

/**
 * An error, in the shape the OpenAI clients unwrap.
 *
 * They look for `error.message` and show it; a bare string leaves a caller
 * reading "unknown error" and guessing.
 */
std::string error(const std::string& message, const std::string& type);

}

}
}

#endif // JLIB_AI_OPENAI_HH
