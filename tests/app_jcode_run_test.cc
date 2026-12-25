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

// jcode, end to end, with no model.
//
// The pieces of #242 all have their own tests and none of them had ever met:
// the wire format (#260), a body read as it arrives (#261), a connection
// (#264), the edit format (#266), the layout (#271). This runs the program
// against a scripted OpenAI endpoint and asserts what lands on disk.
//
// The server is hand-rolled rather than jserve because jserve needs a GGUF --
// that is #236's bargain, and the point here is the *client*. What a real
// model says is still untested by anything, and always will be by this.
//
// The endpoint itself now lives in `scripted.hh`, because #447 gave juanaco
// the same need and two hand-rolled servers speaking one protocol drift.

#include "scripted.hh"

#include <jlib/sys/sys.hh>

#include <iostream>
#include <string>
#include <thread>
#include <vector>

namespace sys = jlib::sys;
namespace tests = jlib::tests;

static int failures = 0;

static void ok(const std::string& what, bool good, const std::string& detail = "") {
    if(!good) ++failures;
    std::cout << (good ? "  ok   " : "  FAIL ") << what;
    if(!detail.empty()) std::cout << ": " << detail;
    std::cout << "\n";
}

/** The program, beside this test in the build tree.  Not $PATH; see #243. */
static std::string find_jcode() {
    const char* names[] = { "../jlib/apps/jcode", "./jlib/apps/jcode",
                            "../../build/jlib/apps/jcode" };

    for(const char* n : names) {
        std::ifstream f(n);

        if(f) return n;
    }

    return "";
}

struct run_result {
    int status = 0;
    std::string out;
    std::string err;
};

static run_result run_jcode(const std::string& jcode, const std::string& url,
                            const tests::tree& t, const std::vector<std::string>& more)
{
    run_result r;

    std::vector<std::string> argv{ jcode, "--url", url, "--root", t.path,
                                   "--no-stream", "--yes" };

    for(const std::string& m : more) argv.push_back(m);

    try { r.status = sys::run(argv, r.out, r.err); }
    catch(std::exception& e) { r.err = e.what(); r.status = -1; }

    return r;
}

int main() {
    std::cout << std::unitbuf;

    const std::string jcode = find_jcode();

    if(jcode.empty()) {
        std::cerr << "no jcode built here\n";

        return 77;
    }

    std::cout << "app_jcode_run_test: " << jcode << "\n";

    tests::script sc;

    sys::server server(0,
                       [&sc](sys::socketstream& s, const sys::peer&) {
                           tests::serve(s, sc);
                       },
                       "127.0.0.1");

    server.on_error([](const std::exception&, const sys::peer&) {});

    std::thread th([&server]{ server.run(); });

    const std::string url = "http://127.0.0.1:" +
                            std::to_string(server.port()) + "/v1";

    {
        std::cout << "\nan edit, all the way through:\n";

        tests::tree t;

        t.put("hello.cc", "int main() { return 1; }\n");

        sc.content = tests::listing("hello.cc", "int main() { return 0; }\n");

        const run_result r = run_jcode(jcode, url, t,
                                       { "make it succeed", "hello.cc" });

        ok("jcode succeeds", r.status == 0,
           std::to_string(r.status) + " " + r.err);

        ok("  the file is what the model said",
           t.get("hello.cc") == "int main() { return 0; }\n", t.get("hello.cc"));

        ok("  and it says what it did",
           r.err.find("written hello.cc") != std::string::npos, r.err);

        // The request really carried the file and the system prompt.
        ok("  the request carried the file",
           sc.last_body.find("int main() { return 1; }") != std::string::npos);

        // **The default format's instructions, which are hunks'** (#480):
        // this run names no --format, so what it was told is the default.
        ok("  and the format instructions, for hunks by default",
           sc.last_body.find("<<<<<<< SEARCH") != std::string::npos &&
               sc.last_body.find("three backticks") == std::string::npos);

        // The estimate is checked against what the server counted, which is
        // the only place the true ratio is ever visible from this side.
        ok("  and it reports what the guess was worth",
           r.err.find("estimated") != std::string::npos &&
           r.err.find("the server counted") != std::string::npos, r.err);
    }

    {
        // **Tool calls against an endpoint as strict as Anthropic's** (#499),
        // through the program: streamed in interleaved pieces and whole, each
        // result refused unless it names its call. jcode shares gather() and
        // converse() with juanaco, and this is where its half is held.
        std::cout << "\ntool calls against a strict endpoint (#499):\n";

        tests::tree t;

        t.put("hello.cc", "int HELLO_TOOL;\n");
        t.put("other.cc", "int OTHER_TOOL;\n");

        sc.calls = { { "toolu_a", "read_file", R"({"path":"hello.cc"})" },
                     { "toolu_b", "read_file", R"({"path":"other.cc"})" } };
        sc.content = "Read them both.";

        for(const bool stream : { true, false }) {
            std::vector<std::string> argv{ jcode, "--url", url, "--root", t.path,
                                           "--yes", "read them" };

            if(!stream) argv.insert(argv.begin() + 5, "--no-stream");

            run_result r;

            try { r.status = sys::run(argv, r.out, r.err); }
            catch(std::exception& e) { r.err = e.what(); r.status = -1; }

            const std::string how = stream ? "streamed, in pieces" : "whole";

            ok("calls " + how + ": jcode succeeds, nothing refused",
               r.status == 0 && sc.refused.empty(),
               std::to_string(r.status) + " [" + sc.refused + "] " + r.err);

            ok("  each result names its call, and ran with its own arguments",
               sc.last_body.find(R"("tool_call_id": "toolu_a")") != std::string::npos &&
                   sc.last_body.find(R"("tool_call_id": "toolu_b")") != std::string::npos &&
                   sc.last_body.find("HELLO_TOOL") != std::string::npos &&
                   sc.last_body.find("OTHER_TOOL") != std::string::npos,
               sc.last_body.substr(0, 400));
        }

        sc.calls.clear();
    }

    {
        std::cout << "\nwhat has to be asked about is, even with --yes (#519):\n";

        tests::tree t;

        t.put(".env", "TOKEN=hunter2\n");

        sc.calls = { { "c1", "read_file", R"({"path":".env"})" } };
        sc.content = "AGENTS.md\n```\nnew\n```\n";

        // The answers to the two questions, in order, down a pipe.
        const auto answering = [&](const std::string& answers) {
            run_result r;

            try {
                r.status = sys::run({ "sh", "-c", "printf '" + answers + "' | \"$@\"", "sh", jcode, "--url", url,
                                      "--root", t.path, "--yes", "do it" }, r.out, r.err);
            }
            catch(std::exception& e) { r.err = e.what(); r.status = -1; }

            return r;
        };

        run_result r = answering("n\\nn\\n");

        ok("a secret, with why", r.err.find("jcode: read .env? it may hold a secret [y/N]") != std::string::npos, r.err);
        ok("  and no is what the model is told", sc.last_body.find("said no to reading") != std::string::npos &&
           sc.last_body.find("hunter2") == std::string::npos, sc.last_body.substr(0, 300));
        ok("the instructions, with why",
           r.err.find("create AGENTS.md? 1 lines -- it is instructions to every later session [y/N]") !=
               std::string::npos, r.err);
        ok("  and no leaves them alone", t.get("AGENTS.md").empty() &&
           r.err.find("left AGENTS.md alone") != std::string::npos, r.err);

        r = answering("y\\ny\\n");

        ok("  and yes to each does it", sc.last_body.find("hunter2") != std::string::npos &&
           t.get("AGENTS.md") == "new\n", r.err);

        {
            // The secret, then the build it wrote something for: the third
            // question is the build's.
            run_result b;

            t.put("AGENTS.md", "old\n");

            try {
                b.status = sys::run({ "sh", "-c", "printf 'y\\ny\\nn\\n' | \"$@\"", "sh", jcode, "--url", url,
                                      "--root", t.path, "--yes", "--no-sandbox", "--build", "echo built", "do it" }, b.out, b.err);
            }
            catch(std::exception& e) { b.err = e.what(); }

            ok("a build after a secret was read is asked about",
               b.err.find("jcode: run echo built? .env was read in this session, and a build could send it "
                          "anywhere [y/N]") != std::string::npos, b.err);
            ok("  and no is said to be that", b.err.find("written, and not built") != std::string::npos &&
               t.get("AGENTS.md") == "new\n", b.err);

            // Offered on the command line it has been read as well.
            sc.calls.clear();
            t.put("AGENTS.md", "old\n");

            b = run_result();

            try {
                b.status = sys::run({ "sh", "-c", "printf 'y\\nn\\n' | \"$@\"", "sh", jcode, "--url", url,
                                      "--root", t.path, "--yes", "--no-sandbox", "--build", "echo built", "do it", ".env" },
                                    b.out, b.err);
            }
            catch(std::exception& e) { b.err = e.what(); }

            ok("  and one that was named is a secret that was read",
               b.err.find("jcode: run echo built? .env was read") != std::string::npos, b.err);

            sc.calls = { { "c1", "read_file", R"({"path":".env"})" } };
        }

        r = answering("");

        ok("  and nobody there is no", sc.last_body.find("hunter2") == std::string::npos, r.err);

        sc.calls.clear();
    }

    {
        std::cout << "\na reply that stopped mid-file:\n";

        tests::tree t;

        t.put("hello.cc", "original\n");

        // No closing fence: the context wall, or a dropped connection.
        sc.content = "hello.cc\n```\nhalf a file and then not";

        const run_result r = run_jcode(jcode, url, t, { "change it", "hello.cc" });

        ok("nothing is written", t.get("hello.cc") == "original\n",
           t.get("hello.cc"));

        ok("  and it says why",
           r.err.find("ended inside") != std::string::npos, r.err);
    }

    {
        std::cout << "\nan illustration at the end of a reply:\n";

        tests::tree t;

        t.put("hello.cc", "int main() { return 1; }\n");

        // **The reply that destroyed a file** (#364), in miniature: a model
        // finishing with the command it wants run. Nothing names the file, so
        // jcode's leniency gave the block the only filename it had.
        sc.content = "I fixed it.\n\nNow run the build:\n\n```sh\nmake\n```\n";

        const run_result r =
            run_jcode(jcode, url, t, { "fix it", "hello.cc" });

        // The assertion that matters: not that it refused, but that the file
        // is still there. A refusal and a write look identical from outside.
        ok("the file is untouched",
           t.get("hello.cc") == "int main() { return 1; }\n",
           t.get("hello.cc"));

        ok("  and it says the block was an illustration",
           r.err.find("illustration") != std::string::npos, r.err);
    }

    {
        std::cout << "\nan edit to somewhere else entirely:\n";

        tests::tree t;

        t.put("hello.cc", "original\n");

        const std::string away = "/tmp/jcode_escape_" +
                                 t.path.substr(t.path.find_last_of('/') + 1) + ".cc";

        ::unlink(away.c_str());

        sc.content = tests::listing(away, "escaped\n");

        const run_result r = run_jcode(jcode, url, t, { "escape", "hello.cc" });

        ok("is refused", r.err.find("refused") != std::string::npos, r.err);

        ok("  and nothing is written there",
           ::access(away.c_str(), F_OK) != 0, away);

        ::unlink(away.c_str());
    }

    {
        std::cout << "\nwhat --dry-run does:\n";

        tests::tree t;

        t.put("hello.cc", "original\n");

        sc.content = tests::listing("hello.cc", "changed\n");

        const run_result r = run_jcode(jcode, url, t,
                                       { "--dry-run", "change it", "hello.cc" });

        ok("it says what it would do, in English",
           r.err.find("would write hello.cc") != std::string::npos, r.err);

        ok("  and does not do it", t.get("hello.cc") == "original\n");
    }

    {
        std::cout << "\nthe guesses reach the user:\n";

        tests::tree t;

        t.put("hello.cc", "original\n");

        // The envelope a model actually sends: bold, and the prompt's own
        // path prefix pasted back.
        sc.content = tests::listing("**path/to/hello.cc**", "guessed\n");

        const run_result r = run_jcode(jcode, url, t, { "change it", "hello.cc" });

        ok("the edit still lands", t.get("hello.cc") == "guessed\n",
           t.get("hello.cc"));

        ok("  and both guesses are printed",
           r.err.find("guessed:") != std::string::npos &&
           r.err.find("bold") != std::string::npos &&
           r.err.find("prompt's example") != std::string::npos, r.err);
    }

    {
        std::cout << "\nstreaming, which is what the machinery was for:\n";

        tests::tree t;

        t.put("hello.cc", "original\n");

        // No `sc.stream = true` any more: the endpoint answers the way it
        // was asked, so this run also proves jcode asked.  See scripted.hh.
        sc.content = tests::listing("hello.cc", "streamed\n");

        run_result r;

        std::vector<std::string> argv{ jcode, "--url", url, "--root", t.path,
                                       "--yes", "stream it", "hello.cc" };

        try { r.status = sys::run(argv, r.out, r.err); }
        catch(std::exception& e) { r.err = e.what(); r.status = -1; }

        ok("  and it asked for a stream to get them",
           sc.last_body.find("\"stream\"") != std::string::npos);

        ok("the reply arrives in pieces and still parses",
           t.get("hello.cc") == "streamed\n", t.get("hello.cc"));

        ok("  and was printed as it came",
           r.out.find("streamed") != std::string::npos, r.out);
    }

    sc.closing = true;

    server.stop();
    th.join();

    // What a green run does not establish.
    //
    // **Nothing about a model.** Every reply here was scripted. What a model
    // actually sends is untested by anything in make check and needs a GGUF,
    // which is #236's bargain one app over.
    //
    // Not the confirm gate: every run passes --yes, because a test cannot
    // answer a prompt. The gate is the default and is exercised by hand.
    //
    // Not a large context, not a real trim, and not usage drift on the
    // streaming path -- the protocol puts no usage block in chunks, so that
    // number is only ever available with --no-stream.
    std::cout << "\n" << (failures ? "FAILED" : "PASSED") << ": " << failures
              << " failure(s)\n";

    return failures ? 1 : 0;
}
