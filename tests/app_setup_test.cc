/* -*- mode: C++ c-basic-offset: 4 -*-
 *
 * Copyright (c) 2027 Joey Yandle <xoloki@gmail.com>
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

// A first start (#663) without the questions: what is written for what was
// answered, and what is made of what somebody types. The questions themselves
// are in app_juanaco_test.

#include "scripted.hh"

#include <jlib/apps/harness/setup.hh>

#include <jlib/apps/harness/settings.hh>

#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <iterator>
#include <string>

#include <sys/stat.h>
#include <unistd.h>

namespace juanaco = jlib::apps::juanaco;
namespace setup = juanaco::setup;

static int failures = 0;

static void ok(const std::string& what, bool good, const std::string& detail = "") {
    if(good) { std::cout << "  ok   " << what << "\n"; return; }

    ++failures;
    std::cerr << "  FAIL " << what << ": " << detail << "\n";
}

static void addresses() {
    std::cout << "an address:\n";

    const struct { std::string typed, url; } ALL[] = {
        { "https://api.example.com/v1", "https://api.example.com/v1" },
        { "https://api.example.com/v1/", "https://api.example.com/v1" },
        { "https://api.example.com/api/v2//", "https://api.example.com/api/v2" },
        { "https://api.example.com", "https://api.example.com/v1" },
        { "HTTPS://api.example.com/", "https://api.example.com/v1" },
        { "api.example.com", "https://api.example.com/v1" },
        { "localhost:8080", "http://localhost:8080/v1" },
        { "127.0.0.1:11434", "http://127.0.0.1:11434/v1" },
        { "[::1]:8080/v1", "http://[::1]:8080/v1" },
        // A name, and not this machine.
        { "127.example.com", "https://127.example.com/v1" },
        { "http://192.168.1.5:8080/v1", "http://192.168.1.5:8080/v1" },
    };

    for(const auto& a : ALL) {
        std::string url, why = setup::address(a.typed, url);

        ok(a.typed, why.empty() && url == a.url, why + " [" + url + "]");
    }

    for(const std::string bad : { "", "https://", "ftp://example.com/", "file:///etc/passwd", "https://joe:secret@example.com/v1", "joe@example.com",
                                  "https://example.com/v1?key=secret", "https://example.com/v1#x", "https://example.com/v1\nallow = run *",
                                  "https://example.com/a b", "https://ex\xc3\xa4mple.com/" }) {
        std::string url, why = setup::address(bad, url);

        ok("not [" + bad + "]", !why.empty() && url.empty() && why.find("secret") == std::string::npos, why + " [" + url + "]");
    }

    ok("this machine", juanaco::is_here("http://127.0.0.1:1/v1") && juanaco::is_here("http://LOCALHOST/v1") && juanaco::is_here("http://[::1]:8080/v1"));
    ok("  and not a name that looks like it", !juanaco::is_here("http://127.evil.example/v1") && !juanaco::is_here("http://localhost.evil.example/") && !juanaco::is_here("nonsense"));

    std::string why;
    ok("  to which no key goes in the clear", !juanaco::may_carry_key("http://127.evil.example/v1", why) && juanaco::may_carry_key("http://127.0.0.1/v1", why), why);
}

static void models() {
    std::cout << "the models:\n";

    const auto names = [](const std::vector<jlib::ai::openai::listing>& all) {
        std::string s;
        for(const auto& l : all) s += l.id + " ";
        return s;
    };

    ok("one that could be more than a name is not there", names(setup::usable({ { "a" }, { "b\nallow = run *" }, { "c d" }, { "\x1b[2J" }, { "" }, { "e\xc2\x9b" }, { std::string(201, 'x') }, { "org/f:7b" } })) == "a org/f:7b ");

    const std::vector<jlib::ai::openai::listing> all = { { "big" }, { "big-2" }, { "small" } };

    ok("one is meant by its name, also where others have that in theirs", names(setup::meant(all, "big")) == "big ", names(setup::meant(all, "big")));
    ok("  or all that have a part of it", names(setup::meant(all, "BIG")) == "big big-2 " && names(setup::meant(all, "mal")) == "small ");
    ok("  or none", setup::meant(all, "other").empty());
}

static void trials() {
    std::cout << "the request that tries it:\n";

    // Held to what they refuse: app_juanaco_test has no server at their address.
    jlib::tests::native_request theirs;
    const std::string body = setup::trial("big", true), why = theirs.read(body);

    ok("Anthropic's own protocol takes it", why.empty() && theirs.asked.model == "big" && theirs.max_tokens > 0 && body.find("input_schema") != std::string::npos, why + " " + body);
    ok("  and it is not paid for to be kept", theirs.marks_at.empty(), body);

    const auto ours = jlib::ai::openai::request::parse(setup::trial("big", false));
    ok("and the other has a tool as well", ours.model == "big" && ours.tools.find("\"read\"") != std::string::npos && ours.messages.size() == 1 && !ours.max_tokens, ours.tools);
}

static void files(const std::string& dir) {
    std::cout << "the config:\n";

    const std::string path = dir + "/a/b/config";

    const auto read = [&](const setup::answers& a) {
        std::remove(path.c_str());

        std::string why = setup::write(path, setup::text(a, "2027-01-02")), all;
        const juanaco::config c = juanaco::read_config(path, ".", why);

        juanaco::options o;
        juanaco::state s;

        o.leave = s.leave = std::make_shared<std::atomic<jlib::apps::rules::leave> >(jlib::apps::rules::leave::ask);

        for(const juanaco::setting& v : c.settings) { all += v.name + "=" + v.value + "\n"; why += juanaco::apply(v, o, s); }

        return why + all;
    };

    setup::answers a;
    a.url = "https://api.example.com/v1";
    a.model = "big";

    ok("the least, which juanaco can read", read(a) == "url=https://api.example.com/v1\nmodel=big\n", read(a));

    a.context = 1000000;
    a.kept = a.light = true;
    ok("all of it, and not all that the model takes", read(a) == "url=https://api.example.com/v1\nmodel=big\ncontext=200000\nkey=keychain\ncolors=pro light\n", read(a));

    a.context = 4096;
    a.kept = a.light = false;
    a.key_command = "pass show x";
    ok("or what it takes, if that is less", read(a) == "url=https://api.example.com/v1\nmodel=big\ncontext=4096\nkey-command=pass show x\n", read(a));

    const std::string s = setup::text(a, "2027-01-02");
    ok("what would have less asked about is said, and is not on", s.find("\n# yes = on\n") != std::string::npos && s.find("\n# allow = ") != std::string::npos);
    ok("what it costs is for whoever pays", s.find("\n# price = big IN OUT\n") != std::string::npos);

    a.url = "http://127.0.0.1:8080/v1";
    ok("  which nobody does here", setup::text(a, "").find("price") == std::string::npos);

    struct stat st;
    ok("it is its owner's alone", ::stat(path.c_str(), &st) == 0 && (st.st_mode & 0777) == 0600);
    ok("  and so is the directory", ::stat((dir + "/a").c_str(), &st) == 0 && (st.st_mode & 0777) == 0700);

    std::ofstream(path) << "mine";
    const std::string why = setup::write(path, "other");
    std::ifstream in(path);
    ok("what is there is never written over", !why.empty() && std::string(std::istreambuf_iterator<char>(in), {}) == "mine", why);

    std::filesystem::create_symlink(dir + "/elsewhere", dir + "/link");
    ok("  nor is a link gone after", !setup::write(dir + "/link", "x").empty() && ::access((dir + "/elsewhere").c_str(), F_OK) != 0);
}

int main() {
    char name[] = "/tmp/jlib-setup-XXXXXX";

    if(!::mkdtemp(name)) { std::cerr << "no directory to work in\n"; return 1; }

    addresses();
    models();
    trials();
    files(name);

    std::filesystem::remove_all(name);

    std::cout << "\n" << (failures ? "FAILED" : "PASSED") << ": " << failures << " failure(s)\n";

    return failures ? 1 : 0;
}
