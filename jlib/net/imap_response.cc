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

#include <jlib/net/imap_response.hh>

#include <algorithm>
#include <cstdlib>
#include <jlib/net/rfc3501.hh>

#include <jlib/util/abnf.hh>
#include <jlib/util/util.hh>

#include <istream>

namespace jlib {
namespace net {
namespace imap {

namespace {

using util::abnf::grammar;
using util::abnf::match;
using util::abnf::options;
using util::abnf::rule;

/**
 * The grammar, with literal supplied in combinators.
 *
 * RFC 3501 4.3 writes the length constraint in a comment because ABNF cannot
 * express it, so rfc3501.hh references `literal` and never defines it and
 * counted() defines it here.  check() runs after, not before -- an undefined
 * rule is exactly what it would object to.
 *
 * Function-local for the reason at crypt/curve.hh:42.
 */
const grammar& responses()
{
    static grammar g = [] {
        grammar g = util::abnf::compile(rfc3501::RESPONSE);

        const rule size = util::abnf::as("literal-size",
                                         +util::abnf::core::DIGIT());

        g.define("literal",
                 util::abnf::lit("{") >> size >> util::abnf::lit("}")
                 >> util::abnf::core::CRLF()
                 >> util::abnf::as("literal-text", util::abnf::counted(size)));

        g.check();

        return g;
    }();

    return g;
}

options parse_options()
{
    options o;

    o.captures = options::capture_policy::listed;
    o.capture_only = {
        "continue-req", "response-tagged", "response-data",
        "rtag", "cond-name", "resp-text-code", "code-number", "text",
        "mailbox-data", "capability-data", "list-name", "count-name",
        "flags-name", "search-name", "status-name",
        "mailbox", "delim", "capability", "message-data", "number",
        "flag-list", "flag",
        "msg-att", "msg-att-item", "att-name", "att-section", "att-value",
        "att-group",
        "nstring", "nil", "quoted-body", "literal-text",
    };

    return o;
}

/** The text of an astring or an attribute value, however it was written. */
std::string text_of(const match& m)
{
    // A parenthesised value is handed back as written: jlib does not
    // interpret an ENVELOPE or a BODYSTRUCTURE, and reaching inside for the
    // first string it finds -- which is what this did before the test caught
    // it -- turns "(\"d\" \"s\" NIL NIL)" into "d".
    if(m["att-group"]) return m.str();

    if(const match q = m["quoted-body"]) {
        // RFC 3501 4.3: inside a quoted string, only DQUOTE and backslash may
        // be escaped, and each stands for itself.
        std::string out;
        const std::string_view s = q.text();

        for(std::size_t i = 0; i < s.size(); i++) {
            if(s[i] == '\\' && i + 1 < s.size()) i++;

            out += s[i];
        }

        return out;
    }

    if(const match l = m["literal-text"]) return l.str();
    if(m["nil"])                          return std::string();

    return m.str();
}

}

// ------------------------------------------------------------------ writing

std::string quote(std::string_view s)
{
    // ASTRING-CHAR, as rfc3501.hh works it out: the run that needs no quoting
    // at all.  The empty string is not one of them -- "" is how an empty
    // astring is written.
    const auto bare = [](unsigned char c) {
        return c == 0x21 || (c >= 0x23 && c <= 0x24) || (c >= 0x26 && c <= 0x27) ||
               (c >= 0x2B && c <= 0x5B) || (c >= 0x5D && c <= 0x7A) ||
               (c >= 0x7C && c <= 0x7E);
    };

    bool plain = !s.empty();

    for(unsigned char c : s) {
        if(c == '\r' || c == '\n' || c == '\0') {
            throw error("a CR, LF or NUL cannot go in an IMAP command argument");
        }

        if(!bare(c)) plain = false;
    }

    if(plain) return std::string(s);

    std::string out = "\"";

    for(char c : s) {
        // RFC 3501 4.3: inside a quoted string these two, and only these two,
        // are escaped.
        if(c == '"' || c == '\\') out += '\\';

        out += c;
    }

    return out + "\"";
}

// ------------------------------------------------------------------ reading

bool literal_size(const std::string& line, std::size_t& n)
{
    // The introducer is the last thing on the line, so this is where it has to
    // start if it is anywhere.
    const std::string::size_type b = line.rfind('{');

    if(b == line.npos) return false;

    static const grammar& g = [] () -> const grammar& {
        static grammar h = [] {
            grammar h = util::abnf::compile(
                "literal-introducer = \"{\" number [\"+\"] \"}\"\r\n"
                "number             = 1*DIGIT\r\n");
            h.check();

            return h;
        }();

        return h;
    }();

    options o;
    o.captures = options::capture_policy::listed;
    o.capture_only = { "number" };

    const util::abnf::parse_result r =
        g.at("literal-introducer").try_parse(line.substr(b), o);

    // A whole-input match, so "{12} more words" is not a literal and neither
    // is "{}", "{-1}" or "{12x}".
    if(!r) return false;

    try {
        const unsigned long long v = std::stoull(r.root()["number"].str());

        // This decides how many octets to read and it comes from the network.
        if(v > 0x7FFFFFFFull) return false;

        n = static_cast<std::size_t>(v);
    }
    catch(std::exception&) {
        return false;
    }

    return true;
}

std::string read(std::istream& is)
{
    std::string out;

    for(;;) {
        std::string line;

        // And not only if there is nothing: a line without its end is the
        // beginning of one, "* SEARCH 2 84 8" of 88 say.
        if(!std::getline(is, line) || is.eof()) {
            throw error("connection ended in the middle of a response");
        }

        // Exactly one CRLF comes off and goes straight back on.  A literal's
        // octets are message content and a line of them may genuinely end in
        // CR; sys::getline erases every trailing one.
        const bool crlf = !line.empty() && line.back() == '\r';

        if(crlf) line.pop_back();

        out += line;
        out += crlf ? "\r\n" : "\n";

        std::size_t n = 0;

        if(!literal_size(line, n)) return out;

        // Exactly n octets, whatever they are.  In pieces, since n is only
        // what the server says is to come: room for all of it at once would
        // be 2 GB for a line of sixty octets.
        while(n > 0) {
            const std::size_t at = out.size();
            const std::size_t piece = std::min<std::size_t>(n, 64 * 1024);

            out.resize(at + piece);
            is.read(&out[at], static_cast<std::streamsize>(piece));

            if(is.gcount() != static_cast<std::streamsize>(piece)) {
                throw error("connection ended inside a literal");
            }

            n -= piece;
        }
    }
}

namespace {

/**
 * One line, or false if the stream ended before its end did.
 *
 * The newline is consumed and not stored, as getline does.  Any CR before it
 * is kept, because the caller takes off exactly one and puts it back.
 */
sys::task<bool> read_line(sys::async_reader& in, std::string& line) {
    line.clear();

    for(;;) {
        const int c = in.get();

        if(c == sys::async_reader::empty) {
            if(!co_await in.fill()) co_return false;

            continue;
        }

        if(c == '\n') co_return true;

        line += static_cast<char>(c);
    }
}

}

/**
 * The same, suspending instead of blocking.
 *
 * The other hard framing function, and a different shape from HTTP's chunked
 * body: there the size is a line of its own, here it is the *tail of the line
 * just read*, found by re-parsing it with a separate grammar.  A suspension
 * can fall inside the line, inside the introducer, or anywhere in the literal
 * that follows.
 *
 * Everything that decides what the bytes *mean* is untouched: literal_size()
 * is the same function the blocking version calls, and response::parse() takes
 * a string_view and is not a coroutine.
 */
sys::task<std::string> read(sys::async_reader& in)
{
    std::string out;

    for(;;) {
        std::string line;

        if(!co_await read_line(in, line)) {
            throw error("connection ended in the middle of a response");
        }

        // Exactly one CRLF comes off and goes straight back on.  A literal's
        // octets are message content and a line of them may genuinely end in
        // CR; getline erases every trailing one.
        const bool crlf = !line.empty() && line.back() == '\r';

        if(crlf) line.pop_back();

        out += line;
        out += crlf ? "\r\n" : "\n";

        std::size_t n = 0;

        if(!literal_size(line, n)) co_return out;

        // Exactly n octets, whatever they are -- which is the whole reason
        // read() exists and why a response is not a line.  Room is made only
        // for what is here, as in the blocking one.
        while(n > 0) {
            const std::size_t have = std::min(n, in.buffered());

            if(have == 0) {
                if(!co_await in.fill())
                    throw error("connection ended inside a literal");

                continue;
            }

            const std::size_t at = out.size();

            out.resize(at + have);
            in.take(&out[at], have);

            n -= have;
        }
    }
}

// ------------------------------------------------------------------ parsing

struct reader {

    /**
     * Everything a resp-text-code carries, wherever one appears.
     *
     * **Two callers, and forgetting the second is a real bug rather than a
     * gap.** A code turns up in a tagged response, an untagged one and a
     * continuation, and `A00002 OK [CAPABILITY ...]` after authentication is
     * the one that matters: RFC 3501 6.2.2 lets a server send a new list
     * there precisely because authenticating changes it, and a client that
     * misses it keeps a stale `LOGINDISABLED` and refuses to send a password
     * the server would now accept.
     *
     * Scoped to the code match rather than the whole response, so the
     * untagged `* CAPABILITY ...` form -- which is capability-data outside
     * any code -- is still data_of's to collect and is not counted twice.
     */
    static void code_of(response& r, const match& code)
    {
        if(!code) return;

        r.m_code = code.str();
        r.m_code_name = util::upper(r.m_code.substr(0, r.m_code.find(' ')));

        if(const match n = code["code-number"])
            r.m_code_number = digits(n.str());

        if(const match c = code["capability-data"]) {
            r.m_capabilities.clear();

            for(const match& one : c.all("capability"))
                r.m_capabilities.push_back(one.str());
        }
    }

    static void condition_of(response& r, const match& m)
    {
        const match c = m["cond-name"];

        if(!c) return;

        const std::string name = util::upper(c.str());

        if(name == "OK")           r.m_condition = response::condition::ok;
        else if(name == "NO")      r.m_condition = response::condition::no;
        else if(name == "BAD")     r.m_condition = response::condition::bad;
        else if(name == "PREAUTH") r.m_condition = response::condition::preauth;
        else if(name == "BYE")     r.m_condition = response::condition::bye;

        code_of(r, m["resp-text-code"]);

        if(const match text = m["text"]) r.m_text = text.str();
    }

    /** Digits that the grammar has seen, of which a server may have sent more than any number has. */
    static unsigned long digits(const std::string& s)
    {
        try { return std::stoul(s); }
        catch(const std::out_of_range&) { throw error("a number that is too large: " + s.substr(0, 40)); }
    }

    static void flags_of(response& r, const match& m)
    {
        for(const match& f : m.all("flag")) r.m_flags.push_back(f.str());
    }

    static void data_of(response& r, const match& m)
    {
        // capability-data is a sibling of mailbox-data in response-data, not
        // a part of it -- so looking for "CAPABILITY" inside mailbox-data,
        // which is what this did, found nothing and silently produced a
        // response with no name and no capabilities.
        // **Only the bare form, `* CAPABILITY ...`, belongs to this
        // function.** capability-data also appears inside a resp-text-code
        // -- `* OK [CAPABILITY ...]` -- and code_of() takes that one, because
        // a code replaces the client's list where a bare response *is* the
        // list.
        //
        // The guard is needed rather than tidy: operator[] searches
        // descendants, so without it the lookup below finds the one inside
        // the code as well and every capability is counted twice. Which is
        // what happened, and what the test asserting a count caught.
        if(m["resp-text-code"]) return;

        if(const match c = m["capability-data"]) {
            r.m_name = "CAPABILITY";

            for(const match& one : c.all("capability")) {
                r.m_capabilities.push_back(one.str());
            }

            return;
        }

        const match d = m["mailbox-data"];

        if(d) {
            for(const char* const rule : { "list-name", "count-name", "flags-name", "search-name", "status-name" })
                if(const match n = d[rule]) r.m_name = util::upper(n.str());

            flags_of(r, d);

            if(const match mb = d["mailbox"]) r.m_mailbox = text_of(mb);

            if(const match dl = d["delim"]) {
                // DQUOTE QUOTED-CHAR DQUOTE, so the delimiter is the middle.
                const std::string s = dl.str();

                r.m_delimiter = s.size() >= 3 ? s.substr(1, s.size() - 2)
                                              : std::string();
            }

            for(const match& n : d.all("number")) {
                if(r.m_name == "SEARCH") r.m_numbers.push_back(digits(n.str()));
                else                     r.m_number = digits(n.str());
            }

            return;
        }

        const match msg = m["message-data"];

        if(!msg) return;

        if(const match n = msg["number"]) r.m_number = digits(n.str());

        r.m_name = msg["msg-att"] ? "FETCH" : "EXPUNGE";

        for(const match& item : msg.all("msg-att-item")) {
            if(const match fl = item["flag-list"]) {
                flags_of(r, fl);
                r.m_attributes["FLAGS"] = fl.str();

                continue;
            }

            const match name = item["att-name"];

            if(!name) continue;

            std::string key = util::upper(name.str());

            // The section is part of what was asked for: a caller that fetched
            // BODY[HEADER] looks for BODY[HEADER].
            if(const match sec = item["att-section"]) key += sec.str();

            const match value = item["att-value"];

            const std::string is = value ? text_of(value) : std::string();

            if(util::upper(name.str()) == "BODY" && item["att-section"] && !r.m_section) r.m_section = is;

            r.m_attributes[key] = is;
        }
    }

    static response of(const match& m, std::string_view raw)
    {
        response r;

        r.m_raw = std::string(raw);

        if(m["continue-req"]) {
            r.m_kind = response::kind::continuation;

            if(const match t = m["text"]) r.m_text = t.str();

            code_of(r, m["resp-text-code"]);

            return r;
        }

        if(const match t = m["response-tagged"]) {
            r.m_kind = response::kind::tagged;
            r.m_tag = m["rtag"].str();

            condition_of(r, t);

            return r;
        }

        r.m_kind = response::kind::untagged;

        const match d = m["response-data"];

        condition_of(r, d);
        data_of(r, d);

        return r;
    }
};

response response::parse(std::string_view s)
{
    try {
        return reader::of(responses().at("response").parse(s, parse_options()), s);
    }
    catch(util::abnf::budget_exceeded& e) {
        throw error(std::string("gave up reading a response: ") + e.what());
    }
    catch(util::abnf::error& e) {
        // Not e.what(): the expected set for this grammar is most of ASCII.
        throw error("not an IMAP response at column " + std::to_string(e.column())
                    + ": " + e.context_line());
    }
}

response response::read(std::istream& is)
{
    return parse(imap::read(is));
}

bool response::valid(std::string_view s)
{
    // Not by the grammar alone, which has no end to a number.
    try { parse(s); }
    catch(const error&) { return false; }

    return true;
}

bool response::ok() const
{
    return m_condition == condition::ok || m_condition == condition::preauth;
}

}
}
}
