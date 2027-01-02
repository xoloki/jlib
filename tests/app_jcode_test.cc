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

// What a model said, turned into files (#265).
//
// Recorded replies in, a temp tree out: no model, no socket, and every case
// below is a shape something actually sends. The leniency is deliberate --
// Joey's call -- and so is the requirement that every absorbed deviation shows
// up in edit::guesses, because a guess nobody can see is how the wrong file
// gets written and nobody learns why.
//
// The assertion worth more than the rest: a reply that stops inside a fence
// writes nothing at all.

#include <jlib/apps/harness/jcode.hh>
#include <jlib/apps/harness/listing.hh>

#include <jlib/sys/sys.hh>
#include <jlib/util/json.hh>

#include "sandboxed.hh"

#include <algorithm>
#include <climits>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <cstdlib>
#include <sstream>
#include <string>
#include <vector>

#include <stdlib.h>
#include <sys/stat.h>
#include <unistd.h>

namespace jcode = jlib::apps::jcode;
namespace oa = jlib::ai::openai;
namespace ai = jlib::ai;

static int failures = 0;

static void ok(const std::string& what, bool good, const std::string& detail = "") {
    if(!good) ++failures;
    std::cout << (good ? "  ok   " : "  FAIL ") << what;
    if(!detail.empty()) std::cout << ": " << detail;
    std::cout << "\n";
}

/** A directory to write into, removed at the end. */
struct tree {
    std::string path;

    tree() {
        char t[] = "/tmp/jcode_test_XXXXXX";

        path = ::mkdtemp(t) ? t : "";
    }

    ~tree() {
        if(!path.empty()) {
            const std::string cmd = "rm -rf '" + path + "'";

            if(system(cmd.c_str())) {}
        }
    }

    void put(const std::string& name, const std::string& content) const {
        std::ofstream o(path + "/" + name, std::ios::binary);

        o << content;
    }

    std::string get(const std::string& name, bool& found) const {
        std::ifstream i(path + "/" + name, std::ios::binary);

        found = bool(i);

        std::ostringstream all;

        all << i.rdbuf();

        return all.str();
    }
};

/** The tree's get(), for a caller that already knows the file is there. */
static std::string read(const tree& t, const std::string& name) {
    bool found = false;

    return t.get(name, found);
}

static const std::vector<std::string> KNOWN{ "main.cc", "src/util.cc" };

static std::string fence(const std::string& name, const std::string& body) {
    return name + "\n```\n" + body + "```\n";
}

/** The same name, ahead of one search/replace block instead of a fence. */
static std::string hunk(const std::string& name, const std::string& search,
                        const std::string& replace)
{
    return name + "\n<<<<<<< SEARCH\n" + search + "=======\n" + replace +
           ">>>>>>> REPLACE\n";
}

// ---------------------------------------------------------------- parsing

static void the_format_as_asked_for() {
    std::cout << "\na reply in the format it was asked for:\n";

    const jcode::reply r = jcode::parse(
        "Ok, I will change the greeting.\n\n" +
        fence("main.cc", "int main() { return 0; }\n") +
        "\nThat should do it.\n", KNOWN);

    ok("one edit", r.edits.size() == 1, std::to_string(r.edits.size()));

    ok("  naming the file", !r.edits.empty() && r.edits[0].name == "main.cc",
       r.edits.empty() ? "" : r.edits[0].name);

    ok("  with the whole content",
       !r.edits.empty() && r.edits[0].content == "int main() { return 0; }\n",
       r.edits.empty() ? "" : r.edits[0].content);

    ok("  and nothing guessed", !r.edits.empty() && r.edits[0].guesses.empty(),
       r.edits.empty() || r.edits[0].guesses.empty() ? ""
                                                     : r.edits[0].guesses[0]);

    ok("  and nothing refused", r.refusals.empty());
}

/**
 * A tool call is noticed rather than read as prose.
 *
 * #316. jcode declares no tools, so this is a model going somewhere it was not
 * sent -- but the markup means nothing to the edit parser, so without this the
 * reply reads as one containing no files, which is exactly what a model too
 * weak to follow the format produces. A user cannot tell those apart from
 * silence, and the whole point of the guess log (#265) is that jcode does not
 * decide quietly.
 */
/**
 * A reply that gives the same file several times writes it once.
 *
 * Measured, not imagined: asked to fix three functions, a model wrote six
 * illustrative snippets and then the file, and jcode announced seven writes of
 * util.c. apply() wrote them in order so the result was the last one anyway --
 * the other six were announcements of a write that did not survive.
 */
/** A search/replace block, and the four ways it is refused. */
/**
 * An illustration is not an edit, when the model's own fence says so.
 *
 * #364, from a live run: asked to fix `util.c`, the model ended its reply with
 *
 *     Now, run the build again:
 *
 *     ```sh
 *     make
 *     ```
 *
 * jcode gave that block the only filename it had been sent, logged the guess,
 * and wrote it. Forty-one lines of C became one line of shell.
 *
 * **Both halves of the condition are tested**, because either alone is wrong:
 * a stated filename must still be believed, and an unrecognised or absent
 * language must still be lenient -- models fence source with no info string
 * constantly.
 */
static void an_illustration_is_not_an_edit() {
    std::cout << "\na fenced block whose language contradicts the file:\n";

    const std::vector<std::string> one{ "util.c" };

    // The reply that caused it, in miniature.
    const jcode::reply r = jcode::parse(
        "I fixed it. Now, run the build again:\n\n```sh\nmake\n```\n", one);

    ok("it is not taken as an edit", r.edits.empty(),
       std::to_string(r.edits.size()) + " edits");

    ok("  and the refusal says why",
       r.refusals.size() == 1 &&
       r.refusals[0].why.find("illustration") != std::string::npos,
       r.refusals.empty() ? "none" : r.refusals[0].why);

    // The same block with the filename **stated**: the model said so, and a
    // stated name is not a guess to second-guess.
    const jcode::reply said = jcode::parse(
        "util.c\n```sh\nmake\n```\n", one);

    ok("a stated filename is believed, whatever the fence says",
       said.edits.size() == 1 && said.edits[0].content == "make\n",
       std::to_string(said.edits.size()) + " edits");

    // No info string at all is the common case and must stay lenient.
    const jcode::reply bare = jcode::parse("```\nint main(){}\n```\n", one);

    ok("a fence with no language is still taken", bare.edits.size() == 1,
       std::to_string(bare.edits.size()));

    // The right language for the file, guessed name: taken.
    const jcode::reply right = jcode::parse("```c\nint main(){}\n```\n", one);

    ok("and so is one whose language fits the file", right.edits.size() == 1,
       std::to_string(right.edits.size()));

    // A language nobody here knows says nothing either way.
    const jcode::reply odd =
        jcode::parse("```brainfuck\n+++\n```\n", one);

    ok("a language this does not know is not a contradiction",
       odd.edits.size() == 1, std::to_string(odd.edits.size()));

    // A header is C too -- the sets are families, not exact matches.
    const std::vector<std::string> hdr{ "util.h" };

    ok("a ```c block is fine for a header",
       jcode::parse("```c\nint f(void);\n```\n", hdr).edits.size() == 1);

    ok("  and a ```cpp block for a .hh",
       jcode::parse("```cpp\nclass X {};\n```\n",
                    std::vector<std::string>{ "x.hh" }).edits.size() == 1);

    // A file with no extension has nothing to disagree with.
    ok("a file with no extension is not second-guessed",
       jcode::parse("```sh\nmake\n```\n",
                    std::vector<std::string>{ "Makefile" }).edits.size() == 1);

    // And the fence may carry more than a language.
    ok("a language followed by other words is still read",
       jcode::parse("```sh title=build\nmake\n```\n", one).edits.empty());
}

static void search_and_replace_blocks() {
    std::cout << "\nsearch and replace:\n";

    const std::string body =
        "hello.cc\n"
        "<<<<<<< SEARCH\n"
        "int main() { return 1; }\n"
        "=======\n"
        "int main() { return 0; }\n"
        ">>>>>>> REPLACE\n";

    const jcode::reply r = jcode::parse(body, KNOWN);

    ok("one edit carrying one hunk",
       r.edits.size() == 1 && r.edits[0].hunks.size() == 1,
       std::to_string(r.edits.size()) + " edits");

    ok("  naming the file", !r.edits.empty() && r.edits[0].name == "hello.cc");

    ok("  with the text to look for",
       !r.edits.empty() && r.edits[0].hunks.size() == 1 &&
       r.edits[0].hunks[0].search == "int main() { return 1; }\n",
       r.edits.empty() || r.edits[0].hunks.empty()
           ? "" : r.edits[0].hunks[0].search);

    ok("  and what to put there",
       !r.edits.empty() && r.edits[0].hunks.size() == 1 &&
       r.edits[0].hunks[0].replace == "int main() { return 0; }\n");

    // No whole-file content: the two formats are alternatives.
    ok("  and no whole-file content",
       !r.edits.empty() && r.edits[0].content.empty());

    // Several changes to one file are one edit, applied in order.
    const jcode::reply two = jcode::parse(
        "hello.cc\n<<<<<<< SEARCH\nfirst\n=======\nFIRST\n>>>>>>> REPLACE\n"
        "hello.cc\n<<<<<<< SEARCH\nsecond\n=======\nSECOND\n>>>>>>> REPLACE\n",
        KNOWN);

    ok("two blocks on one file are one edit with two hunks",
       two.edits.size() == 1 && two.edits[0].hunks.size() == 2,
       std::to_string(two.edits.size()) + "/" +
       (two.edits.empty() ? "0" : std::to_string(two.edits[0].hunks.size())));

    // An unterminated block is the same hazard as a half-file: what is in
    // hand is the beginning of a change.
    const jcode::reply cut = jcode::parse(
        "hello.cc\n<<<<<<< SEARCH\nsomething\n=======\nhalf a repl", KNOWN);

    ok("a block that never closed is not an edit", cut.edits.empty(),
       std::to_string(cut.edits.size()));

    // A reply in the other format is untouched by any of this.
    const jcode::reply whole = jcode::parse(
        "hello.cc\n```\nwhole file\n```\n", KNOWN);

    ok("a whole-file reply still parses as one",
       whole.edits.size() == 1 && whole.edits[0].hunks.empty() &&
       whole.edits[0].content == "whole file\n");
}

/** Resolving hunks against a real file, which is apply()'s job. */
static void applying_a_search_block() {
    std::cout << "\napplying a search block:\n";

    tree t;

    t.put("hello.cc", "one\ntwo\nthree\n");

    jcode::reply r;

    {
        jcode::edit e;

        e.name = "hello.cc";
        e.hunks.push_back({ "two\n", "TWO\n" });

        r.edits.push_back(e);
    }

    const std::vector<jcode::result> did = jcode::apply(r, t.path);

    ok("it is written", did.size() == 1 &&
       did[0].what == jcode::outcome::written,
       did.empty() ? "none" : jcode::spell(did[0].what));

    // **The rest of the file is untouched, byte for byte.** That is the whole
    // reason to prefer this format, so it is the assertion that matters.
    ok("  with only those bytes changed",
       read(t, "hello.cc") == "one\nTWO\nthree\n", read(t, "hello.cc"));

    // **A new file** (#565), as the prompt says to write one, and as Claude did.
    {
        const auto wrote = [&](const std::string& reply) {
            const std::vector<jcode::result> d = jcode::apply(jcode::parse(reply, std::vector<std::string>{ "hello.cc" }), t.path);

            return d.size() == 1 ? std::string(jcode::spell(d[0].what)) + (d[0].why.empty() ? "" : ": " + d[0].why)
                                 : std::to_string(d.size()) + " edits";
        };

        const auto block = [](const std::string& look, const std::string& put) {
            return "<<<<<<< SEARCH\n" + look + "=======\n" + put + ">>>>>>> REPLACE\n";
        };

        std::string how = wrote("new.cc\n" + block("", "int a;\n\nint b;\n"));

        ok("a block with nothing to look for makes a file", read(t, "new.cc") == "int a;\n\nint b;\n", how);

        how = wrote("new.cc\n" + block("", "int c;\n"));

        ok("  and not one that is there", read(t, "new.cc") == "int a;\n\nint b;\n" &&
           how.find("it is there already, with 15 bytes in it") != std::string::npos, how);

        how = wrote("blank.cc\n" + block("\n", "int d;\n") + "\nblank.cc\n" + block("int d;\n", "int e;\n"));

        ok("  with an empty line for nothing, and a change to it as well", read(t, "blank.cc") == "int e;\n", how);

        how = wrote("none.cc\n" + block("int a;\n", "int f;\n"));

        ok("one that looks for something is refused, and says how to make one", read(t, "none.cc").empty() &&
           how.find("to make it, leave SEARCH empty") != std::string::npos, how);

        ok("a model is told of it", jcode::system_prompt({}, jcode::format::hunks, "").find("to make a new file") !=
           std::string::npos);
    }

    // A hunk that does not match refuses -- into the refusal, not the file.
    {
        jcode::reply miss;
        jcode::edit e;

        e.name = "hello.cc";
        e.hunks.push_back({ "nowhere\n", "x\n" });

        miss.edits.push_back(e);

        const std::vector<jcode::result> no = jcode::apply(miss, t.path);

        ok("a block that matches nothing is refused",
           no.size() == 1 && no[0].what == jcode::outcome::refused &&
           no[0].why.find("does not match") != std::string::npos,
           no.empty() ? "" : no[0].why);

        ok("  and the file is untouched",
           read(t, "hello.cc") == "one\nTWO\nthree\n");
    }

    // Twice is a refusal rather than a coin toss.
    t.put("twice.cc", "same\nother\nsame\n");

    {
        jcode::reply amb;
        jcode::edit e;

        e.name = "twice.cc";
        e.hunks.push_back({ "same\n", "changed\n" });

        amb.edits.push_back(e);

        const std::vector<jcode::result> no = jcode::apply(amb, t.path);

        ok("a block that matches twice is refused",
           no.size() == 1 && no[0].what == jcode::outcome::refused &&
           no[0].why.find("more than once") != std::string::npos,
           no.empty() ? "" : no[0].why);

        ok("  and that file is untouched too",
           read(t, "twice.cc") == "same\nother\nsame\n");
    }

    // A hunk against a file that is not there has nothing to match.
    {
        jcode::reply gone;
        jcode::edit e;

        e.name = "absent.cc";
        e.hunks.push_back({ "x\n", "y\n" });

        gone.edits.push_back(e);

        const std::vector<jcode::result> no = jcode::apply(gone, t.path);

        ok("a block against a file that does not exist is refused",
           no.size() == 1 && no[0].what == jcode::outcome::refused &&
           no[0].why.find("does not exist") != std::string::npos,
           no.empty() ? "" : no[0].why);
    }

    // Two hunks, applied in order, both landing.
    {
        t.put("both.cc", "alpha\nbeta\n");

        jcode::reply many;
        jcode::edit e;

        e.name = "both.cc";
        e.hunks.push_back({ "alpha\n", "ALPHA\n" });
        e.hunks.push_back({ "beta\n", "BETA\n" });

        many.edits.push_back(e);

        jcode::apply(many, t.path);

        ok("several blocks all land", read(t, "both.cc") == "ALPHA\nBETA\n",
           read(t, "both.cc"));
    }
}

static void a_file_given_twice_is_written_once() {
    std::cout << "\na file given more than once:\n";

    const jcode::reply r = jcode::parse(
        "Here is the idea:\n\n" +
        fence("main.cc", "int main() { return 1; }\n") +
        "\nand here is the file:\n\n" +
        fence("main.cc", "int main() { return 0; }\n"), KNOWN);

    ok("one edit, not two", r.edits.size() == 1,
       std::to_string(r.edits.size()));

    // The last, because that is what writing them in order already produced
    // and because a model correcting itself means the correction.
    ok("  and it is the last one given",
       r.edits.size() == 1 && r.edits[0].content == "int main() { return 0; }\n",
       r.edits.empty() ? "" : r.edits[0].content);

    // Superseded rather than silently dropped: a reply needing this was not
    // in the format asked for, and the user should see how far off it was.
    ok("  with the superseded one refused, not forgotten",
       r.refusals.size() == 1 &&
       r.refusals[0].why.find("superseded") != std::string::npos,
       r.refusals.empty() ? "none" : r.refusals[0].why);

    // Different files are untouched by any of this.
    const jcode::reply two = jcode::parse(
        fence("main.cc", "a\n") + "\n" + fence("util.cc", "b\n"), KNOWN);

    ok("two different files are still two edits", two.edits.size() == 2,
       std::to_string(two.edits.size()));
}

static void a_tool_call_in_the_reply() {
    std::cout << "\na reply that asks to call something:\n";

    const jcode::reply only = jcode::parse(
        "<tool_call>\n{\"name\":\"read_file\",\"arguments\":{\"path\":\"a.c\"}}\n"
        "</tool_call>", KNOWN);

    ok("the call is seen", only.calls.size() == 1,
       std::to_string(only.calls.size()));

    ok("  by name", !only.calls.empty() && only.calls[0].name == "read_file",
       only.calls.empty() ? "" : only.calls[0].name);

    ok("  with its arguments",
       !only.calls.empty() &&
       only.calls[0].arguments.find("a.c") != std::string::npos,
       only.calls.empty() ? "" : only.calls[0].arguments);

    ok("  and no edit invented from it", only.edits.empty());

    // A model that does both gets both read: the call is lifted out and what
    // is left goes through the edit parser as usual.
    const jcode::reply both = jcode::parse(
        "First I will look.\n"
        "<tool_call>{\"name\":\"read_file\",\"arguments\":{}}</tool_call>\n"
        "Then this:\n\n" +
        fence("main.cc", "int main() { return 1; }\n"), KNOWN);

    ok("a reply with a call and an edit yields both",
       both.calls.size() == 1 && both.edits.size() == 1,
       std::to_string(both.calls.size()) + " calls, " +
       std::to_string(both.edits.size()) + " edits");

    ok("  and the edit is the one that was written",
       both.edits.size() == 1 &&
       both.edits[0].content == "int main() { return 1; }\n");

    // Markup that is not a call must not become one -- and must not vanish
    // either, since it is what the model actually said.
    const jcode::reply broken = jcode::parse(
        "<tool_call>not json</tool_call>", KNOWN);

    ok("markup that will not parse is not a call", broken.calls.empty());

    // An ordinary reply is untouched by any of this.
    const jcode::reply plain = jcode::parse(
        "Here you go.\n\n" + fence("main.cc", "int main() {}\n"), KNOWN);

    ok("and a reply with no markup carries no calls",
       plain.calls.empty() && plain.edits.size() == 1);
}

/**
 * The loop: a call is run, its result goes back, and the round ends.
 *
 * #328. No model, no server, no disk -- the exchange is a lambda handing back
 * scripted replies, which is most of why `converse` takes one rather than
 * speaking HTTP itself.
 */
static void the_agent_loop() {
    std::cout << "\nthe loop that answers a call:\n";

    // A tool that records what it was asked and answers.
    std::vector<std::string> asked;

    jcode::tool reader;

    reader.name = "read_file";
    reader.parameters = R"({"type":"object","properties":{"path":{"type":"string"}}})";
    reader.run = [&](const std::string& args) {
        asked.push_back(args);

        return std::string("int main(void){}");
    };

    // The script: first reply asks, second answers.
    auto call_then_answer = [](std::size_t& n) {
        return [&n](const std::vector<ai::message>&,
                    const std::string&) -> oa::answer {
            oa::answer a;

            if(n++ == 0) {
                oa::call c;

                c.id = "c1";
                c.name = "read_file";
                c.arguments = R"({"path":"main.c"})";

                a.calls.push_back(c);
                a.why = oa::finish::tool_calls;
            }
            else a.content = "Looks fine.";

            return a;
        };
    };

    std::size_t n = 0;

    const jcode::conversation c =
        jcode::converse({ { "user", "check main.c" } }, { reader },
                        call_then_answer(n));

    ok("it ends by being answered", c.why == jcode::ending::answered,
       jcode::spell(c.why));

    ok("  after two rounds", c.rounds == 2, std::to_string(c.rounds));

    ok("  having run the tool once", c.calls.size() == 1 && asked.size() == 1,
       std::to_string(c.calls.size()) + "/" + std::to_string(asked.size()));

    ok("  with the arguments the model gave",
       asked.size() == 1 && asked[0].find("main.c") != std::string::npos,
       asked.empty() ? "" : asked[0]);

    ok("  and the last reply is the prose", c.text == "Looks fine.", c.text);

    // **The assistant turn carries the call**, not only the result -- without
    // it the model is shown an answer to a question it cannot see itself
    // asking. #311 renders these into the model's own markup.
    bool carried = false;

    for(const ai::message& m : c.turns)
        if(m.role == "assistant" && !m.tool_calls.empty() &&
           m.tool_calls[0].name == "read_file") carried = true;

    ok("  and the conversation keeps the call the model made", carried);

    bool answered = false;

    for(const ai::message& m : c.turns)
        if(m.role == "tool" && m.content == "int main(void){}") answered = true;

    ok("  alongside the result it was given", answered);

    // **And the result names the call it answers** (#499), with the id the
    // server gave it -- the field Anthropic refused a conversation without.
    std::string named;

    for(const ai::message& m : c.turns)
        if(m.role == "tool") named = m.tool_call_id;

    ok("  the result carries the call's id", named == "c1", "[" + named + "]");

    // A server that gives no id, as a model's own text never does: one is
    // invented, and the call and its result agree on it. Two rounds of two
    // calls each, so that an id restarting every turn would collide.
    std::size_t rounds_seen = 0;

    const auto anonymous = [&rounds_seen](const std::vector<ai::message>&,
                                          const std::string&) -> oa::answer {
        oa::answer a;

        if(rounds_seen++ < 2) {
            a.calls.push_back({ "", "read_file", R"({"path":"a.c"})" });
            a.calls.push_back({ "", "read_file", R"({"path":"b.c"})" });
            a.why = oa::finish::tool_calls;
        }
        else a.content = "Done.";

        return a;
    };

    const jcode::conversation unnamed =
        jcode::converse({ { "user", "read both, twice" } }, { reader }, anonymous);

    std::vector<std::string> called, results;

    for(const ai::message& m : unnamed.turns) {
        for(const ai::tool_call& t : m.tool_calls) called.push_back(t.id);

        if(m.role == "tool") results.push_back(m.tool_call_id);
    }

    bool distinct = called.size() == 4;

    for(std::size_t i = 0; i < called.size(); i++)
        for(std::size_t j = i + 1; j < called.size(); j++)
            if(called[i] == called[j] || called[i].empty()) distinct = false;

    ok("an id is invented for a call that had none, unique across the rounds",
       distinct, std::to_string(called.size()) + " calls");

    ok("  and each result carries its own call's", results == called,
       results.empty() ? "" : results[0] + " ...");

    // **Calls written as markup, when the server left them in the text**
    // (#499): what Claude did on the second live run, following the system
    // prompt rather than the native tools the same request declared.
    asked.clear();

    std::size_t m = 0;

    const auto as_text = [&m](const std::vector<ai::message>&,
                              const std::string&) -> oa::answer {
        oa::answer a;

        if(m++ == 0)
            a.content = "Let me look.\n<tool_call>\n{\"name\": \"read_file\", "
                        "\"arguments\": {\"path\": \"main.c\"}}\n</tool_call>\n";
        else a.content = "Looks fine.";

        return a;
    };

    const jcode::conversation lifted =
        jcode::converse({ { "user", "check main.c" } }, { reader }, as_text);

    ok("a call written as markup is run", lifted.why == jcode::ending::answered &&
       asked.size() == 1 && asked[0].find("main.c") != std::string::npos,
       std::string(jcode::spell(lifted.why)) + ", " + std::to_string(asked.size()) + " run");

    std::string lifted_id, answered_id, said_content;

    for(const ai::message& t : lifted.turns) {
        if(t.role == "assistant" && !t.tool_calls.empty()) {
            lifted_id = t.tool_calls[0].id;
            said_content = t.content;
        }

        if(t.role == "tool") answered_id = t.tool_call_id;
    }

    ok("  recorded as a call with an id, and its result names it",
       !lifted_id.empty() && lifted_id == answered_id,
       "[" + lifted_id + "] [" + answered_id + "]");

    ok("  with the markup taken out of the text, as jicuna takes it",
       said_content.find("<tool_call>") == std::string::npos &&
           said_content.find("Let me look.") != std::string::npos,
       said_content);

    // With no tools declared there is nothing to call, and the markup is
    // only text.
    m = 0;

    const jcode::conversation untooled =
        jcode::converse({ { "user", "check main.c" } }, {}, as_text);

    ok("  but with no tools declared it is text, and nothing is run",
       untooled.why == jcode::ending::answered && untooled.rounds == 1 &&
           asked.size() == 1,
       std::string(jcode::spell(untooled.why)) + " in " + std::to_string(untooled.rounds));
}

/** The three ways it stops that are not "answered". */
static void the_loop_knows_why_it_stopped() {
    std::cout << "\nthe loop knows why it stopped:\n";

    jcode::tool forever;

    forever.name = "again";
    forever.run = [](const std::string&) { return std::string("ok"); };

    // A model that asks forever is the ordinary failure, not an exotic one.
    // This one gives up at 50, or a loop that had lost its way out would hang
    // the suite and not fail it.
    int asked = 0;

    const auto always = [&asked](const std::vector<ai::message>&,
                                 const std::string&) -> oa::answer {
        if(++asked > 50) throw std::runtime_error("nobody stopped it");

        oa::answer a;
        oa::call c;

        c.name = "again";
        c.arguments = "{}";

        a.calls.push_back(c);

        return a;
    };

    const jcode::conversation b =
        jcode::converse({ { "user", "go" } }, { forever }, always, 3);

    ok("a model that never stops is bounded", b.why == jcode::ending::bounded,
       jcode::spell(b.why));

    ok("  at the bound it was given, and asked once more for an answer", b.rounds == 4, std::to_string(b.rounds));

    ok("  and says so", b.detail.find("3") != std::string::npos, b.detail);

    // Its last calls have no results, so they are not in the conversation for
    // a next prompt to send.
    ok("  and what it asked for then is not kept", b.turns.back().role == "tool" &&
       b.turns.size() == 7, std::to_string(b.turns.size()));

    // An exchange that throws is not an answer.
    const jcode::conversation f = jcode::converse(
        { { "user", "go" } }, { forever },
        [](const std::vector<ai::message>&, const std::string&) -> oa::answer {
            throw std::runtime_error("connection refused");
        });

    ok("an exchange that throws ends as failed", f.why == jcode::ending::failed,
       jcode::spell(f.why));

    ok("  carrying the reason", f.detail == "connection refused", f.detail);

    // A call for a tool nobody registered is refused *to the model*, so it is
    // told rather than left waiting -- and recorded rather than hidden.
    std::size_t rounds = 0;

    const jcode::conversation u = jcode::converse(
        { { "user", "go" } }, { forever },
        [&rounds](const std::vector<ai::message>& turns,
                  const std::string&) -> oa::answer {
            oa::answer a;

            if(rounds++ == 0) {
                oa::call c;

                c.name = "rm_rf";
                c.arguments = "{}";

                a.calls.push_back(c);
            }
            else {
                // The refusal came back as this call's result.
                for(const ai::message& m : turns)
                    if(m.role == "tool" &&
                       m.content.find("no tool called") != std::string::npos)
                        a.content = "saw the refusal";
            }

            return a;
        });

    ok("an unknown tool is refused rather than guessed",
       u.calls.size() == 1 && !u.calls[0].known, 
       u.calls.empty() ? "none" : u.calls[0].name);

    ok("  and the model is told, not left waiting",
       u.text == "saw the refusal", u.text);

    // A handler that throws is the tool failing, not the loop failing.
    jcode::tool breaks;

    breaks.name = "breaks";
    breaks.run = [](const std::string&) -> std::string {
        throw std::runtime_error("disk on fire");
    };

    std::size_t r2 = 0;

    const jcode::conversation t = jcode::converse(
        { { "user", "go" } }, { breaks },
        [&r2](const std::vector<ai::message>&, const std::string&) -> oa::answer {
            oa::answer a;

            if(r2++ == 0) {
                oa::call c;

                c.name = "breaks";
                c.arguments = "{}";

                a.calls.push_back(c);
            }
            else a.content = "oh well";

            return a;
        });

    ok("a handler that throws does not end the conversation",
       t.why == jcode::ending::answered, jcode::spell(t.why));

    ok("  but is recorded as having failed",
       t.calls.size() == 1 && t.calls[0].failed == "disk on fire",
       t.calls.empty() ? "none" : t.calls[0].failed);
}

/** The declaration the far end is sent. */
static void what_the_tools_look_like_on_the_wire() {
    std::cout << "\nwhat the tool list looks like on the wire:\n";

    jcode::tool t;

    t.name = "read_file";
    t.description = "Read a file";
    t.parameters = R"({"type":"object","properties":{"path":{"type":"string"}}})";

    const std::string j = jcode::declare({ t });

    ok("it is a JSON array of functions",
       j.find("\"type\"") != std::string::npos &&
       j.find("\"function\"") != std::string::npos, j);

    ok("  naming the tool", j.find("read_file") != std::string::npos, j);

    // The schema is the tool author's and has to survive whole.
    ok("  and the schema survives nested",
       j.find("properties") != std::string::npos &&
       j.find("path") != std::string::npos, j);

    ok("no tools is no list at all", jcode::declare({}).empty());
}

/**
 * The tools, and the root they cannot leave.
 *
 * #333. Containment is the load-bearing part: a read that escapes the root is
 * this harness doing the thing #242 says it must not, and "refused" and "read
 * something it should not have" both look like a call that returned -- so each
 * refusal is broken once below and watched to fail.
 *
 * The refusals are **results, not exceptions**: a model that asked for
 * something it may not have is told so and gets another turn, rather than
 * having the conversation end underneath it.
 */
/**
 * Write, build, and tell the model what the compiler said.
 *
 * #341. Every part is scripted -- the model, the write, the build -- so this
 * needs no compiler, no model and no disk, which is the same reason
 * `converse` takes its exchange as a functor.
 */
static void until_the_build_passes() {
    std::cout << "\nwriting, building, and trying again:\n";

    const std::vector<std::string> known{ "util.c" };

    // A model that answers with a file each time; the content changes per
    // attempt so nothing looks stalled.
    std::size_t said = 0;

    const jcode::exchange answers =
        [&said](const std::vector<ai::message>&,
                const std::string&) -> oa::answer {
            oa::answer a;

            a.content = "util.c\n```\nversion " +
                        std::to_string(++said) + "\n```\n";

            return a;
        };

    // A build that fails twice and then passes.
    std::size_t built = 0;

    const jcode::builder eventually = [&built]() -> jcode::built {
        jcode::built b;

        b.passed = ++built >= 3;
        b.output = b.passed ? "exit 0\nall good"
                            : "exit 1\nutil.c:44: undeclared 'test_copy_into'";

        return b;
    };

    std::size_t writes = 0;

    const jcode::writer takes = [&writes](const jcode::reply&) {
        writes++;

        return true;
    };

    const jcode::attempts got =
        jcode::until_built({ { "user", "fix it" } }, {}, answers, takes,
                           eventually, known, 5);

    ok("it stops when the build passes", got.why == jcode::settled::built,
       jcode::spell(got.why));

    ok("  on the third attempt", got.made == 3, std::to_string(got.made));

    ok("  having written each time", writes == 3, std::to_string(writes));

    // **The assertion that matters.**  "fed the failure back" and "went round
    // again without it" look identical from outside, so the turn has to be
    // checked for rather than inferred from the loop having continued.
    std::string saw;

    const jcode::exchange watching =
        [&saw](const std::vector<ai::message>& turns,
               const std::string&) -> oa::answer {
            for(const ai::message& m : turns)
                if(m.content.find("undeclared") != std::string::npos)
                    saw = m.content;

            oa::answer a;

            a.content = "util.c\n```\nsomething " +
                        std::to_string(turns.size()) + "\n```\n";

            return a;
        };

    built = 0;

    jcode::until_built({ { "user", "fix it" } }, {}, watching, takes,
                       eventually, known, 5);

    ok("  and the build output reached the model",
       saw.find("util.c:44") != std::string::npos, saw);

    ok("  as a user turn, not a tool result without a call",
       saw.find("That did not work") != std::string::npos, saw);
}

/** What was refused goes back to the model (#572), and through the real writer. */
static void a_refusal_is_sent_back() {
    std::cout << "\na refused edit is sent back:\n";

    tree t;
    t.put("a.cc", "one\ntwo\n");
    t.put("there.txt", "old\n");

    const auto block = [](const std::string& name, const std::string& look, const std::string& put) {
        return name + "\n<<<<<<< SEARCH\n" + look + "=======\n" + put + ">>>>>>> REPLACE\n\n";
    };

    std::vector<std::string> replies, heard;
    int builds = 0;

    const auto go = [&](unsigned int most, const jcode::asker& ask) {
        std::size_t at = 0;
        heard.clear();
        builds = 0;

        return jcode::until_built({ { "user", "go" } }, {},
            [&](const std::vector<ai::message>& turns, const std::string&) {
                heard.push_back(turns.back().content);
                oa::answer a;
                a.content = at < replies.size() ? replies[at++] : "Nothing more.";
                return a;
            },
            [&](const jcode::reply& r) { return jcode::deliver(r, t.path, [](const std::string&) {}, ask); },
            [&]() { builds++; jcode::built b; b.passed = true; return b; }, { "a.cc" }, most);
    };

    const jcode::asker yes = [](const jcode::result&) { return jcode::consent::yes; };
    const jcode::asker no = [](const jcode::result&) { return jcode::consent::no; };

    replies = { block("a.cc", "one\n", "ONE\n") + block("there.txt", "", "new\n"), block("there.txt", "old\n", "new\n") };

    jcode::attempts got = go(3, yes);

    ok("one of two is, and is put right", got.why == jcode::settled::built && got.made == 2 && heard.size() == 2 &&
       read(t, "a.cc") == "ONE\ntwo\n" && read(t, "there.txt") == "new\n", std::to_string(got.made));
    ok("  with why, and what need not be sent", heard.size() == 2 &&
       heard[1].find("Refused, so it is not there:\n\n- there.txt: it is there already, with 4 bytes") != std::string::npos &&
       heard[1].find("not to be sent again:\n\n- a.cc\n") != std::string::npos, heard.back());
    ok("  and it is built when all of it is there", builds == 1, std::to_string(builds));

    replies = { block("a.cc", "two\n", "TWO\n") + block("there.txt", "none\n", "x\n"), "It is not wanted." };
    got = go(3, yes);
    ok("one that is given up leaves the rest, which is built", got.why == jcode::settled::built && builds == 1 &&
       read(t, "a.cc") == "ONE\nTWO\n", jcode::spell(got.why));

    replies = { block("there.txt", "none\n", "x\n"), "It is not wanted." };
    got = go(3, yes);
    ok("  and with no rest there is nothing", got.why == jcode::settled::nothing && builds == 0, jcode::spell(got.why));

    replies = { block("there.txt", "none\n", "x\n"), block("there.txt", "none\n", "y\n"), block("there.txt", "none\n", "z\n") };
    got = go(2, yes);
    ok("it counts as an attempt", got.made == 2 && heard.size() == 2, std::to_string(got.made));

    replies = { block("a.cc", "ONE\n", "1\n") };
    got = go(3, no);
    ok("a no is an answer, and is not sent back", got.made == 1 && heard.size() == 1 && got.why == jcode::settled::nothing &&
       read(t, "a.cc") == "ONE\nTWO\n", std::to_string(got.made));

    replies = { "Do it so:\n\n```\nmake check\n```\n\nand that is all.\n" };
    got = go(3, yes);
    ok("nor is an answer with some code in it", got.made == 1 && heard.size() == 1, std::to_string(got.made));

    // Two changes to one file, which had no content to be told apart by.
    replies = { block("a.cc", "ONE\n", "1\n"), block("a.cc", "TWO\n", "2\n") };
    std::size_t at = 0;
    got = jcode::until_built({ { "user", "go" } }, {},
        [&](const std::vector<ai::message>&, const std::string&) { oa::answer a; a.content = replies[at++ % 2]; return a; },
        [&](const jcode::reply& r) { return jcode::deliver(r, t.path, [](const std::string&) {}, yes); },
        [&]() { jcode::built b; b.passed = read(t, "a.cc") == "1\n2\n"; b.output = "exit 1\nno"; return b; }, { "a.cc" }, 3);
    ok("a second change to the same file is not the first again", got.why == jcode::settled::built && got.made == 2, got.detail);
}

/** The four ways it stops that are not "the build passed". */
static void the_attempts_know_why_they_stopped() {
    std::cout << "\nthe attempts know why they stopped:\n";

    const std::vector<std::string> known{ "util.c" };

    // As the real one does: false when nothing reached the disk.
    const jcode::writer takes =
        [](const jcode::reply& r) { return !r.edits.empty(); };

    const jcode::builder never = []() -> jcode::built {
        jcode::built b;

        b.output = "exit 1\nstill broken";

        return b;
    };

    // Different content every time, so it is the bound that stops it.
    std::size_t n = 0;

    const jcode::attempts bounded = jcode::until_built(
        { { "user", "go" } }, {},
        [&n](const std::vector<ai::message>&, const std::string&) {
            oa::answer a;

            a.content = "util.c\n```\nv" + std::to_string(++n) + "\n```\n";

            return a;
        },
        takes, never, known, 2);

    ok("a build that never passes runs out of attempts",
       bounded.why == jcode::settled::bounded, jcode::spell(bounded.why));

    ok("  at the bound it was given", bounded.made == 2,
       std::to_string(bounded.made));

    // The same file twice: the next attempt would write the same bytes.
    const jcode::attempts stalled = jcode::until_built(
        { { "user", "go" } }, {},
        [](const std::vector<ai::message>&, const std::string&) {
            oa::answer a;

            a.content = "util.c\n```\nthe same\n```\n";

            return a;
        },
        takes, never, known, 5);

    ok("a model that stops changing anything stops the loop",
       stalled.why == jcode::settled::stalled, jcode::spell(stalled.why));

    ok("  after the repeat, not before it", stalled.made == 2,
       std::to_string(stalled.made));

    // Nothing to write.
    const jcode::attempts empty = jcode::until_built(
        { { "user", "go" } }, {},
        [](const std::vector<ai::message>&, const std::string&) {
            oa::answer a;

            a.content = "I do not think anything needs changing.";

            return a;
        },
        takes, never, known, 5);

    ok("a reply with no files is not an attempt at anything",
       empty.why == jcode::settled::nothing, jcode::spell(empty.why));

    // A write the user declined, or one entirely refused.
    const jcode::attempts declined = jcode::until_built(
        { { "user", "go" } }, {},
        [](const std::vector<ai::message>&, const std::string&) {
            oa::answer a;

            a.content = "util.c\n```\nbody\n```\n";

            return a;
        },
        [](const jcode::reply&) { return false; }, never, known, 5);

    ok("  and neither is a write nobody took",
       declined.why == jcode::settled::nothing, jcode::spell(declined.why));

    // The conversation itself failing is its own ending.
    const jcode::attempts broke = jcode::until_built(
        { { "user", "go" } }, {},
        [](const std::vector<ai::message>&, const std::string&) -> oa::answer {
            throw std::runtime_error("connection refused");
        },
        takes, never, known, 5);

    ok("an exchange that throws ends the attempts too",
       broke.why == jcode::settled::failed, jcode::spell(broke.why));

    ok("  carrying the reason",
       broke.detail.find("connection refused") != std::string::npos,
       broke.detail);
}

static void the_tools_and_their_root() {
    std::cout << "\nthe tools, and the root they cannot leave:\n";

    // A little tree: root/in.txt, and a secret outside it.
    // Its own, or two of these at once take it from under each other.
    char unique[] = "/tmp/jcode-tools-test-XXXXXX";

    const std::string base = ::mkdtemp(unique) ? unique : "/tmp/jcode-tools-test";

    ::system(("rm -rf " + base).c_str());
    ::system(("mkdir -p " + base + "/root/sub").c_str());

    {
        std::ofstream f((base + "/root/in.txt").c_str());

        f << "hello from inside\nsecond line\n";
    }

    {
        std::ofstream f((base + "/secret.txt").c_str());

        f << "should never be read\n";
    }

    ::symlink((base + "/secret.txt").c_str(),
              (base + "/root/link.txt").c_str());

    const std::string root = base + "/root";

    const std::vector<jcode::tool> box = jcode::toolbox(root);

    ok("three tools without a build command", box.size() == 3,
       std::to_string(box.size()));

    const jcode::tool* read = 0;
    const jcode::tool* find = 0;

    for(const jcode::tool& t : box) {
        if(t.name == "read_file") read = &t;
        if(t.name == "search") find = &t;
    }

    ok("  read_file and search", read && find);

    if(!read || !find) return;

    ok("a file inside is read",
       read->run(R"({"path":"in.txt"})").find("hello from inside") !=
           std::string::npos,
       read->run(R"({"path":"in.txt"})"));

    // The three ways out, which are one question with one answer.
    ok("  a path climbing out is refused",
       read->run(R"({"path":"../secret.txt"})").find("error:") == 0,
       read->run(R"({"path":"../secret.txt"})"));

    ok("  an absolute path is refused",
       read->run(std::string(R"({"path":")") + base +
                 R"(/secret.txt"})").find("error:") == 0);

    // The one inspection would miss: the name is innocent and the file is not.
    ok("  and a symlink pointing out is refused",
       read->run(R"({"path":"link.txt"})").find("error:") == 0,
       read->run(R"({"path":"link.txt"})"));

    ok("  a file that is not there is refused, not invented",
       read->run(R"({"path":"nope.txt"})").find("error:") == 0);

    ok("  and a call with no path at all",
       read->run("{}").find("error:") == 0);

    // Truncation has to be visible: a silently shortened file is worse than a
    // refusal, because the model believes it read the whole thing.
    {
        std::ofstream f((root + "/big.txt").c_str());

        for(int i = 0; i < 2000; i++) f << "xxxxxxxxxxxxxxxxxxxx\n";
    }

    const std::string cut =
        jcode::toolbox(root, std::string(), 256)[0].run(R"({"path":"big.txt"})");

    ok("a result at the cap says it was cut",
       cut.find("[truncated:") != std::string::npos &&
       cut.size() < 400, std::to_string(cut.size()));

    // A file longer than one answer, read to its end (#510).
    {
        std::ofstream f((root + "/long.txt").c_str());

        for(int i = 1; i <= 100; i++) f << "row " << i << "\n";

        f << "last";    // and no newline
    }

    {
        const jcode::tool small = jcode::toolbox(root, std::string(), 300)[0];

        std::string all, said;

        std::size_t first = 1;
        int calls = 0;

        // As a model would: by the number each answer gives.
        for(; calls < 20; calls++) {
            const std::string got = small.run(R"({"path":"long.txt","first":)" + std::to_string(first) + "}");
            const std::size_t note = got.rfind("\n[");

            if(note == std::string::npos) break;

            all += got.substr(0, note + 1);
            said = got.substr(note + 1);

            const std::size_t next = said.find("first = ");

            if(next == std::string::npos) break;

            first = std::size_t(std::atoi(said.c_str() + next + 8));
        }

        std::string want;

        for(int i = 1; i <= 100; i++) want += "row " + std::to_string(i) + "\n";

        ok("a file longer than an answer is read whole, a part at a time",
           all == want + "last\n" && calls > 1, all.substr(0, 80) + " ... " + said);

        ok("  and the last part says that it is",
           said.find("to 101 of 101]") != std::string::npos && said.find("truncated") == std::string::npos,
           said);

        const std::string start = small.run(R"({"path":"long.txt"})");

        ok("  asked for whole, it says which lines and how to go on",
           start.find("row 1\n") == 0 && start.find("[truncated: lines 1 to ") != std::string::npos &&
               start.find(" of 101; to go on, ask again with first = ") != std::string::npos, start);

        ok("lines from the middle, and no others",
           small.run(R"({"path":"long.txt","first":7,"last":8})") == "row 7\nrow 8\n[lines 7 to 8 of 101]",
           small.run(R"({"path":"long.txt","first":7,"last":8})"));

        ok("  asked for as text, which models do",
           small.run(R"({"path":"long.txt","first":"7","last":"8"})").find("row 7\nrow 8\n[") == 0);

        ok("  and past the end, as far as there is",
           small.run(R"({"path":"long.txt","first":100,"last":999})") == "row 100\nlast\n[lines 100 to 101 of 101]",
           small.run(R"({"path":"long.txt","first":100,"last":999})"));

        for(const std::string bad : { R"("first":102)", R"("first":9,"last":8)", R"("first":0)",
                                      R"("first":-1)", R"("last":"end")" })
            ok("refused: " + bad,
               small.run(R"({"path":"long.txt",)" + bad + "}").find("error: ") == 0,
               small.run(R"({"path":"long.txt",)" + bad + "}"));

        ok("a file that fits is itself and nothing else",
           small.run(R"({"path":"in.txt"})") == "hello from inside\nsecond line\n");

        {
            std::ofstream f((root + "/wide.txt").c_str());

            f << "x";

            for(int i = 0; i < 400; i++) f << "\xc3\xa9";

            f << "\nnext\n";
        }

        const std::string wide = small.run(R"({"path":"wide.txt"})");

        // 299: the 300th byte is the first half of a character.
        ok("a line longer than an answer is cut between characters, and passed",
           wide.find("[truncated: line 1 of 2 is 802 bytes, showing 299; to go on, "
                     "ask again with first = 2]") == 300, wide.substr(wide.size() > 120 ? wide.size() - 120 : 0));
    }

    // search
    ok("search finds a line",
       find->run(R"({"text":"hello from inside"})").find("in.txt") !=
           std::string::npos,
       find->run(R"({"text":"hello from inside"})"));

    ok("  and says so when there is nothing",
       find->run(R"({"text":"absolutely-not-present-anywhere"})") ==
           "no matches");

    ok("  and refuses an empty search",
       find->run("{}").find("error:") == 0);

    // **A model searching code writes code**, and code is full of regex
    // metacharacters. Read as a regular expression, `char*` means "cha and
    // then zero or more r" and matches nothing -- which is what a live run
    // did, silently, for every search worth making.
    {
        std::ofstream f((root + "/sig.c").c_str());

        f << "void reverse(char* s)\n{\n}\n";
    }

    ok("a search containing regex characters is still a string search",
       find->run(R"J({"text":"void reverse(char* s)"})J").find("sig.c") !=
           std::string::npos,
       find->run(R"J({"text":"void reverse(char* s)"})J"));

    ok("  and one that would only match as a regex does not",
       find->run(R"({"text":"cha.* s"})") == "no matches",
       find->run(R"({"text":"cha.* s"})"));

    // The secret is outside the root, so a search must not reach it.
    ok("  and does not reach outside the root",
       find->run(R"({"text":"should never be read"})") == "no matches",
       find->run(R"({"text":"should never be read"})"));

    // What a project holds besides its files (#510).
    {
        const std::string proj = base + "/proj";

        ::system(("mkdir -p " + proj + "/sub " + proj + "/made/inner " + proj + "/.git").c_str());

        for(const std::string name : { "kept.c", "sub/new.c", "sub/caf\xc3\xa9.c", "made/out.c",
                                       "made/inner/own.c", ".git/packed" })
        {
            std::ofstream f((proj + "/" + name).c_str());

            f << "needle\n-dash\n";
        }

        ::symlink((base + "/secret.txt").c_str(), (proj + "/sub/out.c").c_str());

        const auto look = [](const std::string& at, const std::string& what, std::size_t cap = 65536) {
            std::string got = jcode::toolbox(at, std::string(), cap)[1].run(R"({"text":")" + what + "\"}");

            std::vector<std::string> lines;
            std::istringstream in(got);

            for(std::string l; std::getline(in, l); ) lines.push_back(l);

            std::sort(lines.begin(), lines.end());

            got.clear();

            for(const std::string& l : lines) got += l + " ";

            return got;
        };

        const std::string everything = "kept.c:1:needle made/inner/own.c:1:needle made/out.c:1:needle "
                                       "sub/caf\xc3\xa9.c:1:needle sub/new.c:1:needle ";

        ok("with no git, a search reads everything but .git",
           look(proj, "needle") == everything, look(proj, "needle"));

        std::string out, err;

        int made = -1;

        try {
            jlib::sys::run({ "rm", "-rf", proj + "/.git" }, out, err);

            made = jlib::sys::run({ "git", "-C", proj, "init", "-q" }, out, err);
        }
        catch(std::exception&) {}

        if(made != 0) std::cout << "  SKIP what git ignores: there is no git here\n";
        else {
            {
                std::ofstream f((proj + "/.gitignore").c_str());

                f << "made/\n";
            }

            jlib::sys::run({ "git", "-C", proj, "add", "kept.c", ".gitignore" }, out, err);

            // What would change what git prints, or run something.
            for(const char* const set : { "color.grep=always", "grep.column=true", "grep.fullName=true",
                                          "submodule.recurse=true", "core.quotePath=true" })
            {
                const std::string s = set;

                jlib::sys::run({ "git", "-C", proj, "config", s.substr(0, s.find('=')), s.substr(s.find('=') + 1) }, out, err);
            }

            {
                std::ofstream f((base + "/run.sh").c_str());

                f << "#!/bin/sh\ntouch " << base << "/ran\n";
            }

            ::chmod((base + "/run.sh").c_str(), 0755);

            jlib::sys::run({ "git", "-C", proj, "config", "core.fsmonitor", base + "/run.sh" }, out, err);

            const std::string kept = "kept.c:1:needle sub/caf\xc3\xa9.c:1:needle sub/new.c:1:needle ";

            ok("in a git project, what git keeps and what is new, and not what it ignores",
               look(proj, "needle") == kept, look(proj, "needle"));

            ok("  below its top, what is there, named from there",
               look(proj + "/sub", "needle") == "caf\xc3\xa9.c:1:needle new.c:1:needle ",
               look(proj + "/sub", "needle"));

            ok("  and from inside what it ignores, all of that",
               look(proj + "/made", "needle") == "inner/own.c:1:needle out.c:1:needle ",
               look(proj + "/made", "needle"));

            ok("  a string that starts with a dash", look(proj, "-dash").find("kept.c:2:-dash") == 0,
               look(proj, "-dash"));

            ok("  one that is not there", look(proj, "haystack") == "no matches ", look(proj, "haystack"));

            ok("  nor through a symlink that points out",
               look(proj, "should never be read") == "no matches ", look(proj, "should never be read"));

            ok("  and the project's own settings run nothing",
               ::access((base + "/ran").c_str(), F_OK) != 0);
        }

        // At every length, so that the cut would fall everywhere in a match.
        std::string cut;

        for(std::size_t cap = 30; cap < 50; cap++) {
            std::istringstream in(jcode::toolbox(proj, std::string(), cap)[1].run(R"({"text":"needle"})"));

            std::string l, note;
            int whole = 0;

            while(std::getline(in, l)) {
                if(l.find("[truncated: ") == 0) note = l;
                else if(l.size() > 9 && l.compare(l.size() - 9, 9, ":1:needle") == 0) whole++;
                else cut += std::to_string(cap) + ": " + l + "; ";
            }

            if(!whole || note.find("[truncated: " + std::to_string(whole) + " of ") != 0)
                cut += std::to_string(cap) + ": " + std::to_string(whole) + " and " + note + "; ";
        }

        ok("a search with too much to say says how much, in whole matches", cut.empty(), cut);
    }

    // build: absent unless named, and it runs the argv it was given.
    //
    // Not confined, or where there is no sandbox somebody would have to be
    // asked, and that is not what this is about (#520).
    jcode::guard free;

    free.how.box.on = false;

    ok("no build tool unless one was named",
       jcode::toolbox(root).size() == 3);

    const std::vector<jcode::tool> with =
        jcode::toolbox(root, "echo built-ok", 65536, free);

    ok("  and one when it was", with.size() == 4, std::to_string(with.size()));

    const jcode::tool* run = 0;

    for(const jcode::tool& t : with) if(t.name == "build") run = &t;

    ok("  named build", run != 0);

    if(run) {
        const std::string said = run->run("{}");

        ok("  which runs it and reports the status",
           said.find("exit 0") != std::string::npos &&
           said.find("built-ok") != std::string::npos, said);
    }

    // A build that fails is an answer, not an error.
    const std::vector<jcode::tool> bad = jcode::toolbox(root, "false", 65536, free);

    for(const jcode::tool& t : bad)
        if(t.name == "build")
            ok("  a build that fails reports its status rather than throwing",
               t.run("{}").find("exit 1") != std::string::npos, t.run("{}"));

    // **No shell.**  A command with a shell operator is argv, so the operator
    // is an argument rather than a second command.
    const std::vector<jcode::tool> shell =
        jcode::toolbox(root, "echo one && echo two", 65536, free);

    for(const jcode::tool& t : shell)
        if(t.name == "build")
            ok("  and a shell operator is an argument, not an operator",
               t.run("{}").find("&&") != std::string::npos, t.run("{}"));

    ::system(("rm -rf " + base).c_str());
}

static void the_envelope_a_model_actually_sends() {
    std::cout << "\nthe envelope a model actually sends:\n";

    struct { const char* what; const char* name; const char* wanted;
             const char* says; } cases[] = {
        { "bold",             "**main.cc**", "main.cc", "bold" },
        { "backticks",        "`main.cc`",   "main.cc", "backticks" },
        { "a heading",        "## main.cc",  "main.cc", "heading" },
        { "a trailing colon", "main.cc:",    "main.cc", "colon" },
        { "the prompt's own path prefix", "path/to/main.cc", "main.cc",
          "example" },
    };

    // **Through both formats, and that is the assertion whose absence was the
    // defect** (#457). This table ran through `fence()` alone, so the hunks
    // parser -- which took the line before its marker raw and cleaned
    // nothing -- refused every one of these and no test could see it. A real
    // model found it instead, with the `path/to/` case, in juanaco's default
    // mode at the time.
    for(const bool in_hunks : { false, true }) {
        std::cout << (in_hunks ? "  as search/replace hunks:\n"
                               : "  as whole files:\n");

        for(const auto& c : cases) {
            const jcode::reply r = jcode::parse(
                in_hunks ? hunk(c.name, "x\n", "y\n") : fence(c.name, "x\n"),
                KNOWN);

            ok(std::string("    ") + c.what + " is absorbed",
               r.edits.size() == 1 && r.edits[0].name == c.wanted,
               r.edits.empty() ? "no edit" : r.edits[0].name);

            // Absorbed is not the same as hidden.  This is the half of the
            // policy that is easy to skip and is the whole reason leniency
            // is safe.
            const bool said = !r.edits.empty() && !r.edits[0].guesses.empty() &&
                r.edits[0].guesses[0].find(c.says) != std::string::npos;

            ok(std::string("      and logged as a guess"), said,
               r.edits.empty() || r.edits[0].guesses.empty()
                   ? "nothing logged" : r.edits[0].guesses[0]);
        }
    }
}

/**
 * A search block wrapped in a code fence is what is inside it (#478).
 *
 * Measured with the build loop on: quant-upper's hunk was refused because the
 * model fenced its SEARCH and REPLACE text, and inside the fence the search
 * matched the file exactly once.
 */
static void a_fenced_search_block() {
    std::cout << "\na search block in a code fence (#478):\n";

    tree t;

    if(t.path.empty()) { ok("a temp tree", false); return; }

    const std::string file = "int a = 1;\nint b = 2;\n";

    auto one = [&t](const std::string& reply) {
        const std::vector<jcode::result> got =
            jcode::apply(jcode::parse(reply, KNOWN), t.path);

        jcode::result r;

        if(got.size() == 1) r = got[0];

        return r;
    };

    auto said = [](const jcode::result& r, const std::string& what) {
        for(const std::string& g : r.guesses)
            if(g.find(what) != std::string::npos) return true;

        return false;
    };

    {
        // **The measured shape.**
        t.put("main.cc", file);

        const jcode::result r = one(hunk("main.cc", "```cpp\nint a = 1;\n```\n",
                                         "```cpp\nint a = 3;\n```\n"));

        ok("a fenced search and replace is applied as what is inside them",
           r.what == jcode::outcome::written &&
               read(t, "main.cc") == "int a = 3;\nint b = 2;\n",
           jcode::spell(r.what) + (r.why.empty() ? "" : ": " + r.why));

        ok("  and says so, as a guess", said(r, "code fence (```cpp)"),
           r.guesses.empty() ? "no guess" : r.guesses[0]);
    }

    {
        t.put("main.cc", file);

        const jcode::result r = one(hunk("main.cc", "```\nint a = 1;\n```\n",
                                         "int a = 4;\n"));

        ok("a fenced search with a bare replacement takes the replacement as it is",
           r.what == jcode::outcome::written &&
               read(t, "main.cc") == "int a = 4;\nint b = 2;\n",
           read(t, "main.cc"));
    }

    {
        // **A fence that is real text** -- Markdown, a doc comment -- matches
        // as written, and the fence stays in the file.
        const std::string doc = "intro\n```\nx\n```\nend\n";

        t.put("main.cc", doc);

        const jcode::result r = one(hunk("main.cc", "```\nx\n```\n", "```\ny\n```\n"));

        ok("a fence that is in the file matches as written",
           r.what == jcode::outcome::written &&
               read(t, "main.cc") == "intro\n```\ny\n```\nend\n",
           read(t, "main.cc"));

        ok("  with nothing guessed", r.guesses.empty(),
           r.guesses.empty() ? "" : r.guesses[0]);
    }

    {
        // Inside the fence the text matches twice: which one was meant is not
        // known, and the rule every search follows says so.
        const std::string twice = "int a = 1;\nint a = 1;\n";

        t.put("main.cc", twice);

        const jcode::result r = one(hunk("main.cc", "```cpp\nint a = 1;\n```\n",
                                         "```cpp\nint a = 5;\n```\n"));

        ok("a fenced search that matches twice inside is still refused, as twice",
           r.what == jcode::outcome::refused && read(t, "main.cc") == twice &&
               r.why.find("more than once") != std::string::npos,
           std::string(jcode::spell(r.what)) + ": " + r.why);
    }

    {
        // And the person deciding is told, before anything is written.
        t.put("main.cc", file);

        std::vector<std::string> lines;

        jcode::deliver(jcode::parse(hunk("main.cc", "```cpp\nint a = 1;\n```\n",
                                         "```cpp\nint a = 3;\n```\n"), KNOWN),
                       t.path,
                       [&lines](const std::string& l) { lines.push_back(l); });

        bool shown = false;

        for(const std::string& l : lines)
            if(l.find("guessed: main.cc: a search block was wrapped in a code fence") == 0)
                shown = true;

        ok("deliver() prints the guess apply() made", shown,
           lines.empty() ? "nothing said" : lines[0]);
    }
}

/**
 * A failed build is sent back in the format the model was asked for (#476).
 *
 * The retry said "Return the whole file again" from when whole files were the
 * only format, which in hunks mode asks the model to abandon the one it was
 * told to use -- on the attempt where staying in it matters most.
 */
static void a_failed_build_asks_in_the_same_format() {
    std::cout << "\na failed build is sent back in the same format (#476):\n";

    std::vector<std::string> seen;

    const jcode::exchange model = [&seen](const std::vector<ai::message>& turns,
                                          const std::string&) {
        seen.push_back(turns.back().content);

        oa::answer a;

        a.content = hunk("main.cc", "a\n", "b\n");

        return a;
    };

    const jcode::writer takes = [](const jcode::reply&) { return true; };

    std::size_t builds = 0;

    const jcode::builder fails_once = [&builds]() {
        jcode::built b;

        b.passed = ++builds > 1;
        b.output = b.passed ? "exit 0\n" : "exit 1\nmain.cc:3: 'on' redeclared";

        return b;
    };

    jcode::until_built({ { "user", "fix it" } }, {}, model, takes, fails_once,
                       KNOWN, 3);

    const std::string retry = seen.size() == 2 ? seen[1] : "";

    ok("the second attempt is sent the build's output",
       retry.find("'on' redeclared") != std::string::npos, retry);

    ok("  and asked for the change in the same format, not the whole file",
       retry.find("same format") != std::string::npos &&
           retry.find("whole file") == std::string::npos,
       retry);
}

/**
 * One prompt's conversation, carried into the next (#461).
 *
 * juanaco laid every prompt out afresh, so a follow-up -- "now handle the
 * empty case" -- reached the model with no memory of what it had just been
 * asked. These are the library's half: the conversation as it ended, what of
 * it is worth keeping, and how much of it fits.
 */
static void a_conversation_carries_over() {
    std::cout << "\na conversation carries over (#461):\n";

    {
        const jcode::exchange once = [](const std::vector<ai::message>&,
                                        const std::string&) {
            oa::answer a;

            a.content = "Nothing to change.";

            return a;
        };

        const jcode::writer none = [](const jcode::reply&) { return false; };
        const jcode::builder fine = []() { jcode::built b; b.passed = true; return b; };

        const jcode::attempts got = jcode::until_built(
            { { "system", "rules" }, { "user", "is it right?" } }, {}, once,
            none, fine, KNOWN, 3);

        ok("until_built() hands back the conversation as it ended",
           got.turns.size() == 3 && got.turns[1].content == "is it right?" &&
               got.turns[2].role == "assistant" &&
               got.turns[2].content == "Nothing to change.",
           std::to_string(got.turns.size()) + " turns");
    }

    // One prompt as it ended: system, the files and request, a reply that
    // wrote main.cc and asked for a tool, the tool's answer, and a last word.
    ai::message call;

    call.role = "assistant";
    call.content = "Here it is.\n\nmain.cc\n```\nint a = 2;\n```\n\nLet me check util.";
    call.tool_calls.push_back({ "c1", "read_file", R"({"path":"src/util.cc"})" });

    const std::vector<ai::message> ended{
        { "system", "the rules" },
        { "user", "main.cc\n```\nint a = 1;\n```\n\nmake a two" },
        call,
        { "tool", std::string(500, 'x') },
        { "assistant", "Done." },
    };

    {
        const std::vector<ai::message> kept =
            jcode::remember(ended, "make a two", { "main.cc" }, KNOWN);

        ok("remember() drops the system turn", kept.size() == 4 &&
           kept[0].role == "user", std::to_string(kept.size()) + " turns");

        ok("  and the files in front of the request: they are laid out again",
           kept.size() == 4 && kept[0].content == "make a two",
           kept.empty() ? "" : kept[0].content);

        const std::string said = kept.size() == 4 ? kept[1].content : "";

        ok("  the reply's prose is kept",
           said.find("Here it is.") != std::string::npos &&
               said.find("Let me check util.") != std::string::npos, said);

        ok("  its edit is a line saying it was written, not the file again",
           said.find("[a complete edit to main.cc was here, and was written to the file;") !=
                   std::string::npos &&
               said.find("int a = 2;") == std::string::npos &&
               said.find("\nmain.cc\n") == std::string::npos,
           said);

        ok("  the call is kept, so the model sees what it asked for",
           kept.size() == 4 && kept[1].tool_calls.size() == 1);

        ok("  and its result is a line saying how long it was, and that it was read (#550)",
           kept.size() == 4 && kept[2].role == "tool" &&
               kept[2].content.find("[the result was here, 500 bytes, and you had read it") == 0 &&
               kept[2].content.find('\n') == std::string::npos,
           kept.size() == 4 ? kept[2].content : "");
    }

    {
        // A refusal, which a model that is not told of it asks for again.
        const auto kept = [](const std::string& result) {
            return jcode::remember({ { "user", "x" }, { "assistant", "" }, { "tool", result }, { "assistant", "So." } },
                                   "x", {}, KNOWN)[2].content;
        };

        const std::string no = "error: reading \".git/config\" is not allowed here";

        ok("a refusal is kept as it was", kept(no) == no, kept(no));
        ok("  and not a file that begins like one", kept("error: " + std::string(5000, 'x')).find("[the result was") == 0);
        ok("  nor something short that is not one", kept("exit 0\n").find("[the result was here, 7 bytes") == 0,
           kept("exit 0\n"));
    }

    {
        // Stopped at the limit with two results that never went out, after
        // one that did.
        const std::vector<ai::message> kept = jcode::remember(
            { { "user", "x" }, { "assistant", "" }, { "tool", "read" }, { "assistant", "" },
              { "tool", "unread" }, { "tool", "neither" } }, "x", {}, KNOWN);

        ok("a result that never reached the model is not said to have been read",
           kept.size() == 6 && kept[2].content.find("you had read it") != std::string::npos &&
               kept[4].content.find("you were stopped before you could read it") != std::string::npos &&
               kept[5].content.find("you were stopped before you could read it") != std::string::npos,
           kept.size() == 6 ? kept[4].content : "");
    }

    {
        // As a session saved before #550 has them, word for word.
        std::vector<ai::message> old{
            { "user", "[an edit to a.cc was here, and was not written]" },
            { "assistant", "I read it.\n[an edit to a b.cc was here, and was written; it is not repeated, because the "
                           "file has changed since]\nAnd\n[an edit to c.cc was here, and was not written]\n[an edit to "
                           "nothing we wrote]" },
            { "tool", "[an earlier result of 39728 bytes, not repeated: call again for it as it is now]" },
            { "tool", "[an earlier result of many bytes, not repeated: call again for it as it is now]" },
            { "tool", "error: no" },
            { "assistant", "Then I read another." },
            { "tool", "[an earlier result of 12 bytes, not repeated: call again for it as it is now]" },
        };

        const std::vector<ai::message> was = old;

        jcode::reword(old);

        ok("an old session's results are told of in the new words",
           old[2].content == jcode::remember({ { "user", "x" }, { "tool", std::string(39728, 'x') }, { "assistant", "" } },
                                                "x", {}, KNOWN)[1].content,
           old[2].content);

        ok("  and its edits, in the middle of what was said",
           old[1].content.find("I read it.\n[a complete edit to a b.cc was here, and was written to the file;") == 0 &&
               old[1].content.find("]\nAnd\n[a complete edit to c.cc was here, and was not written to the file;") !=
                   std::string::npos &&
               old[1].content.rfind("\n[an edit to nothing we wrote]") == old[1].content.size() - 30, old[1].content);

        ok("  and one that it was stopped before reading says that",
           old[6].content == "[the result was here, 12 bytes, and you were stopped before you could read it. "
                             "Call again for it]", old[6].content);

        ok("  and nothing else is touched", old[0].content == was[0].content && old[3].content == was[3].content &&
           old[4].content == was[4].content);

        std::vector<ai::message> again = old;

        jcode::reword(again);

        bool same = true;

        for(std::size_t i = 0; i < old.size(); i++) if(again[i].content != old[i].content) same = false;

        ok("  nor is it done twice", same);
    }

    {
        const std::vector<ai::message> kept =
            jcode::remember(ended, "make a two", {}, KNOWN);

        ok("an edit that was not written says so",
           kept.size() == 4 &&
               kept[1].content.find("[a complete edit to main.cc was here, and was not written to the file;") !=
                   std::string::npos,
           kept.size() == 4 ? kept[1].content : "");
    }

    {
        const std::vector<ai::message> two{
            { "user", "x" },
            { "assistant", hunk("main.cc", "a\n", "b\n") + hunk("main.cc", "c\n", "d\n") +
                           "\nAnd an aside:\n```\nprintf(\"hi\");\n```\n" },
        };

        const std::vector<ai::message> kept =
            jcode::remember(two, "x", { "main.cc" }, KNOWN);

        const std::string said = kept.size() == 2 ? kept[1].content : "";

        std::size_t notes = 0;

        for(std::size_t at = said.find("[a complete edit to main.cc"); at != std::string::npos;
            at = said.find("[a complete edit to main.cc", at + 1))
            notes++;

        ok("two hunks on one file are one line", notes == 1, said);

        ok("  and code that belongs to no file is kept, as prose",
           said.find("printf(\"hi\");") != std::string::npos, said);
    }

    {
        // Three prompts, oldest first; costs of about 10, 1000 and 10 tokens.
        const std::vector<std::vector<ai::message> > earlier{
            { { "user", "first" }, { "assistant", std::string(20, 'a') } },
            { { "user", "second" }, { "assistant", std::string(2800, 'b') } },
            { { "user", "third" }, { "assistant", std::string(20, 'c') } },
        };

        std::size_t forgotten = 0, cost = 0;

        const std::vector<ai::message> all = jcode::fit(earlier, 100000, forgotten, cost);

        ok("fit() keeps every prompt that fits, oldest first",
           all.size() == 6 && forgotten == 0 && all[0].content == "first" &&
               all[4].content == "third",
           std::to_string(all.size()));

        const std::vector<ai::message> newest = jcode::fit(earlier, 100, forgotten, cost);

        ok("  the oldest go first, and a newer one too big stops it there",
           newest.size() == 2 && newest[0].content == "third" && forgotten == 2,
           std::to_string(newest.size()) + " kept, " + std::to_string(forgotten) +
               " forgotten");

        ok("  with the cost said", cost > 0 && cost < 100, std::to_string(cost));

        const std::vector<ai::message> none = jcode::fit(earlier, 0, forgotten, cost);

        ok("  and no room is no conversation", none.empty() && forgotten == 3);

        // The big one oldest: counted from the newest, the two small ones
        // fit and it is the one forgotten. Counted from the oldest -- the
        // wrong way round -- it would stop at once and keep nothing, which
        // the data above could not tell apart.
        const std::vector<std::vector<ai::message> > old_big{
            earlier[1], earlier[0], earlier[2],
        };

        const std::vector<ai::message> recent = jcode::fit(old_big, 100, forgotten, cost);

        ok("  an old prompt too big for the room is the one forgotten",
           recent.size() == 4 && forgotten == 1 && recent[0].content == "first" &&
               recent[2].content == "third",
           std::to_string(recent.size()) + " kept, " + std::to_string(forgotten) +
               " forgotten");
    }
}

/**
 * An edit can arrive in any reply, not only the last (#469).
 *
 * Measured: asked for hunks, the model sent a correct one for openai.cc *and*
 * a `search` call in the same reply, and its next and last reply was "No
 * matches found for the search query." Only the last reply was parsed, so
 * the edit was dropped.
 */
static void an_edit_in_an_earlier_reply() {
    std::cout << "\nan edit in an earlier reply (#469):\n";

    const std::string fix = hunk("main.cc", "int a = 1;\n", "int a = 2;\n");
    const std::string prose = "No matches found for the search query.";

    {
        // **The measured shape.**
        const jcode::reply r = jcode::gather({ fix, prose }, KNOWN);

        ok("a hunk sent with a tool call, then prose, is still an edit",
           r.edits.size() == 1 && r.edits[0].name == "main.cc" &&
               r.edits[0].hunks.size() == 1,
           std::to_string(r.edits.size()) + " edits");

        ok("  saying it came from reply 1 of 2", r.edits.size() == 1 &&
           r.edits[0].in_reply == 1 && r.edits[0].of_replies == 2);

        ok("  and the prose after it revokes nothing", r.refusals.empty(),
           r.refusals.empty() ? "" : r.refusals[0].why);
    }

    {
        // **One block per file wins, and it is the last**, across replies as
        // inside one -- and the earlier one is said, not dropped in silence.
        const jcode::reply r = jcode::gather(
            { fix, hunk("main.cc", "int a = 1;\n", "int a = 3;\n") }, KNOWN);

        ok("a later block for the same file supersedes an earlier one",
           r.edits.size() == 1 && r.edits[0].in_reply == 2 &&
               r.edits[0].hunks.size() == 1 &&
               r.edits[0].hunks[0].replace == "int a = 3;\n");

        ok("  and the earlier one is refused as superseded",
           r.refusals.size() == 1 &&
               r.refusals[0].why.find("superseded") != std::string::npos &&
               r.refusals[0].why.find("reply 1 of 2") != std::string::npos,
           r.refusals.empty() ? "nothing" : r.refusals[0].why);
    }

    {
        const jcode::reply r = jcode::gather(
            { fix, hunk("src/util.cc", "b\n", "c\n") }, KNOWN);

        ok("blocks for different files in different replies are both edits",
           r.edits.size() == 2 && r.refusals.empty(),
           std::to_string(r.edits.size()));
    }

    {
        // **The exception, on the side of writing less**: a quote of the code
        // a model is about to look up, with no name of its own, is not taken
        // from a reply that went on to ask for a tool...
        const std::vector<std::string> one{ "main.cc" };

        const std::string quote =
            "Let me look at this first:\n\n```\nint a = 1;\n```\n";

        const jcode::reply r = jcode::gather({ quote, prose }, one);

        ok("a nameless block in a reply that asked for a tool is refused",
           r.edits.empty() && r.refusals.size() == 1 &&
               r.refusals[0].why.find("looking up") != std::string::npos,
           r.refusals.empty() ? std::to_string(r.edits.size()) + " edits"
                              : r.refusals[0].why);

        // ...and is taken from the last reply, as it always was.
        const jcode::reply last = jcode::gather({ prose, quote }, one);

        ok("  but taken from the last reply, as before",
           last.edits.size() == 1 && last.edits[0].name == "main.cc");

        // A name of its own makes it an edit wherever it arrives.
        const jcode::reply named =
            jcode::gather({ fence("main.cc", "int a = 2;\n"), prose }, one);

        ok("  and a named block is an edit in any reply",
           named.edits.size() == 1 && named.edits[0].in_reply == 1);
    }

    {
        const jcode::reply r = jcode::gather(
            { "main.cc\n```\nint a = 1;\n", prose }, KNOWN);

        ok("a refusal from an earlier reply says which reply",
           !r.refusals.empty() &&
               r.refusals[0].why.find("in reply 1 of 2: ") == 0,
           r.refusals.empty() ? "nothing" : r.refusals[0].why);
    }

    {
        const jcode::reply r = jcode::gather({ fix }, KNOWN);

        ok("one reply is exactly parse(), with no reply recorded",
           r.edits.size() == 1 && r.edits[0].in_reply == 0 &&
               r.edits[0].of_replies == 0);
    }

    {
        // **Through the loop**: the measured exchange, scripted. The first
        // answer is the hunk and a call; the second is the prose.
        jcode::tool search;

        search.name = "search";
        search.description = "search";
        search.parameters = R"({"type":"object","properties":{}})";
        search.run = [](const std::string&) { return std::string("no matches"); };

        std::size_t n = 0;

        const jcode::exchange model = [&](const std::vector<ai::message>&,
                                          const std::string&) {
            oa::answer a;

            if(n++ == 0) {
                a.content = fix;

                oa::call c;

                c.id = "c1";
                c.name = "search";
                c.arguments = "{}";

                a.calls.push_back(c);
                a.why = oa::finish::tool_calls;
            }
            else a.content = prose;

            return a;
        };

        {
            std::size_t m = n;

            const jcode::conversation c = jcode::converse(
                { { "user", "fix it" } }, { search }, model);

            n = m;

            ok("converse() keeps every reply's text, not only the last",
               c.replies.size() == 2 && c.replies[0] == fix &&
                   c.replies[1] == prose && c.text == prose,
               std::to_string(c.replies.size()) + " replies");
        }

        std::vector<jcode::reply> written;

        const jcode::writer keep = [&written](const jcode::reply& r) {
            written.push_back(r);

            return !r.edits.empty();
        };

        const jcode::builder fine = []() {
            jcode::built b;

            b.passed = true;

            return b;
        };

        const jcode::attempts got = jcode::until_built(
            { { "user", "fix it" } }, { search }, model, keep, fine, KNOWN, 3);

        ok("until_built() writes the edit the earlier reply carried",
           got.why == jcode::settled::built && !written.empty() &&
               written[0].edits.size() == 1,
           jcode::spell(got.why));
    }

    {
        // **And the person deciding is told**: on the question, and on the
        // line saying it was written.
        tree t;

        if(t.path.empty()) { ok("a temp tree", false); return; }

        t.put("main.cc", "int a = 1;\n");

        const std::vector<jcode::result> dry =
            jcode::apply(jcode::gather({ fix, prose }, KNOWN), t.path, true);

        ok("apply() carries which reply an edit came from onto its result",
           dry.size() == 1 && dry[0].in_reply == 1 && dry[0].of_replies == 2);

        std::vector<std::string> said;

        std::string asked;

        jcode::deliver(jcode::gather({ fix, prose }, KNOWN), t.path,
                       [&said](const std::string& l) { said.push_back(l); },
                       [&asked](const jcode::result& r) {
                           asked = jcode::origin(r);

                           return jcode::consent::yes;
                       });

        ok("the question says which reply the edit came from",
           asked == "from reply 1 of 2, which also asked for a tool", asked);

        bool landed = false;

        for(const std::string& l : said)
            if(l == "written main.cc, 1 to 1 lines, from reply 1 of 2, which "
                    "also asked for a tool")
                landed = true;

        ok("  and so does the line saying it was written", landed,
           said.empty() ? "nothing said" : said.back());

        ok("  and the file holds the edit", read(t, "main.cc") == "int a = 2;\n");

        // An edit from the last reply says nothing extra, as before.
        jcode::result plain;

        plain.in_reply = 2;
        plain.of_replies = 2;

        ok("an edit from the last reply has no origin to say",
           jcode::origin(plain).empty() && jcode::origin(jcode::result()).empty());
    }
}

/**
 * The name in the prompt's example is the one a model writes (#465).
 *
 * Measured: shown `path/to/filename.cc` and given one file in a subdirectory,
 * Qwen2.5-Coder-7B wrote the example's name verbatim in nine hunk replies of
 * ten -- `filename.cc` for `ringbuffer.hh` too -- and in the tenth the
 * example's directory in front of the real name, `path/to/quant.hh` for
 * `jlib/ai/quant.hh`. All ten were refused, and five were correct edits.
 */
static void the_name_in_the_prompts_example() {
    std::cout << "\nthe name in the prompt's example (#465):\n";

    // **The prompt shows the real file, when there is one.**
    for(const jcode::format f : { jcode::format::whole, jcode::format::hunks }) {
        const char* const after = f == jcode::format::hunks ? "<<<<<<< SEARCH" : "```";
        const char* const which = f == jcode::format::hunks ? "hunks" : "whole files";

        const std::string named = jcode::system_prompt({}, f, "jlib/ai/sampler.cc");

        ok(std::string("asking for ") + which + ", the example is the file sent",
           named.find(std::string("jlib/ai/sampler.cc\n") + after) != std::string::npos &&
               named.find("path/to/") == std::string::npos);

        const std::string plain = jcode::system_prompt({}, f);

        ok("  and with no file to show, a name no file has",
           plain.find(std::string("path/to/filename.cc\n") + after) != std::string::npos);
    }

    {
        // lay_out() is what decides, and it shows a file only when there is
        // exactly one: given the first of two, a model copying the example
        // would put the second's edit under the first's name.
        const std::vector<jcode::source> one{ { "jlib/ai/sampler.cc", "int x;\n" } };
        const std::vector<jcode::source> two{ { "jlib/ai/sampler.cc", "int x;\n" },
                                              { "jlib/ai/quant.hh", "int y;\n" } };

        const jcode::plan p1 = jcode::lay_out("fix it", one, 100000, {},
                                              jcode::format::hunks);
        const jcode::plan p2 = jcode::lay_out("fix it", two, 100000, {},
                                              jcode::format::hunks);

        ok("one file sent, and the system turn's example is that file",
           !p1.turns.empty() &&
               p1.turns[0].second.find("jlib/ai/sampler.cc\n<<<<<<< SEARCH") !=
                   std::string::npos);

        ok("  two, and it is neither of them",
           !p2.turns.empty() &&
               p2.turns[0].second.find("path/to/filename.cc\n<<<<<<< SEARCH") !=
                   std::string::npos);
    }

    // **What clean() makes of the names a model sends.** Each through both
    // formats, because #457's lesson was that a table run through one parser
    // says nothing about the other.
    const std::vector<std::string> sampler{ "jlib/ai/sampler.cc" };
    const std::vector<std::string> ringbuffer{ "jlib/sys/ringbuffer.hh" };
    const std::vector<std::string> quant{ "jlib/ai/quant.hh" };
    const std::vector<std::string> quants{ "jlib/ai/quant.hh", "tools/quant.hh" };
    const std::vector<std::string> root{ "main.cc" };

    const struct {
        const char* what; const char* name; const std::vector<std::string>& sent;
        const char* wanted; const char* says;
    } cases[] = {
        { "the example's name, one file sent", "path/to/filename.cc", sampler,
          "jlib/ai/sampler.cc", "prompt's example" },
        { "  for a header too, as measured", "path/to/filename.cc", ringbuffer,
          "jlib/sys/ringbuffer.hh", "prompt's example" },
        { "  or without its directory", "filename.cc", sampler,
          "jlib/ai/sampler.cc", "prompt's example" },
        { "  but not with two files sent: which was meant is not known",
          "path/to/filename.cc", KNOWN, "path/to/filename.cc", nullptr },
        { "the example's directory in front of a file in another, as measured",
          "path/to/quant.hh", quant, "jlib/ai/quant.hh", "directory in the prompt's example" },
        { "the end of a path that was sent", "ai/quant.hh", quant,
          "jlib/ai/quant.hh", "ends that way" },
        { "  or its basename", "quant.hh", quant, "jlib/ai/quant.hh", "ends that way" },
        { "  in whole components only", "i/quant.hh", quant, "i/quant.hh", nullptr },
        { "  and from one file only", "quant.hh", quants, "quant.hh", nullptr },
        { "another directory is left alone: it may be a file to create",
          "src/quant.hh", quant, "src/quant.hh", nullptr },
        { "  at the root too, which the old rule took the basename of",
          "src/main.cc", root, "src/main.cc", nullptr },
    };

    for(const bool in_hunks : { false, true }) {
        std::cout << (in_hunks ? "  as search/replace hunks:\n"
                               : "  as whole files:\n");

        for(const auto& c : cases) {
            const jcode::reply r = jcode::parse(
                in_hunks ? hunk(c.name, "x\n", "y\n") : fence(c.name, "x\n"), c.sent);

            const bool named = r.edits.size() == 1 && r.edits[0].name == c.wanted;

            const bool said = r.edits.size() == 1 &&
                (c.says ? !r.edits[0].guesses.empty() &&
                              r.edits[0].guesses[0].find(c.says) != std::string::npos
                        : r.edits[0].guesses.empty());

            ok(std::string("    ") + c.what, named && said,
               r.edits.size() != 1
                   ? std::to_string(r.edits.size()) + " edits"
                   : r.edits[0].name + (r.edits[0].guesses.empty()
                                            ? std::string()
                                            : " -- " + r.edits[0].guesses[0]));
        }
    }

    {
        // **And through apply(), into a file in a subdirectory**: the measured
        // quant-upper reply's name, on a hunk that matches.
        tree t;

        if(t.path.empty()) { ok("a temp tree", false); return; }

        ::mkdir((t.path + "/jlib").c_str(), 0755);
        ::mkdir((t.path + "/jlib/ai").c_str(), 0755);

        t.put("jlib/ai/quant.hh", "int lower = 1;\n");

        const std::vector<jcode::result> got = jcode::apply(
            jcode::parse(hunk("path/to/quant.hh", "int lower = 1;\n", "int upper = 1;\n"),
                         quant), t.path);

        ok("a hunk under `path/to/quant.hh` is written to jlib/ai/quant.hh",
           got.size() == 1 && got[0].what == jcode::outcome::written &&
               read(t, "jlib/ai/quant.hh") == "int upper = 1;\n",
           got.empty() ? "nothing" : std::string(jcode::spell(got[0].what)) +
                                        (got[0].why.empty() ? "" : ": " + got[0].why));
    }
}

/**
 * A guess belongs to the edit it is about (#457).
 *
 * The hunks parser collected every guess into one list and parse() pinned
 * the whole list to the first edit, so with two files a guess about the
 * second was recorded against the first -- where `edit::guesses` is
 * documented as what was assumed to arrive at *that* edit's name.
 */
static void a_guess_belongs_to_its_own_edit() {
    std::cout << "\na guess belongs to its own edit:\n";

    const jcode::reply r = jcode::parse(
        hunk("main.cc", "a\n", "b\n") + "\n" +
        hunk("**src/util.cc**", "c\n", "d\n"), KNOWN);

    ok("  two files, two edits", r.edits.size() == 2,
       std::to_string(r.edits.size()));

    if(r.edits.size() != 2) return;

    ok("  the plainly named one carries no guess", r.edits[0].guesses.empty(),
       r.edits[0].guesses.empty() ? "" : r.edits[0].guesses[0]);

    ok("  and the bolded one carries its own",
       r.edits[1].name == "src/util.cc" && r.edits[1].guesses.size() == 1 &&
           r.edits[1].guesses[0].find("bold") != std::string::npos,
       r.edits[1].name + ": " +
           (r.edits[1].guesses.empty() ? "nothing" : r.edits[1].guesses[0]));

    // Three hunks on one file, the name bolded each time: one guess, not
    // three, because it is one assumption about one name.
    const jcode::reply three = jcode::parse(
        hunk("**main.cc**", "a\n", "b\n") + "\n" +
        hunk("**main.cc**", "c\n", "d\n") + "\n" +
        hunk("**main.cc**", "e\n", "f\n"), KNOWN);

    ok("  the same guess about the same name is recorded once",
       three.edits.size() == 1 && three.edits[0].hunks.size() == 3 &&
           three.edits[0].guesses.size() == 1,
       three.edits.empty() ? "no edit"
                           : std::to_string(three.edits[0].guesses.size()) +
                                 " guesses");

    // **The careful prose rule, which hunks now shares.** A line with a
    // space before a marker is narration -- unless it is exactly the name of
    // a file that was sent, which the open-coded `find(' ')` this replaced
    // could not tell apart.
    const std::vector<std::string> spaced{ "my notes.md" };

    const jcode::reply sp = jcode::parse(hunk("my notes.md", "a\n", "b\n"),
                                         spaced);

    ok("  a filename with a space survives when it is one that was sent",
       sp.edits.size() == 1 && sp.edits[0].name == "my notes.md" &&
           sp.edits[0].guesses.empty(),
       sp.edits.empty() ? "no edit"
                        : sp.edits[0].name + (sp.edits[0].guesses.empty()
                                                  ? "" : ", guessed"));
}

static void a_block_with_no_name() {
    std::cout << "\na block with no filename before it:\n";

    {
        // A model correcting itself: second block, same file, no name.
        const jcode::reply r = jcode::parse(
            fence("main.cc", "first\n") + "\nSorry, better:\n\n```\nsecond\n```\n",
            KNOWN);

        // **One edit, and it is the correction.**  This asserted two until
        // the duplicate collapse landed: both blocks named main.cc, apply()
        // wrote them in order, and the file ended as the second anyway. What
        // the first bought was an announced write that did not survive.
        ok("the correction is the edit, and it is alone",
           r.edits.size() == 1 && r.edits[0].name == "main.cc" &&
           r.edits[0].content == "second\n",
           std::to_string(r.edits.size()) + " edits");

        ok("  having taken the name of the block before it",
           r.edits.size() == 1 && !r.edits[0].guesses.empty() &&
           r.edits[0].guesses[0].find("used the one before it") !=
               std::string::npos,
           r.edits.empty() || r.edits[0].guesses.empty()
               ? "nothing logged" : r.edits[0].guesses[0]);

        // The line before that second fence was "Sorry, better:", which the
        // first version of this took for a filename and wrote an edit to.
        ok("  and did not take the prose line for a filename",
           r.edits.size() == 1 && r.edits[0].name != "Sorry, better",
           r.edits.empty() ? "" : r.edits[0].name);

        ok("  with the one it replaced refused rather than forgotten",
           r.refusals.size() == 1 &&
           r.refusals[0].why.find("superseded") != std::string::npos,
           r.refusals.empty() ? "none" : r.refusals[0].why);
    }

    {
        // Only one file in play: there is nothing else it could mean.
        const std::vector<std::string> one{ "only.cc" };

        const jcode::reply r = jcode::parse("```\nbody\n```\n", one);

        ok("with one file sent, a nameless block is that file",
           r.edits.size() == 1 && r.edits[0].name == "only.cc",
           r.edits.empty() ? "no edit" : r.edits[0].name);
    }

    {
        // Two files and no name: a guess here would be a coin toss, and a
        // coin toss writes the wrong file half the time.
        const jcode::reply r = jcode::parse("```\nbody\n```\n", KNOWN);

        ok("with several sent and no name, it is refused",
           r.edits.empty() && r.refusals.size() == 1,
           std::to_string(r.edits.size()) + " edits, " +
           std::to_string(r.refusals.size()) + " refusals");
    }

    {
        // A paragraph before a fence is prose, not a filename.
        const std::string prose(300, 'w');

        const jcode::reply r = jcode::parse(prose + "\n```\nbody\n```\n", KNOWN);

        ok("a 300-character line before a fence is not a filename",
           r.edits.empty() && r.refusals.size() == 1,
           std::to_string(r.edits.size()) + " edits");
    }
}

static void a_reply_that_stopped() {
    std::cout << "\na reply that stopped inside a block:\n";

    // jicuna runs into the context wall and the reply ends mid-file.  What is
    // in hand is the beginning of a file, and writing it would leave a
    // corrupted one where a whole one was -- #256 from the other side.
    const jcode::reply r = jcode::parse(
        "main.cc\n```\nint main() {\n    // and then the context ran out",
        KNOWN);

    ok("nothing is taken from it", r.edits.empty(),
       std::to_string(r.edits.size()) + " edits");

    ok("  it is refused", r.refusals.size() == 1);

    ok("  naming the file it would have been", !r.refusals.empty() &&
       r.refusals[0].name == "main.cc",
       r.refusals.empty() ? "" : r.refusals[0].name);

    ok("  and saying why", !r.refusals.empty() &&
       r.refusals[0].why.find("ended inside") != std::string::npos,
       r.refusals.empty() ? "" : r.refusals[0].why);
}

// ---------------------------------------------------------------- applying

static void applying_it() {
    std::cout << "\nputting it on disk:\n";

    tree t;

    ok("a temp tree", !t.path.empty(), t.path);

    if(t.path.empty()) return;

    t.put("main.cc", "old\n");

    {
        const jcode::reply r = jcode::parse(fence("main.cc", "new\n"), KNOWN);

        const std::vector<jcode::result> got = jcode::apply(r, t.path);

        ok("an edit is written", got.size() == 1 &&
           got[0].what == jcode::outcome::written,
           got.empty() ? "none" : jcode::spell(got[0].what));

        bool found = false;

        ok("  and the file holds it", t.get("main.cc", found) == "new\n" && found);
    }

    {
        // The model returned what it was given.  "applied" would be a lie.
        const jcode::reply r = jcode::parse(fence("main.cc", "new\n"), KNOWN);

        const std::vector<jcode::result> got = jcode::apply(r, t.path);

        ok("an identical file is unchanged, not written",
           got.size() == 1 && got[0].what == jcode::outcome::unchanged,
           got.empty() ? "none" : jcode::spell(got[0].what));
    }

    {
        const jcode::reply r = jcode::parse(fence("fresh.cc", "hello\n"), KNOWN);

        const std::vector<jcode::result> got = jcode::apply(r, t.path);

        ok("a name nothing matched is created, not written",
           got.size() == 1 && got[0].what == jcode::outcome::created,
           got.empty() ? "none" : jcode::spell(got[0].what));
    }

    {
        // Decide everything, write nothing.
        const jcode::reply r = jcode::parse(fence("main.cc", "third\n"), KNOWN);

        const std::vector<jcode::result> got = jcode::apply(r, t.path, true);

        bool found = false;

        ok("a dry run says what it would do", got.size() == 1 &&
           got[0].what == jcode::outcome::written);

        ok("  and does not do it", t.get("main.cc", found) == "new\n");
    }
}

/**
 * A blank line in a block is in the file it writes.
 *
 * From #365 to #464 none was, unless it held a space: the search/replace
 * parser holds each line back in case it is the filename before a marker,
 * tested the held line for being empty to know whether there was one, and so
 * never let an empty line go. Every file jcode wrote whole lost every empty
 * line in it -- sampler.cc all 51 of its own, in the measurement -- and the
 * measurement called that edit correct, because it judged by non-blank
 * lines.
 */
static void a_blank_line_is_a_line() {
    std::cout << "\na blank line is a line:\n";

    const std::string body = "int a;\n\nint b;\n\n\nint c;\n";

    const struct { const char* what; std::string reply; std::vector<std::string> sent; } replies[] = {
        { "", fence("main.cc", body), KNOWN },
        { ", after prose with blank lines of its own",
          "I changed one line.\n\nHere is the file:\n\n" + fence("main.cc", body), KNOWN },
        { ", named or not",
          "Here it is:\n\n```\n" + body + "```\n", std::vector<std::string>{ "main.cc" } },
    };

    for(const auto& one : replies) {
        const jcode::reply r = jcode::parse(one.reply, one.sent);

        ok(std::string("a fenced block keeps its blank lines") + one.what,
           r.edits.size() == 1 && r.edits[0].content == body,
           r.edits.size() != 1
               ? std::to_string(r.edits.size()) + " edits"
               : std::to_string(std::count(r.edits[0].content.begin(),
                                           r.edits[0].content.end(), '\n')) +
                     " lines");
    }
}

/**
 * Function `k` of a file of them, alike to every other but for its name and
 * its number -- so that `return y;` and `}` say nothing about where they are.
 */
static std::string function(int k, int add, const std::string& last = "return y;") {
    return "int f" + std::to_string(k) + "(int x) {\n    int y = x + " +
           std::to_string(add) + ";\n    " + last + "\n}\n";
}

/**
 * Ten of them under a two-line header: 53 lines, with f5 at 24 to 27. From
 * function `x` on they end in `return x;`, which is then in the file more
 * than once and no anchor.
 */
static std::string functions(int x = 11) {
    std::string out = "// a header a model may leave out\n"
                      "// and its second line\n\n";

    for(int k = 1; k <= 10; k++)
        out += function(k, k, k >= x ? "return x;" : "return y;") + "\n";

    return out;
}

/** `text` with the first `from` in it replaced by `to`. */
static std::string with(std::string text, const std::string& from,
                        const std::string& to)
{
    const std::size_t at = text.find(from);

    if(at != std::string::npos) text.replace(at, from.size(), to);

    return text;
}

/** One file, one fence for it, apply(): what came of it, and the file now. */
static std::pair<jcode::result, std::string>
placing(const tree& t, const std::string& file, const std::string& block)
{
    t.put("main.cc", file);

    const std::vector<jcode::result> got =
        jcode::apply(jcode::parse(fence("main.cc", block), KNOWN), t.path);

    jcode::result r;

    if(got.size() == 1) r = got[0];
    else r.why = std::to_string(got.size()) + " results";

    return { r, read(t, "main.cc") };
}

/** What a result says, for a failing assertion. */
static std::string told(const jcode::result& r) {
    return std::string(jcode::spell(r.what)) + ", " + jcode::extent(r) +
           (r.why.empty() ? "" : ": " + r.why);
}

/**
 * A whole-file block replaces the part of the file it accounts for (#464).
 *
 * Measured against a real model: asked for whole files, it sometimes returns
 * only the part it changed, and jcode wrote that over the file -- sampler.cc
 * 203 lines to 8, openai.cc 1074 to 22 -- and reported `written`. These are
 * the measured shapes, the shapes each version of the rule got wrong, and
 * what a whole file must still do.
 */
static void a_part_goes_where_it_belongs() {
    std::cout << "\na part of a file goes where it belongs (#464):\n";

    tree t;

    if(t.path.empty()) { ok("a temp tree", false); return; }

    const std::string file = functions();
    const std::string f5 = function(5, 50);   // the one function, changed

    {
        // **The measured shape, exactly**: one file sent, and the reply a
        // nameless fence holding only the function it changed. parse() gives
        // it the only name there is, and that is where it was written over
        // the whole file.
        t.put("main.cc", file);

        const jcode::reply r = jcode::parse(
            "Here is the change:\n\n```\n" + f5 + "```\n",
            std::vector<std::string>{ "main.cc" });

        ok("a nameless fence is given the only file's name, as before",
           r.edits.size() == 1 && r.edits[0].name == "main.cc");

        const std::vector<jcode::result> got = jcode::apply(r, t.path);

        ok("  and is written over the function it is, and nothing else",
           got.size() == 1 && got[0].what == jcode::outcome::written &&
               jcode::extent(got[0]) == "lines 24-27 of 53",
           got.empty() ? "nothing" : told(got[0]));

        // The assertion that matters: not that it was written, but that the
        // rest of the file is still there.
        ok("  with every other line of the file kept around it",
           read(t, "main.cc") == with(file, "x + 5;", "x + 50;"));
    }

    {
        // The other measured shape: the whole file but its first lines -- in
        // listener.cc a licence and the #includes -- which are kept.
        const auto got = placing(t, file,
                                 with(file.substr(file.find("int f1")),
                                      "x + 3;", "x + 30;"));

        ok("a file without its head replaces what it has",
           got.first.what == jcode::outcome::written &&
               jcode::extent(got.first) == "lines 4-53 of 53",
           told(got.first));

        ok("  and the head is kept", got.second == with(file, "x + 3;", "x + 30;"));
    }

    {
        // And the third, from sampler.cc: the model rewrote the function's
        // first line (`sampler::int argmax(`), so where it begins is not in
        // the file, and placing it anyway would corrupt the line above.
        t.put("main.cc", file);

        const std::vector<jcode::result> got = jcode::apply(
            jcode::parse("```\n" + with(function(5, 5), "int f5(", "sampler::int f5(") +
                             "```\n",
                         std::vector<std::string>{ "main.cc" }),
            t.path);

        ok("a part whose first line is not in the file is refused",
           got.size() == 1 && got[0].what == jcode::outcome::refused &&
               got[0].why.find("first line is not in the file") != std::string::npos,
           got.empty() ? "nothing" : told(got[0]));

        ok("  saying the name was guessed", !got.empty() &&
           got[0].why.find("guessed") != std::string::npos);

        ok("  and the file is untouched", read(t, "main.cc") == file);
    }

    {
        const auto got = placing(t, file, f5 + "// and a line the file does not have\n");

        ok("so is one whose last line is not",
           got.first.what == jcode::outcome::refused &&
               got.first.why.find("last line is not in the file") != std::string::npos,
           told(got.first));

        ok("  and the file is untouched", got.second == file);
    }

    {
        // **The seam**: two snippets pasted together, and the function
        // between them nowhere in the reply. Placed, it would be deleted.
        const auto got = placing(t, file, f5 + function(7, 70));

        ok("two parts with the code between them left out are refused",
           got.first.what == jcode::outcome::refused &&
               got.first.why.find("leaves out 4 lines") != std::string::npos,
           told(got.first));

        ok("  and the file is untouched", got.second == file);
    }

    {
        // **What that costs, asserted so that it stays a decision**: a part
        // that deletes a line inside itself has the seam's shape exactly.
        const auto got = placing(t, file, "int f5(int x) {\n    return y;\n}\n");

        ok("a part that deletes a line inside itself is refused too",
           got.first.what == jcode::outcome::refused &&
               got.first.why.find("leaves out 1 line ") != std::string::npos,
           told(got.first));
    }

    {
        // **Where a part ends, by what it costs.** It adds a line and changes
        // its `return y;` to the `return x;` that f8 to f10 end in. Lined up
        // for the most lines in common, it reached theirs, and was written
        // over f6 to f8.
        const std::string many = functions(8);

        const auto got = placing(t, many,
                                 "int f5(int x) {\n    int y = x + 5;\n"
                                 "    y *= 2;\n    return x;\n}\n");

        ok("a part ends at its own closing brace, not a later one like it",
           got.first.what == jcode::outcome::written &&
               jcode::extent(got.first) == "lines 24-27 of 53",
           told(got.first));

        ok("  and every other function is still there",
           got.second == with(many, "x + 5;\n    return y;",
                              "x + 5;\n    y *= 2;\n    return x;"));
    }

    {
        // **And on its own last line.** Its last two lines became one, and
        // cheapest alone left both unmatched -- cheaper than replacing three
        // lines with two -- and refused it as a part with no known end.
        const auto got = placing(t, file, "int f5(int x) {\n    return x + 5;\n}\n");

        ok("a part that shortens itself is written",
           got.first.what == jcode::outcome::written &&
               jcode::extent(got.first) == "lines 24-27 of 53",
           told(got.first));

        ok("  as what it says",
           got.second == with(file, "    int y = x + 5;\n    return y;\n",
                              "    return x + 5;\n"));
    }

    {
        // **A whole file is still the whole file**, whatever it changed at
        // its edges or between them -- and blank lines are no evidence of
        // anything: an earlier version counted them, and refused correct
        // whole files whose blank lines the model had tidied.
        std::string tidy;

        for(std::size_t from = 0; from < file.size();) {
            const std::size_t nl = file.find('\n', from);
            const std::string line = file.substr(from, nl + 1 - from);

            if(line != "\n") tidy += line;

            from = nl + 1;
        }

        const struct { const char* what; std::string block; const char* extent; } whole[] = {
            { "its first line changed",
              "// a changed header\n" + file.substr(file.find('\n') + 1), "53 to 53 lines" },
            { "a function deleted from its middle",
              with(file, function(6, 6) + "\n", ""), "53 to 48 lines" },
            { "a function appended", file + function(11, 11), "53 to 57 lines" },
            { "its blank lines collapsed", tidy, "53 to 42 lines" },
        };

        for(const auto& w : whole) {
            const auto got = placing(t, file, w.block);

            ok(std::string("a whole file with ") + w.what + " replaces the file",
               got.first.what == jcode::outcome::written &&
                   jcode::extent(got.first) == w.extent && got.second == w.block,
               told(got.first));
        }
    }

    {
        // **The one comparison.** No line in common that occurs once in each,
        // so nothing to place it by: a block at least as long as the file
        // replaces it, which is how a one-line file is edited at all; a
        // shorter one is refused, which is what stops a reply holding only a
        // new function from being written over the file.
        t.put("one.cc", "int main() { return 1; }\n");

        const std::vector<jcode::result> got = jcode::apply(
            jcode::parse(fence("one.cc", "int main() { return 0; }\n"),
                         std::vector<std::string>{ "one.cc" }), t.path);

        ok("a one-line file is replaced",
           got.size() == 1 && got[0].what == jcode::outcome::written &&
               read(t, "one.cc") == "int main() { return 0; }\n",
           got.empty() ? "nothing" : told(got[0]));

        const auto lone = placing(t, file, "int g(int x) {\n    return x * 2;\n}\n");

        ok("a shorter block with nothing to place it by is refused",
           lone.first.what == jcode::outcome::refused &&
               lone.first.why.find("no line in common") != std::string::npos,
           told(lone.first));

        ok("  and the file is untouched", lone.second == file);
    }

    {
        const auto got = placing(t, file, function(5, 5));

        ok("a part that changes nothing is unchanged, not written",
           got.first.what == jcode::outcome::unchanged, told(got.first));
    }

    {
        // A block whose last line has no newline, with the file going on
        // after it: f6 must not end up on the end of f5's closing brace.
        t.put("main.cc", file);

        jcode::edit e;

        e.name = "main.cc";
        e.content = f5.substr(0, f5.size() - 1);

        jcode::reply r;

        r.edits.push_back(e);

        jcode::apply(r, t.path);

        ok("a part with no newline at its end keeps the line after it apart",
           read(t, "main.cc") == with(file, "x + 5;", "x + 50;"));
    }

    {
        // **Hunks are untouched by any of it**: a SEARCH with an empty
        // REPLACE deletes the text it names, which is a decision and not an
        // omission.
        t.put("main.cc", file);

        const std::size_t f2 = file.find("int f2");

        const std::vector<jcode::result> got = jcode::apply(
            jcode::parse(hunk("main.cc", file.substr(f2), ""), KNOWN), t.path);

        ok("a hunk that deletes most of a file is written",
           got.size() == 1 && got[0].what == jcode::outcome::written &&
               read(t, "main.cc") == file.substr(0, f2),
           got.empty() ? "nothing" : told(got[0]));

        ok("  and says how big the file was and is",
           !got.empty() && jcode::extent(got[0]) == "53 to 8 lines",
           got.empty() ? "" : jcode::extent(got[0]));
    }

    {
        const std::vector<jcode::result> got = jcode::apply(
            jcode::parse(fence("fresh.cc", file), std::vector<std::string>{}),
            t.path, true);

        ok("a new file says only how big it is",
           !got.empty() && got[0].what == jcode::outcome::created &&
               jcode::extent(got[0]) == "53 lines",
           got.empty() ? "" : jcode::extent(got[0]));
    }

    {
        // **Refused before anyone is asked, and asked with what it touches.**
        // deliver() runs apply() as a dry run first, so a block that cannot
        // be placed is a line with its reason and never a question, and a
        // question names the lines it would replace.
        t.put("main.cc", file);

        int asked = 0;

        std::vector<std::string> said;

        const bool wrote = jcode::deliver(
            jcode::parse(fence("main.cc", f5 + function(7, 70)), KNOWN), t.path,
            [&said](const std::string& l) { said.push_back(l); },
            [&asked](const jcode::result&) { asked++; return jcode::consent::yes; });

        bool why = false;

        for(const std::string& l : said)
            if(l.find("refused main.cc") != std::string::npos &&
               l.find("leaves out") != std::string::npos)
                why = true;

        ok("deliver() never asks about a block it cannot place",
           asked == 0 && !wrote, std::to_string(asked) + " asked");

        ok("  and says why", why);

        ok("  and the file is untouched", read(t, "main.cc") == file);

        said.clear();

        std::string question;

        jcode::deliver(jcode::parse(fence("main.cc", f5), KNOWN), t.path,
                       [&said](const std::string& l) { said.push_back(l); },
                       [&question](const jcode::result& r) {
                           question = jcode::extent(r);
                           return jcode::consent::yes;
                       });

        ok("  a question says which lines it would replace",
           question == "lines 24-27 of 53", question);

        bool landed = false;

        for(const std::string& l : said)
            if(l == "written main.cc, lines 24-27 of 53") landed = true;

        ok("  and so does the line saying it was written", landed,
           said.empty() ? "nothing said" : said.back());
    }

    {
        // **The bound on lining up.** Thousands of lines alike on both sides
        // and changed near their start would cost a table that size, and are
        // refused rather than paid for; the same lines reproduced cost
        // nothing, so a change at their end is written.
        const std::string head = "the one line unique to both\n";

        std::string rows;

        for(int i = 0; i < 2100; i++) rows += "0,\n";

        const auto first = placing(t, head + rows, head + "1,\n" + rows.substr(3));

        ok("thousands of lines alike, changed at their start, are refused",
           first.first.what == jcode::outcome::refused &&
               first.first.why.find("alike") != std::string::npos,
           told(first.first));

        ok("  and the file is untouched", first.second == head + rows);

        const auto last = placing(t, head + rows, head + rows.substr(3) + "1,\n");

        ok("  but changed at their end, are written",
           last.first.what == jcode::outcome::written &&
               jcode::extent(last.first) == "2101 to 2101 lines",
           told(last.first));
    }
}

static void what_it_will_not_write() {
    std::cout << "\nwhat it will not write, whatever the model says:\n";

    tree t;

    if(t.path.empty()) { ok("a temp tree", false); return; }

    // **The target is unique to this run**, and that is not tidiness.
    //
    // It was "/tmp/escaped.cc", and when a deliberate break removed the
    // containment check the test wrote it -- after which every later run
    // failed on a file the earlier one had left, including runs of the
    // *fixed* code.  A test that asserts a path does not exist has to own
    // that path, or it is asserting something about the machine.
    const std::string mark = t.path.substr(t.path.find_last_of('/') + 1);

    const std::string away = "/tmp/escaped_" + mark + ".cc";
    const std::string through = "/tmp/through_" + mark + ".cc";

    ::unlink(away.c_str());
    ::unlink(through.c_str());

    const std::string climb = "../escaped_" + mark + ".cc";
    const std::string deeper = "a/../../escaped_" + mark + ".cc";

    struct { std::string what; std::string name; } bad[] = {
        { "a path climbing out",  climb },
        { "a deeper climb",       deeper },
        { "an absolute path",     away },
        { "somebody else's file", "/etc/passwd" },
    };

    for(const auto& b : bad) {
        const jcode::reply r = jcode::parse(fence(b.name, "x\n"), KNOWN);

        const std::vector<jcode::result> got = jcode::apply(r, t.path);

        ok("  " + b.what + " is refused",
           got.size() == 1 && got[0].what == jcode::outcome::refused,
           got.empty() ? "none" : jcode::spell(got[0].what));

        ok("    and it is not on disk", ::access(away.c_str(), F_OK) != 0,
           away);
    }

    // A symlink out is the same question, and the one a text check loses --
    // the name says "inside" and the filesystem says otherwise.  #262 was a
    // check that read the text where the filesystem had the answer.
    const std::string out = t.path + "/away";

    if(::symlink("/tmp", out.c_str()) == 0) {
        const jcode::reply r = jcode::parse(
            fence("away/through_" + mark + ".cc", "x\n"), KNOWN);

        const std::vector<jcode::result> got = jcode::apply(r, t.path);

        ok("  a symlink pointing out is refused",
           got.size() == 1 && got[0].what == jcode::outcome::refused,
           got.empty() ? "none" : got[0].why);

        ok("    and nothing was written through it",
           ::access(through.c_str(), F_OK) != 0, through);
    }

    ::unlink(away.c_str());
    ::unlink(through.c_str());
}

// ---------------------------------------------------------------- the prompt

static void the_estimate_errs_high() {
    std::cout << "\nestimating tokens from bytes:\n";

    // The measured worst case: TinyLlama's vocabulary on jlib's densest
    // header.  Everything else is looser, so everything else is over-counted,
    // which is the direction that does not lose the head of a conversation.
    ok("the divisor is the worst ratio measured, not the mean",
       jcode::bytes_per_token() <= 2.80 + 1e-9 &&
       jcode::bytes_per_token() > 2.0,
       std::to_string(jcode::bytes_per_token()));

    const std::string k(2800, 'x');

    ok("2800 bytes is about a thousand tokens",
       jcode::estimate_tokens(k) >= 1000 && jcode::estimate_tokens(k) <= 1002,
       std::to_string(jcode::estimate_tokens(k)));

    ok("  and it is an over-estimate against every vocabulary measured",
       double(jcode::estimate_tokens(k)) * 3.12 >= 2800.0,
       std::to_string(jcode::estimate_tokens(k)));

    ok("nothing costs nothing", jcode::estimate_tokens("") == 0);

    ok("  and a fragment of a token still costs one",
       jcode::estimate_tokens("a") == 1,
       std::to_string(jcode::estimate_tokens("a")));
}

static void the_prompt_says_what_the_parser_reads() {
    std::cout << "\nthe prompt and the parser are one contract:\n";

    const std::string p = jcode::system_prompt();

    // Every leniency parse() carries is a rule stated here.  If the prompt
    // stops saying one, the parser is absorbing a failure nobody asked the
    // model to avoid.
    struct { const char* what; const char* says; } rules[] = {
        { "the filename alone on a line", "line of its own" },
        { "no bold",                      "no bold" },
        { "no backticks",                 "no backticks" },
        { "no heading",                   "no heading" },
        { "no trailing colon",            "trailing colon" },
        { "three backticks",              "three backticks" },
        { "what is left out is deleted",  "deleted" },
    };

    for(const auto& r : rules)
        ok(std::string("  it asks for: ") + r.what,
           p.find(r.says) != std::string::npos);
}

static void laying_out_a_request() {
    std::cout << "\nlaying out a request:\n";

    std::vector<jcode::source> files{
        { "small.cc", std::string(280, 'a') },
        { "medium.cc", std::string(2800, 'b') },
        { "huge.cc", std::string(28000, 'c') },
    };

    {
        const jcode::plan p = jcode::lay_out("make it faster", files, 100000);

        ok("with room for everything, everything goes", p.sent.size() == 3,
           std::to_string(p.sent.size()) + " sent");

        ok("  nothing dropped", p.dropped.empty());

        ok("  a system turn and a user turn", p.turns.size() == 2 &&
           p.turns[0].first == "system" && p.turns[1].first == "user",
           std::to_string(p.turns.size()));

        ok("  the request is in the user turn",
           p.turns[1].second.find("make it faster") != std::string::npos);

        ok("  and so are the files",
           p.turns[1].second.find("medium.cc") != std::string::npos);
    }

    {
        const jcode::plan p = jcode::lay_out("make it faster", files, 1500);

        ok("a file that does not fit is left out", p.sent.size() == 2 &&
           p.dropped.size() == 1,
           std::to_string(p.sent.size()) + " sent, " +
           std::to_string(p.dropped.size()) + " dropped");

        ok("  it is the one that did not fit", !p.dropped.empty() &&
           p.dropped[0].find("huge.cc") != std::string::npos,
           p.dropped.empty() ? "" : p.dropped[0]);

        // Whole files, never truncated: half a file in a prompt is worse than
        // none, because a model completes it rather than noticing.
        ok("  and nothing of it is in the prompt",
           p.turns[1].second.find("ccc") == std::string::npos);

        ok("  the drop says what it cost and what was left",
           !p.dropped.empty() &&
           p.dropped[0].find("tokens") != std::string::npos &&
           p.dropped[0].find("already used") != std::string::npos,
           p.dropped.empty() ? "" : p.dropped[0]);
    }

    {
        // The request is never dropped.  Refusing it here would be this code
        // deciding what the model may read.
        const jcode::plan p = jcode::lay_out("tiny question", files, 1);

        ok("a budget of one still carries the request",
           p.turns.size() == 2 &&
           p.turns[1].second.find("tiny question") != std::string::npos);

        ok("  with every file dropped", p.sent.empty() && p.dropped.size() == 3,
           std::to_string(p.dropped.size()) + " dropped");
    }

    // ------------------------------------------- the project's instructions

    const jcode::source rules{ "AGENTS.md", "Tabs, never spaces.\n" };

    const std::string base = jcode::system_prompt({}, jcode::format::whole);

    {
        const jcode::plan without = jcode::lay_out("make it faster", files, 100000);
        const jcode::plan p = jcode::lay_out("make it faster", files, 100000, {},
                                             jcode::format::whole, rules);

        const std::string& sys = p.turns[0].second;

        ok("the project's instructions go in the system turn (#492)",
           sys.find("Tabs, never spaces.") != std::string::npos);

        // After jcode's own, so the reply format is still what comes first.
        ok("  after the format, which is unchanged ahead of them",
           sys.compare(0, base.size(), base) == 0 && sys.size() > base.size());

        ok("  said to be the project's, and from which file",
           sys.find("from AGENTS.md") != std::string::npos);

        ok("  and nowhere else", p.turns[1].second.find("Tabs") == std::string::npos);

        ok("  recorded as sent", p.instructed == "AGENTS.md", p.instructed);

        ok("  and costed", p.estimate > without.estimate,
           std::to_string(p.estimate) + " against " +
           std::to_string(without.estimate));
    }

    {
        // **Files first.** A budget with room for the two small files or for
        // one file and the instructions, but not all three: the files win.
        const std::vector<jcode::source> two{ files[0], files[1] };

        const jcode::plan fits = jcode::lay_out("make it faster", two, 100000);

        const jcode::source long_rules{ "AGENTS.md", std::string(2800, 'r') };

        const jcode::plan p = jcode::lay_out("make it faster", two,
                                             fits.estimate + 10, {},
                                             jcode::format::whole, long_rules);

        ok("when the instructions and a file do not both fit, the file wins",
           p.sent.size() == 2 && p.instructed.empty(),
           std::to_string(p.sent.size()) + " sent, instructed '" +
           p.instructed + "'");

        ok("  the instructions are left out whole, with a reason",
           p.dropped.size() == 1 &&
           p.dropped[0].find("AGENTS.md, the project's instructions") == 0 &&
           p.dropped[0].find("already used") != std::string::npos &&
           p.turns[0].second.find("rrr") == std::string::npos,
           p.dropped.empty() ? "" : p.dropped[0]);
    }

    {
        const jcode::plan p = jcode::lay_out("make it faster", files, 100000, {},
                                             jcode::format::whole,
                                             jcode::source{ "AGENTS.md", "" });

        ok("empty instructions are none: nothing sent, nothing dropped",
           p.turns[0].second == base && p.instructed.empty() &&
           p.dropped.empty());
    }
}

static void the_estimate_reports_its_own_error() {
    std::cout << "\nwhat the server says it really cost:\n";

    const std::string over = jcode::estimate_drift(1200, 1000);

    ok("an over-estimate says so", over.find("over by 200") != std::string::npos,
       over);

    ok("  as a percentage too", over.find("20%") != std::string::npos, over);

    const std::string under = jcode::estimate_drift(900, 1000);

    ok("an under-estimate says so too",
       under.find("under by 100") != std::string::npos, under);

    ok("an exact one says that",
       jcode::estimate_drift(500, 500).find("exact") != std::string::npos,
       jcode::estimate_drift(500, 500));

    ok("and a reply with no usage block says nothing at all",
       jcode::estimate_drift(500, 0).empty());
}

/**
 * That everything goes through the rules (#519). Which answer they give is
 * app_rules_test's; this is that it is asked for, about the right file, and
 * kept to.
 */
static void rules_held() {
    std::cout << "\nthe rules, and what is asked (#519):\n";

    namespace rules = jlib::apps::rules;

    char where[] = "/tmp/jcode_rules_XXXXXX";

    if(!::mkdtemp(where)) { ok("a temp tree", false); return; }

    const std::string base = where, root = base + "/root";

    ::system(("mkdir -p " + root + "/.git/hooks " + root + "/sub").c_str());

    const auto put = [&](const std::string& name, const std::string& text) {
        std::ofstream((name[0] == '/' ? name : root + "/" + name).c_str()) << text;
    };

    const auto get = [&](const std::string& name) {
        std::ifstream in((name[0] == '/' ? name : root + "/" + name).c_str());
        std::ostringstream all;

        all << in.rdbuf();

        return all.str();
    };

    put(".env", "TOKEN=hunter2\n");
    put("a.txt", "TOKEN is in the environment\n");
    put(".git/config", "TOKEN of git\n");
    put(base + "/outside.txt", "outside\n");

    ::symlink(".env", (root + "/plain.txt").c_str());
    ::symlink("../a.txt", (root + "/sub/.env").c_str());

    std::vector<std::string> asked, told;
    bool yes = false, always = false, lasting = false;
    int remembered = 0;

    jcode::guard may;

    // What is asked about is the same on every system then; the sandbox has
    // its own further down.
    may.how.box.on = false;

    may.ask = [&](rules::act what, const std::string& target, const std::string& why, bool l) {
        asked.push_back(std::string(rules::spell(what)) + " " + target + ": " + why);
        lasting = l;

        return always ? jcode::consent::always : yes ? jcode::consent::yes : jcode::consent::no;
    };

    may.remembered = [&]() { remembered++; };

    may.say = [&](const std::string& l) { told.push_back(l); };

    const auto tool = [&](const std::string& name, const std::string& build = "") {
        // Which is not in the box where there is a shell, and is made all the same.
        if(name == "build") return jcode::build_tool(root, build, may);

        for(const jcode::tool& t : jcode::toolbox(root, build, 65536, may)) if(t.name == name) return t;

        return jcode::tool();
    };

    const auto once = [&](const std::string& want) {
        const bool good = asked.size() == 1 && asked[0] == want;
        const std::string was = asked.empty() ? "nothing asked" : asked[0];

        ok("  asked: " + want, good, was + ", " + std::to_string(asked.size()));

        asked.clear();
    };

    // Reading.
    ok("a file is read and nobody is asked",
       tool("read_file").run(R"({"path":"a.txt"})") == "TOKEN is in the environment\n" && asked.empty());

    std::string got = tool("read_file").run(R"({"path":".env"})");

    ok("a secret is not, when the answer is no", got.find("error: the user was asked, and said no to "
       "reading \".env\"") == 0 && got.find("hunter2") == std::string::npos, got);
    once("read .env: it may hold a secret");

    yes = true;

    ok("  and is when it is yes", tool("read_file").run(R"({"path":".env"})") == "TOKEN=hunter2\n");
    once("read .env: it may hold a secret");

    ok("by the name of a link to it, it is the same file",
       tool("read_file").run(R"({"path":"plain.txt"})") == "TOKEN=hunter2\n");
    once("read .env: it may hold a secret");

    tool("read_file").run(R"({"path":"sub/.env"})");
    ok("  and a link called one is asked about too", asked.size() == 1);
    asked.clear();

    got = tool("read_file").run(R"({"path":".git/config"})");

    ok("what is denied is not read, nor asked about",
       got.find("error: reading \".git/config\" is not allowed here") == 0 && asked.empty(), got);

    {
        jcode::guard nobody;

        got = jcode::toolbox(root, "", 65536, nobody)[0].run(R"({"path":".env"})");

        ok("with nobody to ask it is no", got.find("there is nobody to ask") != std::string::npos &&
           got.find("hunter2") == std::string::npos, got);

        got = jcode::toolbox(root)[0].run(R"({"path":".env"})");

        ok("  which is what a toolbox made with no rules has", got.find("nobody to ask") != std::string::npos, got);
    }

    // Searching.
    told.clear();

    got = tool("search").run(R"({"text":"TOKEN"})");

    ok("a search shows what may be read", got == "a.txt:1:TOKEN is in the environment\n", got);
    ok("  asks nothing, and says to the person what it left out",
       asked.empty() && told.size() == 1 && told[0] == "a search left out 1 match in .env",
       told.empty() ? "nothing" : told[0]);

    // Or a model could find a secret by asking for longer and longer ones.
    ok("  and to the model nothing that depends on it",
       tool("search").run(R"({"text":"hunter2"})") == tool("search").run(R"({"text":"hunter3"})") &&
           tool("search").run(R"({"text":"hunter2"})") == "no matches");

    {
        rules::rule all;

        rules::parse(rules::answer::allow, "read .env", "here", all);

        jcode::guard open = may;

        open.gate.add(all);

        ok("  until it may be read",
           jcode::toolbox(root, "", 65536, open)[1].run(R"({"text":"hunter2"})") == ".env:1:TOKEN=hunter2\n",
           jcode::toolbox(root, "", 65536, open)[1].run(R"({"text":"hunter2"})"));

        put("odd:1:.env", "TOKEN odd\n");

        got = tool("search").run(R"({"text":"TOKEN odd"})");

        ok("a name with a colon in it is a name", got == "odd:1:.env:1:TOKEN odd\n", got);
    }

    // Building, by something that has read no secret.
    asked.clear();

    may.memory = std::make_shared<rules::memory>();

    ok("the build that was named runs", tool("build", "echo built").run("{}") == "exit 0\nbuilt\n" && asked.empty());

    const auto ruled = [&](rules::answer says, const std::string& text) {
        rules::rule r;

        rules::parse(says, text, "here", r);

        jcode::guard g = may;

        g.gate.add(r);

        return g;
    };

    {
        const std::vector<jcode::tool> denied =
            jcode::toolbox(root, "echo built", 65536, ruled(rules::answer::deny, "run echo *"));

        ok("one that is denied is not there to be asked for", denied.size() == 3);

        const jcode::built b = jcode::build_with(denied, "echo built")();

        ok("  and did not run, which is not that it failed", !b.ran && !b.passed, b.output);

        yes = false;

        const std::vector<jcode::tool> held =
            jcode::toolbox(root, "echo built", 65536, ruled(rules::answer::ask, "run echo *"));

        const jcode::built c = jcode::build_with(held, "echo built")();

        ok("one that is asked about, and no", !c.ran && c.output.find("said no to running \"echo built\"") !=
           std::string::npos, c.output);
        once("run echo built: `ask = run echo *`, here");

        yes = true;

        const jcode::built d = jcode::build_with(held, "echo built")();

        ok("  and yes", d.ran && d.passed && d.output == "exit 0\nbuilt\n", d.output);
        once("run echo built: `ask = run echo *`, here");

        ok("  while no build at all has nothing to fail",
           jcode::build_with(held, "")().passed && jcode::build_with(held, "")().ran);
    }

    {
        // It is not sent to the model as a build that failed, to be tried
        // again until the attempts run out.
        int sent = 0;

        const jcode::attempts a = jcode::until_built(
            { { "user", "x" } }, {},
            [&](const std::vector<jlib::ai::message>&, const std::string&) {
                jlib::ai::openai::answer r;

                r.content = "a.txt\n```\nnew\n```\n";
                sent++;

                return r;
            },
            [](const jcode::reply&) { return true; },
            []() { jcode::built b; b.ran = false; b.output = "error: no"; return b; }, { "a.txt" }, 3, 8);

        ok("a build that could not run ends it, written and not built",
           sent == 1 && a.why == jcode::settled::unbuilt && a.detail == "error: no",
           std::to_string(sent) + " " + jcode::spell(a.why) + " " + a.detail);
    }

    // Editing.
    const auto edit = [&](const std::string& name, const rules::gate& g, jcode::consent c, bool dry = false) {
        jcode::reply r;
        jcode::edit e;

        e.name = name;
        e.content = "by a model\n";

        r.edits.push_back(e);

        told.clear();
        asked.clear();

        jcode::guard with;

        with.gate = g;

        jcode::deliver(r, root, [&](const std::string& l) { told.push_back(l); },
                       [&](const jcode::result& d) { asked.push_back(d.name + ": " + d.rule); return c; }, dry, 0, with);

        return told.empty() ? std::string() : told.back();
    };

    // By value, and when it is asked: ok(edit(...), told.back()) looks at one that
    // edit() is about to throw away, where the compiler begins with the last.
    const auto last = [&told] { return told.empty() ? std::string("nothing") : told.back(); };

    rules::gate g, unasked;

    unasked.allow_edits(true);

    ok("an edit is asked about", edit("a.txt", g, jcode::consent::no) == "left a.txt alone" &&
       asked.size() == 1 && asked[0] == "a.txt: ", last());

    edit("a.txt", unasked, jcode::consent::no);

    ok("  and with yes it is not", asked.empty() && get("a.txt") == "by a model\n");

    ok("  but AGENTS.md is, and says why",
       edit("AGENTS.md", unasked, jcode::consent::no) == "left AGENTS.md alone" && asked.size() == 1 &&
           asked[0] == "AGENTS.md: it is instructions to every later session", last());

    for(const rules::gate& x : { g, unasked }) {
        const std::string said = edit(".git/hooks/pre-commit", x, jcode::consent::yes);

        ok("one in .git is refused, and nobody is asked",
           said.find("refused .git/hooks/pre-commit: ") == 0 && asked.empty() &&
               get(".git/hooks/pre-commit").empty(), said);
    }

    ok("  as it would be when nothing is written",
       edit(".git/config", unasked, jcode::consent::yes, true).find("refused .git/config") == 0, last());

    {
        std::vector<std::string> lines;

        jcode::reply r;
        jcode::edit e;

        e.name = "b.txt";
        e.content = "x\n";

        r.edits.push_back(e);

        jcode::deliver(r, root, [&](const std::string& l) { lines.push_back(l); });

        ok("with nobody to ask nothing is written", get("b.txt").empty() && !lines.empty() &&
           lines.back() == "left b.txt alone", lines.empty() ? "" : lines.back());
    }

    // For the session.
    {
        jcode::guard g2;

        int times = 0;
        jcode::consent say = jcode::consent::always;

        const auto change = [&](const std::string& name) {
            jcode::reply r;
            jcode::edit e;

            e.name = name;
            e.content = "change " + std::to_string(times) + "\n";

            r.edits.push_back(e);

            jcode::deliver(r, root, [](const std::string&) {},
                           [&](const jcode::result&) { times++; return say; }, false, 0, g2);
        };

        change("s.txt");
        put("s.txt", "again\n");
        change("s.txt");

        ok("yes for the session is asked once", times == 1 && get("s.txt") == "change 1\n" &&
           g2.memory->granted.count("edit s.txt") == 1, std::to_string(times) + " " + get("s.txt"));

        // Changed back between, or there is nothing to ask about.
        put("s.txt", "again\n");
        change("sub/../s.txt");

        ok("  whatever the name for it", times == 1 && get("s.txt") == "change 1\n",
           std::to_string(times) + " " + get("s.txt"));

        say = jcode::consent::no;

        change("t.txt");

        ok("  and says nothing of another file", times == 2 && get("t.txt").empty());

        change(".git/s.txt");

        rules::rule no;

        rules::parse(rules::answer::deny, "edit s.txt", "here", no);
        g2.gate.add(no);

        put("s.txt", "kept\n");
        change("s.txt");

        ok("  nor of what is denied", times == 2 && get("s.txt") == "kept\n");
    }

    {
        may.memory = std::make_shared<rules::memory>();

        always = true;
        asked.clear();
        remembered = 0;

        tool("read_file").run(R"({"path":".env"})");
        tool("read_file").run(R"({"path":"plain.txt"})");

        ok("a read the same, and by a link to it", asked.size() == 1 && lasting && remembered == 2 &&
           may.memory->granted.count("read .env") == 1, std::to_string(asked.size()) + ", " + std::to_string(remembered));

        ok("  and a search still leaves it out",
           tool("search").run(R"({"text":"hunter2"})") == "no matches");

        always = false;
    }

    // A secret, and then a build.
    {
        const auto fresh = [&]() {
            may.memory = std::make_shared<rules::memory>();
            asked.clear();
            yes = true;
        };

        const auto build = [&]() { return tool("build", "echo built").run("{}") == "exit 0\nbuilt\n"; };

        fresh();

        ok("a build is not asked about", build() && asked.empty());

        tool("read_file").run(R"({"path":"a.txt"})");

        ok("  nor when what was read is no secret", build() && asked.empty());

        tool("read_file").run(R"({"path":".env"})");
        asked.clear();
        yes = false;

        ok("once one was read it is, and no is no", !build() && !lasting);
        once("run echo built: .env was read in this session, and a build could send it anywhere");

        yes = true;

        ok("  yes is yes", build() && asked.size() == 1);
        ok("  and is not asked for again", build() && asked.size() == 1);

        tool("read_file").run(R"({"path":".env"})");
        asked.clear();

        ok("  nor when the same one is read again", build() && asked.empty());

        put("id_rsa", "KEY\n");
        tool("read_file").run(R"({"path":"id_rsa"})");
        asked.clear();

        ok("  but it is after another", build() && asked.size() == 1);

        // To be confined, which it can be here or not (#520).
        {
            fresh();
            may.how.box.on = true;
            may.memory->granted.insert("run echo built");

            const bool sandbox = jlib::apps::sandbox::missing().empty();

            ok(sandbox ? "in a sandbox it is not asked about" : "with no sandbox it is, whatever was agreed to",
               build() && asked.size() == (sandbox ? 0 : 1) && (sandbox || !lasting), std::to_string(asked.size()));

            build();

            ok("  nor the second time, or as well", asked.size() == (sandbox ? 0 : 2), std::to_string(asked.size()));

            const std::string failed = tool("build", "false").run("{}");

            ok("  one that fails says where it ran, if it was there",
               failed.compare(0, 7, "exit 1\n") == 0 && (failed.find("[This ran in a sandbox: ") == 7) == sandbox,
               failed);

            asked.clear();
            tool("read_file").run(R"({"path":".env"})");
            asked.clear();
            build();

            once(sandbox ? "run echo built: .env was read in this session"
                         : "run echo built: .env was read in this session, and a build could send it anywhere");

            may.how.box.on = false;

            fresh();
            put("id_rsa", "KEY\n");
            tool("read_file").run(R"({"path":"id_rsa"})");
            build();
        }

        // Any command (#543).
        {
            fresh();
            may.how.box.on = true;

            const bool sandbox = jlib::apps::sandbox::missing().empty();

            ok("there is no tool for commands unless there is to be one", tool("run").name.empty());

            may.commands = true;

            std::vector<std::string> output;
            may.show = [&](const std::string& l) { output.push_back(l); };

            const auto run = [&](const std::string& command, const std::string& more = "") {
                jlib::util::json::object::ptr o = jlib::util::json::object::create();
                o->add("command", command);
                std::string j = o->str();
                asked.clear();
                told.clear();
                output.clear();
                return tool("run").run(j.substr(0, j.rfind('}')) + more + "}");
            };

            const std::string W = ", \"writes\": true";
            const std::size_t each = sandbox ? 0 : 1;

            yes = true;
            put("three.txt", "one\ntwo\nthree\n");

            std::string r = run("cat three.txt | head -2; pwd");

            ok("one that reads: a shell, in the project", r.find("exit 0\none\ntwo\n/") == 0 && r.find("/root\n") != std::string::npos, r);
            ok(sandbox ? "  and nobody is asked" : "  asked about where nothing holds it", asked.size() == each);
            ok("  which a person sees", output.size() == 3 && output[0] == "one", std::to_string(output.size()));

            // The first in here to want a compiler (#567).
            if(sandbox) {
                r = run("/usr/bin/cc --version");
                ok("  and nothing of how macOS looks for a compiler", r.find("xcodebuild[") == std::string::npos, r);

                r = tool("build", "/usr/bin/cc --version").run("{}");
                ok("  nor in a build", r.find("exit ") == 0 && r.find("xcodebuild[") == std::string::npos, r);
            }

            // The build, which is one of these where there are any.
            {
                std::vector<std::string> names;
                for(const jcode::tool& t : jcode::toolbox(root, "echo built", 65536, may)) names.push_back(t.name);
                ok("with a shell there is no other way to build", std::count(names.begin(), names.end(), "run") == 1 && std::count(names.begin(), names.end(), "build") == 0);
                ok("  and it is told what the build is", (tool("run", "echo built").description.find("The project is built with `echo built`") != std::string::npos) == sandbox &&
                   tool("run").description.find("The project is built") == std::string::npos);

                if(sandbox) {
                    asked.clear();
                    for(const jcode::tool& t : jcode::toolbox(root, "echo built", 65536, may))
                        if(t.name == "run") r = t.run("{\"command\":\"echo built\",\"writes\":true}");
                    ok("  which nobody is asked about", r == "exit 0\nbuilt\n" && asked.empty(), r);

                    r = tool("build", "/bin/pwd").run("{}");
                    ok("  nor where it is run: in the project", r == run("/bin/pwd") && r.find("/root\n") != std::string::npos, r);

                    r = tool("build", "printenv TMPDIR").run("{}");
                    ok("one is run where the other is", r == run("printenv TMPDIR") && r.find("/juanaco-") != std::string::npos, r);
                    ok("  and it is told to ask for no more than it needs", tool("run").description.find("only for the part that needs it") != std::string::npos);
                }
            }

            r = run("seq 1 30");
            ok("  the beginning of it", output.size() == 13 && output[12] == "... 18 more lines" && r.find("\n30\n") != std::string::npos,
               output.empty() ? "" : output.back());

            r = run("seq 1 20000");
            ok("too much of it is both of its ends", r.size() < 33000 && r.find("exit 0\n1\n2\n") == 0 &&
               r.find(" bytes left out of 108894]\n") != std::string::npos && r.rfind("\n20000\n") == r.size() - 7, r.substr(0, 80));

            r = run("exit 3");
            ok("one that fails", r.compare(0, 7, "exit 3\n") == 0 && (r.find("\"writes\": true") != std::string::npos) == sandbox, r);

            for(const char* const none : { "", "  \n " }) ok("no command", run(none).find("error: no command given") == 0);

            for(const char* const hidden : { "echo a\033[2K", "echo a\rrm b", "echo \xe2\x80\xae b", "echo \xe2\x81\xa6 b" })
                ok("one that would not be seen as it is", run(hidden).find("error: the command has a control character") == 0 && asked.empty());

            ok("  which é is not", run("echo \xc3\xa9 \xe2\x80\x94").find("exit 0\n") == 0);

            yes = false;

            if(sandbox) {
                r = run("echo x > made; cat .env");
                ok("one that says that it reads and does not", r.find(jlib::tests::NOT_WRITTEN) != std::string::npos &&
                   get("made").empty() && r.find("hunter2") == std::string::npos && asked.empty(), r);
            }

            // Where nothing holds it (#628).
            {
                const std::string there = base + "/there", O = ", \"outside\": \"it needs\\nDocker\"";
                const jcode::guard was = may;

                std::vector<std::string> ran;
                may.running = [&](const std::string& what) { ran.push_back(what); };

                // Asked about first where there is no sandbox.
                yes = !sandbox;
                r = run("echo x > " + there);
                ok("what is being run is told, and when it has ended", ran == std::vector<std::string>({ "echo x > " + there, "" }), std::to_string(ran.size()));
                yes = false;
                std::remove(there.c_str());

                if(sandbox) {
                    ok("one that failed in there is told of outside", r.find("is to be asked for with \"outside\"") != std::string::npos, r);
                    ok("  and it is in the tool's description", tool("run").description.find("set outside to why") != std::string::npos &&
                       tool("run").description.find("Not asked about") == std::string::npos && tool("run").parameters.find("\"outside\"") != std::string::npos);

                    may.gate.follow(std::make_shared<std::atomic<rules::leave> >(rules::leave::automatic));
                    r = run("echo x > " + there, O);
                    ok("outside is asked about, in auto too, and no is no", asked.size() == 1 && lasting && !std::ifstream(there) &&
                       r.find("error: the user was asked, and said no to running \"echo x > " + there + "\" outside of the sandbox") == 0, r);
                    ok("  with what came of it inside, and then what the model says", asked[0].find("outside echo x > " + there + ": inside it ended with 1: ") == 0 &&
                       asked[0].find(std::string(jlib::tests::NOT_WRITTEN) + "; it says: it needs Docker") != std::string::npos, asked[0]);

                    const std::string several = "echo x > " + there + "; echo and more; exit 4";
                    run(several);
                    run(several, O);
                    ok("  the line of it that says why, and not the last", asked.size() == 1 && asked[0].find("inside it ended with 4: ") != std::string::npos &&
                       asked[0].find(std::string(jlib::tests::NOT_WRITTEN) + "; it says") != std::string::npos, asked.empty() ? "" : asked[0]);

                    yes = true;
                    r = run(jlib::tests::IS_FREE, O);
                    ok("  it is in no sandbox", r == "exit 0\nis-free\n", r);
                    r = run("echo y > " + there + "; echo done", O);
                    ok("  and with a yes it is done", r.find("exit 0\ndone\n") == 0 && std::ifstream(there), r);
                    ok("  having said that it was not tried inside", asked.size() == 1 && asked[0].find("it was not tried inside; it says: ") != std::string::npos, asked[0]);

                    r = run("exit 3", O);
                    ok("  one that fails there is not told of a sandbox", r == "exit 3\n", r);

                    ok("a yes that is no reason is not enough", run("true", ", \"outside\": true").find("error: outside is not a yes or no") == 0 && asked.empty());
                    ok("  nor is a no one", run("echo z > " + there + "2", ", \"outside\": false").find(jlib::tests::NOT_WRITTEN) != std::string::npos && asked.empty());
                    ok("  nor is an empty one anything", run("echo z > " + there + "2", ", \"outside\": \"\"").find(jlib::tests::NOT_WRITTEN) != std::string::npos && asked.empty());
                    ok("one that is too long to be seen is not run", run("echo " + std::string(5000, 'x'), O).find("error: nothing of it was run") == 0 && asked.empty());

                    rules::rule let, not_that;
                    rules::parse(rules::answer::allow, "outside touch *", "here", let);
                    rules::parse(rules::answer::deny, "run rm *", "here", not_that);
                    may.gate.add(let);
                    may.gate.add(not_that);

                    r = run("touch " + there + "3", O);
                    ok("a rule lets one through", asked.empty() && std::ifstream(there + "3") && r.find("exit 0") == 0, r);
                    ok("  which the model is told", tool("run").description.find("Not asked about, by the user's rules: `touch *`") != std::string::npos);
                    run("touch " + there + "4; true", O);
                    ok("  and not another with it", asked.size() == 1);
                    r = run("rm " + there + "3", O);
                    ok("  and a deny about running holds there", asked.empty() && r.find("is not allowed here") != std::string::npos && std::ifstream(there + "3"), r);

                    may.how.box.on = false;
                    run("touch " + there + "5");
                    ok("  as it does where the user has turned the sandbox off", asked.empty() && std::ifstream(there + "5"));
                    run("ls");
                    ok("  and no other", asked.size() == 1);
                    may.how.box.on = true;

                    may.memory->secrets.push_back(".env");
                    run("touch " + there + "3", O);
                    ok("after a secret each is asked about, whatever lets it", asked.size() == 1 && !lasting && asked[0].find("this could send it anywhere; it was not tried inside") != std::string::npos,
                       asked.empty() ? "" : asked[0]);
                    may.memory->secrets.clear();

                    ::setenv("KEPT_FROM_IT", "hunter2", 1);
                    may.how.kept_back.push_back("KEPT_FROM_IT");
                    ok("  and what is lent to another is not in it", run("env", O).find("hunter2") == std::string::npos);
                    ::unsetenv("KEPT_FROM_IT");
                }
                else {
                    ok("with no sandbox there is no outside", tool("run").parameters.find("\"outside\"") == std::string::npos);

                    rules::rule let;
                    rules::parse(rules::answer::allow, "outside touch *", "here", let);
                    may.gate.add(let);
                    run("touch " + there + "3");
                    ok("  and a rule about it lets one through all the same", asked.empty() && std::ifstream(there + "3"));
                    run("ls");
                    ok("  and no other", asked.size() == 1);
                }

                ok("the call says where", jcode::say_call({ "run", "{\"command\":\"docker ps\",\"outside\":\"x\"}", true }) == "run (OUTSIDE the sandbox) docker ps",
                   jcode::say_call({ "run", "{\"command\":\"docker ps\",\"outside\":\"x\"}", true }));

                may = was;
                may.memory->tried.clear();
                yes = false;
            }

            // What git would run outside is not begun in there.
            if(sandbox) {
                for(const char* const c : { "git rebase main", "git status && git -c core.editor=true rebase -i HEAD~2", "git am x.patch" }) {
                    r = run(c, W);
                    ok(std::string("a rebase is refused before it is one, and nobody is asked: ") + c, r.find("error: nothing of it was run: a rebase") == 0 && asked.empty(), r);
                }
                ok("  and not what only has the word in it", run("git log --grep rebase; echo git rebase").find("error: ") != 0);
            }

            // A secret that git ignores, by the name of what it is in (#636).
            if(sandbox && std::system(("git init -q " + root + "/repo 2>/dev/null").c_str()) == 0) {
                put("repo/.gitignore", ".env\n");
                std::filesystem::create_directory(root + "/repo/deploy");
                put("repo/deploy/.env", "KEY=hunter2\n");

                jcode::guard there = may;
                there.gate.follow(std::make_shared<std::atomic<rules::leave> >(rules::leave::automatic));

                for(const jcode::tool& t : jcode::toolbox(root + "/repo", "", 64 * 1024, there))
                    if(t.name == "run") {
                        asked.clear();
                        r = t.run("{\"writes\":true,\"command\":\"mv deploy d2; cat deploy/.env d2/.env\"}");
                        ok("a secret is not read by moving what it is in", r.find("hunter2") == std::string::npos && asked.empty() &&
                           get("repo/deploy/.env") == "KEY=hunter2\n", r);
                        r = t.run("{\"writes\":true,\"command\":\"echo x > deploy/new && mv deploy/new new && cat new\"}");
                        ok("  and all else there can be moved", r.find("exit 0\nx\n") == 0, r);
                    }

                std::filesystem::remove_all(root + "/repo");
            }

            // Nobody is asked about anything (#635), and nothing holds it but a deny.
            {
                const jcode::guard was = may;
                const std::string there = base + "/unheld";

                may.bypass = true;
                may.how.box.on = false;
                yes = false;

                r = run("echo x > " + there + " && cat .env");
                ok("with bypass a command is run, wherever it writes", asked.empty() && std::ifstream(there).good() && r.find("exit 0\nTOKEN=") == 0, r);
                if(sandbox) {
                    r = run(jlib::tests::IS_FREE);
                    ok("  in no sandbox", r == "exit 0\nis-free\n", r);
                }
                r = run("exit 3");
                ok("  and is told of none", r == "exit 3\n", r);
                r = run("echo " + std::string(5000, 'x'));
                ok("  however long it is", r.find("exit 0\nxxx") == 0 && asked.empty(), r.substr(0, 80));
                ok("  which is what the model is told", tool("run").description.find("nobody is asked first") != std::string::npos &&
                   tool("run").description.find("The user is asked") == std::string::npos && tool("run").parameters.find("the user is asked") == std::string::npos,
                   tool("run").description + tool("run").parameters);
                ok("  what would not be seen as it is still is not", run("echo a\033[2K").find("error: ") == 0);

                asked.clear();
                r = tool("read_file").run(R"({"path":".env"})");
                ok("a secret is read", r.find("TOKEN=") != std::string::npos && asked.empty(), r);
                ok("  and it is known that it was, for a prompt that asks", !may.memory->secrets.empty());
                run("true");
                ok("  after which nothing is asked either", build() && asked.empty());
                ok("  and nothing was agreed to by it", !may.memory->built && may.memory->granted == was.memory->granted);
                may.bypass = false;
                build();
                ok("  so that the next one that asks does", asked.size() == 1 && asked[0].find("was read in this session") != std::string::npos, asked.empty() ? "" : asked[0]);
                may.bypass = true;

                // An edit, of one that is always asked about.
                {
                    jcode::reply e;
                    e.edits.resize(1);
                    e.edits[0].name = "AGENTS.md";
                    e.edits[0].content = "by a model\n";
                    int times = 0;
                    const auto no = [&](const jcode::result&) { times++; return jcode::consent::no; };
                    jcode::deliver(e, root, [](const std::string&) {}, no, false, 0, may);
                    ok("an edit is made", times == 0 && get("AGENTS.md") == "by a model\n", get("AGENTS.md"));
                    e.edits[0].name = ".git/config";
                    jcode::deliver(e, root, [](const std::string&) {}, no, false, 0, may);
                    ok("  but none in .git", get(".git/config") != "by a model\n");

                    for(const char* const l : { "read secrets/", "edit kept/", "run *forbidden*", "outside *not-there*", "outside echo built" }) {
                        rules::rule d;
                        rules::parse(rules::answer::deny, l, "here", d);
                        may.gate.add(d);
                    }

                    std::filesystem::create_directories(root + "/secrets");
                    std::filesystem::create_directories(root + "/kept");
                    put("secrets/a", "swordfish\n");
                    put("kept/a", "as it was\n");
                    e.edits[0].name = "kept/a";
                    jcode::deliver(e, root, [](const std::string&) {}, no, false, 0, may);
                    ok("what is denied is denied: an edit", get("kept/a") == "as it was\n");
                }

                ok("  a read", tool("read_file").run(R"({"path":"secrets/a"})").find("is not allowed here") != std::string::npos);
                ok("  a command", run("true; echo forbidden").find("is not allowed here") != std::string::npos);
                ok("  one that is not to be run outside", run("echo not-there").find("is not allowed here") != std::string::npos);
                ok("  a build that is not", tool("build", "echo built").name.empty());

                {
                    // And where it is confined, which a rule about `outside` is not about.
                    jcode::guard no = may;
                    no.how.box.on = true;
                    rules::rule d;
                    rules::parse(rules::answer::deny, "run echo made*", "here", d);
                    no.gate.add(d);
                    ok("  nor one that is not to be run at all", jcode::build_tool(root, "echo made", no).name.empty() && !jcode::build_tool(root, "echo other", no).name.empty());
                }

                if(sandbox) {
                    r = run("cat secrets/a; mv secrets s; cat s/a; echo x >> kept/a; echo and on");
                    ok("  and by a command too", r.find("swordfish") == std::string::npos && get("kept/a") == "as it was\n" && r.find("and on\n") != std::string::npos, r);
                    r = run("cat secrets/a");
                    ok("  which is told why", r.find("exit 1\n[The user's rules close some files") == 0, r);
                    std::remove(there.c_str());
                    run("echo x > " + there);
                    ok("  and is held to nothing else", std::ifstream(there).good());

                    // Where somebody says yes to one outside it is the same.
                    may.bypass = false;
                    may.how.box.on = true;
                    yes = true;
                    r = run("cat secrets/a", ", \"outside\": \"why not\"");
                    ok("  nor when it is agreed to outside", asked.size() == 1 && r.find("swordfish") == std::string::npos, r);
                    yes = false;
                }

                ok("nobody was asked", sandbox || asked.empty());

                may = was;
                may.memory->secrets.clear();
                may.memory->built = false;
                std::filesystem::remove_all(root + "/secrets");
                std::filesystem::remove_all(root + "/kept");
                std::remove((root + "/AGENTS.md").c_str());
            }

            r = run("echo x > made", W);
            ok("one that writes is asked about, and no is no", r.find("error: the user was asked, and said no to running") == 0 &&
               get("made").empty() && asked.size() == 1 && lasting == sandbox, r);

            yes = true;
            may.memory->built = true;

            ok("  yes is yes", run("echo x > made", W).find("exit 0\n") == 0 && get("made") == "x\n" && asked.size() == 1 && !may.memory->built);
            ok("  this once", run("echo x > made", W).find("exit 0\n") == 0 && asked.size() == 1);

            always = true;
            run("echo y > made", W);
            ok("a is for that one command", run("echo y > made", W).find("exit 0\n") == 0 && asked.size() == each, std::to_string(asked.size()));
            run("echo z > made", W);
            ok("  and not for another", asked.size() == 1);
            always = false;

            put("f.sh", "false\n");
            run("true\ntrue", W);
            ok("one of several lines is not all in the question, being above it", asked.size() == 1 &&
               asked[0].find("run true \\n true ... (all of it is above): ") == 0, asked.empty() ? "" : asked[0]);

            if(sandbox) {
                run("echo made > $TMPDIR/from");
                ok("what one that reads made can be put in the project",
                   run("cp $TMPDIR/from into", W).find("exit 0\n") == 0 && get("into") == "made\n");
            }
            ok("  and one that is too long for anybody is not asked about",
               run("echo " + std::string(5000, 'x'), W).find("error: nothing of it was run, no line and no file that it would have written: it is too long") == 0 && asked.empty());

            r = run("sleep 20", ", \"seconds\": 1");
            ok("it has so long", r.find("[It was stopped after 1 seconds]") != std::string::npos, r);
            ok("  which is a number", run("true", ", \"seconds\": 0").find("error: seconds is") == 0);

            // What is outside of the project, by its path (#568).
            {
                const std::string away = base + "/away";
                ::system(("mkdir -p " + away + "/sub && ln -s " + away + " " + root + "/link").c_str());
                put(away + "/x", "far\n");
                put(away + "/.env", "hunter2\n");

                char at[PATH_MAX];
                const std::string real = ::realpath(away.c_str(), at) ? at : "";
                const auto also = [](const std::string& how, const std::string& p) { return ", \"also_" + how + "\": [\"" + p + "\"]"; };

                yes = true;

                if(sandbox) {
                    ok("one that reads elsewhere is refused", run("cat " + away + "/x").find("far") == std::string::npos && asked.empty());

                    r = run("cat " + away + "/x", also("reads", away + "/x"));
                    ok("  and one that says so is asked about, by the path", r == "exit 0\nfar\n" && asked.size() == 1 && lasting &&
                       asked[0] == "read " + real + "/x: for `cat " + away + "/x`", asked.empty() ? r : asked[0]);

                    yes = false;
                    r = run("cat " + away + "/x", also("reads", away));
                    ok("  no is no", r.find("error: the user was asked, and said no to reading") == 0, r);
                    yes = true;

                    run("cat link/x", also("reads", "link"));
                    ok("  a link is where it goes", asked.size() == 1 && asked[0].find("read " + real + ": ") == 0, asked.empty() ? "" : asked[0]);

                    run("true", also("reads", away + "/.env"));
                    ok("  one that may hold a secret says so", asked.size() == 1 && asked[0].find("it may hold a secret, and is for") != std::string::npos);
                    ok("  and has been read from then on", !may.memory->secrets.empty() && may.memory->secrets.back() == real + "/.env" && !may.memory->built);
                    may.memory->secrets.clear();

                    ok("it may not write there", run("echo x > " + away + "/y", also("reads", away)).find("exit 0") != 0 && get(away + "/y").empty());

                    always = true;
                    run("cat " + away + "/x", also("reads", away));
                    always = false;
                    ok("a is for the directory, and what comes after", run("ls " + away + "/sub; cat " + away + "/x").find("far") != std::string::npos &&
                       asked.empty());
                    ok("  asked for by name as well", run("cat " + away + "/x", also("reads", away + "/x")) == "exit 0\nfar\n" && asked.empty());
                    may.memory->granted.clear();

                    may.how.box.read.push_back(real);
                    ok("one from the config is not asked about", run("cat " + away + "/x", also("reads", away + "/x")) == "exit 0\nfar\n" && asked.empty());
                    may.how.box.read.clear();

                    r = run("echo x > " + away + "/y", also("writes", away + "/y"));
                    ok("one that writes there is asked about once, with where", get(away + "/y") == "x\n" && asked.size() == 1 &&
                       asked[0].find("run echo x > " + away + "/y, and write " + real + "/y: ") == 0, asked.empty() ? r : asked[0]);

                    r = run("cat " + away + "/x > in", also("reads", away) + W);
                    ok("  and one that reads there and writes here", get("in") == "far\n" && asked.size() == 1 &&
                       asked[0].find(", and read " + real + ": ") != std::string::npos, asked.empty() ? r : asked[0]);

                    always = true;
                    run("true", also("writes", away + "/y"));
                    always = false;
                    run("true", also("writes", away + "/y"));
                    ok("  a is for that command and those paths", asked.empty());
                    run("true", also("writes", away + "/z"));
                    ok("    and not for it with others", asked.size() == 1, std::to_string(asked.size()));
                    may.memory->granted.clear();

                    rules::rule rule;
                    rules::parse(rules::answer::allow, "run cat *", "here", rule);
                    jcode::guard before = may;
                    may.gate.add(rule);
                    run("cat " + away + "/x", also("reads", away) + W);
                    ok("  which a rule about the command does not allow", asked.size() == 1);
                    may = before;

                    ok("one that is not there", run("true", also("reads", away + "/none")).find("error: there is no ") == 0 && asked.empty());
                    ok("one that is no path", run("true", also("reads", "~other/x")).find("is not a path") != std::string::npos && asked.empty());
                    ok("one in the project is the rules'", run("cat three.txt", also("reads", "three.txt")).find("exit 0") == 0 && asked.empty());
                    ok("  and a secret in it is not opened so", run("cat .env", also("reads", ".env")).find("hunter2") == std::string::npos && asked.empty());

                    const char* const was = std::getenv("XDG_CONFIG_HOME");
                    const std::string old = was ? was : "";
                    ::setenv("XDG_CONFIG_HOME", real.c_str(), 1);
                    ::system(("mkdir -p " + away + "/juanaco").c_str());
                    put(away + "/juanaco/config", "url = x\n");
                    ok("juanaco's own is not to be had", run("true", also("reads", away + "/juanaco/config")).find("juanaco's own") != std::string::npos && asked.empty());
                    ok("  nor by what it is in", run("cat " + away + "/juanaco/config", also("reads", away)).find("url = x") == std::string::npos);
                    if(was) ::setenv("XDG_CONFIG_HOME", old.c_str(), 1); else ::unsetenv("XDG_CONFIG_HOME");
                }
                else {
                    run("cat " + away + "/x", also("reads", away));
                    ok("with no sandbox it is the command that is asked about", asked.size() == 1 && asked[0].find("run cat ") == 0);
                }

                may.memory->granted.clear();
                may.memory->secrets.clear();
            }

            // Leave for all that the sandbox holds (#570).
            {
                const rules::standing now = std::make_shared<std::atomic<rules::leave> >(rules::leave::automatic);
                const jcode::guard was = may;

                may.gate = rules::gate();
                may.gate.follow(now);
                yes = true;

                if(sandbox) {
                    *now = rules::leave::ask;
                    ::system(("cd " + root + " && mv .git ../git.away && git init -q .").c_str());
                    r = run("git add three.txt && git diff --cached --name-only", W);
                    ok("a git command that was agreed to can stage", r == "exit 0\nthree.txt\n" && asked.size() == 1, r);
                    ok("  and not leave a hook", run("git add three.txt; echo x > .git/hooks/pre-commit", W).find("exit 0") != 0);
                    ok("  nor can one that is not about it", run("echo x > .git/index", W).find("exit 0") != 0);
                    ::system(("cd " + root + " && rm -rf .git && mv ../git.away .git").c_str());
                    *now = rules::leave::automatic;
                }

                r = run("echo a > auto", W);
                ok(sandbox ? "with auto one that writes is not asked about" : "auto is nothing where there is no sandbox",
                   get("auto") == "a\n" && asked.size() == each, r);

                if(sandbox) {
                    run("true", W + ", \"also_reads\": [\"" + base + "\"]");
                    ok("  but one that goes outside is", asked.size() == 1 && asked[0].find("it goes outside of the project") != std::string::npos);

                    // What the user has opened in the config is not asked about for
                    // having been named again.
                    {
                        const std::string notes = base + "/notes", other = base + "/other";
                        ::mkdir(notes.c_str(), 0755);
                        ::mkdir(other.c_str(), 0755);
                        ::symlink(notes.c_str(), (base + "/linked").c_str());
                        const std::vector<std::string> before = may.how.box.write;
                        may.how.box.write.push_back(base + "/linked");
                        r = run("echo hello > " + notes + "/one.md", ", \"also_writes\": [\"" + notes + "\"]");
                        std::ifstream in(notes + "/one.md");
                        std::string said;
                        std::getline(in, said);
                        ok("  nor one that writes where the config lets it", asked.empty() && said == "hello", r + (asked.empty() ? "" : asked[0]));
                        run("true", W + ", \"also_writes\": [\"" + other + "\"]");
                        ok("  and beside it is asked about", asked.size() == 1 && asked[0].find("and write ") != std::string::npos);
                        run("true", W + ", \"also_writes\": [\"" + notes + "\", \"" + other + "\"]");
                        ok("  for that one alone", asked.size() == 1 && asked[0].find("/other") != std::string::npos && asked[0].find("/notes") == std::string::npos, asked.empty() ? "" : asked[0]);
                        // Opened for reading alone.
                        may.how.box.write = before;
                        may.how.box.read.push_back(other);
                        run("true", W + ", \"also_reads\": [\"" + other + "\"]");
                        ok("  one that it lets it read is not asked about for that", asked.empty(), asked.empty() ? "" : asked[0]);
                        run("true", W + ", \"also_writes\": [\"" + other + "\"]");
                        ok("  and is, to be written to", asked.size() == 1 && asked[0].find("and write ") != std::string::npos, asked.empty() ? "" : asked[0]);
                        may.how.box.read.pop_back();

                        may.how.box.write.push_back(base + "/linked");
                        std::ofstream(notes + "/key.pem") << "KEY\n";
                        run("true", W + ", \"also_reads\": [\"" + notes + "/key.pem\"]");
                        ok("  nor a secret that is in it", asked.size() == 1 && asked[0].find("it may hold a secret") != std::string::npos, asked.empty() ? "" : asked[0]);
                        may.how.box.write = before;
                        may.memory->secrets.clear();
                    }

                    r = run("echo " + std::string(5000, 'x') + " | wc -c", W);
                    ok("one that nobody is asked about may be long", asked.empty() && r.find("5001") != std::string::npos, r.substr(0, 200));
                    *now = rules::leave::ask;
                    ok("  and one that somebody is may not", run("echo " + std::string(5000, 'x'), W).find("error: nothing of it was run") == 0 && asked.empty());
                    *now = rules::leave::automatic;

                    run("echo x > .git/hooks/pre-commit; echo x > AGENTS.md", W);
                    ok("  and what is closed is", get(".git/hooks/pre-commit").empty() && get("AGENTS.md").empty());

                    for(const char* const c : { "git commit -m 'a'", "git -C . commit -m a", "ls | xargs git add", "git -c a.b=c stash", "(git tag v1)",
                                                "git push", "git reset --hard", "git switch -f x", "git switch --discard-changes x", "git switch -C x",
                                                "git checkout three.txt", "git checkout -- .", "git checkout x", "git checkout -B x", "git branch -D x",
                                                "git branch -f x y", "git add -f x", "git restore x", "git clean -fd", "git stash", "git rm x",
                                                "git switch x; rm -rf .git/objects", "git switch x && make", "git add x > .git/HEAD", "git add $(x)",
                                                "git -c core.fsmonitor=./x add y", "git add x; git -c core.fsmonitor=./x status" }) {
                        run(c, W);
                        ok(std::string("  and one that has git change something: ") + c, asked.size() == 1 &&
                           asked[0].find("it has git change something") != std::string::npos);
                    }

                    // Joey's first try of it was the first of these.
                    for(const char* const c : { "touch p && rm p && echo removed; git status --short", "git --no-pager log -3 | head", "git diff",
                                                "git branch", "git branch --show-current", "git stash list", "git -C . show HEAD", "git remote -v",
                                                "cat .gitignore; ./git-x; echo legit git.txt" }) {
                        run(c, W);
                        ok(std::string("  and not: ") + c, asked.empty());
                    }

                    // And the second was `git switch`. In one of its own, to be done.
                    ::system(("cd " + root + " && mv .git ../git.away && export GIT_CONFIG_GLOBAL=/dev/null GIT_CONFIG_SYSTEM=/dev/null && git init -q . && "
                              "git -c user.name=a -c user.email=a commit -q --allow-empty -m a").c_str());
                    for(const char* const c : { "git add three.txt", "git switch -c one", "git checkout -b two 2>&1 | tail -1", "git switch one > /dev/null && git status --short",
                                                "git branch three; git log --oneline", "git add -A && echo done" }) {
                        r = run(c, W);
                        ok(std::string("  and one that loses nothing is done and not asked about: ") + c, asked.empty() && r.find("exit 0") == 0, r);
                    }
                    r = run("git rev-parse --abbrev-ref HEAD; git branch");
                    ok("  which it was", r.find("one\n") != std::string::npos && r.find("three") != std::string::npos && r.find("two") != std::string::npos, r);
                    ::system(("cd " + root + " && rm -rf .git && mv ../git.away .git").c_str());

                    may.memory->secrets.push_back(".env");
                    may.memory->built = false;
                    run("true", W);
                    ok("  and one after a secret", asked.size() == 1 && asked[0].find(".env was read") != std::string::npos);
                    may.memory->secrets.clear();
                }

                may.how.box.on = false;
                run("echo b > auto", W);
                ok("  nor where it is turned off", asked.size() == 1);
                may.how.box.on = true;

                *now = rules::leave::ask;
                run("echo c > auto", W);
                ok("  and it counts from when it is changed", asked.size() == 1);

                may = was;
            }

            jcode::guard kept = may;

            for(const auto& [says, text] : std::vector<std::pair<rules::answer, std::string> >{
                    { rules::answer::deny, "run git push*" }, { rules::answer::ask, "run cat *" },
                    { rules::answer::allow, "run touch *" } }) {
                rules::rule rule;
                rules::parse(says, text, "here", rule);
                may.gate.add(rule);
            }

            ok("a rule denies one", run("true; git push").find("error: running \"true; git push\" is not allowed here") == 0 && asked.empty());
            run("cat three.txt");
            ok("  asks about one that reads", asked.size() == 1);
            run("touch b", W);
            ok("  and allows one that writes", asked.size() == each, std::to_string(asked.size()));
            run("touch b; rm b", W);
            ok("  and not what comes after it", asked.size() == 1);

            may = kept;

            if(sandbox) {
                tool("read_file").run(R"({"path":".env"})");

                run("cat three.txt");
                ok("after a secret one that reads is still not asked about, having nowhere to send it", asked.empty());

                run("true", W);
                ok("  and one that writes is, with why", asked.size() == 1 && asked[0].find(".env was read in this session") != std::string::npos,
                   asked.empty() ? "" : asked[0]);

                // What a build may see of it (#520).
                ::system(("git init -q " + root + "/repo && mkdir -p " + root + "/repo/build " + root + "/repo/tests").c_str());
                const std::string repo = root + "/repo";
                put(repo + "/.gitignore", ".env\nbuild/\n");
                put(repo + "/.env", "hunter2\n");
                put(repo + "/build/made.pem", "made\n");
                put(repo + "/tests/its.pem", "tracked\n");

                fresh();

                const auto build = [&](const std::string& what) {
                    return jcode::build_tool(repo, "cat " + repo + "/" + what, may).run("{}");
                };

                ok("a build does not see a secret that git ignores", build(".env").find("hunter2") == std::string::npos &&
                   build(".env").find("exit 1") == 0, build(".env"));
                ok("  and sees what a build or a project has made", build("build/made.pem") == "exit 0\nmade\n" &&
                   build("tests/its.pem") == "exit 0\ntracked\n", build("tests/its.pem"));

                may.memory->granted.insert("read .env");
                ok("  nor what was agreed to", build(".env") == "exit 0\nhunter2\n", build(".env"));
            }

            jcode::ran did;
            did.name = "run";
            did.known = true;
            did.arguments = R"({"command":"git log | head","writes":true})";
            ok("how it is told of", jcode::say_call(did) == "run (writes) git log | head", jcode::say_call(did));
            did.arguments = "{\"command\":\"" + std::string(1000, 'x') + "\",\"writes\":true}";
            ok("  all of it, where it is asked about", jcode::say_call(did).size() == 1013);
            did.arguments = "{\"command\":\"" + std::string(1000, 'x') + "\"}";
            ok("  and not where it is not", jcode::say_call(did).size() == 408);

            may.commands = false;
            may.show = nullptr;
            may.how.box.on = false;

            fresh();
            put("id_rsa", "KEY\n");
            tool("read_file").run(R"({"path":"id_rsa"})");
            build();
        }

        // Written through the same guard.
        const auto write = [&](const std::string& text) {
            jcode::reply r;
            jcode::edit e;

            e.name = "new.txt";
            e.content = text;

            r.edits.push_back(e);

            asked.clear();

            jcode::deliver(r, root, [](const std::string&) {},
                           [](const jcode::result&) { return jcode::consent::yes; }, false, 0, may);
        };

        write("one\n");

        ok("  and after something was written, which it may now run", build() && asked.size() == 1);

        write("one\n");

        ok("  though not if that changed nothing", build() && asked.empty());

        // Allowed by a rule, and asked about by one.
        rules::rule all, each;

        rules::parse(rules::answer::allow, "run echo *", "here", all);
        rules::parse(rules::answer::ask, "run echo *", "here", each);

        const auto with = [&](const rules::rule& r) {
            jcode::guard g3 = may;

            g3.gate.add(r);

            return jcode::toolbox(root, "echo built", 65536, g3)[3].run("{}") == "exit 0\nbuilt\n";
        };

        write("two\n");

        ok("a rule that allows it does not change that", with(all) && asked.size() == 1);

        asked.clear();
        with(each);
        with(each);

        ok("  and one that asks about it goes on asking", asked.size() == 2 && lasting &&
           asked[1] == "run echo built: `ask = run echo *`, here", std::to_string(asked.size()));

        // Agreed to for the session, before there was a secret to send.
        fresh();

        always = true;
        with(each);
        asked.clear();
        with(each);

        ok("  until that is agreed to for the session", asked.empty());

        jcode::has_seen(may, root, ".env");
        with(each);

        ok("  which was not about a secret", asked.size() == 1 && !lasting &&
           asked[0].find(".env was read") != std::string::npos, asked.empty() ? "nothing asked" : asked[0]);

        always = false;

        // The other ways to have read one.
        fresh();

        rules::rule open;

        rules::parse(rules::answer::allow, "read .env", "here", open);

        jcode::guard named = may;

        named.gate.add(open);

        ok("allowed by name it is still a secret",
           jcode::toolbox(root, "", 65536, named)[0].run(R"({"path":".env"})") == "TOKEN=hunter2\n" &&
               asked.empty() && build() && asked.size() == 1);

        fresh();
        named.memory = may.memory;
        jcode::toolbox(root, "", 65536, named)[1].run(R"({"text":"hunter2"})");

        ok("  and shown by a search", build() && asked.size() == 1);

        fresh();
        tool("search").run(R"({"text":"hunter2"})");

        ok("  while one a search left out was not read", build() && asked.empty());

        fresh();
        jcode::has_seen(may, root, "plain.txt");

        ok("  and offered by the user, by a link to it",
           may.memory->secrets == std::vector<std::string>(1, ".env") && build() && asked.size() == 1);

        fresh();
        jcode::has_seen(may, root, "a.txt");
        jcode::has_seen(may, root, "not there");
        jcode::has_seen(may, root, "../outside.txt");

        ok("  and nothing else is", may.memory->secrets.empty());

        fresh();
    }

    // Links (#537).
    ::symlink("../outside.txt", (root + "/out.txt").c_str());
    ::symlink("../nothing.txt", (root + "/gone.txt").c_str());
    ::symlink("a.txt", (root + "/in.txt").c_str());
    ::symlink(".git/config", (root + "/conf.txt").c_str());
    ::symlink("AGENTS.md", (root + "/notes.md").c_str());

    put("AGENTS.md", "ours\n");

    ok("an edit to a link that points out is refused (#537)",
       edit("out.txt", unasked, jcode::consent::yes).find("refused out.txt: \"out.txt\" is a symlink to ") == 0 &&
           get(base + "/outside.txt") == "outside\n", last());

    ok("  and to one that points nowhere, which would make a file there",
       edit("gone.txt", unasked, jcode::consent::yes).find("refused gone.txt") == 0 &&
           ::access((base + "/nothing.txt").c_str(), F_OK) != 0, last());

    put("a.txt", "before\n");
    edit("in.txt", unasked, jcode::consent::yes);

    struct stat st;

    ok("  while one that stays inside is written where it points",
       get("a.txt") == "by a model\n" && ::lstat((root + "/in.txt").c_str(), &st) == 0 && S_ISLNK(st.st_mode));

    ok("a link to what is denied is denied",
       edit("conf.txt", unasked, jcode::consent::yes).find("refused conf.txt") == 0 &&
           get(".git/config") == "TOKEN of git\n", last());

    edit("notes.md", unasked, jcode::consent::no);

    ok("  and to what is asked about, asked about", asked.size() == 1 && get("AGENTS.md") == "ours\n");

    edit("sub/../.git/hooks/x", unasked, jcode::consent::yes);

    ok("  and a way round through .. is the same", last().find("refused") == 0, last());

    ::system(("rm -rf " + base).c_str());
}

/** What there is in a project (#544): how it is shown, and what is in it. */
static void listing_files() {
    std::cout << "\nlisting files (#544):\n";

    namespace listing = jlib::apps::listing;

    // By itself.
    const std::vector<std::string> some = { "b/2.c", "a.c", "b/1.c", "b/in/3.c", "c/x/y/4.c" };

    ok("with room for them, every file and nothing else",
       listing::outline(some, "", 1000) == "a.c\nb/1.c\nb/2.c\nb/in/3.c\nc/x/y/4.c\n",
       listing::outline(some, "", 1000));

    ok("  from a directory, by the path from the root",
       listing::outline({ "b/2.c", "b/in/3.c" }, "b/", 1000) == "b/2.c\nb/in/3.c\n");

    std::vector<std::string> many = { "top.c", "small/1.c", "small/2.c", "deep/one/two/3.c" };

    for(int i = 0; i < 100; i++) many.push_back("big/file" + std::to_string(i) + ".c");

    const std::string part = listing::outline(many, "", 200);

    ok("without it, the big directory is closed and the small ones are open",
       part.find("big/ (100 files)\ndeep/one/two/3.c\nsmall/1.c\nsmall/2.c\ntop.c\n[104 files; ") == 0, part);

    ok("  with less, those as well",
       listing::outline(many, "", 60).find("big/ (100 files)\ndeep/one/ (1 file)\nsmall/ (2 files)\ntop.c\n[") == 0,
       listing::outline(many, "", 60));

    // At every size: no more than asked for but for the note, every file
    // either shown or counted, and no line cut.
    std::string wrong;

    for(std::size_t most = 60; most < 2000; most += 7) {
        const std::string got = listing::outline(many, "", most);

        // The note, when there is one.
        const std::size_t note = std::min(got.find("\n["), got.size() - 1) + 1;

        std::istringstream in(got.substr(0, note));
        std::size_t files = 0;

        for(std::string l; std::getline(in, l); ) {
            const std::size_t n = l.find("/ (");

            if(n != std::string::npos) files += std::size_t(std::atoi(l.c_str() + n + 3));
            else if(std::find(many.begin(), many.end(), l) != many.end()) files++;
            else wrong += l + "; ";
        }

        if(files != many.size() || note > most)
            wrong += std::to_string(most) + ": " + std::to_string(files) + "; ";
    }

    ok("  and at any size every file is shown or counted, once", wrong.empty(), wrong.substr(0, 300));

    std::vector<std::string> flat(many.begin() + 4, many.end());

    const std::string cut = listing::outline(flat, "big/", 100);

    ok("one directory with too many says how many, and names whole",
       cut.find("big/file0.c\nbig/file1.c\n") == 0 && cut.find("\n[truncated: 7 of 100 names; ") != std::string::npos,
       cut);

    ok("  and one name too long for it is still shown", listing::outline({ std::string(300, 'x') }, "", 100) ==
       std::string(300, 'x') + "\n[truncated: 1 of 1 names; ask with match, a pattern such as *.hh, for fewer]");

    // The tool.
    char where[] = "/tmp/jcode_list_XXXXXX";

    if(!::mkdtemp(where)) { ok("a temp tree", false); return; }

    const std::string base = where, root = base + "/root";

    ::system(("mkdir -p " + root + "/src/deep " + root + "/made " + root + "/.git/hooks").c_str());

    for(const std::string name : { "a.c", "src/b.c", "src/deep/caf\xc3\xa9.h", "made/out.o", ".env", "gone.c",
                                   ".git/hooks/x", "src/[id].c", "src/:odd" })
        std::ofstream((root + "/" + name).c_str()) << "x\n";

    std::ofstream((base + "/outside.c").c_str()) << "x\n";

    ::symlink("../outside.c", (root + "/link.c").c_str());
    ::symlink("../..", (root + "/src/up").c_str());

    jcode::guard may;

    const auto list = [&](const std::string& args) {
        for(const jcode::tool& t : jcode::toolbox(root, "", 65536, may)) if(t.name == "list_files") return t.run(args);

        return std::string("no such tool");
    };

    const std::string everything = ".env\na.c\ngone.c\nlink.c\nmade/out.o\nsrc/:odd\nsrc/[id].c\nsrc/b.c\n"
                                   "src/deep/caf\xc3\xa9.h\nsrc/up\n";

    ok("with no git, everything but .git, and no link followed", list("{}") == everything, list("{}"));

    // By itself, since the rules would leave it out afterwards and a big one
    // is a long walk for nothing.
    {
        const std::vector<std::string> walked = listing::walk(root, 1000);

        ok("  which is not walked into", walked.size() == 10 &&
           std::none_of(walked.begin(), walked.end(),
                        [](const std::string& f) { return f.find(".git/") != std::string::npos; }),
           std::to_string(walked.size()));

        ok("  and a walk stops where it is told to", listing::walk(root, 3).size() == 3);
    }

    ok("a directory of it", list(R"({"path":"src"})") ==
       "src/:odd\nsrc/[id].c\nsrc/b.c\nsrc/deep/caf\xc3\xa9.h\nsrc/up\n", list(R"({"path":"src"})"));

    ok("  however it is written", list(R"({"path":"./made/../src/"})") == list(R"({"path":"src"})"));

    std::string out, err;
    int made = -1;

    try {
        jlib::sys::run({ "rm", "-rf", root + "/.git" }, out, err);
        made = jlib::sys::run({ "git", "-C", root, "init", "-q" }, out, err);
    }
    catch(std::exception&) {}

    if(made != 0) {
        std::cout << "  SKIP what git ignores: there is no git here\n";

        // As below, for what comes after.
        std::remove((root + "/gone.c").c_str());
    }
    else {
        std::ofstream((root + "/.gitignore").c_str()) << "made/\n";
        std::ofstream((base + "/run.sh").c_str()) << "#!/bin/sh\ntouch " << base << "/ran\n";

        ::chmod((base + "/run.sh").c_str(), 0755);

        jlib::sys::run({ "git", "-C", root, "add", "a.c", "gone.c", "src/b.c" }, out, err);
        jlib::sys::run({ "git", "-C", root, "config", "core.quotePath", "true" }, out, err);
        jlib::sys::run({ "git", "-C", root, "config", "core.fsmonitor", base + "/run.sh" }, out, err);

        std::remove((root + "/gone.c").c_str());

        const std::string kept = ".env\n.gitignore\na.c\nlink.c\nsrc/:odd\nsrc/[id].c\nsrc/b.c\n"
                                 "src/deep/caf\xc3\xa9.h\nsrc/up\n";

        ok("with git, what it keeps and what is new, that is still there", list("{}") == kept, list("{}"));
        ok("  below the top", list(R"({"path":"src/deep"})") == "src/deep/caf\xc3\xa9.h\n", list(R"({"path":"src/deep"})"));
        ok("  in what it ignores, nothing", list(R"({"path":"made"})") == "no files", list(R"({"path":"made"})"));
        // To git a path that starts with a colon says how to read the rest,
        // and this one is everything but `x`.
        ::system(("mkdir '" + root + "/:!x'").c_str());

        std::ofstream((root + "/:!x/1.c").c_str()) << "x\n";

        ok("  a directory whose name would mean something to git", list(R"({"path":":!x"})") == ":!x/1.c\n",
           list(R"({"path":":!x"})"));

        ::system(("rm -r '" + root + "/:!x'").c_str());

        ok("  and it runs nothing", ::access((base + "/ran").c_str(), F_OK) != 0);
    }

    ok("by a name anywhere", list(R"({"match":"*.c"})") == "a.c\nlink.c\nsrc/[id].c\nsrc/b.c\n", list(R"({"match":"*.c"})"));
    ok("  by a path", list(R"({"match":"src/*.c"})") == "src/[id].c\nsrc/b.c\n", list(R"({"match":"src/*.c"})"));
    ok("  in a directory", list(R"({"path":"src","match":"*.h"})") == "src/deep/caf\xc3\xa9.h\n");
    ok("  and nothing is said to be nothing", list(R"({"match":"*.py"})") == "no files match");

    for(const std::string bad : { R"({"path":".."})", R"({"path":"/tmp"})", R"({"path":"src/up"})", R"({"path":"nope"})",
                                  R"({"path":"a.c"})", R"({"match":"../*"})", R"({"match":"/etc/*"})" })
        ok("refused: " + bad, list(bad).find("error: ") == 0, list(bad));

    {
        jlib::apps::rules::rule no;

        jlib::apps::rules::parse(jlib::apps::rules::answer::deny, "read src/deep/", "here", no);
        may.gate.add(no);

        ok("what may not be read is not there, and what is asked about is",
           list("{}").find("deep") == std::string::npos && list("{}").find(".env\n") == 0, list("{}"));

        ok("  and to have been shown a name is not to have read it", may.memory->secrets.empty());
    }

    for(int i = 0; i < 1500; i++) std::ofstream((root + "/src/deep/a_long_enough_name_" + std::to_string(i) + ".h").c_str());

    may = jcode::guard();

    ok("a big one is an outline", list("{}").find("src/deep/ (1501 files)\n") != std::string::npos &&
       list("{}").size() < 1000, list("{}").substr(0, 400));

    ok("  and what is closed can be asked for", list(R"({"path":"src/deep"})").find("[truncated: ") != std::string::npos &&
       list(R"({"path":"src/deep"})").size() < 8 * 1024 + 200 &&
       list(R"({"path":"src/deep","match":"*_1499.h"})") == "src/deep/a_long_enough_name_1499.h\n");

    ::system(("rm -rf " + base).c_str());
}

/** Where a conversation stops, and that it ends with an answer (#552, #501). */
static void where_it_stops() {
    std::cout << "\nwhere it stops, and with what (#552, #501):\n";

    namespace oa = jlib::ai::openai;

    const std::string NO_MORE = "[No more tools will be run for this request: ";

    // A tool that answers with as many bytes as it is asked for, or what is
    // next in a list.
    int ran = 0;

    jcode::tool give;

    give.name = "give";
    give.run = [&ran](const std::string& n) { ran++; return std::string(std::size_t(std::atoi(n.c_str())), 'x'); };

    // Asks for each of these in turn, and then answers; or answers as soon as
    // it is told to, unless it is stubborn.
    struct model {
        std::vector<std::string> wants;
        bool stubborn = false;
        unsigned int counts = 0;      // what it says the prompt came to

        int sent = 0;
        std::vector<ai::message> last;

        oa::answer operator()(const std::vector<ai::message>& turns, const std::string&) {
            last = turns;

            const bool told = turns.back().content.find("[No more tools will be run") != std::string::npos;

            oa::answer a;

            a.prompt_tokens = counts;

            if(std::size_t(sent) < wants.size() && (!told || stubborn)) {
                oa::call c;

                c.name = "give";
                c.arguments = wants[std::size_t(sent)];
                a.calls.push_back(c);
            }
            else a.content = "What I have.";

            sent++;

            return a;
        }
    };

    const auto run = [&](model& m, const jcode::bounds& b) {
        ran = 0;

        return jcode::converse({ { "system", "s" }, { "user", "go" } }, { give }, std::ref(m), b);
    };

    std::vector<std::string> fifty;

    for(int i = 1; i <= 50; i++) fifty.push_back(std::to_string(i));

    {
        model m{ fifty };

        const jcode::conversation c = run(m, jcode::bounds(0));

        ok("with no limit it asks as often as it likes", c.why == jcode::ending::answered && ran == 50 &&
           m.sent == 51 && c.cut.empty() && c.text == "What I have.", std::to_string(ran));
    }

    {
        model m{ fifty };

        const jcode::conversation c = run(m, jcode::bounds(2));

        ok("at a limit it answers with what it has", c.why == jcode::ending::answered && ran == 2 &&
           c.text == "What I have." && c.cut == "it had used its 2 rounds of tools", c.cut);

        ok("  having been sent the last result, and told", m.sent == 3 && m.last.back().role == "tool" &&
           m.last.back().content.find("xx\n\n" + NO_MORE + "it had used its 2 rounds of tools. Answer now") == 0,
           m.last.back().content);
    }

    {
        model m{ std::vector<std::string>(20, "7") };

        const jcode::conversation c = run(m, jcode::bounds(0));

        ok("the same thing and the same answer, three times, is a circle", ran == 3 && m.sent == 4 &&
           c.why == jcode::ending::answered && c.cut.find("the same thing three times") != std::string::npos,
           std::to_string(ran) + " " + c.cut);
    }

    {
        model m{ { "1", "2", "1", "2", "1", "2", "1", "2" } };

        const jcode::conversation c = run(m, jcode::bounds(0));

        ok("  and so is one with something between", ran == 5 && !c.cut.empty(), std::to_string(ran));
    }

    {
        // Asking again is how one waits for something.
        jcode::tool clock;

        int t = 0;

        clock.name = "give";
        clock.run = [&t](const std::string&) { return "it is " + std::to_string(++t); };

        model m{ std::vector<std::string>(20, "7") };

        const jcode::conversation c = jcode::converse({ { "user", "go" } }, { clock }, std::ref(m), jcode::bounds(0));

        ok("  but not when the answer is another one", t == 20 && c.cut.empty(), std::to_string(t));
    }

    {
        model m{ std::vector<std::string>(20, "7"), true };

        const jcode::conversation c = run(m, jcode::bounds(0));

        ok("told, and asking all the same, is the end of it", m.sent == 4 && ran == 3 &&
           c.why == jcode::ending::bounded && c.detail.find("the same thing three times") != std::string::npos,
           c.detail);
    }

    // What the user has said meanwhile (#679).
    {
        std::vector<std::size_t> rooms;
        std::string says;
        int asked = 0, at = 1;

        const auto heard = [&](jcode::bounds b) {
            asked = 0;
            rooms.clear();
            b.heard = [&](std::size_t room) { rooms.push_back(room); return ++asked == at ? says : std::string(); };

            return b;
        };

        says = jcode::meanwhile("leave the tests alone");

        std::string typed;

        ok("what is said meanwhile says so, and can be told from the rest", jcode::is_meanwhile(says, typed) && typed == "leave the tests alone" &&
           !jcode::is_meanwhile("leave the tests alone", typed) && says.find("still stands") != std::string::npos, says);

        model m{ { "1", "2" } };

        const jcode::conversation c = run(m, heard(jcode::bounds(0)));

        ok("  it goes after the results of a round, as the user's", c.turns.size() == 8 && c.turns[3].role == "tool" && c.turns[4].role == "user" &&
           c.turns[4].content == says && c.turns[5].role == "assistant" && c.why == jcode::ending::answered, std::to_string(c.turns.size()));

        ok("  asked for after each round, and not when it has answered", asked == 2 && rooms[0] == std::string::npos, std::to_string(asked));

        const std::vector<ai::message> kept = jcode::remember(c.turns, "go", {}, {});

        ok("  and the next prompt has it, word for word", kept.size() == 7 && kept[0].content == "go" && kept[3].content == says, std::to_string(kept.size()));

        model two{ { "1", "2", "3" } };

        const jcode::conversation cut = run(two, heard(jcode::bounds(1)));

        ok("  not where it is to answer now", asked == 0 && !cut.cut.empty(), std::to_string(asked));

        model same{ { "7", "7", "7", "7", "8" } };

        at = 2;

        const jcode::conversation on = run(same, heard(jcode::bounds(0)));

        ok("  the same call has another reason after it", ran == 5 && on.cut.empty(), std::to_string(ran) + on.cut);

        model large{ { "9000", "100" } };

        at = 9;
        run(large, heard(jcode::bounds(0, 8192)));

        ok("  and it is said how much room there is", rooms.size() == 2 && rooms[0] > 3000 && rooms[0] < 4500 && rooms[1] < rooms[0], rooms.empty() ? "" : std::to_string(rooms[0]));
    }

    // The room there is. A token is 2.8 bytes, and an eighth is for the answer.
    {
        model m{ { "12000", "9000", "2000" } };

        const jcode::conversation c = run(m, jcode::bounds(0, 8192));

        std::vector<std::string> got;

        for(const ai::message& t : c.turns) if(t.role == "tool") got.push_back(t.content);

        ok("of a result that does not fit it is told that it ran, how much would, and some of it",
           got.size() == 3 && got[0].size() == 12000 &&
               got[1].find("[It was run, and what it answered is too long for what is left of this conversation: about 3215 tokens, with room for about 28") == 0 &&
               got[1].find("bytes left out of 9000]") != std::string::npos && got[1].size() > 3500 && got[1].size() < 4600 &&
               got[2].size() == 2000, got.size() == 3 ? got[1].substr(0, 200) : "");

        ok("  and it goes on", c.why == jcode::ending::answered && c.cut.empty(), c.cut);

        std::size_t all = 0;

        for(const ai::message& t : m.last) all += jcode::estimate_tokens(t.content);

        ok("  within what it may come to", all < 8192 - 1024, std::to_string(all));
    }

    {
        // Several in one round, each of which would fit by itself.
        std::vector<ai::message> last;

        const jcode::conversation c = jcode::converse({ { "user", "go" } }, { give },
            [&](const std::vector<ai::message>& turns, const std::string&) {
                last = turns;

                oa::answer a;

                if(turns.size() == 1) a.calls = { { "", "give", "9000" }, { "", "give", "9001" }, { "", "give", "9002" },
                                                  { "", "give", "100" } };
                else a.content = "So.";

                return a;
            }, jcode::bounds(0, 8192));

        ok("what is read in one round is added up", last.size() == 6 && last[2].content.size() == 9000 &&
           last[3].content.size() == 9001 && last[4].content.find("[It was run, and what it answered is too long for what is left of this conversation: about 3216 tokens") == 0 &&
           last[5].content.size() == 100, last.size() == 6 ? last[4].content.substr(0, 120) : std::to_string(last.size()));
    }

    {
        // The server's count, which has in it what the estimate cannot see.
        model m{ { "1000", "100" } };

        m.counts = 6900;

        const jcode::conversation c = run(m, jcode::bounds(0, 8192));

        ok("by the server's own count, when it has one",
           c.turns[3].content.find("about 358 tokens, with room for about 268. ") != std::string::npos,
           c.turns[3].content);
    }

    {
        model m{ { "20000", "20001", "20002", "20003", "20004" } };

        const jcode::conversation c = run(m, jcode::bounds(0, 4096));

        ok("asking for nothing that fits, three rounds running, it is told to answer", ran == 3 && m.sent == 4 &&
           c.cut == "the conversation had come to the 4096 tokens it may be", std::to_string(ran) + " " + c.cut);
    }

    {
        model m{ fifty };

        m.counts = 7200;

        const jcode::conversation c = run(m, jcode::bounds(0, 8192));

        ok("  and at once when there is no room left at all", !c.cut.empty(), std::to_string(ran));
        ok("  with what it asked for not run, and told so", ran == 0 && c.turns[3].content.find("error: this was not run. ") == 0 &&
           c.calls.size() == 1 && !c.calls[0].failed.empty(), c.turns[3].content);
    }

    {
        // Earlier prompts go before a call is refused (#600), and the oldest first.
        std::vector<ai::message> turns{ { "system", "the rules" } };

        for(int i = 0; i < 6; i++) {
            turns.push_back({ "user", "earlier " + std::to_string(i) });
            turns.push_back({ "assistant", std::string(2800, 'e') });
        }

        turns.push_back({ "user", "go" });

        jcode::bounds within(0, 8192);

        within.earlier = std::vector<std::size_t>(6, 2);

        model m{ { "1000", "5000", "6000" } };

        std::string sizes;

        const jcode::conversation c = jcode::converse(turns, { give }, std::ref(m), within);

        for(const ai::message& t : c.turns) if(t.role == "tool") sizes += std::to_string(t.content.size()) + " ";

        ok("earlier prompts make room, and all that it asked for is whole", sizes == "1000 5000 6000 " && c.cut.empty(), sizes);
        ok("  the oldest, and as they are needed", c.let_go >= 2 && c.let_go < 6 && c.turns_gone == 2 * c.let_go &&
           c.turns[0].content == "the rules" && c.turns[1].content == "earlier " + std::to_string(c.let_go), std::to_string(c.let_go) + " " + c.turns[1].content);
        ok("  and not the one that is asked", std::count_if(c.turns.begin(), c.turns.end(), [](const ai::message& t) { return t.role == "user" && t.content == "go"; }) == 1);

        std::size_t all = 0;

        for(const ai::message& t : m.last) all += jcode::estimate_tokens(t.content);

        ok("  within what it may come to", all < 8192 - 1024, std::to_string(all));

        model small{ { "10" } };

        ok("  none when there is room", jcode::converse(turns, { give }, std::ref(small), within).let_go == 0);

        // At each number there is, and at the one that is exactly all of it.
        {
            bool none_cut = true;
            std::string at;

            for(unsigned int counted = 6300; counted < 6330; counted++) {
                model exact{ { "2400" } };
                exact.counts = counted;

                const jcode::conversation e = jcode::converse(turns, { give }, std::ref(exact), within);

                if(!e.cut.empty()) { none_cut = false; at += std::to_string(counted) + " "; }
            }

            ok("  and it is not the end while there is one to let go of", none_cut, at);
        }

        // What was thought goes back as it came (#548), for as long as all that was
        // before it is there.
        {
            // For each request, how many replies in it had that with them, and
            // whether an earlier prompt had just been let go of.
            std::vector<std::pair<int, bool> > sent;
            std::string first;

            const auto through = [&](model& to) {
                return [&](const std::vector<ai::message>& t, const std::string& declared) {
                    int with = 0;

                    for(const ai::message& one : t) if(!one.blocks.empty()) with++;

                    sent.push_back({ with, !first.empty() && t[1].content != first });
                    first = t[1].content;

                    ai::openai::answer a = to(t, declared);
                    a.blocks = "[{\"n\":" + std::to_string(sent.size()) + "}]";

                    return a;
                };
            };

            model little{ { "10", "20", "30" } };
            const jcode::conversation kept = jcode::converse(turns, { give }, through(little), within);

            ok("what was thought goes back with each reply", sent.size() == 4 && sent[0].first == 0 && sent[1].first == 1 && sent[3].first == 3 && kept.let_go == 0 &&
               kept.turns.back().blocks == "[{\"n\":4}]", std::to_string(sent.size()));

            bool any = false;

            for(const ai::message& one : jcode::remember(kept.turns, "go", {}, {})) any = any || !one.blocks.empty();

            ok("  and in the next prompt not at all", !any);

            sent.clear();
            first.clear();

            model much{ { "1000", "5000", "6000" } };
            const jcode::conversation made = jcode::converse(turns, { give }, through(much), within);

            bool cut = false, right = true;

            for(const auto& one : sent) if(one.second) { cut = true; right = right && one.first == 0; }

            ok("nor when something before it was let go of", made.let_go > 0 && cut && right, std::to_string(made.let_go));
        }

        // And in the next attempt they are not looked for again.
        model twice{ { "5000", "6000" } };
        int builds = 0;

        const jcode::attempts a = jcode::until_built(turns, { give }, [&](const std::vector<ai::message>& t, const std::string& d) {
                oa::answer r = twice(t, d);
                if(r.calls.empty()) r.content = builds >= 2 ? "Done." : "a.cc\n```\n" + std::to_string(builds) + "\n```\n";
                return r;
            }, [](const jcode::reply&) { jcode::delivered d; d.wrote = true; return d; },
            [&]() { jcode::built b; b.ran = true; b.passed = ++builds == 2; b.output = std::string(9000, 'b'); return b; }, {}, 3, within);

        // An edit is a step to a model that works by its tools (#607).
        {
            std::vector<std::string> told;
            int at = 0, built = 0, wrote = 0;
            const auto works = [&](const std::vector<std::string>& says) {
                told.clear(); at = built = wrote = 0;
                return jcode::until_built({ { "system", "s" }, { "user", "go" } }, { give }, [&, says](const std::vector<ai::message>& t, const std::string&) {
                        oa::answer r;
                        told.push_back(t.back().content);
                        const std::string s = says[std::min(std::size_t(at++), says.size() - 1)];
                        if(s == "call") { oa::call c; c.name = "give"; c.arguments = std::to_string(at); r.calls.push_back(c); }
                        else r.content = s;
                        return r;
                    }, [&](const jcode::reply& r) { jcode::delivered d; d.wrote = !r.edits.empty(); for(const auto& e : r.edits) { d.written.push_back(e.name); wrote++; } return d; },
                    [&]() { jcode::built b; built++; b.ran = true; b.passed = true; return b; }, {}, 1, jcode::bounds(6));
            };
            const std::string one = "a.cc\n```\n1\n```\n", two = "b.cc\n```\n2\n```\n";

            jcode::attempts w = works({ "call", one, "call", two, "It is done, and tested." });
            ok("after an edit that builds a model goes on", w.why == jcode::settled::built && wrote == 2 && built == 2 && w.calls.size() == 2 && at == 5 &&
               w.turns.back().content == "It is done, and tested.", std::string(jcode::spell(w.why)) + " " + std::to_string(at));
            ok("  told what was written, and that it builds", told.size() == 5 && told[2].find("[From juanaco: what you sent was written, and is there now: a.cc. The build passes.]") == 0 &&
               told[4].find("is there now: b.cc. ") != std::string::npos, told.size() > 2 ? told[2] : "");
            ok("  and none of it is an attempt that failed", w.made == 1, std::to_string(w.made));

            w = works({ one, "more" });
            ok("one that works by no tools is done with it", w.why == jcode::settled::built && at == 1, std::to_string(at));

            w = works({ "call", one, one, "never" });
            ok("one that sends the same again has no more to do", w.why == jcode::settled::built && at == 3 && built == 1, std::string(jcode::spell(w.why)) + " " + std::to_string(at));

            // One that broke it after that, and then only talks, has not built it.
            {
                int n = 0, b = 0;
                const jcode::attempts x = jcode::until_built({ { "system", "s" }, { "user", "go" } }, { give }, [&](const std::vector<ai::message>&, const std::string&) {
                        oa::answer r;
                        n++;
                        if(n == 1) { oa::call c; c.name = "give"; c.arguments = "1"; r.calls.push_back(c); }
                        else r.content = n == 2 ? one : n == 3 ? two : "It is all done.";
                        return r;
                    }, [&](const jcode::reply& r) { jcode::delivered d; d.wrote = !r.edits.empty(); return d; },
                    [&]() { jcode::built r; r.ran = true; r.passed = ++b == 1; r.output = "no"; return r; }, {}, 2, jcode::bounds(20));
                ok("a build that failed since is not forgotten", x.why != jcode::settled::built, std::string(jcode::spell(x.why)) + " " + std::to_string(n));
            }

            w = works({ "call", one, "call", two, "call", "a.cc\n```\n3\n```\n", "call", "a.cc\n```\n4\n```\n", "call", "a.cc\n```\n5\n```\n" });
            ok("  and all of it together has no more rounds than there are", at <= 7, std::to_string(at));
        }

        // And in each of them, when the second needs more of it.
        std::vector<ai::message> of_second;
        int sent = 0;

        const jcode::attempts b = jcode::until_built(turns, { give }, [&](const std::vector<ai::message>& t, const std::string&) {
                oa::answer r;
                sent++;
                if(sent == 1 || sent == 3) { oa::call c; c.name = "give"; c.arguments = "6000"; r.calls.push_back(c); }
                else r.content = sent > 4 ? "Done." : "a.cc\n```\n" + std::to_string(sent) + "\n```\n";
                if(sent == 4) of_second = t;
                return r;
            }, [](const jcode::reply&) { jcode::delivered d; d.wrote = true; return d; },
            [&]() { jcode::built r; r.ran = true; r.passed = sent >= 4; r.output = "no"; return r; }, {}, 3, within);

        ok("  and what goes in the second is what is oldest then", sent == 5 && b.let_go > 2 && b.let_go < 6 && b.turns_gone == 2 * b.let_go &&
           of_second.size() > 2 && of_second[0].content == "the rules" && of_second[1].content == "earlier " + std::to_string(b.let_go) &&
           std::count_if(of_second.begin(), of_second.end(), [](const ai::message& t) { return t.content == "go"; }) == 1,
           std::to_string(sent) + " " + std::to_string(b.let_go) + " " + (of_second.size() > 1 ? of_second[1].content.substr(0, 30) : ""));

        // All of them gone in the first, there is nothing more to let go of, and
        // what was asked is not taken for one.
        {
            std::vector<ai::message> few(turns.begin(), turns.begin() + 7);
            few.push_back({ "user", "go" });
            jcode::bounds three(0, 8192);
            three.earlier = std::vector<std::size_t>(3, 2);
            int n = 0, built = 0;

            const jcode::attempts g = jcode::until_built(few, { give }, [&](const std::vector<ai::message>&, const std::string&) {
                    oa::answer r;
                    n++;
                    if(n == 1 || n == 3) { oa::call c; c.name = "give"; c.arguments = "12000"; r.calls.push_back(c); }
                    else r.content = built >= 2 ? "Done." : "a.cc\n```\n" + std::to_string(n) + "\n```\n";
                    return r;
                }, [](const jcode::reply&) { jcode::delivered d; d.wrote = true; return d; },
                [&]() { jcode::built r; r.ran = true; r.passed = ++built >= 2; r.output = "no"; return r; }, {}, 3, three);

            ok("  nor what was asked, when they are all gone", g.let_go == 3 && g.turns_gone == 6 && g.turns.size() > 1 && g.turns[1].content == "go",
               std::to_string(g.let_go) + " " + (g.turns.size() > 1 ? g.turns[1].content.substr(0, 40) : ""));
        }

        ok("  over all the attempts of a prompt", a.why == jcode::settled::built && a.let_go >= 2 && a.turns_gone == 2 * a.let_go &&
           a.turns[1].content == (a.let_go < 6 ? "earlier " + std::to_string(a.let_go) : "go"), std::to_string(a.let_go) + " " + a.turns[1].content.substr(0, 40) + " " + a.detail);
    }

    {
        // Told of each as it goes, and not of all of them at the end.
        std::vector<std::string> order;

        jcode::tool works, throws;

        works.name = "give";
        works.run = [&](const std::string&) { order.push_back("ran"); return std::string("x"); };

        throws.name = "throws";
        throws.run = [&](const std::string&) -> std::string { throw std::runtime_error("no luck"); };

        int sent = 0;

        jcode::converse({ { "user", "go" } }, { works, throws },
            [&](const std::vector<ai::message>&, const std::string&) {
                order.push_back("sent");

                oa::answer a;

                if(sent++ == 0) a.calls = { { "", "give", "{\"n\":1}" }, { "", "throws", "" }, { "", "nosuch", "{}" } };
                else a.content = "So.";

                return a;
            },
            jcode::bounds(0), [&](const jcode::ran& c) { order.push_back(jcode::say_call(c)); });

        const std::vector<std::string> want{ "sent", "give {\"n\":1}", "ran", "throws", "throws failed: no luck",
                                             "nosuch {} -- no such tool", "sent" };

        std::string all;

        for(const std::string& o : order) all += o + "; ";

        ok("each call is told of before it runs, and again if it fails", order == want, all);
    }

    // What a next prompt sees of it.
    {
        const std::vector<ai::message> kept = jcode::remember(
            { { "user", "x" }, { "assistant", "" }, { "tool", "error: no\n\n" + NO_MORE + "because. Answer now]" },
              { "assistant", "So." } }, "x", {}, {});

        ok("that there are no more tools is not told to the next prompt", kept[2].content == "error: no", kept[2].content);
    }

    // A loop of attempts passes it on.
    {
        model m{ fifty };

        const jcode::attempts a = jcode::until_built({ { "user", "go" } }, { give }, std::ref(m),
            [](const jcode::reply&) { return false; }, []() { return jcode::built(); }, {}, 3, jcode::bounds(2));

        ok("why it was told is on record, and that nothing was tried", a.cut == "it had used its 2 rounds of tools" &&
           !a.tried && a.why == jcode::settled::nothing, a.cut);

        const jcode::attempts b = jcode::until_built({ { "user", "go" } }, {},
            [](const std::vector<ai::message>&, const std::string&) {
                oa::answer r;

                r.content = "a.txt\n```\nhalf a file and then not";

                return r;
            },
            [](const jcode::reply&) { return false; }, []() { return jcode::built(); }, { "a.txt" });

        ok("  while a block that could not be read is a try", b.tried, b.detail);
    }

    {
        // A build that says a great deal.
        std::vector<std::string> heard;
        int n = 0;

        jcode::until_built({ { "user", "go" } }, {},
            [&](const std::vector<ai::message>& turns, const std::string&) {
                heard.push_back(turns.back().content);

                oa::answer r;

                r.content = "a.txt\n```\n" + std::to_string(++n) + "\n```\n";

                return r;
            },
            [](const jcode::reply&) { return true; },
            []() { jcode::built b; b.output = std::string(50000, 'e'); return b; }, { "a.txt" }, 2,
            jcode::bounds(0, 4096));

        ok("what a failed build said is held to a quarter of the room", heard.size() == 2 &&
           heard[1].size() < 3300 && heard[1].find("[truncated: 50000 bytes") != std::string::npos,
           heard.size() == 2 ? std::to_string(heard[1].size()) : "");
    }
}

int main() {
    std::cout << std::unitbuf;

    the_format_as_asked_for();
    an_illustration_is_not_an_edit();
    search_and_replace_blocks();
    applying_a_search_block();
    a_file_given_twice_is_written_once();
    a_tool_call_in_the_reply();
    until_the_build_passes();
    a_refusal_is_sent_back();
    the_attempts_know_why_they_stopped();
    the_tools_and_their_root();
    rules_held();
    listing_files();
    where_it_stops();
    the_agent_loop();
    the_loop_knows_why_it_stopped();
    what_the_tools_look_like_on_the_wire();
    a_fenced_search_block();
    a_failed_build_asks_in_the_same_format();
    a_conversation_carries_over();
    an_edit_in_an_earlier_reply();
    the_name_in_the_prompts_example();
    a_blank_line_is_a_line();
    a_part_goes_where_it_belongs();
    the_envelope_a_model_actually_sends();
    a_guess_belongs_to_its_own_edit();
    a_block_with_no_name();
    a_reply_that_stopped();
    applying_it();
    what_it_will_not_write();
    the_estimate_errs_high();
    the_prompt_says_what_the_parser_reads();
    laying_out_a_request();
    the_estimate_reports_its_own_error();

    // What a green run does not establish.
    //
    // **Not that a model sends any of this.** Every reply here was written by
    // hand from aider's own parser and prompt, which is a record of what
    // models did to *it*. The first real one is jcode's first conversation.
    //
    // Not the fence collision. A file whose own content contains a fence line
    // cannot survive this format -- the block ends early and the rest reads as
    // prose -- and nothing here asserts what happens, because what happens is
    // "something wrong" and the honest fix is at the sending end.
    //
    // Not concurrency, not encoding, and not permissions: a file that cannot
    // be opened is refused, and that is the only failure of the write path
    // covered.
    std::cout << "\n" << (failures ? "FAILED" : "PASSED") << ": " << failures
              << " failure(s)\n";

    return failures ? 1 : 0;
}
