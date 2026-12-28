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
 * @file app_rules_test.cc
 *
 * What a model may do (#519), as a table: rules, what is asked for, and the
 * answer. By itself, because every mistake in it is a quiet one. That a read,
 * an edit and a build each go through it is app_jcode_test's.
 */

#include <jlib/apps/harness/rules.hh>

#include <cstdlib>
#include <iostream>
#include <regex>
#include <string>
#include <vector>

using namespace jlib::apps;

namespace {

int failures = 0;

void ok(const std::string& what, bool good, const std::string& detail = "") {
    std::cout << (good ? "  ok   " : "  FAIL ") << what;

    if(!good) { std::cout << ": " << detail; failures++; }

    std::cout << "\n";
}

/** `allow = read docs/`, as the config has it. */
rules::rule rule(const std::string& line) {
    const std::size_t eq = line.find(" = ");
    const std::string says = line.substr(0, eq);

    rules::rule r;

    const std::string wrong = rules::parse(
        says == "allow" ? rules::answer::allow : says == "ask" ? rules::answer::ask : rules::answer::deny,
        line.substr(eq + 3), "here", r);

    ok("a rule: " + line, wrong.empty(), wrong);

    return r;
}

struct question { const char* what; const char* target; const char* want; };

void table(const std::string& name, const std::vector<std::string>& written, bool yes,
           const std::vector<question>& asked)
{
    std::cout << "\n" << name << ":\n";

    rules::gate g;

    for(const std::string& w : written) g.add(rule(w));

    g.allow_edits(yes);
    g.name_build("make -C build -j8");

    for(const question& q : asked) {
        const std::string what = q.what;

        const rules::ruling r = g.judge(what == "read"   ? rules::act::read
                                        : what == "edit" ? rules::act::edit
                                        : what == "fetch" ? rules::act::fetch
                                        : what == "outside" ? rules::act::outside : rules::act::run,
                                        q.target);

        ok(what + " " + q.target + ": " + q.want, rules::spell(r.says) == std::string(q.want),
           std::string(rules::spell(r.says)) + ", " + r.why);
    }
}

void defaults() {
    table("with no rules", {}, false, {
        { "read", "src/main.cc", "allow" }, { "read", ".gitignore", "allow" },
        { "read", ".github/workflows/ci.yml", "allow" },
        { "read", "AGENTS.md", "allow" },
        { "edit", "src/main.cc", "ask" }, { "edit", "AGENTS.md", "ask" },
        { "run", "make -C build -j8", "allow" }, { "run", "make -C build -j8 install", "ask" },
        { "run", "curl example.com", "ask" },

        { "read", ".env", "ask" }, { "read", "deploy/.env", "ask" }, { "read", ".env.production", "ask" },
        { "read", ".ENV", "ask" }, { "read", "certs/server.pem", "ask" }, { "read", "server.KEY", "ask" },
        { "read", "id_rsa", "ask" }, { "read", "home/.ssh/config", "ask" },
        { "read", ".env/inner", "ask" }, { "read", ".netrc", "ask" },

        { "read", ".env.example", "allow" }, { "read", "id_ed25519.pub", "allow" },
        { "read", "id_map.cc", "allow" }, { "read", "environment", "allow" }, { "read", ".envrc.md", "allow" },
        { "read", "keys.cc", "allow" }, { "read", "monkey", "allow" }, { "read", "a.pem.md", "allow" },

        { "read", ".git/config", "deny" }, { "edit", ".git/hooks/pre-commit", "deny" },
        { "edit", ".git", "deny" }, { "edit", "third/party/.git/hooks/x", "deny" },
        { "edit", ".GIT/hooks/pre-commit", "deny" },
    });

    table("with yes", {}, true, {
        { "edit", "src/main.cc", "allow" }, { "edit", "AGENTS.md", "ask" },
        { "edit", ".claude/skills/a/SKILL.md", "ask" }, { "read", ".claude/skills/a/SKILL.md", "allow" },
        { "edit", ".claude/settings.json", "ask" }, { "edit", ".claude", "ask" }, { "edit", "a.claude", "allow" },
        { "edit", "docs/CLAUDE.md", "ask" }, { "edit", "agents.md", "ask" },
        { "edit", ".git/hooks/pre-commit", "deny" }, { "read", ".env", "ask" },
        { "run", "curl example.com", "ask" },
    });
}

void written() {
    table("a page", { "allow = fetch docs.python.org", "allow = fetch *.rust-lang.org", "allow = fetch https://github.com/xoloki/*",
                      "deny = fetch example.org", "ask = fetch docs.python.org/2", "deny = fetch github.com/xoloki/secret" }, false, {
        { "fetch", "https://docs.python.org/3/", "allow" }, { "fetch", "https://docs.python.org:8443/3/", "allow" },
        { "fetch", "https://docs.python.org/2/library", "ask" }, { "fetch", "https://python.org/", "ask" },
        { "fetch", "https://docs.python.org.evil.org/", "ask" }, { "fetch", "https://a.docs.python.org/", "ask" },
        { "fetch", "https://evil.org/docs.python.org", "ask" }, { "fetch", "https://evil.org/?docs.python.org/", "ask" },
        { "fetch", "https://doc.rust-lang.org/std", "allow" }, { "fetch", "https://rust-lang.org/", "ask" },
        { "fetch", "https://github.com/xoloki/jlib", "allow" }, { "fetch", "https://github.com/other/x", "ask" },
        { "fetch", "https://github.com/xoloki/secret/a", "deny" }, { "fetch", "https://github.com/XOLOKI/Secret", "deny" },
        { "fetch", "https://example.org/", "deny" }, { "fetch", "https://www.example.org/a", "deny" }, { "fetch", "https://notexample.org/", "ask" },
        { "fetch", "https://EXAMPLE.org", "deny" },
    });

    // A shell takes more than one command for a line (#543).
    table("a command that is several", { "allow = run git diff*", "allow = run ls | head", "deny = run git push*",
                                         "ask = run rm *" }, false, {
        { "run", "git diff", "allow" }, { "run", "git diff --stat HEAD~1 -- 'a b'", "allow" },
        { "run", "git diff; make install", "ask" }, { "run", "git diff && x", "ask" }, { "run", "git diff | sh", "ask" },
        { "run", "git diff > a.cc", "ask" }, { "run", "git diff $(x)", "ask" }, { "run", "git diff `x`", "ask" },
        { "run", "git diff\nx", "ask" }, { "run", "git diff & x", "ask" }, { "run", "git diff <(x)", "ask" },
        { "run", "ls | head", "allow" }, { "run", "ls | head; x", "ask" },
        { "run", "git push", "deny" }, { "run", "make && git push origin", "deny" }, { "run", "(git push)", "deny" },
        { "run", "x\n  git push -f", "deny" }, { "run", "echo $(git push)", "deny" }, { "run", "GIT PUSH", "deny" },
        { "run", "git diff; git push", "deny" }, { "run", "echo git push", "ask" },
    });

    // Where nothing holds it (#628).
    for(const bool yes : { false, true })
        table("a command outside of the sandbox", { "allow = outside docker run*", "allow = run make*", "allow = run git*", "deny = run git push*",
                                                    "ask = outside docker run --privileged*", "deny = outside sudo *" }, yes, {
            { "outside", "docker run --rm x", "allow" }, { "outside", "docker run x; curl y", "ask" }, { "outside", "docker run x | sh", "ask" },
            { "outside", "docker run --privileged x", "ask" }, { "outside", "docker ps", "ask" }, { "outside", "make check", "ask" },
            { "outside", "make -C build -j8", "ask" }, { "outside", "git push", "deny" }, { "outside", "true && git push -f", "deny" },
            { "outside", "git status", "ask" }, { "outside", "sudo rm x", "deny" }, { "outside", "x; sudo rm x", "deny" },
            { "run", "docker run x", "ask" }, { "run", "make check", "allow" }, { "run", "sudo rm x", "ask" },
        });

    {
        rules::gate g;
        g.add(rule("allow = outside docker run*"));
        ok("it goes out of the machine, whatever lets it", g.judge(rules::act::outside, "docker run x").out && g.judge(rules::act::outside, "ls").out &&
           !g.judge(rules::act::run, "ls").out);
    }

    table("deny beats ask and ask beats allow, whatever the order",
          { "allow = read **", "deny = read private/", "ask = read private/notes.txt", "ask = read notes.txt",
            "allow = read notes.txt" }, false, {
        { "read", "a.cc", "allow" }, { "read", "private/notes.txt", "deny" }, { "read", "private/a/b", "deny" },
        { "read", "docs/notes.txt", "ask" },
    });

    table("an edit is allowed where one says so, and asked about elsewhere",
          { "allow = edit docs/**", "allow = edit ./README.md", "ask = edit docs/api/" }, false, {
        { "edit", "docs/a.md", "allow" }, { "edit", "docs/x/y.md", "allow" }, { "edit", "docs/api/z.md", "ask" },
        { "edit", "src/docs/a.md", "ask" }, { "edit", "README.md", "allow" },
        { "edit", "src/README.md", "ask" }, { "edit", "docs", "ask" }, { "edit", "Docs/a.md", "ask" },
        { "edit", "docs/CLAUDE.md", "ask" }, { "edit", "docs/.git/config", "deny" },
        { "read", "docs/a.md", "allow" },
    });

    table("yes does not take an exception away",
          { "ask = edit configure.ac", "deny = edit vendor/" }, true, {
        { "edit", "a.cc", "allow" }, { "edit", "configure.ac", "ask" }, { "edit", "sub/configure.ac", "ask" },
        { "edit", "Configure.AC", "ask" }, { "edit", "vendor/a.c", "deny" }, { "edit", "third/vendor/b.c", "deny" },
        { "edit", "vendor", "deny" }, { "edit", "vendors/a.c", "allow" },
    });

    table("a secret is let through by name, and not by everything",
          { "allow = read **", "allow = read .env", "allow = read *.pem", "allow = read test/*.key",
            "allow = edit **" }, false, {
        { "read", ".env", "allow" }, { "read", "a/.env", "allow" }, { "read", "x.pem", "allow" },
        { "read", ".env.production", "ask" }, { "read", "test/server.key", "ask" },
        { "read", "id_rsa", "ask" }, { "edit", "AGENTS.md", "ask" }, { "edit", "a.cc", "allow" },
        { "read", ".git/config", "deny" },
    });

    table("and one that names .git changes nothing", { "allow = edit .git/config", "allow = read .git/" }, true, {
        { "edit", ".git/config", "deny" }, { "read", ".git/HEAD", "deny" },
    });
}

void patterns() {
    table("stars",
          { "allow = edit a/*.cc", "allow = edit b/**/x.cc", "allow = edit c/**", "allow = edit ?.md",
            "allow = edit app/[id].tsx", "allow = edit f/x?y", "allow = edit d/*", "deny = edit e/*" }, false, {
        { "edit", "a/1.cc", "allow" }, { "edit", "a/b/1.cc", "ask" }, { "edit", "a/.cc", "allow" },
        { "edit", "b/x.cc", "allow" }, { "edit", "b/1/x.cc", "allow" }, { "edit", "b/1/2/x.cc", "allow" },
        { "edit", "b/1x.cc", "ask" }, { "edit", "bb/x.cc", "ask" },
        { "edit", "c/1/2/3", "allow" }, { "edit", "c", "ask" }, { "edit", "cc/1", "ask" },
        { "edit", "a.md", "allow" }, { "edit", "ab.md", "ask" }, { "edit", "z/a.md", "allow" },
        { "edit", "f/x1y", "allow" }, { "edit", "f/x/y", "ask" },
        { "edit", "app/[id].tsx", "allow" }, { "edit", "app/i.tsx", "ask" },
        // One star is one level to let through, and all of it to hold back.
        { "edit", "d/1", "allow" }, { "edit", "d/1/2", "ask" }, { "edit", "e/1/2", "deny" },
    });

    table("commands", { "allow = run make *", "deny = run * install*", "ask = run make -C build -j8" }, false, {
        { "run", "make check", "allow" }, { "run", "make -C /a/b x", "allow" }, { "run", "make", "ask" },
        { "run", "make install", "deny" }, { "run", "MAKE install", "deny" }, { "run", "cmake x", "ask" },
        { "run", "make -C build -j8", "ask" }, { "run", ".git/hooks/x", "ask" },
    });

    // One star after another, on a name that is nearly right: tried one way
    // after another this does not come back.
    rules::gate g;

    g.add(rule("deny = edit " + []() { std::string s; for(int i = 0; i < 40; i++) s += "*a"; return s; }() + "b"));

    ok("a pattern of forty stars comes back",
       g.judge(rules::act::edit, std::string(4000, 'a')).says == rules::answer::ask);
}

void wrong() {
    std::cout << "\nrules that are not:\n";

    for(const std::string bad : { "", "read", "read ", "write a.c", "docs/**", "Read a", "read /etc/passwd",
                                  "read ~/.ssh/id_rsa", "edit ../x", "edit a/../../x", "edit a/..", "read a//b",
                                  "read a/./b", "read .", "read ./",
                                  "fetch ", "fetch /x", "fetch http://x.org", "fetch me@x.org", "fetch x.org:80", "fetch a b" })
    {
        rules::rule r;

        const std::string why = rules::parse(rules::answer::deny, bad, "here", r);

        ok("[" + bad + "]", !why.empty() && why.find("deny ") == 0, why);
    }

    rules::rule r;

    ok("but what a name may have in it is not one of them",
       rules::parse(rules::answer::allow, "edit  ..a/b..c/ d ", "", r).empty() && r.pattern == "..a/b..c/ d",
       r.pattern);
    ok("nor what a command may", rules::parse(rules::answer::allow, "run /usr/bin/make ../x", "", r).empty());
}

/** What is said, and what is denied wherever the root is. */
void rest() {
    std::cout << "\nreasons, and juanaco's own files:\n";

    ::setenv("XDG_CONFIG_HOME", "/nowhere/config", 1);
    ::unsetenv("XDG_DATA_HOME");
    ::setenv("HOME", "/nowhere/home", 1);

    rules::gate g;

    g.add(rule("ask = edit a.cc"));

    ok("a rule is named, and where it was written",
       g.judge(rules::act::edit, "a.cc").why == "`ask = edit a.cc`, here", g.judge(rules::act::edit, "a.cc").why);
    ok("one of ours says why", g.judge(rules::act::read, ".env").why == "it may hold a secret");
    ok("and none is not a reason", g.judge(rules::act::edit, "b.cc").why.empty());

    const auto says = [&g](const std::string& full) {
        return std::string(rules::spell(g.judge(rules::act::read, "some/name", full).says));
    };

    ok("the config is denied", says("/nowhere/config/juanaco/config") == "deny");
    ok("  and the sessions", says("/nowhere/home/.local/share/juanaco/p/1.json") == "deny");
    ok("  and the directory itself", says("/nowhere/config/juanaco") == "deny");
    ok("  and not one that begins like it", says("/nowhere/config/juanaco2/config") == "allow");

    g.hold(rules::act::edit, "docs/rules.md", "it is instructions");

    ok("one that was added asks", g.judge(rules::act::edit, "docs/rules.md").why == "it is instructions");

    const rules::ruling allow{ rules::answer::allow, "a" }, ask{ rules::answer::ask, "b" },
                        plain{ rules::answer::ask, "" };

    ok("the stricter of two", rules::stricter(allow, ask).why == "b" && rules::stricter(ask, allow).why == "b" &&
       rules::stricter(plain, ask).why == "b" && rules::stricter(ask, plain).why == "b");
}

}

/** What a session that has read it is to be careful after, and /rules. */
void seen() {
    std::cout << "\nwhat may be a secret, and the rules in words:\n";

    ::setenv("XDG_CONFIG_HOME", "/nowhere/config", 1);

    rules::gate g;

    for(const char* const r : { "allow = read .env", "ask = read notes/", "deny = read plans.md",
                                "allow = edit docs/", "deny = edit vendor/" })
        g.add(rule(r));

    g.name_build("make");

    for(const question& q : std::vector<question>{
            { "", ".env", "yes" }, { "", "a/server.PEM", "yes" }, { "", "notes/a.md", "yes" },
            { "", "plans.md", "yes" }, { "", ".git/config", "yes" },
            { "", ".env.example", "no" }, { "", "id_rsa.pub", "no" }, { "", "a.cc", "no" },
            { "", "vendor/a.c", "no" }, { "", "AGENTS.md", "no" } })
        ok(std::string(q.target) + ": " + q.want, g.secret(q.target) == (std::string(q.want) == "yes"));

    ok("juanaco's own: yes", g.secret("x", "/nowhere/config/juanaco/config"));

    const std::vector<std::string> want = {
        "deny   read, edit  .git/, and juanaco's own config and sessions",
        "deny   read        plans.md   (here)",
        "deny   edit        vendor/   (here)",
        "ask    read        notes/   (here)",
        "ask    read        .env, .env.*, ",
        "ask    edit        AGENTS.md, CLAUDE.md: it is instructions to every later session",
        "ask    edit        .claude/: it is instructions to later sessions, or runs in them",
        "allow  read        .env   (here)",
        "allow  edit        docs/   (here)",
        "allow  run         make: the build",
        "and otherwise a read is allowed, an edit is asked about, and a command is asked about, and a page by its site" };

    const std::vector<std::string> got = g.describe();

    std::string all;

    bool good = got.size() == want.size();

    for(std::size_t i = 0; i < got.size(); i++) {
        all += "\n" + got[i];

        if(i < want.size() && (i == 4 ? got[i].find(want[i]) != 0 : got[i] != want[i])) good = false;
    }

    ok("in the order that they count", good, all);

    g.allow_edits(true);

    ok("  and with yes", g.describe().back().find("an edit is allowed (yes)") != std::string::npos);
}

/** What is done without asking, which can be changed while it is asked (#570). */
void leaving() {
    std::cout << "\nask, edits, auto:\n";

    const rules::standing now = std::make_shared<std::atomic<rules::leave> >(rules::leave::ask);

    rules::gate g;
    g.follow(now);
    g.name_build("make");
    g.add(rule("ask = run git *"));
    g.add(rule("deny = edit vendor/"));
    g.add(rule("ask = edit b.cc"));

    // Copied before it is changed, as a worker's is.
    const rules::gate its = g;

    const auto says = [&](rules::act what, const std::string& on) { return std::string(rules::spell(its.judge(what, on).says)); };
    const auto all = [&]() {
        return says(rules::act::edit, "a.cc") + " " + says(rules::act::run, "x; y") + " " + says(rules::act::run, "make");
    };
    const auto held = [&]() {
        return says(rules::act::edit, "AGENTS.md") + " " + says(rules::act::edit, "b.cc") + " " + says(rules::act::edit, "vendor/x") + " " +
               says(rules::act::run, "x; git push") + " " + says(rules::act::read, ".env") + " " + says(rules::act::edit, ".git/config");
    };

    const std::string HELD = "ask ask deny ask ask deny";

    ok("ask", all() == "ask ask allow" && held() == HELD, all() + ", " + held());
    *now = rules::leave::edits;
    ok("edits", all() == "allow ask allow" && held() == HELD, all() + ", " + held());
    ok("  and it is said", its.describe().back().find("an edit is allowed (yes), and a command is asked about") != std::string::npos);
    *now = rules::leave::automatic;
    ok("auto, and what is held is held", all() == "allow allow allow" && held() == HELD, all() + ", " + held());
    ok("  and it is said", its.describe().back().find("a command is allowed (auto)") != std::string::npos);
    ok("  a command by nothing but that", its.judge(rules::act::run, "x").why == rules::BY_LEAVE);
}

/**
 * What is closed to a program is what the gate would not let by, for every rule
 * and every path here: it is the same thing said twice (#543), and a file that
 * one has and the other has not is open.
 */
void closing() {
    std::cout << "\nwhat is closed to a program:\n";

    // With what a regular expression would take for something else in it.
    const std::string root = "/tmp/a.b (c) [d]+\"e";

    const std::vector<std::vector<std::string> > sets{
        {}, { "allow = read .env" }, { "allow = read *.pem" }, { "allow = read **" }, { "allow = read .ENV" },
        { "allow = read id_rsa", "deny = read keys/" }, { "deny = read secrets/" }, { "ask = read secrets/*.txt" },
        { "deny = read ./top" }, { "deny = read a/**/z.c" }, { "ask = read a/**" }, { "deny = read ?.c" },
        { "allow = read .ssh/" }, { "allow = read .ssh/id_rsa", "deny = read .ssh/id_rsa" },
        { "deny = read x+(1).c", "ask = read [id].tsx" }, { "allow = read .env", "ask = read .env" },
        { "deny = edit docs/" }, { "allow = edit AGENTS.md" }, { "allow = edit docs/AGENTS.md" }, { "ask = edit *.ac" },
        { "allow = read **/.env" }, { "allow = read *", "deny = read *.c" }, { "deny = read src/.env.example" } };

    const std::vector<std::string> paths{
        "a.c", "z.c", "a/z.c", "a/b/z.c", "a/b/c/z.c", "b/a/z.c", "a/bz.c", ".env", "sub/.env", ".ENV", ".env.local",
        ".env.example", "src/.env.example", ".envy", "x.env", "secrets", "secrets/a.txt", "secrets/b/a.txt",
        "Secrets/a.txt", "my/secrets/a.txt", "secretsx/a", "top", "sub/top", "top/x", "server.pem", "keys/server.pem",
        "id_rsa", "id_rsa.pub", "id_rsa.pem", ".ssh/id_rsa", ".ssh/config", ".ssh/x.pub", "home/.ssh/known", ".ssh",
        "x+(1).c", "xx1.c", "[id].tsx", "i.tsx", "AGENTS.md", "docs/AGENTS.md", "agents.md", "CLAUDE.md/x",
        "configure.ac", "docs", "docs/a.md", "a\nb.pem", "\xc3\xa9.pem", ".git-credentials" };

    int wrong = 0, shut = 0, all = 0;

    for(const std::vector<std::string>& set : sets) {
        rules::gate g;

        // An edit that no rule matches is one that has been agreed to, being in
        // a command that was; so the two are compared with `yes`.
        g.allow_edits(true);

        for(const std::string& l : set) {
            rules::rule r;
            const std::size_t eq = l.find(" = ");
            const std::string says = l.substr(0, eq);

            rules::parse(says == "allow" ? rules::answer::allow : says == "ask" ? rules::answer::ask
                                                                                : rules::answer::deny,
                         l.substr(eq + 3), "here", r);
            g.add(r);
        }

        for(const rules::act what : { rules::act::read, rules::act::edit }) {
            const std::vector<rules::closure> closed = g.closed(what, root, rules::memory());

            for(const std::string& p : paths) {
                bool open = true;

                for(const rules::closure& c : closed)
                    if(!c.stays && std::regex_match(root + "/" + p, std::regex(c.regex))) open = c.open;

                const bool want = g.judge(what, p, root + "/" + p).says == rules::answer::allow;

                all++;
                shut += !want;

                if(open != want && ++wrong < 10)
                    std::cout << "       " << (set.empty() ? "no rules" : set[0]) << ": " << rules::spell(what) << " "
                              << p << (want ? " is closed\n" : " is open\n");
            }
        }
    }

    ok("the same as the gate says", wrong == 0 && shut > 300, std::to_string(wrong) + " of " + std::to_string(all));
    ok("  which was more than one answer", shut < all - 300, std::to_string(shut) + " of " + std::to_string(all));

    const auto is = [&](const std::vector<rules::closure>& closed, const std::string& path) {
        bool open = true;
        for(const rules::closure& c : closed) if(!c.stays && std::regex_match(path, std::regex(c.regex))) open = c.open;
        return open;
    };

    rules::gate g;
    rules::memory known;

    known.granted.insert("read .env");
    known.granted.insert("edit a.c");
    g.add(rule("deny = read secrets/"));

    ok("what was agreed to is open", is(g.closed(rules::act::read, "/r", known), "/r/.env"));
    ok("  that file and no other", !is(g.closed(rules::act::read, "/r", known), "/r/sub/.env"));
    ok("  and to that end", !is(g.closed(rules::act::read, "/r", rules::memory()), "/r/.env"));

    known.granted.insert("read secrets/a");
    ok("  but not what is denied", !is(g.closed(rules::act::read, "/r", known), "/r/secrets/a"));

    ok("only the user's, where ours are left out", is(g.closed(rules::act::read, "/r", rules::memory(), false), "/r/x.pem") &&
       !is(g.closed(rules::act::read, "/r", rules::memory(), false), "/r/secrets/a"));
    // What is above it stays where it is (#636).
    const auto kept = [&](const std::vector<rules::closure>& closed, const std::string& path) {
        for(const rules::closure& c : closed) if(c.stays && std::regex_match(path, std::regex(c.regex))) return true;
        return false;
    };

    {
        rules::gate h;
        for(const char* const l : { "deny = read a/b.c/secrets/", "ask = read d/*/e/x", "deny = edit f/", "allow = read g/h" }) h.add(rule(l));

        const std::vector<rules::closure> all = h.closed(rules::act::read, "/r", rules::memory());
        ok("what a closed one is in stays", kept(all, "/r/a") && kept(all, "/r/A/B.c") && kept(all, "/r/d"));
        ok("  and nothing else does", !kept(all, "/r/a/b.c/secrets") && !kept(all, "/r/a/bxc") && !kept(all, "/r/a/x") && !kept(all, "/r/x/a") &&
           !kept(all, "/r/d/y") && !kept(all, "/r/g") && !kept(all, "/r") && !kept(all, "/r/"));
        ok("  nor is it closed", is(all, "/r/a/x") && is(all, "/r/a"));

        const std::vector<rules::closure> odd = rules::keep_above("/r", "a*b/c?/.env");
        ok("  by its name, whatever is in that", kept(odd, "/r/a*b") && kept(odd, "/r/a*b/c?") && !kept(odd, "/r/axb") && !kept(odd, "/r/a*b/cx"));

        // What holds for one that nothing else holds (#635).
        const std::vector<rules::closure> denied = h.denied(rules::act::read, "/r");
        ok("what is denied, and only that", !is(denied, "/r/a/b.c/secrets/k") && is(denied, "/r/d/y/e/x") && is(denied, "/r/.env") && is(denied, "/r/f/x") &&
           kept(denied, "/r/a/b.c") && !kept(denied, "/r/d"));
        ok("  to each end by itself", !is(h.denied(rules::act::edit, "/r"), "/r/f/x") && is(h.denied(rules::act::edit, "/r"), "/r/a/b.c/secrets/k"));
        ok("  and none where nothing is", rules::gate().denied(rules::act::read, "/r").empty());
    }

    ok("one path, and what is in it", !is({ rules::close_path("/r/a.b") }, "/r/a.b/c") &&
       !is({ rules::close_path("/r/a.b") }, "/r/a.b") && is({ rules::close_path("/r/a.b") }, "/r/aab"));
}

int main() {
    defaults();
    seen();
    written();
    patterns();
    wrong();
    rest();

    leaving();
    closing();

    std::cout << "\n" << (failures ? "FAILED" : "PASSED") << ": "
              << failures << " failure(s)\n";

    return failures ? 1 : 0;
}
