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

// Commands that run for as long as juanaco does, and what they say (#591).

#include <jlib/apps/harness/monitor.hh>

#include <chrono>
#include <cstdlib>
#include <ctime>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iostream>
#include <sstream>
#include <string>
#include <thread>
#include <vector>

#include <limits.h>
#include <signal.h>
#include <sys/time.h>
#include <sys/wait.h>
#include <unistd.h>

namespace fs = std::filesystem;
using namespace jlib::apps;

static int failures = 0;

static void ok(const std::string& what, bool good, const std::string& detail = "") {
    if(!good) ++failures;
    std::cout << (good ? "  ok   " : "  FAIL ") << what;
    if(!good && !detail.empty()) std::cout << ": " << detail.substr(0, 900);
    std::cout << std::endl;
}

static bool has(const std::string& s, const std::string& what) { return s.find(what) != s.npos; }

static std::string joined(const std::vector<std::string>& all) { std::string out; for(const std::string& s : all) out += s + "|"; return out; }

static bool until(const std::function<bool()>& what, double seconds = 20) {
    const auto from = std::chrono::steady_clock::now();
    while(!what()) {
        if(std::chrono::duration<double>(std::chrono::steady_clock::now() - from).count() > seconds) return false;
        std::this_thread::sleep_for(std::chrono::milliseconds(20));
    }
    return true;
}

static void settings() {
    std::cout << "what a setting may be:\n";

    ::setenv("HOME", "/home/me", 1);

    monitor::spec m;
    ok("a name and a command", monitor::parse(" reviews  sh ~/watch.sh '*.md' a~/b", m).empty() && m.name == "reviews" &&
       m.argv == std::vector<std::string>{ "sh", "/home/me/watch.sh", "'*.md'", "a~/b" }, joined(m.argv));
    for(const char* const bad : { "", "reviews", "../x sh", "a/b sh", "a.b sh", "this-is-a-name-that-is-far-too-long sh" })
        ok("not '" + std::string(bad) + "'", !monitor::parse(bad, m).empty());
}

static void prompts() {
    std::cout << "what a model is given:\n";

    const std::string p = monitor::prompt({ { "reviews", "a.md" }, { "ci", "--- 000000000000" } }, 3);
    ok("that it is not the user", p.find("[From juanaco and not from the user: ") == 0 && has(p, "allows nothing"), p);
    ok("each line, by whom", has(p, "\nreviews: a.md\nci: --- 000000000000\nand 3 more\n"), p);
    const std::string mark = p.substr(p.rfind("\n--- ") + 5);
    ok("between two that it cannot know", mark.size() == 12 && p.find("--- " + mark) < p.find("a.md") && mark != monitor::prompt({}, 0).substr(monitor::prompt({}, 0).rfind("--- ") + 4));

    std::vector<std::string> lines;
    ok("it is known again", monitor::made(p, lines) && lines == std::vector<std::string>{ "reviews: a.md", "ci: --- 000000000000", "and 3 more" }, joined(lines));
    ok("  and is called by its first", monitor::title(p) == "reviews: a.md" && monitor::title("a prompt") == "a prompt");
    ok("  and what somebody typed is not that", !monitor::made("what is [From juanaco?", lines));
}

int main() {
    char t[] = "/tmp/jlib_monitor_XXXXXX", real[PATH_MAX];
    const std::string base = ::realpath(::mkdtemp(t), real), root = base + "/project", state = base + "/state";
    struct tidy { std::string at; ~tidy() { std::error_code e; fs::remove_all(at, e); } } const after{ base };
    fs::create_directories(root);

    const char* const src = std::getenv("srcdir");
    const std::string script = fs::absolute(std::string(src ? src : ".") + "/../tools/monitor/new-files.sh").lexically_normal();
    const std::string home = std::getenv("HOME") ? std::getenv("HOME") : "/";

    settings();
    ::setenv("HOME", home.c_str(), 1);
    prompts();

    const bool boxed = sandbox::missing().empty();
    const sandbox::manner how;
    const auto spec = [](const std::string& name, const std::string& shell) { return monitor::spec{ name, { "sh", "-c", shell } }; };
    const auto get = [](const std::string& p) { std::ifstream in(p); std::ostringstream all; all << in.rdbuf(); return all.str(); };

    std::cout << "one that runs:\n";
    {
        monitor::watchers w({ spec("a", "echo one; echo; printf 'tw'; sleep 0.3; echo o; printf 'x\\033[2Jy\\302\\233z\\342\\200\\256w\\n'; sleep 60"),
                              spec("b", "echo last; printf 'and no end'; exit 3") }, root, how, state);
        std::vector<std::string> said;
        const auto look = [&] { for(const std::string& l : w.look()) said.push_back(l); return true; };

        ok("is started", w.start("a").empty() && w.start("b").empty() && !w.start("a").empty() && !w.start("c").empty());
        ok("each line is an event, and an empty one is none", until([&] { look(); return w.waiting() >= 5; }) && has(joined(said), "a: one|") && has(joined(said), "a: two|"), joined(said));
        ok("  with nothing in it that a terminal obeys", has(joined(said), "a: x?[2Jy?z?w|"), joined(said));
        ok("one that ends says so, after its last word", until([&] { look(); return has(joined(said), "the monitor b has ended, with status 3"); }) &&
           joined(said).find("b: and no end|") < joined(said).find("the monitor b has"), joined(said));
        ok("  which is no event", w.waiting() == 5, std::to_string(w.waiting()));
        ok("a model is not woken in the middle", !w.ready());
        ok("  and is when it is quiet", until([&] { look(); return w.ready(); }, 5));
        const std::string p = w.take();
        ok("all of it is one prompt", has(p, "a: one\n") && has(p, "b: and no end\n") && !w.waiting() && !w.ready(), p);
        ok("each is described", has(joined(w.describe()), "a: running, 3 lines so far: sh -c") && has(joined(w.describe()), "b: ended, with status 3, 2 lines"), joined(w.describe()));

        monitor::watchers other({ spec("a", "echo mine; sleep 60") }, root, how, state);
        ok("a second juanaco leaves it to the first", has(other.start("a"), "left to another juanaco") && !other.waiting());
        ok("it is stopped", w.stop("a").empty() && !w.stop("a").empty() && has(joined(w.describe()), "a: stopped"));
        ok("  and then is the other's", other.start("a").empty() && until([&] { other.look(); return other.waiting() == 1; }));
    }

    std::cout << "what it may do:\n";
    {
        monitor::watchers w({ spec("a", "echo x > made; echo $JUANACO_TEST_KEY.; pwd; (sleep 5; echo still) & sleep 60") }, root, how, "");
        ::setenv("JUANACO_TEST_KEY", "hunter2", 1);
        const auto from = std::chrono::steady_clock::now();
        std::string said;
        w.start("a");
        until([&] { said += joined(w.look()); return has(said, root); });
        ok("it is run in the project", has(said, "a: " + root + "|"), said);
        if(boxed) ok("it changes nothing, and is given no key", !fs::exists(root + "/made") && has(said, "a: .|"), said);
        w.stop("a");
        ok("ending it does not wait for it", std::chrono::steady_clock::now() - from < std::chrono::seconds(20));
    }

    std::cout << "a great deal:\n";
    {
        monitor::watchers w({ spec("a", "i=0; while [ $i -lt 200 ]; do echo $i; i=$((i+1)); done; head -c 9000 /dev/zero | tr '\\0' x; echo") }, root, how, "");
        std::string said;
        w.start("a");
        until([&] { said += joined(w.look()); return has(said, "has ended"); });
        const std::string p = w.take();
        ok("is counted, and not all of it told", has(p, "a: 49\nand 151 more\n") && !has(p, "a: 50\n"), p.substr(p.size() - 200));
        monitor::watchers v({ spec("a", "head -c 9000 /dev/zero | tr '\\0' x; echo") }, root, how, "");
        v.start("a");
        until([&] { v.look(); return v.waiting() == 1; });
        const std::string q = v.take();
        ok("  nor all of a long line", q.size() < 1500 && has(q, "xxx ...\n"), std::to_string(q.size()));
    }

    std::cout << "between two sessions:\n";
    {
        const std::string show = "echo since $JUANACO_SINCE; sleep 60", at = base + "/since";
        const auto since = [&](bool told) {
            monitor::watchers w({ spec("a", show) }, root, how, at);
            std::string said;
            w.start("a");
            until([&] { said += joined(w.look()); return has(said, "since"); });
            if(told) w.take();
            return std::atol(said.substr(said.find("since ") + 6).c_str());
        };
        const long start = long(std::time(0));
        const long first = since(false);
        ok("the first time it is now", first >= start && first <= start + 5, std::to_string(first - start));
        std::this_thread::sleep_for(std::chrono::milliseconds(2100));
        ok("what no model was told is still to be", since(true) == first);
        ok("  and what one was is not", since(false) >= first + 2, get(at + "/a.since"));
        std::ofstream(at + "/a.since") << "99999999999";
        ok("one that is not to be is not gone by", since(false) <= long(std::time(0)));
    }

    std::cout << "new-files.sh:\n";
    {
        const std::string dir = root + "/reviews";
        fs::create_directories(dir);
        const auto put = [&](const std::string& name, long age) {
            std::ofstream(dir + "/" + name) << "x";
            const long when = long(std::time(0)) - age;
            const struct timeval tv[2] = { { when, 0 }, { when, 0 } };
            ::utimes((dir + "/" + name).c_str(), tv);
        };
        put("a-to-kilo.md", 1000);
        put("b to-to-kilo $(x) 'q'.md", 10);
        put("c-to-juliet.md", 10);
        const std::string at = base + "/files";
        fs::create_directories(at);
        std::ofstream(at + "/r.since") << long(std::time(0)) - 100;

        // Where a project has it: one from elsewhere is not to be read.
        fs::copy_file(script, root + "/new-files.sh");

        monitor::watchers w({ monitor::spec{ "r", { "sh", "new-files.sh", dir, "*-to-*kilo*.md", "1" } } }, root, how, at);
        std::string said;
        w.start("r");
        ok("what came while nobody watched", until([&] { said += joined(w.look()); return has(said, "r: b to-to-kilo $(x) 'q'.md|"); }), said);
        std::this_thread::sleep_for(std::chrono::milliseconds(1500));
        put("d-to-kilo.md", 0);
        put("e-to-juliet.md", 0);
        ok("  and what comes since", until([&] { said += joined(w.look()); return has(said, "r: d-to-kilo.md|"); }), said);
        ok("  each once, and nothing else", said == "r: b to-to-kilo $(x) 'q'.md|r: d-to-kilo.md|", said);
    }

    // It is asked to go when nobody reads it any more, as when juanaco was killed.
    int ends[2];
    if(::pipe(ends) == 0) {
        const pid_t pid = ::fork();
        if(pid == 0) { ::signal(SIGPIPE, SIG_DFL); ::dup2(ends[1], 1); ::close(ends[0]); ::close(ends[1]); ::execl("/bin/sh", "sh", script.c_str(), root.c_str(), "*", "1", static_cast<char*>(0)); ::_exit(127); }
        ::close(ends[1]);
        ::close(ends[0]);
        int status = 0;
        ok("  and it does not outlive who reads it", until([&] { return ::waitpid(pid, &status, WNOHANG) == pid; }, 10));
        ::kill(pid, SIGKILL);
    }

    std::cout << (failures ? "FAILED " + std::to_string(failures) : "all ok") << std::endl;
    return failures ? 1 : 0;
}
