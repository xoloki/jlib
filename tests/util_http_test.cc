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

// An HTTP/1.1 response head, read against RFC 9112's grammar.
//
// No server here: read_head() takes an std::istream, so an istringstream is
// the whole harness, and the awkward cases -- a head with no end, both framing
// fields at once, a chunk whose data looks like a chunk header -- can be
// written down exactly rather than coaxed out of something real.
//
// sys_proxy_live_test is the other half: it drives the same reader against a
// real tinyproxy, because a server nobody wrote produces responses nobody
// thought of.

#include <jlib/util/http.hh>
#include <jlib/util/URL.hh>
#include <jlib/util/abnf.hh>

#include <iostream>
#include <sstream>
#include <set>
#include <algorithm>
#include <string>

namespace http = jlib::util::http;
namespace abnf = jlib::util::abnf;

using jlib::util::URL;

static int failures = 0;

static void ok(const std::string& what, bool good, const std::string& detail = "") {
    if(!good) ++failures;
    std::cout << (good ? "  ok   " : "  FAIL ") << what;
    if(!detail.empty()) std::cout << ": " << detail;
    std::cout << "\n";
}

/** Did parsing this head throw? */
static bool refused(const std::string& head) {
    try {
        http::parse_head(head);

        return false;
    }
    catch(http::error&) {
        return true;
    }
}

static void the_grammar_is_the_whole_rfc() {
    std::cout << "\nthe grammar is the whole of both RFCs:\n";

    const jlib::util::abnf::grammar& g = http::grammar();

    // 3986 + 9110 + 9112, pasted whole rather than the dozen rules the client
    // uses.  If this number moves, a rule was added or lost and the reader
    // checking this file against the RFCs deserves to know.
    ok("it compiles, and has every rule in it", g.rules().size() == 194,
       std::to_string(g.rules().size()));

    ok("nothing is referenced and undefined", g.undefined().empty());

    // check() finds undefined references, left recursion and nullable
    // repetition.  It does NOT find an alternation that commits to the wrong
    // branch, which is the failure every grammar in this tree has actually
    // had -- so this passing is necessary and a long way from sufficient.
    bool checked = true;

    try { g.check(); } catch(std::exception&) { checked = false; }

    ok("and it passes check()", checked);

    // Exactly three rules are still prose, and they are the three RFC 9110
    // imports from documents jlib does not have: RFC 4647, RFC 5646, RFC 5322.
    // Anything else appearing here means an import was missed and a rule that
    // looks defined will fail at parse time.
    const std::vector<std::string> prose = g.prose_rules();

    ok("three rules are still prose, and only three", prose.size() == 3,
       std::to_string(prose.size()));

    bool expected = prose.size() == 3;

    for(const std::string& p : prose) {
        if(p != "language-range" && p != "language-tag" && p != "mailbox")
            expected = false;
    }

    ok("and they are the ones from RFCs jlib has not pasted", expected);
}

/**
 * The authentication rules, which were wrong as published for four years.
 *
 * This is the "alternation that commits to the wrong branch" the section above
 * says `check()` cannot find, caught the only way it can be: by parsing things
 * and looking at what came back.  Both rules put `token68` first, and `token68`
 * ends in `*"="` -- so `Basic realm="jlib"` matched `realm=` and left the
 * quoted string over.  Every challenge a server actually sends failed to parse.
 *
 * The fix is not simply swapping them.  The auth-param branch as published is
 * wrapped in `[ ]`, so first in line it matches the empty string, always
 * succeeds, and `token68` becomes unreachable -- trading a rule that rejects
 * challenges for one that rejects credentials.  It needs `1*` on that branch
 * *and* the reorder, which is why both halves are asserted below.
 */
static void the_authentication_rules() {
    std::cout << "\nauthentication, both directions:\n";

    const jlib::util::abnf::grammar& g = http::grammar();

    struct { const char* rule; const char* text; bool good; const char* why; } cases[] = {
        // token68, which is what Basic and Bearer actually send.  These are
        // the ones a naive reorder breaks.
        { "credentials", "Basic dXNlcjpwYXNz", true, "Basic, a base64 token68" },
        { "credentials", "Basic dXNlcg==", true, "and with \"=\" padding on it" },
        { "credentials", "Bearer mF_9.B5f-4.1JqM", true, "Bearer, RFC 6750's own example" },

        // auth-param, which is what the published order broke.
        { "credentials", "Digest username=\"x\"", true, "a single auth-param" },
        { "credentials", "Newauth realm=\"apps\", type=1", true, "a list of them" },

        { "credentials", "Basic", true, "a bare scheme, argument omitted" },
        { "credentials", "Bearer ", false, "a scheme and a space and nothing" },

        { "WWW-Authenticate", "Basic realm=\"jlib\"", true,
          "the commonest challenge there is" },
        { "WWW-Authenticate", "Bearer realm=\"api\", error=\"invalid_token\"", true,
          "a Bearer challenge carrying an error" },
        { "WWW-Authenticate", "Basic realm=\"x\", Bearer realm=\"y\"", true,
          "two challenges, which is one comma list inside another" },

        // RFC 9110 11.6.1 offers this one as the reason a challenge list is
        // hard to parse: the comma before `Basic` ends the parameter list
        // rather than continuing it, and only the shape of what follows says
        // which.  A greedy inner repetition gets it right by stopping where
        // `Basic realm` is not a `token BWS "=" BWS ...`.
        { "WWW-Authenticate",
          "Newauth realm=\"apps\", type=1, title=\"Login to \\\"apps\\\"\", Basic realm=\"simple\"",
          true, "9110's own ambiguous example" }
    };

    for(std::size_t i = 0; i < sizeof cases / sizeof cases[0]; i++) {
        const bool parsed = bool(g.at(cases[i].rule).try_parse(cases[i].text));

        ok(cases[i].why, parsed == cases[i].good,
           std::string(cases[i].rule) + " \"" + cases[i].text + "\" -> " +
           (parsed ? "parsed" : "failed"));
    }

    // Not just that it parses: that the scheme is readable, since a server
    // choosing between Basic and Bearer reads exactly this.
    const jlib::util::abnf::parse_result r =
        g.at("credentials").try_parse("Bearer mF_9.B5f-4.1JqM");

    ok("and the scheme can be read back out",
       r && r.root()["auth-scheme"].str() == "Bearer",
       r ? r.root()["auth-scheme"].str() : std::string("did not parse"));
}

static void a_status_line_and_a_field_section() {
    std::cout << "\na status line and a field section:\n";

    const http::Response r = http::parse_head(
        "HTTP/1.1 200 OK\r\n"
        "Content-Type: text/html; charset=utf-8\r\n"
        "Date: Mon, 01 Jan 2024 00:00:00 GMT\r\n"
        "Content-Length: 12\r\n"
        "\r\n");

    // A number, not a string.  http::get() compared the status against the
    // string "200" and treated everything else as an error, which is why it
    // could neither follow a redirect nor read the body of a 400.
    ok("the status is a number", r.status() == 200, std::to_string(r.status()));
    ok("the version is there", r.version() == "HTTP/1.1", r.version());
    ok("and the reason phrase", r.reason() == "OK", r.reason());
    ok("2xx is ok()", r.ok());

    // The field value comes out of the match, and field-line puts the OWS
    // outside field-value, so it arrives trimmed without anyone trimming it.
    ok("a field value has no leading space",
       r.fields().get("Content-Type") == "text/html; charset=utf-8",
       "\"" + r.fields().get("Content-Type") + "\"");

    // RFC 9110 5.1: field names are case-insensitive.
    ok("names are matched without case",
       r.fields().has("content-type") && r.fields().has("CONTENT-TYPE"));

    // The one that proves the field-content fix.  As RFC 9110 publishes it,
    // field-content cannot match past a space under possessive repetition, and
    // this value would have read as "Mon,".
    ok("a value with spaces in it survives",
       r.fields().get("Date") == "Mon, 01 Jan 2024 00:00:00 GMT",
       "\"" + r.fields().get("Date") + "\"");

    ok("Content-Length gives length framing",
       r.body_framing() == http::framing::length && r.content_length() == 12,
       std::to_string(r.content_length()));

    // RFC 9112 4: the second SP is required even with no reason phrase.
    // Servers omit it, so this is a deliberate and narrow leniency.
    const http::Response bare = http::parse_head("HTTP/1.1 204\r\n\r\n");

    ok("a status line with no trailing space is read anyway",
       bare.status() == 204 && bare.reason().empty());

    // 204 has no body however the fields are written (9112 6.3).
    ok("and a 204 has no body", bare.body_framing() == http::framing::none);

    const http::Response err = http::parse_head(
        "HTTP/1.1 400 Bad Request\r\nContent-Length: 27\r\n\r\n");

    // A non-2xx is not an exception.  A token endpoint answers 400 with a body
    // saying whether the refresh token was revoked or the server hiccuped.
    ok("a 400 parses, with its body still to come",
       err.status() == 400 && !err.ok() && err.content_length() == 27);
}

static void what_rfc_9112_section_6_refuses() {
    std::cout << "\nwhat RFC 9112 section 6 refuses:\n";

    // The request-smuggling primitive.  Two recipients disagreeing about where
    // a message ends is how one request becomes two.
    ok("both Content-Length and Transfer-Encoding",
       refused("HTTP/1.1 200 OK\r\n"
               "Content-Length: 5\r\n"
               "Transfer-Encoding: chunked\r\n\r\n"));

    ok("two Content-Lengths that disagree",
       refused("HTTP/1.1 200 OK\r\nContent-Length: 5\r\nContent-Length: 6\r\n\r\n"));

    // Two that agree are redundant rather than dangerous, and 9112 6.3 says to
    // take the value.
    bool agreed = false;

    try {
        const http::Response r = http::parse_head(
            "HTTP/1.1 200 OK\r\nContent-Length: 5\r\nContent-Length: 5\r\n\r\n");

        agreed = r.content_length() == 5;
    }
    catch(http::error&) {}

    ok("but two that agree are allowed", agreed);

    ok("a Content-Length that is not a number",
       refused("HTTP/1.1 200 OK\r\nContent-Length: 5, 6\r\n\r\n"));

    // The grammar refuses these on its own -- field-line is
    // field-name ":" OWS field-value OWS and field-name is a token.
    ok("whitespace before the colon",
       refused("HTTP/1.1 200 OK\r\nContent-Length : 5\r\n\r\n"));

    ok("a field name that is not a token",
       refused("HTTP/1.1 200 OK\r\nCon tent: 5\r\n\r\n"));

    // 9112 5.2: obs-fold must be rejected or replaced by a recipient.
    ok("obs-fold, the obsolete continuation line",
       refused("HTTP/1.1 200 OK\r\nX-Long: one\r\n  two\r\n\r\n"));

    // 9112 2.2 permits accepting a bare LF as a terminator and forbids a bare
    // CR.  jlib accepts neither: the only way not to disagree with the
    // recipient in front of you is to insist on CRLF.
    ok("a bare LF as a line ending", refused("HTTP/1.1 200 OK\nX: 1\n\n"));

    ok("a bare CR inside a field value",
       refused("HTTP/1.1 200 OK\r\nX: one\rtwo\r\n\r\n"));

    ok("something that is not a status line at all",
       refused("220 mail.example.com ESMTP\r\n\r\n"));

    ok("and a status code that is not three digits",
       refused("HTTP/1.1 20 OK\r\n\r\n"));

    // **Three digits is not the same as a status code** (#268), found by the
    // coverage-guided fuzzer from `HTTP/1.1 600 OK`. RFC 9112 4 writes
    // status-code = 3DIGIT, so 600 parses; RFC 9110 15 defines the classes
    // 1xx to 5xx and tells a client to read an unrecognised code as the x00
    // of its class, which leaves a 6xx with no class and no fallback.
    ok("a status code above the last class", refused("HTTP/1.1 600 OK\r\n\r\n"));

    ok("and one below the first", refused("HTTP/1.1 099 OK\r\n\r\n"));

    // The edges themselves stay good: refusing 600 must not cost 599.
    ok("the last valid code is still read",
       http::parse_head("HTTP/1.1 599 Whatever\r\n\r\n").status() == 599);

    ok("and the first",
       http::parse_head("HTTP/1.1 100 Continue\r\n\r\n").status() == 100);
}

/**
 * Every rule in the HTTP grammar, drawn from and then read back.
 *
 * The property is one sentence -- **anything `generate()` produces,
 * `try_parse()` on the same rule must accept in full** -- and it covers the
 * grammar in a way no list of examples does: 191 productions, most of which
 * no test had ever exercised because nothing in the library parses with them.
 *
 * Where it does not hold, the cause is the engine rather than either half of
 * the round trip. This is a PEG: `alternation` takes the first branch that
 * matches and `concat` never comes back to try another, and repetition is
 * possessive. So a grammar whose earlier branch shadows a later one sharing a
 * prefix has strings in its language it cannot read -- exactly what
 * util_abnf_test's ordered_choice_is_not_unordered_alternation() asserts,
 * there on RFC 5234's own `repeat` rule.
 *
 * The eight below are those cases in RFC 9110 and 9112. **None of them is
 * parsed with at runtime**: jlib reads `chunk-size`, `credentials`,
 * `field-line`, `field-value`, `method`, `request-line`, `status-line` and
 * `WWW-Authenticate`, and nothing else. They are compiled because they came
 * in the RFC text, and they are listed here so that a *new* divergence fails
 * this test loudly instead of joining them unnoticed.
 */
static void every_rule_draws_something_it_can_read_back() {
    std::cout << "\nthe grammar draws strings it can read back:\n";

    // Ordered choice or possessive repetition makes these unreadable for some
    // draws. `chunk` is the clearest and is unreadable for *every* draw:
    // chunk-data is 1*OCTET, which swallows the CRLF that has to follow it.
    const std::set<std::string> known = {
        "Accept", "Range", "Vary", "chunk", "chunked-body",
        "media-range", "range-set", "ranges-specifier",
    };

    const abnf::grammar& g = http::grammar();

    std::size_t drawn = 0;
    std::size_t rules = 0;
    std::size_t skipped = 0;

    std::vector<std::string> broke;
    std::size_t chunk_failed = 0;

    for(const std::string& name : g.rules()) {
        const abnf::rule r = g.at(name);

        bool first = true;
        bool usable = true;

        for(unsigned seed = 1; seed <= 300 && usable; seed++) {
            abnf::generate_options o;
            o.seed = seed;

            std::string s;

            try {
                s = r.generate(o);
            }
            catch(const abnf::generate_error&) {
                // Prose: an RFC production written in words has nothing to
                // draw from. Asked rather than listed -- prose_rules() names
                // the three productions themselves and not the rules that
                // reach them, which is a distinction that has now cost two
                // false findings elsewhere.
                usable = false;
                break;
            }

            if(first) { rules++; first = false; }

            bool read_back = false;

            try { read_back = static_cast<bool>(r.try_parse(s)); }
            catch(const abnf::grammar_error&) { usable = false; break; }

            drawn++;

            if(read_back) continue;

            if(name == "chunk") chunk_failed++;

            if(known.count(name) == 0 &&
               std::find(broke.begin(), broke.end(), name) == broke.end()) {
                broke.push_back(name + " [" + s.substr(0, 40) + "]");
            }
        }

        if(!usable && first) skipped++;
    }

    ok("every rule outside the eight known to the engine reads its own draw",
       broke.empty(),
       broke.empty() ? std::to_string(drawn) + " draws over " +
                           std::to_string(rules) + " rules, " +
                           std::to_string(skipped) + " prose-dependent"
                     : broke[0]);

    // Pinned because it is structural rather than a matter of which draw came
    // up: possessive 1*OCTET can never leave the trailing CRLF unread. If
    // this ever passes, the engine gained backtracking and the list above is
    // out of date.
    ok("chunk cannot read any draw of itself, on every seed",
       chunk_failed == 300, std::to_string(chunk_failed) + "/300");
}

static void reading_a_head_off_a_stream() {
    std::cout << "\nreading a head off a stream:\n";

    std::istringstream is("HTTP/1.1 200 OK\r\nX: 1\r\n\r\nbody goes here");

    const std::string head = http::read_head(is);

    ok("it stops at the blank line", head == "HTTP/1.1 200 OK\r\nX: 1\r\n\r\n",
       std::to_string(head.size()) + " octets");

    std::string rest;
    std::getline(is, rest);

    ok("and leaves the body in the stream", rest == "body goes here", rest);

    // A head with no end to it is an unbounded read from a stranger.  This is
    // the cap open_proxy() had and the reason its reader was worth keeping.
    std::string endless = "HTTP/1.1 200 OK\r\n";

    for(int i = 0; i < 500; i++) endless += "X-Padding: aaaaaaaaaaaaaaaaaaaa\r\n";

    std::istringstream big(endless);
    bool capped = false;

    try { http::read_head(big, 4096); }
    catch(http::error&) { capped = true; }

    ok("a head with no end is given up on", capped);

    std::istringstream cut("HTTP/1.1 200 OK\r\nX: 1\r\n");
    bool truncated = false;

    try { http::read_head(cut); }
    catch(http::error&) { truncated = true; }

    ok("and so is one the connection cut short", truncated);
}

static void reading_a_body() {
    std::cout << "\nreading a body:\n";

    {
        std::istringstream is("HTTP/1.1 200 OK\r\nContent-Length: 5\r\n\r\nhelloAND MORE");

        const http::Response head = http::read_response_head(is);

        ok("Content-Length octets, and no more",
           http::read_body(is, head) == "hello");
    }

    {
        // The case that catches a chunked reader written with find(): the
        // chunk data contains a line that looks exactly like a chunk header.
        // Framing by the counts is what makes this work, and framing by
        // searching is what does not.
        const std::string trap = "5\r\nnope\r\n";

        std::ostringstream o;

        o << "HTTP/1.1 200 OK\r\nTransfer-Encoding: chunked\r\n\r\n"
          << std::hex << trap.size() << "\r\n" << trap << "\r\n"
          << "3\r\nend\r\n"
          << "0\r\n\r\n";

        std::istringstream is(o.str());

        const http::Response head = http::read_response_head(is);

        ok("Transfer-Encoding: chunked gives chunked framing",
           head.body_framing() == http::framing::chunked);

        const std::string body = http::read_body(is, head);

        ok("a chunk whose data looks like a chunk header reassembles",
           body == trap + "end", body);
    }

    {
        // A chunk extension is parsed off and discarded, and so is the trailer
        // section -- something has to consume the trailer or the connection is
        // not at a message boundary and the next reader takes it for a status
        // line.
        std::istringstream is(
            "HTTP/1.1 200 OK\r\nTransfer-Encoding: chunked\r\n\r\n"
            "4;name=value\r\nabcd\r\n"
            "0\r\nX-Checksum: 1234\r\n\r\n"
            "HTTP/1.1 200 OK\r\n\r\n");

        const http::Response head = http::read_response_head(is);

        ok("a chunk extension is ignored", http::read_body(is, head) == "abcd");

        // And the proof that the trailer was consumed: what is left is the
        // next message, starting exactly where it should.
        const http::Response next = http::read_response_head(is);

        ok("and the trailer section is consumed", next.status() == 200);
    }

    {
        // **A chunk size that is well-formed and does not fit** (#354), found
        // by the body-reader fuzz target in under thirty seconds.
        //
        // RFC 9112 7.1 writes chunk-size = 1*HEXDIG and sets no limit on how
        // many, so twenty f's is a *valid* chunk-size that overflows a 64-bit
        // conversion. What came out was std::out_of_range from stoull -- not
        // http::error, which is the only type read_body documents and the
        // only one the server's framing catch names, so a request like this
        // was answered with a dropped connection instead of the 400 the code
        // one frame up intends.
        //
        // The same hazard on Content-Length has been guarded since it was
        // written. This is the other framing, and it had no guard.
        std::istringstream is(
            "HTTP/1.1 200 OK\r\nTransfer-Encoding: chunked\r\n\r\n"
            "ffffffffffffffffffff\r\nx\r\n0\r\n\r\n");

        const http::Response head = http::read_response_head(is);

        bool refused_as_http_error = false;
        bool something_else = false;

        try {
            (void) http::read_body(is, head);
        }
        catch(const http::error&)      { refused_as_http_error = true; }
        catch(const std::exception&)   { something_else = true; }

        ok("an overlong chunk size is refused as an http error",
           refused_as_http_error && !something_else);

        // The boundary: the largest chunk size that does fit is still read as
        // a size rather than refused for being long. It asks for more octets
        // than the stream holds, so the body is short -- an http error too,
        // and a different one.
        std::istringstream big(
            "HTTP/1.1 200 OK\r\nTransfer-Encoding: chunked\r\n\r\n"
            "ffffffffffffffff\r\nx\r\n0\r\n\r\n");

        const http::Response big_head = http::read_response_head(big);

        bool big_refused = false;

        try { (void) http::read_body(big, big_head, 64); }
        catch(const http::error&) { big_refused = true; }

        ok("and the largest one that fits is refused for its size, not its "
           "length", big_refused);
    }

    {
        std::istringstream is("HTTP/1.1 200 OK\r\nX: 1\r\n\r\nall of this");

        const http::Response head = http::read_response_head(is);

        ok("with no framing fields the body runs to end of stream",
           head.body_framing() == http::framing::until_close &&
           http::read_body(is, head) == "all of this");
    }

    {
        // A Content-Length from a stranger decides an allocation.
        std::istringstream is("HTTP/1.1 200 OK\r\nContent-Length: 999999999\r\n\r\nx");

        const http::Response head = http::read_response_head(is);
        bool capped = false;

        try { http::read_body(is, head, 1024); }
        catch(http::error&) { capped = true; }

        ok("an enormous Content-Length is refused rather than allocated", capped);
    }
}

/** What parsing this request head complained about, or empty. */
static std::string why_refused_request(const std::string& head) {
    try {
        http::parse_request_head(head);

        return std::string();
    }
    catch(http::error& e) {
        return e.what();
    }
}

/**
 * A malformed request is reported as a malformed *request*.
 *
 * split_lines() serves both parsers and its messages all said "response", so
 * a scanner sending a bad request line produced, in a live server's error log:
 *
 *     [client 152.32.183.27:52808] the response head does not end in CRLF
 *
 * which tells an operator their own server emitted something broken. Nothing
 * asserted the noun, so nothing caught it -- and it was the second error line
 * six live sites logged after a deploy whose point was a trustworthy log.
 */
static void a_refusal_says_whose_fault_it_is() {
    std::cout << "\na refusal names the message it was reading:\n";

    struct { const char* head; const char* why; } cases[] = {
        { "GET / HTTP/1.1\r\nHost: x",        "no CRLF at the end" },
        { "GET / HTTP/1.1\rHost: x\r\n\r\n", "a bare CR in the head" },
        { "GET / HTTP/1.1\r\nHost: x\r\n",   "no blank line at the end" }
    };

    for(std::size_t i = 0; i < sizeof cases / sizeof cases[0]; i++) {
        const std::string said = why_refused_request(cases[i].head);

        ok(std::string("  ") + cases[i].why + " is refused",
           !said.empty(), said);

        // The point of the test: which noun it used.
        ok("  and blamed on the request, not on our own response",
           said.find("response") == std::string::npos, said);
    }
}

/** Did parsing this request head throw? */
static bool refused_request(const std::string& head) {
    try {
        http::parse_request_head(head);

        return false;
    }
    catch(http::error&) {
        return true;
    }
}

static void a_request_head_reads_the_same_way() {
    std::cout << "\na request head reads the same way:\n";

    const http::Request r = http::parse_request_head(
        "POST /token?a=1 HTTP/1.1\r\n"
        "Host: accounts.example.com\r\n"
        "Content-Type: application/x-www-form-urlencoded\r\n"
        "Content-Length: 9\r\n"
        "\r\n");

    ok("the method is there", r.method() == "POST", r.method());

    // Query and all: a target with the query stripped is a different request,
    // and for half the requests jlib makes the query is the whole message.
    ok("the target is as it arrived", r.target() == "/token?a=1", r.target());
    ok("the version too", r.version() == "HTTP/1.1", r.version());
    ok("Host is where HTTP/1.1 requires it",
       r.host() == "accounts.example.com", r.host());
    ok("and the field section reads",
       r.fields().get("Content-Type") == "application/x-www-form-urlencoded");
    ok("with its framing", r.body_framing() == http::framing::length &&
       r.content_length() == 9);

    // **The one difference from a response.**  RFC 9112 6.3: a request with
    // neither framing field has no body.  A response with neither runs to the
    // close -- and reading a request that way means waiting out a client that
    // is itself waiting for an answer, which is a hang rather than a body.
    const http::Request bare = http::parse_request_head("GET / HTTP/1.1\r\nHost: x\r\n\r\n");

    ok("a request with no framing fields has no body, where a response would "
       "read to the close",
       bare.body_framing() == http::framing::none);

    const http::Request chunked = http::parse_request_head(
        "POST /x HTTP/1.1\r\nHost: x\r\nTransfer-Encoding: chunked\r\n\r\n");

    ok("and chunked is chunked", chunked.body_framing() == http::framing::chunked);

    // For the same reason: a coding that is not chunked leaves the server with
    // no way to know where the request ends.
    ok("but a Transfer-Encoding that does not end in chunked is refused",
       refused_request("POST /x HTTP/1.1\r\nHost: x\r\n"
                       "Transfer-Encoding: gzip\r\n\r\n"));

    // Everything the response side refuses, refused here too -- the field
    // section and the framing checks are one piece of code now.
    ok("both Content-Length and Transfer-Encoding",
       refused_request("POST /x HTTP/1.1\r\nContent-Length: 5\r\n"
                       "Transfer-Encoding: chunked\r\n\r\n"));
    ok("two Content-Lengths that disagree",
       refused_request("POST /x HTTP/1.1\r\nContent-Length: 5\r\n"
                       "Content-Length: 6\r\n\r\n"));
    ok("obs-fold", refused_request("GET / HTTP/1.1\r\nX: one\r\n  two\r\n\r\n"));
    ok("whitespace before the colon",
       refused_request("GET / HTTP/1.1\r\nHost : x\r\n\r\n"));
    ok("a bare LF as a line ending", refused_request("GET / HTTP/1.1\nHost: x\n\n"));
    ok("something that is not a request line at all",
       refused_request("HTTP/1.1 200 OK\r\n\r\n"));
    ok("and a target that is not one",
       refused_request("GET not a target HTTP/1.1\r\n\r\n"));

    // **#343: the refusal was right and the attribution was wrong.**
    //
    // Every line here is correctly refused both before and after, so a test
    // that only checked `refused_request` passed against the bug. What is
    // asserted is *which part* the message blames -- which is the whole of
    // the issue, since an operator reading "not a request line" about a line
    // that plainly is one goes looking for a broken parser.
    {
        struct {
            const char* what;
            const char* line;
            const char* says;
        } cases[] = {
            // RFC 3986 2.2 reserves the brackets and 3.2.2 permits them only
            // in an IP-literal host, so these targets are invalid and the
            // refusal stays. Both are real lines from the production log.
            { "a bracketed path names the target",
              "GET /[locale]/* HTTP/1.1", "an invalid request target" },
            { "and so does a templating placeholder",
              "GET /build/_app/immutable/entry/app%2e[hash]%2ejs HTTP/1.1",
              "an invalid request target" },
            { "a bad version names the version",
              "GET /x HTTP/9", "an invalid HTTP version" },

            // The counter-example #343 itself gives: two spaces and no
            // target, where the old message is exactly right and must stay.
            // An earlier draft of the fix reported `an invalid request
            // target: ""` here, which is both less true and sillier -- caught
            // because the issue named the line.
            { "a line with no target keeps the old message",
              "SSTP_DUPLEX_POST  HTTP/1.0", "not a request line" },
            { "and so does something with no shape at all",
              "garbage", "not a request line" },

            // Beyond what #343 asked for. Seen in production as
            // `not a request line: "\x16\x03\x01`, which is true and tells
            // an operator nothing: it is a TLS ClientHello -- content type 22,
            // version 3.1 -- so somebody spoke HTTPS to the cleartext port.
            { "a TLS ClientHello is named rather than called a bad line",
              "\x16\x03\x01\x00\xf4\x01", "a TLS handshake on a cleartext port" },
        };

        for(std::size_t i = 0; i < sizeof cases / sizeof cases[0]; i++) {
            const std::string said =
                why_refused_request(std::string(cases[i].line) +
                                    "\r\nHost: a\r\n\r\n");

            ok(std::string("  #343 ") + cases[i].what,
               said.find(cases[i].says) != std::string::npos, said);
        }
    }

    // **#361: the status travels with the error**, so a caller does not have
    // to recover it from the message text -- the reason #438 settled one
    // layer down. 400 for a bad request; 431 and 413 for a message that is
    // well formed and larger than will be read.
    {
        int status = 0;

        try { http::parse_request_head("garbage\r\n\r\n"); }
        catch(const http::error& e) { status = e.status(); }

        ok("  #361 an ordinary refusal is 400", status == 400,
           std::to_string(status));

        // A head that does not end inside the cap. Not malformed: longer than
        // this server will read, which RFC 9110 15.5.32 has a code for.
        status = 0;

        std::istringstream big("GET / HTTP/1.1\r\nX: " +
                               std::string(200, 'y') + "\r\n\r\n");

        try { http::read_request_head(big, 64); }
        catch(const http::error& e) { status = e.status(); }

        ok("  #361 an over-cap head is 431, not 400", status == 431,
           std::to_string(status));

        // And a body larger than the cap: 413, which is the one a client can
        // act on -- it means "the same request, smaller".
        status = 0;

        std::istringstream body("hello world");
        http::Request q =
            http::parse_request_head("POST / HTTP/1.1\r\nHost: a\r\n"
                                     "Content-Length: 11\r\n\r\n");

        try { http::read_body(body, q.body_framing(), q.content_length(), 4); }
        catch(const http::error& e) { status = e.status(); }

        ok("  #361 an over-cap body is 413, not 400", status == 413,
           std::to_string(status));
    }

    // Off a stream, which is how a server gets one.
    std::istringstream is("GET /x HTTP/1.1\r\nHost: y\r\n\r\nleftovers");

    const http::Request read = http::read_request_head(is);

    ok("read off a stream, leaving the body behind",
       read.target() == "/x" && is.peek() == 'l');
}

static void a_relative_reference_parses_now() {
    std::cout << "\na relative reference parses now:\n";

    // RFC 9110 makes Location a URI-reference, and a 302 pointing at "/signin"
    // is the ordinary case.  relative-ref was simply not in the pasted grammar
    // -- the first version of rfc3986.hh took only the rules URL::parse needed.
    ok("a path-only reference", URL::valid_reference("/signin?next=/inbox"));
    ok("a reference with no leading slash", URL::valid_reference("next/page"));
    ok("and one beginning with //", URL::valid_reference("//example.com/x"));

    URL u;
    u.parse_reference("/signin?next=%2Finbox");

    ok("it has no scheme, and says so", u.relative() && u.get_protocol().empty());
    ok("and the path is there", u.get_path() == "/signin", u.get_path());

    // parse() is deliberately NOT widened.  "imap:/host" is a typo and also a
    // perfectly good relative reference; a parse() that accepted it would stop
    // throwing and start handing Imap4 something with no host to connect to.
    ok("but parse() still refuses a relative reference",
       !URL::valid("example.com/x"));

    ok("and an absolute URL goes through either", URL::valid_reference("https://x/y") &&
       URL::valid("https://x/y"));
}

// ---- a body handed over as it arrives (#242) ------------------------------

/** Every block a sink was called with, and how many calls that was. */
struct poured {
    std::string body;
    std::size_t calls = 0;
    std::size_t largest = 0;
};

static poured pour_it(const std::string& wire, http::framing how,
                      std::size_t length, std::size_t cap = http::no_cap,
                      std::size_t stop_after = 0)
{
    poured p;

    std::istringstream is(wire);

    http::read_body(is, how, length,
                    [&](std::string_view piece) {
                        p.calls++;
                        p.body.append(piece);

                        if(piece.size() > p.largest) p.largest = piece.size();

                        return !stop_after || p.calls < stop_after;
                    },
                    cap);

    return p;
}

static void a_body_reaches_a_sink() {
    std::cout << "\na body handed over as it arrives:\n";

    {
        const poured p = pour_it("hello there", http::framing::length, 11);

        ok("a body of a stated length arrives whole", p.body == "hello there",
           p.body);

        ok("  in one block, being short", p.calls == 1,
           std::to_string(p.calls) + " calls");
    }

    {
        // The contract the header states: a block is not a chunk.  This chunk
        // is larger than the block size, so it cannot arrive in one call, and
        // a caller that assumed one-call-per-chunk would be wrong here.
        const std::string big(10000, 'z');

        std::ostringstream wire;

        wire << std::hex << big.size() << "\r\n" << big << "\r\n"
             << "3\r\nend\r\n0\r\n\r\n";

        const poured p = pour_it(wire.str(), http::framing::chunked, 0);

        ok("a chunked body arrives complete", p.body == big + "end",
           std::to_string(p.body.size()) + " octets");

        ok("  in blocks rather than chunks", p.calls > 2,
           std::to_string(p.calls) + " calls for 2 chunks");

        ok("  none larger than the block size", p.largest <= 4096,
           std::to_string(p.largest));
    }

    {
        // Stopping inside a *chunked* body is its own path: the chunk loop has
        // to notice and give up rather than go round for the next chunk size.
        // Asserted separately because the length case above does not reach it
        // -- removing the check in the chunk loop broke nothing until this
        // case existed.
        std::ostringstream wire;

        wire << "4\r\nabcd\r\n4\r\nefgh\r\n0\r\n\r\n";

        const poured p = pour_it(wire.str(), http::framing::chunked, 0,
                                 http::no_cap, 1);

        ok("a stop inside a chunked body ends the read",
           p.calls == 1 && p.body == "abcd",
           std::to_string(p.calls) + " calls, \"" + p.body + "\"");
    }

    {
        // Nothing here can put the octets back, which is why the header says
        // the connection cannot be reused after this.
        const poured p = pour_it(std::string(20000, 'a'), http::framing::length,
                                 20000, http::no_cap, 2);

        ok("a sink that says stop is not called again", p.calls == 2,
           std::to_string(p.calls));

        ok("  and read_body returns rather than throwing",
           p.body.size() == 8192, std::to_string(p.body.size()) + " octets read");
    }
}

static void a_cap_is_still_a_cap() {
    std::cout << "\nwhat a cap still bounds:\n";

    const std::string big(2 * 1024 * 1024, 'x');

    {
        // A streaming caller means it, and says so.
        const poured p = pour_it(big, http::framing::length, big.size(),
                                 http::no_cap);

        ok("no_cap reads a body past the old default",
           p.body.size() == big.size(), std::to_string(p.body.size()));
    }

    {
        bool threw = false;

        std::istringstream is(big);

        // And the refusal still happens before an octet is read, which is the
        // whole value of a declared length.
        try {
            http::read_body(is, http::framing::length, big.size(),
                            [](std::string_view) { return true; },
                            1 << 20);
        }
        catch(http::error&) { threw = true; }

        ok("a declared length past the cap is still refused", threw);

        ok("  before anything was read from the stream",
           is.tellg() == std::streampos(0), std::to_string(long(is.tellg())));
    }

    {
        // The accumulating overload is now this one with a sink that appends,
        // and it has to behave exactly as it did.
        bool threw = false;

        std::istringstream is(big);

        try { http::read_body(is, http::framing::length, big.size(), 1 << 20); }
        catch(http::error&) { threw = true; }

        ok("and the accumulating overload refuses the same body", threw);
    }
}

int main() {
    a_body_reaches_a_sink();
    a_cap_is_still_a_cap();
    std::cout << std::unitbuf;

    the_grammar_is_the_whole_rfc();
    the_authentication_rules();
    a_status_line_and_a_field_section();
    what_rfc_9112_section_6_refuses();
    every_rule_draws_something_it_can_read_back();
    reading_a_head_off_a_stream();
    reading_a_body();
    a_request_head_reads_the_same_way();
    a_refusal_says_whose_fault_it_is();
    a_relative_reference_parses_now();

    // What a green run does not establish.
    //
    // That the rules nothing here exercises are right.  RFC 9110 and RFC 9112
    // are pasted whole and this uses a fraction of them; check() proves they
    // are well-formed, not that each alternation commits to the branch the RFC
    // meant.  Every grammar in this tree that needed reordering -- dec-octet,
    // IPv6address, RFC 5234's own defined-as and repeat, five of RFC 5322's,
    // and field-content on this branch -- was found by running it, never by
    // reading it.  Two are known wrong and written down in rfc9110.hh:
    // credentials/challenge, and chunk.
    //
    // That a real server sends what this expects.  Everything here is an
    // istringstream, which produces exactly the responses somebody thought of.
    // sys_proxy_live_test runs the same reader against tinyproxy, which is one
    // real server and not a survey.
    //
    // The four request-target forms beyond origin-form.  absolute-form (a
    // proxy's GET http://host/path), authority-form (CONNECT) and
    // asterisk-form (OPTIONS *) all compile and none is exercised, because
    // nothing here is a proxy.
    std::cout << "\n" << (failures ? "FAILED" : "PASSED") << ": " << failures
              << " failure(s)\n";

    return failures ? 1 : 0;
}
