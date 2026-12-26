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

// A project as it was before a prompt changed it, and back to that (#577).

#include <jlib/apps/harness/undo.hh>

#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <set>
#include <sstream>
#include <string>
#include <thread>

#include <sys/stat.h>
#include <unistd.h>

namespace fs = std::filesystem;
namespace undo = jlib::apps::undo;

static int failures = 0;

static void ok(const std::string& what, bool good, const std::string& detail = "") {
    if(!good) ++failures;
    std::cout << (good ? "  ok   " : "  FAIL ") << what;
    if(!good && !detail.empty()) std::cout << ": " << detail;
    std::cout << std::endl;
}

/** A project, and somewhere else for the snapshots. */
struct place {
    std::string at, root, dir;

    place() {
        char t[] = "/tmp/jlib_undo_XXXXXX", real[PATH_MAX];
        at = ::realpath(::mkdtemp(t), real);
        root = at + "/project";
        dir = at + "/own/undo";
        fs::create_directories(root);
    }

    ~place() { sh("chmod -R u+rwx ."); std::error_code e; fs::remove_all(at, e); }

    void put(const std::string& name, const std::string& text) const {
        fs::create_directories(fs::path(root + "/" + name).parent_path());
        std::ofstream(root + "/" + name) << text;
    }

    std::string get(const std::string& name) const {
        std::ifstream in(root + "/" + name);
        std::ostringstream all;
        all << in.rdbuf();
        return in ? all.str() : "(none)";
    }

    int sh(const std::string& c) const {
        return ::system(("export GIT_CONFIG_GLOBAL=/dev/null GIT_CONFIG_SYSTEM=/dev/null; cd '" + root + "' && " + c + " >/dev/null 2>&1").c_str());
    }

    std::string out(const std::string& c) const {
        sh("(" + c + ") > ../out 2>&1; true");
        std::ifstream in(at + "/project/../out");
        std::ostringstream all;
        all << in.rdbuf();
        return all.str();
    }

    /** Everything there is, and what is in it: what an undo has to bring back. */
    std::string all() const {
        std::set<std::string> lines;
        for(const auto& e : fs::recursive_directory_iterator(root)) {
            const std::string name = e.path().string().substr(root.size() + 1);
            if(name.compare(0, 4, ".git") == 0) continue;
            struct stat st;
            ::lstat(e.path().c_str(), &st);
            lines.insert(name + " " + std::to_string(st.st_mode) + " " +
                         (e.is_symlink() ? fs::read_symlink(e.path()).string() : e.is_directory() ? "" : get(name)));
        }
        std::string s;
        for(const std::string& l : lines) s += l + "\n";
        return s;
    }
};

static std::string names(const undo::plan& p) {
    std::string s;
    for(const undo::change& c : p.files) s += (c.what == undo::kind::changed ? "~" : c.what == undo::kind::made ? "+" : "-") + c.name + " ";
    for(const std::string& k : p.kept) s += "=" + k + " ";
    for(const std::string& f : p.failed) s += "!" + f + " ";
    return s + (p.git ? "git" : "") + (p.git_kept ? "git kept" : "");
}

static const char* const COMMIT = "git -c user.name=a -c user.email=a commit -q ";

int main() {
    {
        place p;
        undo::history h(p.dir, p.root);
        const std::string why = h.begin();

        if(!why.empty()) {
#if defined(__APPLE__)
            std::cout << "  FAIL there should be a snapshot here: " << why << std::endl;
            return 1;
#else
            // And that is what is said, so that `auto` goes on asking.
            std::cout << "SKIP: " << why << std::endl;
            return 77;
#endif
        }
    }

    std::cout << "one prompt:\n";
    {
        place p;
        p.put("a.cc", "one\n"); p.put("dir/b.cc", "two\n"); p.put("deep/er/c.cc", "three\n"); p.put("run.sh", "x\n");
        p.put(".env", "KEY\n"); p.put("a b\nc", "odd\n"); p.sh("ln -s a.cc link; chmod 755 run.sh; mkdir empty; ln -s nowhere gone");
        const std::string was = p.all();

        undo::history h(p.dir, p.root);

        ok("there is nothing to undo at first", h.size() == 0 && h.look(1).empty() && !h.undone());
        ok("a prompt that changes nothing leaves nothing", h.begin().empty() && (h.end(), h.size() == 0));

        h.begin();
        ok("the snapshot is asked for once in a prompt", h.begin().empty() && h.size() == 1);
        p.put("a.cc", "ONE\n"); p.put("new/x/y.cc", "new\n"); p.put("new.cc", "new\n");
        p.sh("rm -rf deep .env link empty 'a b\nc'; chmod 644 run.sh; ln -sf a.cc gone; rm dir/b.cc; mkdir dir/b.cc");
        h.end();

        const undo::plan would = h.look(1);
        ok("it says what it would do", undo::spell(would) == "3 changed, 2 made, 5 deleted", undo::spell(would) + "\n" + names(would));
        ok("  and has not done it", p.get("a.cc") == "ONE\n");

        const undo::plan did = h.back(1);
        ok("all of it is as it was", p.all() == was && did.failed.empty() && did.kept.empty(), names(did) + "\n" + p.all() + "\nand was\n" + was);
        ok("  what git would not have brought back with it", p.get(".env") == "KEY\n");
        ok("  and nothing is left to undo", h.size() == 0 && h.undone());

        h.again();
        ok("and it can be done again", p.get("a.cc") == "ONE\n" && p.get("new/x/y.cc") == "new\n" && !fs::exists(p.root + "/deep") &&
           fs::is_directory(p.root + "/dir/b.cc") && h.size() == 1 && !h.undone(), p.all());
        h.back(1);
        ok("  and undone again", p.all() == was, p.all());

        h.begin(); p.put("a.cc", "2\n"); h.end();
        ok("what was undone is forgotten once something else is changed", !h.undone() && h.size() == 1);
    }

    std::cout << "several:\n";
    {
        place p;
        p.put("a", "0"); p.put("b", "0"); p.put("c", "0");
        undo::history h(p.dir, p.root);
        std::string states[4] = { p.all() };
        for(int i = 1; i < 4; i++) {
            h.begin();
            p.put("a", std::to_string(i));
            p.put("made" + std::to_string(i), "x");
            if(i == 2) p.sh("rm b");
            h.end();
            states[i] = p.all();
        }
        ok("three at once", h.look(3).prompts == 3 && (h.back(3), p.all() == states[0]), p.all());
        h.again();
        ok("  and again", p.all() == states[3] && h.size() == 3, p.all());

        h.back(1);
        ok("one", p.all() == states[2], p.all());
        undo::plan two = h.back(1);
        ok("  and one more, which is not taken for somebody else's", p.all() == states[1] && two.kept.empty(), names(two) + p.all());
        h.back(1);
        ok("  and the last", p.all() == states[0] && h.size() == 0, p.all());
        two = h.again();
        ok("again, one", p.all() == states[1] && two.kept.empty(), names(two) + p.all());
        two = h.again();
        ok("  and one", p.all() == states[2] && two.kept.empty(), names(two) + p.all());
        h.again();
        ok("  and one", p.all() == states[3] && !h.undone() && h.size() == 3, p.all());
        h.back(2);
        ok("  and back two of them", p.all() == states[1], p.all());
        ok("more than there are is all of them", h.look(9).prompts == 1);

        undo::history other(p.dir, p.root);
        ok("another juanaco finds them, having been resumed", other.size() == 1 && other.undone());

        for(int i = 0; i < 14; i++) { h.begin(); p.put("a", "n" + std::to_string(i)); h.end(); }
        ok("so many are kept", h.size() == undo::MOST, std::to_string(h.size()));
    }

    std::cout << "what somebody else has changed since:\n";
    {
        place p;
        p.put("mine", "0"); p.put("its", "0"); p.put("both", "0");
        undo::history h(p.dir, p.root);
        h.begin();
        p.put("its", "1"); p.put("both", "1"); p.put("made", "1"); p.put("made too", "1");
        h.end();
        p.put("mine", "by hand"); p.put("both", "by hand"); p.put("made too", "by hand"); p.put("another", "by hand");

        undo::plan d = h.back(1);
        ok("what only it changed is put back", p.get("its") == "0" && p.get("made") == "(none)");
        ok("  and what is theirs is not", p.get("mine") == "by hand" && p.get("both") == "by hand" && p.get("made too") == "by hand" && p.get("another") == "by hand");
        ok("  which is said", d.kept == std::vector<std::string>({ "both", "made too" }), names(d));

        h.begin(); p.put("x", "1"); h.end();
        p.put("x", "by hand between");
        h.begin(); p.put("y", "1"); h.end();
        d = h.back(2);
        ok("nor what was between two prompts", p.get("x") == "by hand between" && p.get("y") == "(none)" && d.kept.size() == 1, names(d));

        h.begin(); p.put("dir/its", "1"); h.end();
        p.put("dir/mine", "by hand");
        d = h.back(1);
        ok("a directory that has something of theirs in it stays", p.get("dir/its") == "(none)" && p.get("dir/mine") == "by hand" && d.failed.empty(), names(d));

        h.begin(); p.put("last", "1");
        undo::history after(p.dir, p.root);
        d = after.back(1);
        ok("a prompt that juanaco did not outlive can be undone", d.prompts == 1 && p.get("last") == "(none)", names(d));
    }

    std::cout << "git:\n";
    {
        place p;
        p.put("a", "0"); p.put(".gitignore", "ignored\n"); p.put("ignored", "0");
        p.sh(std::string("git init -q . && git add -A && ") + COMMIT + "-m one");
        const std::string head = p.out("git rev-parse HEAD; git status --short");
        undo::history h(p.dir, p.root);

        h.begin(); p.sh("git status"); h.end();
        ok("git status is no change", h.size() == 0);

        h.begin(); p.put("a", "1"); p.sh("git status"); h.end();
        ok("  nor a part of one", h.look(1).files.size() == 1 && !h.look(1).git, names(h.look(1)));
        h.back(1);

        h.begin();
        p.put("a", "1"); p.put("ignored", "1"); p.put("n", "1");
        p.sh(std::string("git add -A && ") + COMMIT + "-m two && git switch -q -c other && rm -rf ignored && git reset -q --hard HEAD~1");
        h.end();
        undo::plan d = h.look(1);
        ok("what git has is a part of it", d.git && !d.git_kept, names(d));
        h.back(1);
        ok("  and is as it was", p.out("git rev-parse HEAD; git status --short") == head && p.get("a") == "0" && p.get("ignored") == "0" &&
           p.out("git branch") == p.out("git branch --show-current | sed 's/^/* /'") && p.sh("git fsck") == 0, p.out("git status; git branch"));

        h.begin(); p.put("a", "staged"); p.sh("git add a"); h.end();
        ok("to stage is something", h.look(1).git, names(h.look(1)));
        h.back(1);
        ok("  and is undone", p.out("git status --short").empty(), p.out("git status --short"));

        h.begin(); p.sh("git add a"); p.put("b", "1"); p.sh("git add b"); h.end();
        p.sh(std::string(COMMIT) + "-m mine");
        const std::string mine = p.out("git log --oneline");
        d = h.back(1);
        ok("a commit made since is theirs, and all that git has with it", !d.git && d.git_kept && p.out("git log --oneline") == mine && p.sh("git fsck") == 0 &&
           p.get("b") == "(none)", names(d) + mine);

        // In the index and nowhere else, there being nothing new to keep.
        h.begin(); p.sh("git rm -q --cached a"); h.end();
        ok("to take one out of what is staged is something too", h.size() == 1 && h.look(1).git, names(h.look(1)));
        h.back(1);
        ok("  and is undone", p.out("git diff --cached --name-only").find("a") == std::string::npos, p.out("git status --short"));

        h.begin(); p.put("e", "1"); p.sh("git add e"); h.end();
        p.sh("git rm -q --cached a");
        d = h.back(1);
        ok("  and is theirs, if it was them", !d.git && d.git_kept && p.out("git diff --cached --name-only").find("a") != std::string::npos, names(d));
        p.sh("git reset -q");

        h.begin(); p.put("c", "1"); p.sh("git add c"); h.end();
        p.put("d", "mine"); p.sh("git add d");
        d = h.back(1);
        ok("  and so is what they staged", d.git_kept && p.out("git diff --cached --name-only").find("d") != std::string::npos, names(d));
    }

    std::cout << "not out of the project:\n";
    {
        place p;
        fs::create_directories(p.at + "/away");
        std::ofstream(p.at + "/away/x") << "theirs";
        p.put("src/x", "0"); p.put("src/y", "0"); p.put("only/z", "0");
        undo::history h(p.dir, p.root);

        h.begin(); p.sh("rm -rf src && ln -s " + p.at + "/away src"); h.end();
        undo::plan d = h.back(1);
        ok("a link where a directory was goes, and not what it went to", p.get("src/x") == "0" && !fs::is_symlink(p.root + "/src") &&
           std::ifstream(p.at + "/away/x").good() && fs::file_size(p.at + "/away/x") == 6 && !fs::exists(p.at + "/away/y"), names(d));

        h.begin(); p.put("src/x", "1"); p.put("src/made", "1"); h.end();
        // By somebody else, after it.
        p.sh("mv src moved && ln -s " + p.at + "/away src");
        std::ofstream(p.at + "/away/made") << "theirs";
        d = h.back(1);
        ok("nothing is written or removed through one", fs::file_size(p.at + "/away/x") == 6 && fs::exists(p.at + "/away/made"), names(d));

        // The model put a link where a directory was, and somebody another one
        // there since: what was in the directory is not to go where that leads.
        p.sh("rm -rf src moved"); p.put("src/x", "0"); p.put("src/deep/z", "0");
        fs::create_directories(p.at + "/other");
        h.begin(); p.sh("rm -rf src && ln -s " + p.at + "/other src"); h.end();
        p.sh("rm src && ln -s " + p.at + "/away src");
        d = h.back(1);
        ok("  nor where somebody has put one since", fs::file_size(p.at + "/away/x") == 6 && !fs::exists(p.at + "/away/deep") && !d.failed.empty(), names(d));

        // Said as that, and not as whatever the system makes of a copy in itself.
        const std::string own = "the project has juanaco's own directory in it";
        ok("nor is the project one that has the snapshots in it", undo::history(p.root + "/own", p.root).begin() == own &&
           undo::history(p.dir, p.at).begin() == own && !fs::exists(p.root + "/own"));
        ok("nor one that is not there", !undo::history(p.dir, p.at + "/none").begin().empty());
    }

    std::cout << "a build:\n";
    {
        place p;
        p.put("Makefile", "out: in\n\tcp in out\n"); p.put("in", "one\n");
        p.sh("make");
        undo::history h(p.dir, p.root);
        std::this_thread::sleep_for(std::chrono::milliseconds(1100));
        h.begin(); p.put("in", "two\n"); p.sh("make"); h.end();
        ok("what it built is a part of it", p.get("out") == "two\n" && h.look(1).files.size() == 2, names(h.look(1)));
        h.back(1);
        ok("  and goes back with it", p.get("in") == "one\n" && p.get("out") == "one\n");

        h.begin(); p.put("in", "two\n"); h.end();
        std::this_thread::sleep_for(std::chrono::milliseconds(1100));
        p.sh("make");                       // by hand, of what is about to go
        std::this_thread::sleep_for(std::chrono::milliseconds(1100));
        h.back(1);
        p.sh("make");
        ok("make sees that what it was built from went back", p.get("in") == "one\n" && p.get("out") == "one\n", p.get("out"));
    }

    std::cout << "at random:\n";
    {
        place p;
        for(int i = 0; i < 6; i++) p.put((i % 2 ? "d/f" : "f") + std::to_string(i), "0");

        undo::history h(p.dir, p.root);
        // What there was before each prompt that can be undone, and after each
        // undo that can be done again.
        std::vector<std::string> before, after;
        std::vector<unsigned> many;
        unsigned seed = 20261226, wrong = 0, undone = 0, redone = 0;
        const auto any = [&](unsigned n) { seed = seed * 1103515245 + 12345; return (seed >> 16) % n; };
        const char* const names[] = { "f0", "f2", "f4", "d/f1", "d/f3", "d/f5", "d/e/g", "h", "d", "f0/x" };

        for(int step = 0; step < 400 && !wrong; step++) {
            const unsigned what = any(10);

            if(what < 5) {
                const std::string was = p.all();
                h.begin();
                for(unsigned k = 0; k < 1 + any(4); k++) {
                    const std::string n = names[any(10)];
                    if(any(3) == 0) { std::error_code e; fs::remove_all(p.root + "/" + n, e); continue; }
                    // A directory where a file was, and the other way round.
                    for(std::string up = n; (up = fs::path(up).parent_path()) != ""; )
                        if(fs::is_regular_file(p.root + "/" + up)) fs::remove(p.root + "/" + up);
                    if(fs::is_directory(p.root + "/" + n)) fs::remove_all(p.root + "/" + n);
                    p.put(n, std::to_string(step) + "." + std::to_string(k));
                }
                h.end();
                if(h.size() > before.size() || (before.size() == undo::MOST && p.all() != was)) before.push_back(was);
                if(before.size() > undo::MOST) before.erase(before.begin());
                if(!h.undone()) { after.clear(); many.clear(); }
            }
            else if(what < 8 && !before.empty()) {
                const unsigned n = 1 + any(unsigned(before.size()));
                after.push_back(p.all());
                many.push_back(n);
                const undo::plan d = h.back(n);
                const std::string want = before[before.size() - n];
                if(d.empty()) { after.pop_back(); many.pop_back(); if(p.all() != want) wrong++; continue; }
                undone++;
                if(p.all() != want || !d.kept.empty() || !d.failed.empty()) {
                    wrong++;
                    std::cout << "       step " << step << ", " << n << " back: " << names[0] << " " << ::names(d) << "\n" << p.all() << "and was\n" << want;
                }
                before.resize(before.size() - n);
            }
            else if(what >= 8 && !after.empty()) {
                const std::string now = p.all();
                const undo::plan d = h.again();
                redone++;
                if(p.all() != after.back() || !d.kept.empty() || !d.failed.empty()) {
                    wrong++;
                    std::cout << "       step " << step << ", again: " << ::names(d) << "\n" << p.all() << "and was\n" << after.back();
                }
                // One is enough to go on from: those before it are not known here.
                before.assign(h.size(), "");
                std::string w = now;
                while(h.size()) h.back(h.size());
                before.clear(); after.clear(); many.clear();
                (void)w;
            }
        }

        ok("each is what there was", !wrong && undone > 40 && redone > 15, std::to_string(undone) + " undone, " + std::to_string(redone) + " done again");
    }

    std::cout << (failures ? "FAILED " + std::to_string(failures) : "all ok") << std::endl;
    return failures ? 1 : 0;
}
