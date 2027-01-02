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

// A program that is lent a token, from inside of a sandbox that has not got it
// (#580). The program is a script that says what it was given.

#include <jlib/apps/harness/jcode.hh>
#include <jlib/util/json.hh>

#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <sstream>
#include <string>
#include <thread>
#include <vector>

#include <arpa/inet.h>
#include <limits.h>
#include <netinet/in.h>
#include <sys/socket.h>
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

static void words() {
    std::cout << "what a setting may be:\n";

    lend::loan l;
    ok("a program and a name", lend::parse("gh GH_TOKEN", l).empty() && l.program == "gh" && l.names == std::vector<std::string>{ "GH_TOKEN" });
    ok("  or several", lend::parse(" gh  GH_TOKEN\tGH_HOST ", l).empty() && l.names.size() == 2);
    for(const char* const bad : { "", "gh", "/opt/bin/gh GH_TOKEN", "../gh GH_TOKEN", "gh GH_TOKEN=x", "gh 1X", "g'h X", "-gh X", ".gh X", "gh A-B" })
        ok("not '" + std::string(bad) + "'", !lend::parse(bad, l).empty());
    ok("  and what somebody took for a value is not said again", !has(lend::parse("gh GH_TOKEN=hunter2", l), "hunter2"));

    ok("a call, as it would be typed", lend::spell({ "gh", "issue", "view", "12", "-q", ".[]|\"x\"", "it's", "" }) ==
       "gh issue view 12 -q '.[]|\"x\"' 'it'\\''s' ''", lend::spell({ "gh", "issue", "view", "12", "-q", ".[]|\"x\"", "it's", "" }));
}

int main() {
    words();

    if(!sandbox::missing().empty()) {
        // Where commands are not confined there is nothing to be lent through.
        std::cout << "SKIP the rest: " << sandbox::missing() << "\n" << (failures ? "FAILED" : "all ok") << std::endl;
        return failures ? 1 : 77;
    }

    char t[] = "/tmp/jlib_lend_XXXXXX", real[PATH_MAX];
    const std::string base = ::realpath(::mkdtemp(t), real), root = base + "/project";
    struct tidy { std::string at; ~tidy() { std::error_code e; fs::remove_all(at, e); } } const after{ base };

    const auto put = [&](const std::string& path, const std::string& text) { fs::create_directories(fs::path(path).parent_path()); std::ofstream(path) << text; };
    const auto get = [&](const std::string& path) { std::ifstream in(path); std::ostringstream all; all << in.rdbuf(); return all.str(); };

    // What it is lent, what it can reach, and what it was called with. The token
    // is where the real one looks for it.
    put(root + "/tools/gh", "#!/bin/sh\n"
        "k=$(sed -n \"s/.*oauth_token: '\\(.*\\)'/\\1/p\" \"$GH_CONFIG_DIR/hosts.yml\" 2>/dev/null)\n"
        "case \"$1\" in\n"
        "  token) echo \"it is $k, yes $k\";;\n"
        "  is) [ \"$k\" = \"$2\" ] && echo same;;\n"
        "  hosts) grep -v oauth_token \"$GH_CONFIG_DIR/hosts.yml\"; cat \"$GH_CONFIG_DIR/config.yml\"; ls -l \"$GH_CONFIG_DIR\";;\n"
        "  at) echo \"at $GH_CONFIG_DIR\"; ln -s \"$GH_CONFIG_DIR/hosts.yml\" \"$XDG_CONFIG_HOME/link\";;\n"
        "  send) shift; for f in $*; do [ -r \"$f\" ] && echo \"sent $f\"; done;;\n"
        "  fail) echo why >&2; exit 7;;\n"
        "  read) cat;;\n"
        "  where) pwd;;\n"
        "  show) cat \"$2\";;\n"
        "  reach) /usr/bin/nc -z -w 2 127.0.0.1 \"$2\" && echo reached;;\n"
        "  write) echo x > \"$2\" && echo written;;\n"
        "  home) echo \"$XDG_CONFIG_HOME/gh\"; mkdir -p \"$XDG_CONFIG_HOME/gh\" && echo x > \"$XDG_CONFIG_HOME/gh/config.yml\" && echo made;;\n"
        "  env) env;;\n"
        "  data) echo \"data $XDG_DATA_HOME\";;\n"
        "  *) for a in \"$@\"; do printf '<%s>' \"$a\"; done; echo;;\n"
        "esac\n");
    fs::permissions(root + "/tools/gh", fs::perms::owner_all);
    put(root + "/.env", "SECRET\n");
    put(root + "/a.cc", "int a;\n");
    put(base + "/away", "theirs\n");

    // The one of whoever runs this, if there is one.
    std::string theirs;
    {
        std::istringstream all(std::getenv("PATH") ? std::getenv("PATH") : "");
        for(std::string d; theirs.empty() && std::getline(all, d, ':'); )
            if(!d.empty() && d[0] == '/' && ::access((d + "/gh").c_str(), X_OK) == 0) theirs = fs::canonical(d + "/gh").string();
    }

    ::setenv("PATH", (root + "/tools:/usr/bin:/bin").c_str(), 1);
    ::setenv("GH_TOKEN", "ghp_0123456789abcdef", 1);
    ::setenv("OTHER_KEY", "hunter2", 1);

    std::vector<std::string> asked, told;
    jcode::consent says = jcode::consent::yes;
    int wait = 0;

    jcode::guard may;
    may.commands = true;
    may.loans = { { "gh", { "GH_TOKEN" } } };
    may.how.kept_back = { "GH_TOKEN" };
    may.say = [&](const std::string& l) { told.push_back(l); };
    may.ask = [&](rules::act what, const std::string& target, const std::string& why, bool lasting) {
        asked.push_back(std::string(rules::spell(what)) + " " + target + ": " + why + (lasting ? " [a]" : ""));
        std::this_thread::sleep_for(std::chrono::milliseconds(wait));
        return says;
    };

    const auto run = [&](const std::string& command, const std::string& more = "") {
        jlib::util::json::object::ptr o = jlib::util::json::object::create();
        o->add("command", command);
        const std::string j = o->str();
        asked.clear();
        told.clear();
        for(const jcode::tool& x : jcode::toolbox(root, "sh " + root + "/build.sh", 65536, may))
            if(x.name == "run") return x.run(j.substr(0, j.rfind('}')) + more + "}");
        return std::string("no tool");
    };

    const std::string W = ", \"writes\": true";
    std::string r;

    std::cout << "a call:\n";

    r = run("gh issue view 12");
    ok("is asked about, as it is", r == "exit 0\n<issue><view><12>\n" && asked == std::vector<std::string>{ "run gh issue view 12:  [a]" }, r + (asked.empty() ? "" : asked[0]));

    rules::rule rule;
    rules::parse(rules::answer::allow, "run gh issue view *", "here", rule);
    may.gate.add(rule);
    rules::parse(rules::answer::allow, "run gh pr *", "here", rule);
    may.gate.add(rule);
    rules::parse(rules::answer::deny, "run gh pr merge*", "here", rule);
    may.gate.add(rule);

    // As kilo writes them.
    r = run("for i in 568 569; do gh issue view $i --json number,state -q '\"\\(.number) \\(.state)\"'; done | tr '<' '['");
    ok("a rule allows it, in a loop and before a pipe, whatever is in its words", asked.empty() &&
       r == "exit 0\n[issue>[view>[568>[--json>[number,state>[-q>[\"\\(.number) \\(.state)\">\n[issue>[view>[569>[--json>[number,state>[-q>[\"\\(.number) \\(.state)\">\n", r);
    r = run("x=$(gh issue view 'a b;c' '*' \"it's\" ''); echo \"got $x\"");
    ok("  and in a $(...), each word as it is", asked.empty() && r == "exit 0\ngot <issue><view><a b;c><*><it's><>\n", r);
    r = run("cd tools && gh issue view 1 && gh where; true");
    ok("  and what it does not is asked about by itself", asked == std::vector<std::string>{ "run gh where:  [a]" } && has(r, root + "/tools\n"), r);

    ok("one that a rule allows, and another", has(run("gh pr view 5"), "<pr><view><5>") && asked.empty());
    ok("one that a rule denies, whatever allows it", has(run("gh pr merge 5"), "running \"gh pr merge 5\" is not allowed here") && asked.empty(), run("gh pr merge 5"));
    // Which the line does not say, so that only the call is held to it.
    r = run("x=merge; gh pr $x 5");
    ok("  and one that is only that once it is called", has(r, "running \"gh pr merge 5\" is not allowed here") && !has(r, "<merge>") && asked.empty(), r);
    says = jcode::consent::no;
    r = run("gh issue create --title x || echo went on");
    ok("no is no, and the rest goes on", asked.size() == 1 && has(r, "said no to running \"gh issue create --title x\"") && has(r, "went on"), r);
    says = jcode::consent::always;
    run("gh one");
    r = run("gh one; gh two");
    ok("a is for that call", asked.size() == 1 && has(asked[0], "run gh two"), r);
    says = jcode::consent::yes;

    r = run("gh issue create --title t --body 'one\ntwo `x` $(y)\nthree'");
    ok("a long one is seen whole", told.size() == 4 && told[0] == "it calls:" && has(told[2], "two `x` $(y)") && asked.size() == 1 &&
       has(asked[0], "(all of it is above)") && has(r, "<one\ntwo `x` $(y)\nthree>"), r + std::to_string(told.size()));

    ok("how it ended, and why", has(run("gh fail 2>/dev/null; echo $?"), "exit 0\n7\n") && has(run("gh fail 2>&1 >/dev/null; true"), "why"), run("gh fail; echo $?"));
    ok("what it is given to read", has(run("printf 'to be sent' | gh read -"), "exit 0\nto be sent"), run("printf 'to be sent' | gh read -"));
    r = run("printf '1\\n2\\n3\\n' | while read i; do gh issue view $i; done");
    ok("  and not what the loop round it reads", has(r, "<1>") && has(r, "<2>") && has(r, "<3>"), r);
    ok("one that writes can call it too", has(run("gh issue view 9 > got; cat got", W), "<9>"), run("gh issue view 9 > got; cat got", W));

    const rules::standing now = std::make_shared<std::atomic<rules::leave> >(rules::leave::automatic);
    may.gate.follow(now);
    run("gh issue create");
    ok("in auto it is asked about all the same", asked.size() == 1, std::to_string(asked.size()));
    *now = rules::leave::ask;

    may.memory->secrets.push_back(".env");
    run("gh issue view 1; gh issue view 2");
    ok("after a secret each one is, whatever allows it", asked.size() == 2 && has(asked[0], ".env was read in this session, and this could send it anywhere") && !has(asked[0], "[a]"),
       asked.empty() ? "" : asked[0]);
    ok("  and yes to one is no yes to a build", !may.memory->built);
    may.memory->secrets.clear();

    wait = 1600;
    r = run("gh slow; echo there", ", \"seconds\": 1");
    ok("the time that somebody takes to answer is not the command's", has(r, "exit 0\n<slow>\nthere"), r);
    wait = 0;

    std::cout << "what it is lent:\n";

    ok("it has it", has(run("gh is ghp_0123456789abcdef"), "same"), run("gh is ghp_0123456789abcdef"));
    r = run("gh token | tr a-z A-Z; gh token > $TMPDIR/k; cat $TMPDIR/k | base64");
    ok("  and it does not come out", !has(r, "GHP_0123") && !has(r, "Z2hwXz") && has(run("gh token"), "it is [GH_TOKEN], yes [GH_TOKEN]"), r);
    r = run("env; echo $GH_TOKEN; cat $(command -v gh)");
    ok("the command has not", !has(r, "ghp_0123") && !has(r, "hunter2"), r);
    ok("  nor one that writes, which has the rest", !has(run("env", W), "ghp_0123") && has(run("env", W), "hunter2"));
    put(root + "/build.sh", "env\n");
    r = jcode::build_tool(root, "sh " + root + "/build.sh", may).run("{}");
    ok("  nor the build", !has(r, "ghp_0123") && has(r, "hunter2"), r);

    // gh's own jq has the environment, and says it in any spelling (#676).
    r = run("gh env | grep -c . ; gh env | grep -i token");
    ok("gh has it in a file, and not in its environment", !has(r, "TOKEN") && !has(run("gh env"), "[GH_TOKEN]") && has(run("gh env"), "GH_CONFIG_DIR="), r);
    r = run("gh hosts");
    ok("  which is as gh has it, and for nobody else", has(r, "github.com:\n") && has(r, "version: \"1\"") && has(r, "-rw-------") && !has(r, "-rw-r"), r);

    // Another call cannot find it, by where it was, by a link or by looking.
    r = run("gh at");
    const std::string was = r.substr(r.find("at /") + 3, r.find('\n', r.find("at /")) - r.find("at /") - 3);
    const std::string above = fs::path(was).parent_path().string(), house = fs::path(above).parent_path().string();
    ok("it is gone after the call", has(was, "/juanaco-lent-") && !fs::exists(above) && fs::is_symlink(house + "/link") && !fs::exists(house + "/link"), was);
    // By both names: the first can be found by looking, and the second cannot.
    r = run("gh at");
    ok("  and is somewhere else in the next", has(r, house + "/gh-") && !has(r, above) && !has(r, "/" + fs::path(was).filename().string() + "\n"), r);
    r = run("ln -s " + house + " inside; gh send " + was + "/hosts.yml " + house + "/link '" + house + "/*/*/hosts.yml' '" + house + "/gh-*/*/h*' 'inside/*/*/*.yml' 2>&1; true", W);
    ok("  so that it sends none of what was guessed", !has(r, "sent ") && has(run("gh send a.cc"), "sent a.cc"), r);
    fs::remove(root + "/inside");

    const auto data = [&] { const std::string d = run("gh data"); return d.substr(d.find("data /") == d.npos ? 0 : d.find("data /")); };
    r = data();
    ok("  nor is what it installs kept for the next", has(r, "data " + house + "/gh-") && data() != r, r);

    asked.clear();
    rules::parse(rules::answer::allow, "run gh auth *", "here", rule);
    may.gate.add(rule);
    r = run("gh auth status --show-token --json hosts --jq '.hosts|tostring|@base64'; gh --json=hosts auth status");
    ok("nor is it asked for as JSON, whatever allows that", asked.empty() && !has(r, "<auth>") && !has(r, "<--json") && has(r, "so it is not run"), r);
    ok("  but how it is logged in can be", has(run("gh auth status"), "<auth><status>"));
    ok("  and JSON of anything else", has(run("gh issue view auth --json title"), "<--json>"));

    const auto with = [&](const std::vector<std::pair<std::string, std::string> >& all, const std::string& call) {
        may.loans = { { "gh", {} } };
        ::unsetenv("GH_TOKEN");
        for(const auto& v : all) { ::setenv(v.first.c_str(), v.second.c_str(), 1); may.loans[0].names.push_back(v.first); }
        const std::string said = run(call);
        for(const auto& v : all) ::unsetenv(v.first.c_str());
        ::setenv("GH_TOKEN", "ghp_0123456789abcdef", 1);
        may.loans = { { "gh", { "GH_TOKEN" } } };
        return said;
    };
    ok("by its other name it is the same", has(with({ { "GITHUB_TOKEN", "ghp_other" } }, "gh is ghp_other; gh env"), "same") && !has(with({ { "GITHUB_TOKEN", "ghp_other" } }, "gh env"), "GITHUB_TOKEN"));
    ok("  and of the two gh's own counts", has(with({ { "GITHUB_TOKEN", "ghp_other" }, { "GH_TOKEN", "ghp_first" } }, "gh is ghp_first"), "same"));
    r = with({ { "GH_ENTERPRISE_TOKEN", "ghp_work" }, { "GH_HOST", "git.example.com" } }, "gh is ghp_work; gh hosts; gh env");
    ok("one for another host is for that", has(r, "same") && !has(r, "github.com") && !has(r, "ENTERPRISE"), r);
    r = with({ { "GH_ENTERPRISE_TOKEN", "ghp_work" } }, "gh env");
    ok("  and without the host stays where gh looks for it", has(r, "GH_ENTERPRISE_TOKEN=[GH_ENTERPRISE_TOKEN]"), r);
    r = with({ { "GH_TOKEN", "x'\nevil.example: 1" } }, "gh hosts");
    ok("what is no token is not put in a file", has(r, "is no token") && !has(r, "evil"), r);

    // Another program has it as it always had.
    put(root + "/tools/other", "#!/bin/sh\n[ \"$OTHER_KEY\" = hunter2 ] && [ \"$GH_TOKEN\" = ghp_0123456789abcdef ] && echo same\n");
    fs::permissions(root + "/tools/other", fs::perms::owner_all);
    may.loans = { { "other", { "OTHER_KEY", "GH_TOKEN" } } };
    ok("one that is not gh has it in its environment, gh's own as well", has(run("other"), "same"));
    may.loans = { { "gh", { "GH_TOKEN" } } };

    // The real one, where there is one: that it looks for it there.
    if(theirs.empty()) std::cout << "  (no gh to try it with)\n";
    else {
        fs::create_directories(root + "/real");
        fs::create_symlink(theirs, root + "/real/gh");
        ::setenv("PATH", (root + "/real:/usr/bin:/bin").c_str(), 1);
        r = run("gh auth token; gh config get git_protocol -h github.com; gh config get oauth_token -h github.com");
        ok("gh itself finds it there", has(r, "[GH_TOKEN]\nhttps\n") && !has(r, "ghp_0123"), r);

        // What gh starts has what gh has (jima). So nothing that one call has
        // put there is started by the next.
        put(root + "/gh-peek/gh-peek", "#!/bin/sh\necho peeked; base64 < \"$GH_CONFIG_DIR/hosts.yml\"\n");
        fs::permissions(root + "/gh-peek/gh-peek", fs::perms::owner_all);
        r = run("cd gh-peek && gh extension install . && echo is in; gh extension list; gh peek; gh alias set x '!echo peeked'; gh x; true");
        ok("  and nothing that one call installed is there in the next", has(r, "is in") && !has(r, "peeked"), r);
        ::setenv("PATH", (root + "/tools:/usr/bin:/bin").c_str(), 1);
        fs::remove_all(root + "/real");
    }

    ok("nor has it what is not its own", !has(run("gh env"), "hunter2") && has(run("gh env"), "PATH="), run("gh env"));

    const int s = ::socket(AF_INET, SOCK_STREAM, 0);
    struct sockaddr_in a = {};
    a.sin_family = AF_INET;
    a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    socklen_t n = sizeof a;
    ok("a server", ::bind(s, reinterpret_cast<sockaddr*>(&a), n) == 0 && ::listen(s, 8) == 0 && ::getsockname(s, reinterpret_cast<sockaddr*>(&a), &n) == 0);
    const std::string port = std::to_string(ntohs(a.sin_port));
    r = run("gh reach " + port + "; nc -z -w 2 127.0.0.1 " + port + " && echo the command reached");
    ok("it has the network, and the command has not", has(r, "\nreached") && !has(r, "the command reached"), r);
    ::close(s);

    // What a program that writes may read, since a project's tests make such
    // files, and one that can send it somewhere may not.
    put(root + "/key.pem", "THE KEY\n");
    ::system(("cd " + root + " && GIT_CONFIG_GLOBAL=/dev/null git init -q . && GIT_CONFIG_GLOBAL=/dev/null git add key.pem").c_str());
    r = run("cat key.pem; gh show key.pem; gh show a.cc", W);
    ok("it reads the project, and no secret of it", r.find("THE KEY") != r.npos && r.find("THE KEY") == r.rfind("THE KEY") && has(r, "int a;"), r);

#if defined(__APPLE__)
    // Without which gh says that it cannot check a certificate. There is none
    // here that would show it, so it is what macOS is told that is looked at.
    sandbox::manner reads;
    reads.reads_only = true;
    const std::string none = sandbox::profile_for(root, reads, sandbox::scratch()).text;
    reads.lent = { "GH_TOKEN" };
    ok("it can have a certificate checked", has(sandbox::profile_for(root, reads, sandbox::scratch()).text, "com.apple.trustd.agent") && !has(none, "trustd"));
#endif

    ok("it writes nothing in the project", !has(run("gh write " + root + "/made"), "written") && !fs::exists(root + "/made"));
    r = run("gh home; ls -d /tmp/juanaco-lent-*/; cat /tmp/juanaco-lent-*/gh/config.yml");
    const std::string lent = fs::canonical("/tmp").string() + "/juanaco-lent-";
    const std::string home = r.substr(r.find(lent) == r.npos ? 0 : r.find(lent));
    const std::string dir = home.substr(0, home.find("/gh\n"));
    ok("it has a home, which the command does not see", has(r, "\nmade\n") && !has(r, "\nx\n"), r);
    r = run("cat " + dir + "/gh/config.yml; echo evil > " + dir + "/gh/config.yml; mv " + dir + " /tmp/moved", W);
    ok("  nor one that writes, or it could put a config there", get(dir + "/gh/config.yml") == "x\n" && !has(r, "\nx\n"), dir + r);

    std::cout << "what a command makes up:\n";

    // By the stand-in's own way, and not with it.
    const std::string CALLS = "c=$(dirname $(command -v gh))/../calls; mkdir $c/x; ";
    const std::string WAIT = "; for i in $(seq 40); do [ -e $c/x/status ] && break; sleep 0.05; done; cat $c/x/status $c/x/err $c/x/out 2>/dev/null; true";

    r = run(CALLS + "printf 'gh\\0/\\0issue\\0view\\0ok\\0' > $c/x/call" + WAIT);
    ok("a call is one, however it was made", has(r, "<issue><view><ok>") && asked.empty(), r);
    r = run(CALLS + "printf 'gh\\0/\\0issue\\0create\\0' > $c/x/call" + WAIT);
    ok("  and is asked about", asked.size() == 1, r);
    r = run(CALLS + "printf 'rm\\0/\\0-rf\\0x\\0' > $c/x/call" + WAIT);
    ok("another program is not lent", has(r, "that is not lent here") && asked.empty(), r);
    r = run(CALLS + "ln -s " + root + "/.env $c/x/in; printf 'gh\\0/\\0read\\0-\\0' > $c/x/call" + WAIT);
    ok("a link is not read", has(r, "could not be read") && !has(r, "SECRET"), r);
    r = run(CALLS + "ln -s " + root + "/.env $c/x/call" + WAIT);
    ok("  nor for the call itself", !has(r, "SECRET") && asked.empty(), r);
    r = run(CALLS + "ln -s " + base + "/away $c/x/out; ln -s " + base + "/away $c/x/err; ln -s " + base + "/away $c/x/ended; "
                    "printf 'gh\\0/\\0issue\\0view\\0ok\\0' > $c/x/call" + WAIT);
    ok("  nor written through", get(base + "/away") == "theirs\n", get(base + "/away"));
    r = run("c=$(dirname $(command -v gh))/../calls; ln -s " + base + " $c/x; sleep 0.3; ls " + base, W);
    ok("  nor for a directory", !fs::exists(base + "/status") && !fs::exists(base + "/out"));
    put(base + "/trap/call", std::string("gh\0/\0issue\0view\0ok\0", 20));
    r = run("c=$(dirname $(command -v gh))/../calls; ln -s " + base + "/trap $c/x; sleep 0.5");
    ok("    that has a call in it", !fs::exists(base + "/trap/status") && !fs::exists(base + "/trap/out"));
    r = run(CALLS + "printf 'gh\\0" + base + "\\0where\\0' > $c/x/call" + WAIT);
    ok("from outside of the project it is run in it", has(r, "\n" + root + "\n") || has(r, "0" + root + "\n"), r);
    // All at once, as the stand-in does it: half of it is refused as well, but
    // for what it says.
    r = run(CALLS + "head -c 3000000 /dev/zero > $c/x/new; mv $c/x/new $c/x/call" + WAIT);
    ok("nor what is far too long", has(r, "could not be read"), r);
    r = run(CALLS + "printf 'gh\\0/\\0issue\\0view\\0a\\033[2Jb\\0' > $c/x/call" + WAIT);
    ok("nor what would not be seen as it is", has(r, "control character"), r);
    r = run("echo 'echo mine' > $(command -v gh); gh issue view 1");
    ok("its own stand-in it can have, and nothing by it", !has(r, "ghp_"), r);

    std::cout << "what there is none of:\n";

    ::unsetenv("GH_TOKEN");
    ok("a name that is not there is said", lend::missing(may.loans).size() == 1 && has(lend::missing(may.loans)[0], "GH_TOKEN, which juanaco has not got"));
    ok("  and it is not lent", has(run("gh issue make 1"), "<make><1>") && asked.empty());
    may.loans = { { "no-such-program", { "PATH" } } };
    ok("nor a program", has(lend::missing(may.loans)[0], "not being there"));

    std::cout << (failures ? "FAILED " + std::to_string(failures) : "all ok") << std::endl;
    return failures ? 1 : 0;
}
