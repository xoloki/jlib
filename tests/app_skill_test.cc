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

// Instructions for one kind of task, loaded when it comes up (#532).

#include <jlib/apps/harness/skill.hh>

#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <string>
#include <vector>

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

static void put(const std::string& path, const std::string& text) {
    fs::create_directories(fs::path(path).parent_path());
    std::ofstream(path, std::ios::binary) << text;
}

static std::string file(const std::string& description, const std::string& body, const std::string& more = "") {
    return "---\nname: any\ndescription: " + description + "\n" + more + "---\n\n" + body + "\n";
}

static void parsing() {
    std::cout << "what a SKILL.md is:\n";

    const auto described = [](const std::string& field) {
        skill::skill s;
        std::string body;
        const std::string wrong = skill::parse("---\n" + field + "\n---\nDo it.\n", s, body);
        return wrong.empty() ? s.description : "WRONG " + wrong;
    };

    const std::vector<std::pair<std::string, std::string> > values = {
        { "description: For a review.", "For a review." },
        { "description: \"For: a \\\"review\\\" # yes\"", "For: a \"review\" # yes" },
        { "description: 'It''s for one'", "It's for one" },
        { "description: For a review  # and not this", "For a review" },
        { "description: >-\n  For a\n  review.", "For a review." },
        { "description: |\n  \"For\" a # b\n  review.", "\"For\" a # b review." },
        { "description: For a\n  long review", "For a long review" },
        { "name: x\nallowed-tools:\n  - Bash\ndescription: After a list", "After a list" },
        { "description: With \x1b[31mred\tin it", "With [31mred in it" },
        { "name: x", "WRONG it has no description, which is what says when it is for" } };

    for(const auto& v : values) ok("  " + v.second, described(v.first) == v.second, described(v.first));

    skill::skill s;
    std::string body;
    ok("the body is what follows", skill::parse(file("d", "One.\n---\nTwo."), s, body).empty() && body == "One.\n---\nTwo.", body);
    ok("  with the line ends of another system", skill::parse("\xef\xbb\xbf---\r\ndescription: d\r\n---\r\nOne.\r\n", s, body).empty() && body == "One." && s.description == "d", body);
    ok("a model may ask for it", s.offered);
    ok("  unless it says not", skill::parse(file("d", "b", "disable-model-invocation: true\n"), s, body).empty() && !s.offered);
    ok("with no fields it is none", has(skill::parse("Do it.\n", s, body), "does not start with its fields"));
    ok("  nor when they do not end", has(skill::parse("---\ndescription: d\nDo it.\n", s, body), "do not end"));
    ok("  nor with nothing after them", has(skill::parse("---\ndescription: d\n---\n \n", s, body), "nothing in it"));
}

static void finding(const std::string& base) {
    std::cout << "\nwhere they are:\n";

    const std::string root = base + "/project", own = base + "/own", other = base + "/other";

    put(root + "/.claude/skills/review/SKILL.md", file("The project's review", "Theirs."));
    put(root + "/.claude/skills/build/SKILL.md", file("How to build", "Use make for $ARGUMENTS. Then $ARGUMENTS again."));
    put(own + "/review/SKILL.md", file("My review", "Mine."));
    put(own + "/odd/SKILL.md", "nothing\n");
    put(own + "/not a name/SKILL.md", file("d", "b"));
    put(own + "/notes/README", "no skill\n");
    put(own + "/loose.md", "no skill\n");
    put(other + "/review/SKILL.md", file("Another review", "Other."));
    put(other + "/more/SKILL.md", file("More", "More."));

    // What a clone must not be able to have: a file of the user's, by a link.
    put(base + "/private/SKILL.md", file("Private", "Private."));
    fs::create_directory_symlink(base + "/private", root + "/.claude/skills/linked");
    fs::create_directories(root + "/.claude/skills/within");
    fs::create_symlink(base + "/private/SKILL.md", root + "/.claude/skills/within/SKILL.md");
    fs::create_directory_symlink(base + "/private", own + "/mylink");

    const std::vector<skill::skill> all = skill::find(root, { own, other, base + "/none" });

    std::string names;
    for(const skill::skill& s : all) names += s.name + (s.wrong.empty() ? "" : "!") + " ";
    ok("all of them, by name", names == "build linked! more mylink not a name! odd! review within! ", names);

    ok("the user's own is before the project's", skill::named(all, "review")->description == "My review", skill::named(all, "review")->description);
    ok("  and says where it is from", skill::named(all, "review")->from == own + "/review" && skill::named(all, "build")->from == ".claude/skills/build");
    ok("one that is a link out of the project is not used", has(skill::named(all, "linked")->wrong, "outside of the project") && has(skill::named(all, "within")->wrong, "outside of the project"));

    std::string text;
    ok("what was given goes where it says", skill::load(*skill::named(all, "build"), "all $ARGUMENTS", 1000, text).empty() &&
       text == "Use make for all $ARGUMENTS. Then all $ARGUMENTS again.", text);
    ok("  or at the end", skill::load(*skill::named(all, "more"), "than that", 1000, text).empty() && text == "More.\n\nWhat was given with it: than that", text);
    ok("  and nothing is added for nothing", skill::load(*skill::named(all, "more"), "", 1000, text).empty() && text == "More.", text);
    put(other + "/more/SKILL.md", file("More", "Changed."));
    ok("it is read as it is now", skill::load(*skill::named(all, "more"), "", 1000, text).empty() && text == "Changed.", text);
    put(other + "/more/SKILL.md", file("More", std::string(9000, 'x')));
    ok("one that is too long is refused and not cut", has(skill::load(*skill::named(all, "more"), "", 1000, text), "there is room for 1000"));
    fs::remove_all(other + "/more");
    ok("  as is one that has gone", skill::load(*skill::named(all, "more"), "", 1000, text) == "there is no such file");
    ok("  and one that is wrong", !skill::load(*skill::named(all, "odd"), "", 1000, text).empty());

    std::cout << "\nwhat a prompt is that has one:\n";
    const std::string p = skill::prompt(*skill::named(all, "review"), "the last two", "Mine.");
    std::string typed;
    ok("what was typed is found again", skill::made(p, typed) && typed == "/review the last two" && skill::title(p) == "/review the last two", typed);
    ok("  in nothing else", !skill::made("The user typed: /review\nand more", typed) && skill::title("a\nb") == "a\nb");
    ok("  and the rest is there", has(p, "\n\nMine.") && has(p, "from " + own + "/review"));

    std::cout << "\nthe tool:\n";
    put(own + "/hidden/SKILL.md", file("Hidden", "Hidden.", "disable-model-invocation: true\n"));
    put(own + "/review/more/list.md", "The list.\n");
    put(own + "/review/server.key", "KEY\n");
    put(own + "/secret.md", "outside\n");
    put(root + "/.claude/skills/build/x.md", "of the project\n");

    jcode::guard may;
    const std::vector<skill::skill> now = skill::find(root, { own });
    jcode::tool t = skill::make(now, may, 8192);

    ok("its description says what there is", has(t.description, "\n- review: My review") && has(t.description, "\n- build: How to build"), t.description);
    ok("  and not what only the user can load, or nobody", !has(t.description, "hidden") && !has(t.description, "odd") && !has(t.description, "linked"), t.description);
    std::string r = t.run(R"({"name":"review"})");
    ok("one is loaded", r.compare(0, jcode::STAYS.size(), jcode::STAYS) == 0 && has(r, "\n\nMine."), r);
    ok("  and one that is not offered is not", has(t.run(R"({"name":"hidden"})"), "error: there is no skill"));
    ok("  nor one that is not there", has(t.run(R"({"name":"../review"})"), "error: ") && has(t.run("{}"), "error: ") && has(t.run("x"), "error: "));
    ok("another file of it is", t.run(R"({"name":"review","file":"more/list.md"})") == "The list.\n");
    for(const char* const bad : { "../secret.md", "/etc/hosts", "server.key", "none", "more" })
        ok(std::string("  and not ") + bad, t.run(std::string(R"({"name":"review","file":")") + bad + "\"}").compare(0, 7, "error: ") == 0);
    ok("a project's too", t.run(R"({"name":"build","file":"x.md"})") == "of the project\n");

    rules::rule keep;
    rules::parse(rules::answer::deny, "read .claude/skills/build/", "here", keep);
    may.gate.add(keep);
    t = skill::make(now, may, 8192);
    ok("  but not past a rule of the user's", has(t.run(R"({"name":"build"})"), "error: ") && has(t.run(R"({"name":"build","file":"x.md"})"), "error: ") && has(t.run(R"({"name":"review"})"), "Mine."));

    std::vector<skill::skill> many;
    for(int i = 0; i < 60; i++) { skill::skill s; s.name = "skill-" + std::to_string(i); s.description = std::string(1500, 'd'); many.push_back(s); }
    ok("a lot of them keep to a part of the context", jcode::estimate_tokens(skill::make(many, may, 8192).description) < 1000 && has(skill::make(many, may, 8192).description, "skill-59"),
       std::to_string(jcode::estimate_tokens(skill::make(many, may, 8192).description)));
    ok("nothing is offered where there is nothing", !skill::any_offered({}) && skill::any_offered(now));

    std::cout << "\nand afterwards:\n";
    jlib::ai::message ask{ "user", "go" }, call{ "assistant", "" }, given{ "tool", r }, read{ "tool", std::string(900, 'f') }, said{ "assistant", "Done." };
    const std::vector<jlib::ai::message> kept = jcode::remember({ ask, call, given, read, said }, "go", {}, {});
    ok("one that a model loaded stays", kept.size() == 5 && kept[2].content == r, kept.size() > 2 ? kept[2].content : "");
    ok("  and what it read does not", kept.size() == 5 && has(kept[3].content, "the result was here"));
}

int main() {
    char at[] = "/tmp/jlib_skill_XXXXXX";
    const std::string base = fs::canonical(::mkdtemp(at)).string();

    ::setenv("HOME", "/home/me", 1);
    parsing();
    finding(base);
    fs::remove_all(base);

    if(failures) { std::cout << "\nFAILED: " << failures << " failure(s)\n"; return 1; }

    std::cout << "\nskill: ok\n";
}
