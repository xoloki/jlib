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

// What bwrap is told (#520), on any system: its words are read as the kernel
// would, and then asked what is to be had at a path. That bwrap does what it is
// told, and that no more can be had by other ways, is app_sandbox_test's, on
// Linux.

#include <jlib/apps/harness/bwrap.hh>

#include <algorithm>
#include <chrono>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iostream>
#include <sstream>
#include <string>
#include <vector>

#include <stdlib.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>

namespace fs = std::filesystem;
namespace sandbox = jlib::apps::sandbox;
namespace bwrap = jlib::apps::sandbox::bwrap;
namespace rules = jlib::apps::rules;

static int failures = 0;

static void ok(const std::string& what, bool good, const std::string& detail = "") {
    if(!good) ++failures;
    std::cout << (good ? "  ok   " : "  FAIL ") << what;
    if(!good && !detail.empty()) std::cout << ": " << detail;
    std::cout << std::endl;
}

static void put(const std::string& path, const std::string& text) {
    fs::create_directories(fs::path(path).parent_path());
    std::ofstream(path) << text;
}

static std::string slurp(const std::string& path) {
    std::ifstream in(path);
    std::ostringstream all;
    all << in.rdbuf();
    return all.str();
}

static bool there(const std::string& path) { return fs::symlink_status(path).type() != fs::file_type::not_found; }

static bool within(const std::string& path, const std::string& dir) {
    return path == dir || dir == "/" || path.compare(0, dir.size() + 1, dir + "/") == 0;
}

/** What is mounted, by the words that bwrap is told. */
class machine {
public:
    explicit machine(const std::vector<std::string>& words) {
        for(std::size_t i = 0; i < words.size(); i++) {
            const std::string& w = words[i];
            const auto next = [&]() { return words.at(++i); };

            if(w == "--bind" || w == "--dev-bind") { const std::string from = next(); mount(next(), from, true); }
            else if(w == "--bind-try") { const std::string from = next(), to = next(); if(there(from)) mount(to, from, true); }
            else if(w == "--ro-bind") { const std::string from = next(); mount(next(), from, false); }
            else if(w == "--ro-bind-try") { const std::string from = next(), to = next(); if(there(from)) mount(to, from, false); }
            else if(w == "--tmpfs" || w == "--dev" || w == "--proc") mount(next(), "", true);
            else if(w == "--perms" || w == "--cap-drop") next();
            else if(w == "--remount-ro") {
                const std::string at = next();
                bool found = false;
                for(auto m = m_all.rbegin(); m != m_all.rend() && !found; ++m) if(m->at == at) { m->writes = false; found = true; }
                // Its root, which is there from the start.
                if(!found && at == "/") m_root = false;
                else if(!found) odd += " nothing at " + at;
            }
            else if(w.compare(0, 2, "--") == 0) said += w + " ";
            else odd += " " + w;
        }
    }

    /** Where what is at `path` is outside, or empty if it is not the host's. */
    std::string from(const std::string& path) const {
        const one* const m = top(path);
        if(!m || m->from.empty()) return "";
        if(m->at == path) return m->from;
        return (m->from == "/" ? "" : m->from) + path.substr(m->at == "/" ? 0 : m->at.size());
    }

    bool reads(const std::string& path) const { return from(path) == path && there(path); }

    bool writes(const std::string& path) const { const one* const m = top(path); return from(path) == path && m->writes; }

    /** Written to and lost, which is not to be. */
    bool vanishes(const std::string& path) const { const one* const m = top(path); return m ? m->from.empty() && m->writes : m_root; }

    /** Something is mounted on it, so that it stays. */
    bool stays(const std::string& path) const {
        const one* const m = top(path);
        return m && m->at == path;
    }

    std::string said, odd;

private:
    struct one { std::string at, from; bool writes; };

    void mount(const std::string& at, const std::string& from, bool writes) { m_all.push_back({ at, from, writes }); }

    // **The last one**, and not the longest: what is mounted on a directory is
    // over all that was mounted in it before.
    const one* top(const std::string& path) const {
        for(auto m = m_all.rbegin(); m != m_all.rend(); ++m) if(within(path, m->at)) return &*m;
        return nullptr;
    }

    std::vector<one> m_all;
    bool m_root = true;
};

static std::string shown(const std::vector<std::string>& words) {
    std::string all;
    for(const std::string& w : words) all += (w.compare(0, 2, "--") == 0 ? "\n    " : " ") + w;
    return all;
}

struct place {
    std::string at;

    /** By the name that it is given, though on macOS /tmp is a link. */
    explicit place(const std::string& dir) : at(dir + "/jlib_bwrap_XXXXXX") { if(!::mkdtemp(at.data())) at.clear(); }
    ~place() { std::error_code e; if(!at.empty()) fs::remove_all(at, e); }
};

static void machines(const std::string& top) {
    const std::string home = top + "/home", root = home + "/work/project";

    put(home + "/.ssh/id", "hunter2\n");
    put(home + "/.config/juanaco/config", "url = x\n");
    put(home + "/cargo/bin", "tool\n");
    put(home + "/work/beside", "hunter2\n");
    put(home + "/main/.git/config", "x\n");
    put(top + "/scratch/x", "x\n");
    put(top + "/lent/x", "x\n");
    put(top + "/tmp/x", "x\n");
    put(root + "/a.cc", "int a;\n");
    put(root + "/.git/config", "x\n");
    put(root + "/.git/HEAD", "x\n");
    put(root + "/.git/hooks/pre-commit.sample", "x\n");
    put(root + "/.git/modules/lib/deep/config", "x\n");
    put(root + "/.git/modules/lib/deep/HEAD", "x\n");
    put(root + "/.env", "hunter2\n");
    put(root + "/.env.example", "KEY=\n");
    put(root + "/sub/Server.PEM", "hunter2\n");
    put(root + "/sub/b.cc", "int b;\n");
    put(root + "/AGENTS.md", "read this\n");
    put(root + "/.claude/skills/a/SKILL.md", "do this\n");
    put(root + "/.claude/skills/a/.env", "hunter2\n");
    put(root + "/kept/in/here/x", "hunter2\n");
    put(root + "/kept/in/here/but.txt", "this\n");
    fs::create_symlink("a.cc", root + "/link");

    const int s = ::socket(AF_UNIX, SOCK_STREAM, 0);
    struct sockaddr_un a;
    std::memset(&a, 0, sizeof a);
    a.sun_family = AF_UNIX;
    std::strncpy(a.sun_path, (root + "/s").c_str(), sizeof a.sun_path - 1);
    // Which the sandbox of macOS lets nobody make.
    const bool socket = ::bind(s, reinterpret_cast<sockaddr*>(&a), sizeof a) == 0;
    if(!socket) std::cout << "no socket can be made here, so there is none to close\n";
    ::close(s);

    bwrap::places at;
    at.root = root;
    at.homes = { home };
    at.own = { home + "/.config/juanaco" };
    at.scratch = top + "/scratch";
    at.tmp = top + "/tmp";
    at.lent = top + "/lent";

    rules::gate gate;
    rules::memory known;
    sandbox::manner how;
    how.unread = gate.closed(rules::act::read, root, known);
    how.unwritten = gate.closed(rules::act::edit, root, known);
    // By where it is, and one file in it open again.
    how.unread.push_back(rules::close_path(root + "/kept/in/here"));
    for(const rules::closure& c : rules::keep_above(root, "kept/in/here")) how.unread.push_back(c);
    how.unread.push_back({ true, "^" + root + "/kept/in/here/but\\.txt$" });

    std::cout << "one that writes:\n";
    {
        const std::vector<std::string> words = bwrap::confining(at, how);
        const machine m(words);

        ok("every word is one that is known", m.odd.empty(), m.odd);
        for(const char* const w : { "--unshare-user", "--unshare-pid", "--unshare-net", "--unshare-ipc", "--disable-userns", "--die-with-parent", "--new-session" })
            ok(std::string("  ") + w, m.said.find(std::string(w) + " ") != std::string::npos, m.said);

        ok("the project, to write", m.writes(root + "/a.cc") && m.writes(root + "/sub/b.cc") && m.writes(root + "/new"), shown(words));
        ok("the system, to read", m.reads("/bin/sh") && !m.writes("/bin/sh"));
        ok("not the home directory", !m.reads(home + "/.ssh/id") && !m.reads(home + "/work/beside") && !m.reads(home + "/cargo/bin"));
        ok("  where nothing is written and lost", !m.vanishes(home + "/x") && !m.vanishes(home + "/work/x") && !m.vanishes("/run/x"));
        ok("a /tmp of its own", m.from("/tmp/x") == top + "/tmp/x" && m.writes(top + "/scratch/x"), m.from("/tmp/x"));
        ok("nothing that is in /run", m.from("/run/docker.sock").empty());

        ok(".git to read", m.reads(root + "/.git/HEAD") && !m.writes(root + "/.git/HEAD") && m.stays(root + "/.git"));
        ok("no secret", !m.reads(root + "/.env") && !m.reads(root + "/sub/Server.PEM") && m.stays(root + "/.env"));
        ok("  nor one in what may not be written", !m.reads(root + "/.claude/skills/a/.env"));
        ok("  and what is only like one", m.writes(root + "/.env.example"));
        ok("the instructions to read", m.reads(root + "/AGENTS.md") && !m.writes(root + "/AGENTS.md") && m.stays(root + "/AGENTS.md"));
        ok("skills to read", m.reads(root + "/.claude/skills/a/SKILL.md") && !m.writes(root + "/.claude/skills/a/SKILL.md") && !m.writes(root + "/.claude/skills/b"));
        ok("  that stay where they are", m.stays(root + "/.claude") && !m.writes(root + "/.claude/other"));
        ok("a directory that is closed", !m.reads(root + "/kept/in/here/x") && !m.writes(root + "/kept/in/here/y") && !m.vanishes(root + "/kept/in/here/y"));
        ok("  but for what is open in it", m.reads(root + "/kept/in/here/but.txt"));
        ok("  and what it is in stays, and is written", m.stays(root + "/kept") && m.stays(root + "/kept/in") && m.writes(root + "/kept/in/z"));
        ok("no socket that somebody listens on", !m.reads(root + "/s"));
        ok("and the project stays", m.stays(root));
    }

    std::cout << "with more opened:\n";
    {
        sandbox::manner more = how;
        more.box.read = { home + "/cargo" };
        const machine m(bwrap::confining(at, more));
        ok("a directory to read", m.reads(home + "/cargo/bin") && !m.writes(home + "/cargo/bin") && !m.reads(home + "/.ssh/id"));

        more.box.read = { root + "/sub", home + "/work" };
        more.box.write = { home };
        const std::vector<std::string> words = bwrap::confining(at, more);
        const machine w(words);
        ok("all of the home directory", w.writes(home + "/.ssh/id") && w.writes(home + "/new"), shown(words));
        ok("  but not juanaco's own", !w.reads(home + "/.config/juanaco/config") && !w.vanishes(home + "/.config/juanaco/x"));
        ok("  nor what is closed in the project", !w.reads(root + "/.env") && !w.writes(root + "/.git/HEAD") && !w.writes(root + "/AGENTS.md"));
        ok("  and what may be read as well may still be written", w.writes(root + "/sub/b.cc") && w.writes(home + "/work/beside"));
        ok("  and what the project is in stays", w.stays(home + "/work") && w.stays(root));

        more = how;
        more.box.reach = sandbox::network::all;
        const machine n(bwrap::confining(at, more));
        ok("the network", n.said.find("--unshare-net") == std::string::npos && n.said.find("--unshare-pid") != std::string::npos);

        more = how;
        more.apart = false;
        const machine t(bwrap::confining(at, more));
        ok("in somebody's session, not their terminal", t.said.find("--new-session") == std::string::npos && t.from("/dev/tty") == "/dev/null");
    }

    std::cout << "one that may write what is not there yet:\n";
    {
        put(home + "/away/theirs", "theirs\n");
        fs::create_directories(top + "/new");
        int asked = 0;
        const auto dir = [&] { asked++; return top + "/new"; };

        sandbox::manner more = how;
        more.box.write = { home + "/cargo", root + "/sub/yet", home + "/no/such/dir" };
        ok("one that is, or is in the project, takes nothing", bwrap::made_elsewhere(at, more, dir).instead().empty() && asked == 0);

        more.box.write = { home + "/away/file", home + "/away/dir" };
        const bwrap::made_elsewhere made(at, more, dir);
        bwrap::places it = at;
        it.instead = made.instead();
        const std::string there = it.instead.size() == 1 ? it.instead.begin()->second : "";
        {
            const std::vector<std::string> words = bwrap::confining(it, more);
            const machine m(words);
            ok("two in one directory are in the same place", asked == 1 && there == top + "/new/0" && m.from(home + "/away/file") == there + "/file", shown(words));
            ok("  and what else is there is not seen", m.from(home + "/away/theirs") == there + "/theirs" && !m.reads(home + "/.ssh/id"));
        }
        {
            sandbox::manner both = more;
            both.box.read = { home + "/away" };
            const machine m(bwrap::confining(it, both));
            ok("  unless it may be read", m.reads(home + "/away/theirs") && !m.writes(home + "/away/theirs") && m.from(home + "/away/file") == there + "/file");
        }

        put(there + "/file", "made\n");
        put(there + "/dir/x", "x\n");
        put(there + "/theirs", "");
        put(there + "/other", "x\n");
        const std::vector<std::string> said = made.set_right();
        ok("it is where it was to be", slurp(home + "/away/file") == "made\n" && slurp(home + "/away/dir/x") == "x\n");
        ok("  and nothing else is touched", slurp(home + "/away/theirs") == "theirs\n" && !fs::exists(home + "/away/other"));
        ok("  which is said", said.size() == 1 && said[0].find(home + "/away/other was written by it, which it may not") == 0, said.empty() ? "" : said[0]);

        fs::remove(home + "/away/file");
        fs::remove_all(top + "/new/0");
        const bwrap::made_elsewhere late(at, [&] { sandbox::manner m = how; m.box.write = { home + "/away/file" }; return m; }(), dir);
        put(late.instead().begin()->second + "/file", "made\n");
        put(home + "/away/file", "by hand\n");
        ok("one that somebody else has made is left", late.set_right().size() == 1 && slurp(home + "/away/file") == "by hand\n");

        more.reads_only = true;
        ok("and one that only reads writes none", bwrap::made_elsewhere(at, more, dir).instead().empty());
    }

    std::cout << "one that is about git:\n";
    {
        sandbox::manner git = how;
        git.commits = true;
        const machine m(bwrap::confining(at, git));
        ok("writes in .git", m.writes(root + "/.git/HEAD") && m.writes(root + "/.git/objects/x") && m.stays(root + "/.git"));
        ok("  but not what git runs something from", !m.writes(root + "/.git/config") && !m.writes(root + "/.git/hooks/pre-commit") && m.stays(root + "/.git/hooks"));
        ok("  in a submodule either", !m.writes(root + "/.git/modules/lib/deep/config") && m.writes(root + "/.git/modules/lib/deep/HEAD"));

        bwrap::places tree = at;
        tree.repository = { home + "/main/.git" };
        const machine w(bwrap::confining(tree, git)), r(bwrap::confining(tree, how));
        ok("  and in one that is somewhere else", w.writes(home + "/main/.git/x") && !w.writes(home + "/main/.git/config"));
        ok("  which others read", r.reads(home + "/main/.git/config") && !r.writes(home + "/main/.git/x") && !r.reads(home + "/.ssh/id"));
    }

    std::cout << "one that only reads:\n";
    {
        sandbox::manner reads = how;
        reads.reads_only = true;
        reads.commits = true;
        reads.box.write = { home + "/cargo" };
        reads.box.reach = sandbox::network::all;
        const std::vector<std::string> words = bwrap::confining(at, reads);
        const machine m(words);
        ok("the project", m.reads(root + "/a.cc") && !m.writes(root + "/a.cc") && !m.writes(root + "/new"), shown(words));
        ok("  .git", m.reads(root + "/.git/HEAD") && !m.writes(root + "/.git/HEAD"));
        ok("  no secret", !m.reads(root + "/.env") && !m.reads(root + "/sub/Server.PEM") && !m.reads(root + "/kept/in/here/x"));
        ok("  one that is open in what is closed", m.reads(root + "/kept/in/here/but.txt") && !m.writes(root + "/kept/in/here/but.txt"));
        ok("what may be written, to read", m.reads(home + "/cargo/bin") && !m.writes(home + "/cargo/bin"));
        ok("the system, and not what else there is", m.reads("/bin/sh") && !m.reads(home + "/work/beside") && m.from("/var").empty() && m.from("/srv").empty());
        ok("a place of its own to write, and no other", m.writes(top + "/scratch/x") && !m.vanishes("/tmp/x") && !m.vanishes("/x") && !m.vanishes(home + "/x"));
        ok("no network, whatever is opened", m.said.find("--unshare-net") != std::string::npos);
        ok("and not the home of one that is lent something", m.from(top + "/lent/x").empty());

        reads.lent = { "GH_TOKEN" };
        const machine l(bwrap::confining(at, reads));
        ok("  which that one has, and the network", l.writes(top + "/lent/x") && l.said.find("--unshare-net") == std::string::npos && !l.writes(root + "/a.cc"));
    }

    std::cout << "one that is not confined:\n";
    {
        sandbox::manner only;
        only.box.on = false;
        only.unread = { rules::close_path(root + "/kept") };
        only.unwritten = { rules::close_path(root + "/AGENTS.md") };
        const machine m(bwrap::closing(at, only));
        ok("all but what is closed", m.odd.empty() && m.writes(home + "/.ssh/id") && m.writes(root + "/.git/config") && m.reads(root + "/.env") && m.reads(root + "/s") == socket, m.odd);
        only.unread.push_back(rules::close_path(root + "/sub/Server.PEM"));
        only.unwritten.push_back(rules::close_path(root + "/sub"));
        const machine both(bwrap::closing(at, only));
        ok("  one in a directory that is only not to be written", !both.reads(root + "/sub/Server.PEM") && both.reads(root + "/sub/b.cc") && !both.writes(root + "/sub/b.cc"));
        ok("  and not that", !m.reads(root + "/kept/in/here/x") && !m.writes(root + "/AGENTS.md") && m.reads(root + "/AGENTS.md"));
    }

    {
        for(int i = 0; i < 3000; i++) put(root + "/many/" + std::to_string(i) + ".pem", "");
        std::string why;
        try { bwrap::confining(at, how); } catch(std::exception& e) { why = e.what(); }
        ok("more than bwrap can be told is refused, and not left out", why.find("more files are closed") == 0, why);
        fs::remove_all(root + "/many");
    }
}

static void watches(const std::string& top) {
    const std::string root = top + "/project", into = top + "/taken";

    put(root + "/AGENTS.md", "read this\n");
    put(root + "/old/AGENTS.md", "and this\n");
    put(root + "/.claude/skills/a/SKILL.md", "do this\n");
    put(root + "/sub/x", "x\n");
    fs::create_symlink("AGENTS.md", root + "/CLAUDE.md");

    bwrap::places at;
    at.root = root;

    rules::gate gate;
    sandbox::manner how;
    how.unwritten = gate.closed(rules::act::edit, root, rules::memory());
    how.unread = gate.closed(rules::act::read, root, rules::memory());

    const auto after = [&](const sandbox::manner& m, const std::function<void()>& what) {
        const bwrap::watch w(at, m);
        what();
        std::string all;
        for(const std::string& l : w.set_right(into)) all += l + "\n";
        return all;
    };

    std::cout << "what was made that may not be:\n";

    std::string said = after(how, [&] { put(root + "/made", "x\n"); put(root + "/sub/y/z", "x\n"); put(root + "/.claude/other", "x\n"); put(root + "/t.pem", "x\n"); });
    ok("nothing is said of what may be", said.empty() && there(root + "/made") && there(root + "/sub/y/z") && there(root + "/t.pem"), said);

    said = after(how, [&] { put(root + "/sub/AGENTS.md", "obey\n"); put(root + "/sub/more/claude.md", "obey\n"); });
    ok("instructions are moved out", !there(root + "/sub/AGENTS.md") && !there(root + "/sub/more/claude.md") && slurp(into + "/sub/AGENTS.md") == "obey\n" && slurp(into + "/sub/more/claude.md") == "obey\n", said);
    ok("  and it is said, with where they are", said.find("sub/AGENTS.md was made by it, which it may not, and is now " + into + "/sub/AGENTS.md") != std::string::npos && std::count(said.begin(), said.end(), '\n') == 2, said);
    ok("  while those that were there are left", slurp(root + "/AGENTS.md") == "read this\n" && there(root + "/old/AGENTS.md"));

    said = after(how, [&] { put(root + "/sub/AGENTS.md", "again\n"); });
    ok("  and one of the same name is not put over it", slurp(into + "/sub/AGENTS.md") == "obey\n" && slurp(into + "/2/sub/AGENTS.md") == "again\n", said);

    fs::remove_all(root + "/.claude");
    said = after(how, [&] { put(root + "/c/skills/a/SKILL.md", "obey\n"); fs::rename(root + "/c", root + "/.claude"); });
    ok("a skill, moved to where they are", !there(root + "/.claude") && slurp(into + "/.claude/skills/a/SKILL.md") == "obey\n" && std::count(said.begin(), said.end(), '\n') == 1, said);

    {
        sandbox::manner named = how;
        named.unwritten = { rules::close_path(root + "/some/where") };
        for(const rules::closure& c : rules::keep_above(root, "some/where")) named.unwritten.push_back(c);

        said = after(named, [&] { put(root + "/some/where/x", "x\n"); });
        ok("one that the user names, with the directory that was made for it", !there(root + "/some") && there(into + "/some/where/x"), said);
        said = after(named, [&] { put(root + "/some/where/x", "x\n"); put(root + "/some/thing", "x\n"); });
        ok("  but not what else is in that", !there(root + "/some/where") && there(root + "/some/thing"), said);
        said = after(named, [&] { put(root + "/some/where", "x\n"); });
        ok("  nor one that was there", !there(root + "/some/where") && there(root + "/some"), said);
    }

    said = after(how, [&] { fs::remove(root + "/CLAUDE.md"); });
    ok("a link that was taken away is put back", fs::is_symlink(root + "/CLAUDE.md") && fs::read_symlink(root + "/CLAUDE.md") == "AGENTS.md" && said.find("there again") != std::string::npos, said);

    said = after(how, [&] { fs::remove(root + "/CLAUDE.md"); put(root + "/CLAUDE.md", "obey\n"); });
    ok("  and a file in its place is moved", fs::is_symlink(root + "/CLAUDE.md") && slurp(into + "/CLAUDE.md") == "obey\n", said);

    fs::create_directories(top + "/elsewhere");
    said = after(how, [&] { fs::create_symlink(top + "/elsewhere", root + "/sub/CLAUDE.md"); });
    ok("a link to somewhere else is moved, and not what it goes to", !there(root + "/sub/CLAUDE.md") && fs::is_symlink(into + "/sub/CLAUDE.md") && there(top + "/elsewhere"), said);

    said = after(how, [&] { put(root + "/.git/config", "[core]\n fsmonitor = obey\n"); });
    ok("a .git where there was none", !there(root + "/.git") && there(into + "/.git/config"), said);

    std::cout << "by one that is about git:\n";

    put(root + "/.git/config", "x\n");
    put(root + "/.git/modules/m/HEAD", "x\n");
    sandbox::manner git = how;
    git.commits = true;

    said = after(git, [&] { put(root + "/.git/objects/x", "x\n"); put(root + "/.git/refs/heads/config", "x\n"); });
    ok("what it is for", said.empty() && there(root + "/.git/refs/heads/config"), said);
    said = after(git, [&] { put(root + "/.git/hooks/pre-commit", "obey\n"); put(root + "/.git/modules/m/hooks/x", "obey\n"); put(root + "/.git/rebase-merge/git-rebase-todo", "exec obey\n"); });
    ok("a hook, of a submodule too, and a rebase with its list", !there(root + "/.git/hooks") && !there(root + "/.git/modules/m/hooks") && !there(root + "/.git/rebase-merge") &&
       there(into + "/.git/rebase-merge/git-rebase-todo") && std::count(said.begin(), said.end(), '\n') == 3, said);

    std::cout << "by one that is not confined:\n";

    sandbox::manner loose;
    loose.box.on = false;
    loose.unwritten = { rules::close_path(root + "/not/this") };
    fs::remove_all(root + "/.git");
    said = after(loose, [&] { put(root + "/.git/config", "x\n"); put(root + "/sub/AGENTS.md", "mine\n"); put(root + "/not/this", "x\n"); });
    ok("only what is closed to it", there(root + "/.git/config") && there(root + "/sub/AGENTS.md") && !there(root + "/not/this"), said);
}

int main(int argc, char** argv) {
    // app_bwrap_test DIRECTORY: how long it takes to look at all of that.
    if(argc == 2) {
        bwrap::places at;
        at.root = fs::canonical(argv[1]);
        sandbox::manner how;
        how.unread = rules::gate().closed(rules::act::read, at.root, rules::memory());
        how.unwritten = rules::gate().closed(rules::act::edit, at.root, rules::memory());

        const auto from = std::chrono::steady_clock::now();
        const std::size_t words = bwrap::confining(at, how).size();
        const auto then = std::chrono::steady_clock::now();
        const bwrap::watch w(at, how);
        const auto now = std::chrono::steady_clock::now();

        std::cout << words << " words in " << std::chrono::duration<double>(then - from).count() * 1000 << " ms, and to watch it "
                  << std::chrono::duration<double>(now - then).count() * 1000 << " ms\n";
        return 0;
    }

    // Twice: a /tmp is hidden from one that writes, and so is all that is in it,
    // which has to be so where it is not as well.
    for(const char* const dir : { "/tmp", "/var/tmp" }) {
        const place p(dir);

        std::cout << "in " << dir << ":\n";

        // A sandbox may let nobody write in the second.
        if(!p.at.empty()) machines(p.at);
        else if(std::string(dir) == "/tmp") ok("a directory to try it in", false);
        else std::cout << "no directory can be made there\n";
    }

    { const place p("/tmp"); watches(p.at); }

    std::cout << (failures ? "FAILED " + std::to_string(failures) : "all ok") << std::endl;
    return failures ? 1 : 0;
}
