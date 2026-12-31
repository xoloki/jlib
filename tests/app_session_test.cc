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
 * The store juanaco's sessions are kept in (#503): what goes in comes back,
 * where it is put, who can read it, and what happens to a file that is not
 * what it should be. What juanaco does with it is app_juanaco_test's.
 */

#include <jlib/apps/harness/session.hh>

#include <cstdlib>
#include <fstream>
#include <iostream>
#include <sstream>
#include <string>
#include <vector>

#include <sys/stat.h>
#include <unistd.h>

namespace ai = jlib::ai;
namespace session = jlib::apps::session;

static int failures = 0;

static void ok(const std::string& what, bool good, const std::string& detail = "") {
    std::cout << (good ? "  ok   " : "  FAIL ") << what;

    if(!good && !detail.empty()) std::cout << ": " << detail;

    std::cout << "\n";

    if(!good) failures++;
}

/** A directory that removes itself. */
struct scratch {
    std::string path;

    scratch() {
        char t[] = "/tmp/jlib_session_XXXXXX";

        path = ::mkdtemp(t) ? t : "";
    }

    ~scratch() {
        if(!path.empty() && system(("rm -rf '" + path + "'").c_str())) {}
    }
};

static std::string slurp(const std::string& path) {
    std::ifstream in(path, std::ios::binary);
    std::ostringstream all;

    all << in.rdbuf();

    return all.str();
}

static void spill(const std::string& path, const std::string& text) {
    std::ofstream(path, std::ios::binary) << text;
}

static std::string swapped(std::string text, const std::string& from,
                           const std::string& to)
{
    const std::size_t at = text.find(from);

    return at == std::string::npos ? "" : text.replace(at, from.size(), to);
}

static int mode_of(const std::string& path) {
    struct stat st;

    return ::stat(path.c_str(), &st) == 0 ? int(st.st_mode & 0777) : -1;
}

/** What load() says when it refuses, or empty when it does not. */
static std::string refusal(const session::store& st, const std::string& id) {
    try { st.load(id); }
    catch(session::exception& e) { return e.what(); }

    return "";
}

static session::saved one(const std::string& prompt) {
    session::saved s;

    s.url = "https://example.com/v1";
    s.model = "coder";
    s.format = "whole";
    s.loop = true;
    s.rounds = 5;
    s.attempts = 2;
    s.names = { "a.cc", "dir/with space.cc" };
    s.secrets = { ".env", "keys/a b.pem" };
    s.waiting = { "leave the tests alone", "and\ntwo \"lines\"" };

    ai::message asked, called, result, said;

    asked.role = "user";
    asked.content = prompt;

    called.role = "assistant";
    called.tool_calls.push_back({ "toolu_1", "read_file", R"({"path":"a.cc"})" });

    result.role = "tool";
    result.content = "[an earlier result]";
    result.tool_call_id = "toolu_1";

    said.role = "assistant";
    said.content = "Quotes \" and \\ and\ttabs,\nlines, and caf\xc3\xa9.";

    s.conversation.push_back({ asked, called, result, said });

    return s;
}

static void ids() {
    std::cout << "what an id looks like:\n";

    ok("a time is one", session::is_id("20261223-141502"));
    ok("  and with a number after it", session::is_id("20261223-141502-2"));

    for(const char* no : { "", "hello.cc", "20261223", "20261223-14150", "20261223-141502-",
                           "20261223-141502.json", "20261223-141502-2/../x",
                           "2026122x-141502", "20261223_141502" })
        ok(std::string("  '") + no + "' is not", !session::is_id(no));
}

static void a_round_trip(const scratch& t) {
    std::cout << "\nwhat goes in comes back:\n";

    const session::store st(t.path + "/data", t.path + "/project");

    session::saved s = one("first line\nsecond line");

    ok("nothing saved is an empty list, not an error", st.list().empty());

    ok("  a first save is given an id", st.save(s).empty() && session::is_id(s.id), s.id);

    const session::saved b = st.load(s.id);

    ok("the settings come back",
       b.id == s.id && b.at == s.at && b.url == s.url && b.model == s.model &&
           b.format == s.format && b.loop && b.rounds == 5 && b.attempts == 2);

    ok("  and the files", b.names == s.names);
    ok("  and which secrets were read (#519)", b.secrets == s.secrets);
    ok("  and that its last prompt had ended", !b.unfinished);
    ok("  and what the model had not been told (#679)", b.waiting == s.waiting);

    {
        // One saved before there were any.
        const std::string at = t.path + "/before.json";

        std::string file;

        ok("a file with none in it", std::system(("f=$(find '" + t.path + "/data' -name " + s.id + ".json) && "
           "tr -d '\\n' < \"$f\" | sed -E 's/\"secrets\": *\\[[^]]*\\], *//' > '" + at + "' && "
           "! grep -q secrets '" + at + "' && cp \"$f\" \"$f.kept\" && cp '" + at + "' \"$f\"").c_str()) == 0);

        const session::saved old = st.load(s.id);

        ok("  is read as having read none", old.secrets.empty() && old.names == s.names);

        // `rounds` was in every session, and nobody had chosen it (#552).
        ok("a limit of rounds from before there was none", std::system(("f=$(find '" + t.path + "/data' -name " +
           s.id + ".json) && sed -E 's/\"limit\": *5/\"rounds\": 8/' '" + at + "' > \"$f\" && grep -q '\"rounds\": 8' \"$f\"").c_str()) == 0);

        ok("  is not brought back", st.load(s.id).rounds == 0 && b.rounds == 5);

        ok("  and put back", std::system(("f=$(find '" + t.path + "/data' -name " + s.id + ".json) && "
           "mv \"$f.kept\" \"$f\" && rm '" + at + "'").c_str()) == 0);
    }

    bool same = b.conversation.size() == 1 && b.conversation[0].size() == 4;

    for(std::size_t i = 0; same && i < 4; i++) {
        const ai::message& x = s.conversation[0][i];
        const ai::message& y = b.conversation[0][i];

        same = x.role == y.role && x.content == y.content &&
               x.tool_call_id == y.tool_call_id;
    }

    ok("  and every turn, to the byte", same);

    ok("  and the call, with the id its result names",
       same && b.conversation[0][1].tool_calls.size() == 1 &&
           b.conversation[0][1].tool_calls[0].id == "toolu_1" &&
           b.conversation[0][1].tool_calls[0].arguments == R"({"path":"a.cc"})");

    ok("only the owner can read it",
       mode_of(st.directory() + "/" + s.id + ".json") == 0600 &&
           mode_of(st.directory()) == 0700 && mode_of(t.path + "/data") == 0700);

    // Saved again, it is the same file, later.
    const std::string id = s.id;
    const std::int64_t at = s.at;

    s.conversation.push_back(s.conversation[0]);

    ok("saved again it keeps its id, and is later",
       st.save(s).empty() && s.id == id && s.at > at && st.list().size() == 1);

    // The clock set back, which must not make a save look older than the one
    // before it.
    const std::string file = st.directory() + "/" + s.id + ".json";
    const std::int64_t ahead = s.at + 3600ll * 1000000;

    spill(file, swapped(slurp(file), std::to_string(s.at), std::to_string(ahead)));

    s.at = ahead;

    ok("  even if the clock has gone back since", st.save(s).empty() && s.at > ahead);

    s.at = at;

    std::remove(file.c_str());

    st.save(s);

    session::saved other = one("another");

    st.save(other);

    ok("a second session has an id of its own, whatever the second it began in",
       other.id != s.id && st.list().size() == 2);

    st.save(s);

    const std::vector<session::listed> l = st.list();

    ok("the list is newest saved first, not newest begun",
       l.size() == 2 && l[0].id == s.id && l[1].id == other.id);

    ok("  with how many prompts, and the first line of the first",
       l.size() == 2 && l[0].prompts == 2 && l[0].first == "first line",
       l.empty() ? "" : l[0].first);
}

static void two_writers(const scratch& t) {
    std::cout << "\ntwo juanacos on one session:\n";

    const session::store st(t.path + "/two", t.path + "/project");

    session::saved mine = one("shared");

    st.save(mine);

    session::saved theirs = st.load(mine.id);

    theirs.conversation.push_back(theirs.conversation[0]);
    st.save(theirs);

    const std::string was = mine.id;

    mine.model = "mine";

    const std::string left = st.save(mine);

    ok("the second to save goes to a new id, and says which it left",
       left == was && mine.id != was, left + " " + mine.id);

    ok("  and the first one's is untouched",
       st.load(was).conversation.size() == 2 && st.load(mine.id).model == "mine");

    ok("  and it goes on under the new one", st.save(mine).empty());
}

static void projects(const scratch& t) {
    std::cout << "\none project's sessions are not another's:\n";

    ::mkdir((t.path + "/x").c_str(), 0700);
    ::mkdir((t.path + "/x/project").c_str(), 0700);

    const session::store a(t.path + "/data", t.path + "/project");
    const session::store b(t.path + "/data", t.path + "/x/project");

    ok("two with the same name are kept apart",
       a.directory() != b.directory() && b.list().empty());

    if(::symlink((t.path + "/project").c_str(), (t.path + "/link").c_str()) != 0)
        ok("  the symlink could be made", false);

    ok("  and one reached through a symlink is the same one",
       session::store(t.path + "/data", t.path + "/link").directory() == a.directory());

    // As a hash that collided would leave it.
    session::saved s = one("elsewhere");

    b.save(s);

    if(::mkdir(a.directory().c_str(), 0700)) {}

    spill(a.directory() + "/" + s.id + ".json",
          slurp(b.directory() + "/" + s.id + ".json"));

    ok("  and a file for another root is refused, naming it",
       refusal(a, s.id).find("it is for ") != std::string::npos, refusal(a, s.id));

    std::remove((a.directory() + "/" + s.id + ".json").c_str());

    std::string why;

    try { session::store(t.path + "/data", t.path + "/nowhere"); }
    catch(session::exception& e) { why = e.what(); }

    ok("  and a root that does not exist is said",
       why.find("no such directory") != std::string::npos, why);
}

static void bad_files(const scratch& t) {
    std::cout << "\na file that is not what it should be:\n";

    const session::store st(t.path + "/bad", t.path + "/project");

    session::saved s = one("good");

    st.save(s);

    const std::string file = st.directory() + "/" + s.id + ".json";
    const std::string good = slurp(file);

    ok("an id that is not one never becomes a path",
       refusal(st, "../../etc/passwd").find("is not a session id") != std::string::npos);

    ok("  and one that is not there is said",
       refusal(st, "20000101-000000").find("no session 20000101-000000") != std::string::npos);

    const std::string later = swapped(good, "\"version\":1", "\"version\":2");
    const std::string later_spaced = swapped(good, "\"version\": 1", "\"version\": 2");

    spill(file, later.empty() ? later_spaced : later);

    ok("another version is refused by number",
       refusal(st, s.id).find("version 2") != std::string::npos, refusal(st, s.id));

    spill(file, good.substr(0, good.size() / 2));

    ok("half a file is damaged, and the message names it",
       refusal(st, s.id).find(file + ": damaged") != std::string::npos, refusal(st, s.id));

    // Still ours by name, but not something to write over.
    const std::string was = s.id;

    ok("  and saving does not write over it",
       st.save(s) == was && slurp(file) == good.substr(0, good.size() / 2));

    const std::vector<session::listed> l = st.list();

    ok("  and a list says so, after the ones it can read",
       l.size() == 2 && l[0].id == s.id && l[0].error.empty() &&
           l[1].id == was && l[1].error.find("damaged") != std::string::npos);

    spill(st.directory() + "/notes.json", "{}");

    ok("  and passes over a file that is not a session", st.list().size() == 2);

    // A crash mid-write leaves one of these.
    spill(st.directory() + "/" + s.id + ".json.tmp", "half");

    ok("  and one left half written does not stop the next save",
       st.save(s).empty() && refusal(st, s.id).empty());
}

static void where() {
    std::cout << "\nwhere they are kept:\n";

    ::setenv("HOME", "/h", 1);
    ::setenv("XDG_DATA_HOME", "/d", 1);

    ok("under XDG_DATA_HOME", session::data_home() == "/d/juanaco");

    ::setenv("XDG_DATA_HOME", "relative", 1);

    ok("  a relative one is ignored", session::data_home() == "/h/.local/share/juanaco");

    ::unsetenv("XDG_DATA_HOME");

    ok("  as an unset one is", session::data_home() == "/h/.local/share/juanaco");

    ::unsetenv("HOME");

    ok("  and with no HOME there is nowhere", session::data_home().empty());
}

int main() {
    const scratch t;

    ::mkdir((t.path + "/project").c_str(), 0700);

    ids();
    a_round_trip(t);
    two_writers(t);
    projects(t);
    bad_files(t);
    where();

    std::cout << "\n" << (failures ? "FAILED" : "PASSED") << ": "
              << failures << " failure(s)\n";

    return failures ? 1 : 0;
}
