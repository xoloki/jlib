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

/**
 * @file app_settings_test.cc
 *
 * juanaco's settings, without juanaco: which values are refused and in what
 * words, and what a request carries because of them. That the program refuses
 * them before curses, and sends them, is app_juanaco_test's.
 */

#include <jlib/apps/harness/settings.hh>

#include <iostream>
#include <string>

using namespace jlib;
using namespace jlib::apps;

namespace {

int failures = 0;

void ok(const std::string& what, bool good, const std::string& detail = "") {
    std::cout << (good ? "  ok   " : "  FAIL ") << what;

    if(!good) { std::cout << ": " << detail; failures++; }

    std::cout << "\n";
}

/** What `value` for `name` is refused with, or "" and it is applied to `o`. */
std::string set(const std::string& name, const std::string& value,
                juanaco::options& o, juanaco::state& s)
{
    return juanaco::apply({ name, value, "here" }, o, s);
}

void limits() {
    std::cout << "rounds and attempts (#511):\n";

    juanaco::options o;
    juanaco::state s;

    for(const std::string n : { "rounds", "attempts" }) {
        const std::string none = set(n, "0", o, s);

        ok(n + " of none is refused", none == n + " is at least 1", none);
        ok("  and of something that is not a number",
           set(n, "lots", o, s) == n + " is a whole number, not 'lots'");
        ok("  and one is not", set(n, "1", o, s).empty());
    }

    ok("  and it was one that was taken", s.rounds == 1 && s.attempts == 1);
    ok("a limit on rounds can be taken away again", s.rounds == 1 && set("rounds", "none", o, s).empty() && s.rounds == 0);
    ok("  and there is none to begin with", juanaco::state().rounds == 0);
    ok("  but not one on attempts", !set("attempts", "none", o, s).empty());
    ok("no tokens is the server's own limit", set("tokens", "0", o, s).empty());
}

void rules_written() {
    std::cout << "\nallow, ask and deny (#519):\n";

    juanaco::options o;
    juanaco::state s;

    ok("each is taken, and they add up",
       set("allow", "edit docs/**", o, s).empty() && set("deny", "read private/", o, s).empty() &&
           set("ask", "run make *", o, s).empty() && o.rules.size() == 3 &&
           o.rules[0].says == rules::answer::allow && o.rules[0].what == rules::act::edit &&
           o.rules[1].says == rules::answer::deny && o.rules[1].pattern == "private/" &&
           o.rules[2].says == rules::answer::ask && o.rules[2].what == rules::act::run &&
           o.rules[2].where == "here");

    ok("one that is not a rule is refused",
       set("deny", "private/", o, s) == "deny is read, edit, run, outside or fetch and then a pattern, not 'private/'",
       set("deny", "private/", o, s));

    ok("nor is there one that has nothing asked about (#635)",
       set("bypass", "on", o, s) == "bypass is not a setting: it is said each time, as --bypass" && !s.bypass, set("bypass", "on", o, s));

    ok("  and one that would keep nothing back",
       set("deny", "read ~/.ssh/", o, s).find("would match none") != std::string::npos && o.rules.size() == 3);
}

void prices() {
    std::cout << "\nprice (#501):\n";

    juanaco::options o;
    juanaco::state s;

    ok("a model, and two prices", set("price", "claude-x 2 10.5", o, s).empty() && set("price", "local 0 0", o, s).empty() &&
       o.prices.size() == 2 && o.prices["claude-x"].in == 2 && o.prices["claude-x"].out == 10.5);

    ok("  and a later one is instead", set("price", "claude-x 3 15", o, s).empty() && o.prices["claude-x"].in == 3);

    for(const std::string bad : { "", "2 10", "m 2", "m 2 10 1", "m two 10", "m 2 $10", "m -1 10", "m 2 nan", "m 2 1e99" })
        ok("not one: [" + bad + "]", set("price", bad, o, s).find("price is a model, and dollars") == 0 &&
           o.prices.size() == 2);

    // What a cache has costs less, and to put it there a little more (#548).
    ok("with no more said, what is kept costs what it does for most", o.prices["claude-x"].keep == 3.75 && o.prices["claude-x"].kept > 0.299 && o.prices["claude-x"].kept < 0.301);
    ok("  and it can be said", set("price", "claude-x 2 10 2.5 0.1", o, s).empty() && o.prices["claude-x"].keep == 2.5 && o.prices["claude-x"].kept == 0.1);
    ok("  which is what it comes to", juanaco::dollars(o.prices["claude-x"].of(1000000, 100000, 100000, 800000)) == "$1.53",
       juanaco::dollars(o.prices["claude-x"].of(1000000, 100000, 100000, 800000)));

    juanaco::price p;

    p.in = 2;
    p.out = 10;

    ok("what it comes to", juanaco::dollars(p.of(322919, 12054)) == "$0.77", juanaco::dollars(p.of(322919, 12054)));
    ok("  and when that is little", juanaco::dollars(p.of(20000, 300)) == "$0.043", juanaco::dollars(p.of(20000, 300)));
    ok("  at the edge between", juanaco::dollars(0.0996) == "$0.10" && juanaco::dollars(0.099) == "$0.099" &&
       juanaco::dollars(12.5) == "$12.50");

    ok("numbers to be read at a glance", juanaco::grouped(0) == "0" && juanaco::grouped(999) == "999" &&
       juanaco::grouped(1000) == "1,000" && juanaco::grouped(322919) == "322,919" &&
       juanaco::grouped(1234567890) == "1,234,567,890");
}

void unattended() {
    std::cout << "\nunattended (#519):\n";

    juanaco::options o;
    juanaco::state s;

    ok("anywhere but in a section it is refused",
       set("unattended", "on", o, s).find("is for a project's own section") != std::string::npos && !o.unattended);

    ok("  and in one it is not",
       juanaco::apply({ "unattended", "on", "here", true }, o, s).empty() && o.unattended);

    ok("  but has to be on or off", !juanaco::apply({ "unattended", "sure", "here", true }, o, s).empty());
}

void headers() {
    std::cout << "\nheader (#521):\n";

    juanaco::options o;
    juanaco::state s;

    ok("a name and a value", set("header", "X-One:  a b ", o, s).empty() &&
       o.headers.size() == 1 && o.headers[0].first == "X-One" && o.headers[0].second == "a b");

    ok("  another beside it", set("header", "X-Two: http://a:1/", o, s).empty() &&
       o.headers.size() == 2 && o.headers[1].second == "http://a:1/");

    ok("  and one of the same name instead of it, whatever its case",
       set("header", "x-one: c", o, s).empty() && o.headers.size() == 2 &&
           o.headers[0].second == "c");

    for(const std::string bad : { "", "X-One", ": a", "X One: a", "X-One\t: a", "X\xc3\xa9: a" })
        ok("not a field: [" + bad + "]",
           set("header", bad, o, s).find("header is Name: value") == 0, set("header", bad, o, s));

    ok("no value", set("header", "X-One:  ", o, s) == "header X-One has no value");

    ok("commands, unless they are turned off", o.commands && set("commands", "off", o, s).empty() && !o.commands &&
       set("commands", "maybe", o, s) == "commands is on or off, not 'maybe'");

    const auto leave = [&](const std::string& v) { return set("yes", v, o, s).empty() ? jlib::apps::rules::spell(*o.leave) : "?"; };
    ok("yes, or no, or all that a sandbox holds", *o.leave == jlib::apps::rules::leave::ask && std::string(leave("on")) == "edits" &&
       std::string(leave("auto")) == "auto" && std::string(leave("off")) == "ask" &&
       set("yes", "always", o, s) == "yes is on, off or auto, not 'always'");

    ok("pages, asked about by site, or always, or none", o.fetch == jlib::apps::fetch::when::on && set("fetch", "off", o, s).empty() &&
       o.fetch == jlib::apps::fetch::when::off && set("fetch", "ask", o, s).empty() && o.fetch == jlib::apps::fetch::when::ask &&
       set("fetch", "yes", o, s) == "fetch is on, off or ask, not 'yes'");

    ok("what a program is lent, the later one instead", set("lend", "gh GH_HOST", o, s).empty() && set("lend", "gh GH_TOKEN", o, s).empty() &&
       set("lend", "hub HUB_TOKEN", o, s).empty() && o.loans.size() == 2 && o.loans[0].names == std::vector<std::string>{ "GH_TOKEN" } &&
       set("lend", "gh", o, s).find("lend is a program and what it is lent") == 0);

    ok("what is watched, the later one instead", set("monitor", "ci sh a.sh", o, s).empty() && set("monitor", "reviews sh  b.sh '*.md'", o, s).empty() &&
       set("monitor", "ci true", o, s).empty() && o.monitors.size() == 2 && o.monitors[0].name == "reviews" && o.monitors[0].argv.size() == 3 &&
       o.monitors[1].argv[0] == "true" && set("monitor", "ci", o, s) == "monitor ci has no command");
    ok("  whether at all, and how far", o.watch && set("monitors", "off", o, s).empty() && !o.watch && o.monitor_rounds == 50 &&
       set("monitor-rounds", "7", o, s).empty() && o.monitor_rounds == 7 && !set("monitor-rounds", "0", o, s).empty() && !set("monitor-rounds", "x", o, s).empty());

    ok("whether a long conversation is put together", o.compact && set("compact", "off", o, s).empty() && !o.compact && !set("compact", "maybe", o, s).empty());

    // Where a build runs (#520).
    ok("a sandbox, unless it is turned off", o.box.on && set("sandbox", "off", o, s).empty() && !o.box.on &&
       set("sandbox", "on", o, s).empty() && o.box.on);
    ok("  as many paths as there are", set("sandbox-read", "/opt/a", o, s).empty() &&
       set("sandbox-read", "/opt/b/", o, s).empty() && set("sandbox-write", "/opt/c", o, s).empty() &&
       o.box.read == std::vector<std::string>{ "/opt/a", "/opt/b" } &&
       o.box.write == std::vector<std::string>{ "/opt/c" });
    ok("  that are paths", set("sandbox-read", "opt", o, s) == "sandbox-read is an absolute path, or one from ~, "
       "not 'opt'" && o.box.read.size() == 2, set("sandbox-read", "opt", o, s));
    ok("  a network", set("network", "none", o, s).empty() &&
       o.box.reach == jlib::apps::sandbox::network::none);
    ok("  that is one of three", set("network", "on", o, s) == "network is none, loopback or all, not 'on'");

    ok("a line break in one, which would be another field",
       set("header", "X-One: a\r\nX-Two: b", o, s).find("control character") != std::string::npos);

    for(const std::string key : { "Authorization", "authorization", "x-api-key", "Cookie", "Proxy-Authorization" })
        ok("a secret, and it is not repeated: " + key,
           set("header", key + ": hunter2", o, s).find("key-command") != std::string::npos &&
               set("header", key + ": hunter2", o, s).find("hunter2") == std::string::npos);

    for(const std::string ours : { "Host", "Content-Length", "Transfer-Encoding", "content-type" })
        ok("what the request is made with: " + ours,
           set("header", ours + ": 1", o, s).find("juanaco sends itself") != std::string::npos);

    ok("none of those was taken", o.headers.size() == 2);

    const util::http::fields f = juanaco::sent_with("KEY", o.headers);

    ok("a request has the key and the fields",
       f.get("Authorization") == "Bearer KEY" && f.get("x-one") == "c" && f.size() == 3);

    ok("  and with neither it has nothing", juanaco::sent_with("", {}).empty());

    // Anthropic's own (#548).
    const util::http::fields n = juanaco::sent_with("KEY", o.headers, true);
    ok("in Anthropic's own protocol the key is where they have it", n.get("x-api-key") == "KEY" && !n.has("Authorization") &&
       n.get("anthropic-version") == "2026-10-21" && n.get("x-one") == "c");
    ok("  and the version is the one that was set", juanaco::sent_with("", { { "anthropic-version", "2023-06-01" } }, true).count("anthropic-version") == 1);
}

void protocol() {
    std::cout << "\nwhich protocol (#548):\n";

    juanaco::options o;
    juanaco::state s;

    ok("with nothing said it is everybody's", !juanaco::native(o));

    for(const std::string url : { "https://api.anthropic.com/v1", "https://API.anthropic.com/v1" }) {
        o.url = url;
        ok("  but for theirs: " + url, juanaco::native(o));
    }

    for(const std::string url : { "https://api.anthropic.com.example.net/v1", "https://example.net/api.anthropic.com", "not a url", "" }) {
        o.url = url;
        ok("  and nobody else's: " + url, !juanaco::native(o));
    }

    o.url = "https://api.anthropic.com/v1";
    ok("it can be said", set("protocol", "openai", o, s).empty() && !juanaco::native(o));
    o.url = "http://127.0.0.1:1/v1";
    ok("  either way", set("protocol", "anthropic", o, s).empty() && juanaco::native(o) && set("protocol", "by-url", o, s).empty() && !juanaco::native(o));
    ok("  and is one of those", set("protocol", "on", o, s) == "protocol is openai, anthropic or by-url, not 'on'");
    ok("what is sent is kept, unless it is not to be", o.cache && set("cache", "off", o, s).empty() && !o.cache);

    ok("  for half an hour after a prompt, and read in time for that", o.warm == 30 && o.warm_every == 270);
    ok("  or for as long as somebody likes", set("warm", "0", o, s).empty() && o.warm == 0 && set("warm", "90", o, s).empty() && o.warm == 90);
    ok("  but not when it is gone", set("warm-every", "300", o, s).find("less than the 300") != std::string::npos && set("warm-every", "0", o, s).find("less than") != std::string::npos &&
       o.warm_every == 270 && set("warm-every", "299", o, s).empty());
    for(const std::string bad : { "-1", "on", "", "100000" }) ok("  nor for no number: [" + bad + "]", set("warm", bad, o, s).find("warm is a number of minutes") == 0 && o.warm == 90);

    // The list says what a reply may come to, and a request has to say one.
    o.url = "https://api.anthropic.com/v1";
    s.model = "a";
    ok("a reply may be as long as a number that all can", juanaco::most_tokens(o, s) == 32000);
    s.offered = ai::openai::listing::parse(R"({"data":[{"id":"a","max_input_tokens":1000000,"max_tokens":128000},{"id":"b","max_tokens":0}]})");
    ok("  or as this one can", juanaco::most_tokens(o, s) == 128000 && s.offered[1].output == 0);
    s.model = "b";
    ok("  where that is said", juanaco::most_tokens(o, s) == 32000);
    o.tokens = 500;
    ok("  or as somebody wants it", juanaco::most_tokens(o, s) == 500);
    o.tokens = 0;
    o.url = "http://127.0.0.1:1/v1";
    ok("the other protocol leaves it to the server", juanaco::most_tokens(o, s) == 0);
}

void listing() {
    std::cout << "\nasking for the models (#521):\n";

    const juanaco::listing_request a =
        juanaco::ask_for_models("https://api.anthropic.com/v1", "KEY", {});

    ok("Anthropic is sent its version, and asked for all of them",
       a.send.get("anthropic-version") == "2026-10-21" &&
           a.send.get("Authorization") == "Bearer KEY" &&
           a.url == "https://api.anthropic.com/v1/models?limit=1000", a.url);

    const juanaco::listing_request b = juanaco::ask_for_models(
        "https://API.Anthropic.com/v1", "", { { "Anthropic-Version", "2023-06-01" } });

    ok("  or the version that was set, once",
       b.send.count("anthropic-version") == 1 && b.send.get("anthropic-version") == "2023-06-01");

    for(const std::string url : { "http://127.0.0.1:8080/v1", "https://api.openai.com/v1",
                                  "https://api.anthropic.com.example.net/v1",
                                  "https://example.net/api.anthropic.com/v1", "not a url" }) {
        const juanaco::listing_request c = juanaco::ask_for_models(url, "", {});

        ok("nobody else is: " + url, c.send.empty() && c.url == url + "/models", c.url);
    }

    const std::vector<ai::openai::listing> l = ai::openai::listing::parse(
        R"({"data":[{"id":"a","max_input_tokens":200000},{"id":"b","max_input_tokens":null},)"
        R"({"id":"c","context_length":4096,"max_input_tokens":9},{"id":"d","max_input_tokens":-1}],)"
        R"("has_more":false})");

    ok("Anthropic's name for the context is read, and null is not known",
       l.size() == 4 && l[0].context == 200000 && l[1].context == 0 &&
           l[2].context == 4096 && l[3].context == 0);
}

}

int main() {
    limits();
    rules_written();
    prices();
    unattended();
    headers();
    protocol();
    listing();

    std::cout << "\n" << (failures ? "FAILED" : "PASSED") << ": "
              << failures << " failure(s)\n";

    return failures ? 1 : 0;
}
