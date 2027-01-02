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

#include <jlib/apps/harness/commands.hh>

#include <jlib/apps/harness/input.hh>
#include <jlib/apps/harness/settings.hh>
#include <jlib/apps/harness/skill.hh>
#include <jlib/apps/harness/worker.hh>

#include <algorithm>
#include <cstdlib>
#include <ctime>

#include <sys/stat.h>

namespace jlib {
namespace apps {
namespace juanaco {

namespace {

/**
 * A name as its path under the root, so that `./a.cc` and `a.cc` are one
 * file (#494) -- or empty, with `why` said, when it is not a file under it.
 *
 * **jcode's own rule, not a second one.** `under()` is what the read tool
 * asks, and the rule apply() enforces for a write -- there with the parent
 * resolved, because a file being written need not exist yet -- so a file
 * `/add` takes is one an edit can land in, and `..`, an absolute path and a
 * symlink pointing out are all refused by the same resolution.
 */
std::string offerable(const std::string& root, const std::string& name,
                      std::string& why)
{
    const std::string at = jcode::under(root, name);

    struct stat st;

    if(at.empty()) {
        const std::string full = !name.empty() && name[0] == '/'
                                     ? name : root + "/" + name;

        why = ::stat(full.c_str(), &st) != 0 ? "there is no such file"
                                             : "it is not under " + root;

        return "";
    }

    if(::stat(at.c_str(), &st) != 0 || !S_ISREG(st.st_mode)) {
        why = "it is not a file";

        return "";
    }

    return at.substr(jcode::under(root, ".").size() + 1);
}

const char* HELP[] = {
    "/help            this",
    "/quit            leave",
    "/mode            edit format, build, rounds, attempts",
    "/mode whole      send whole files, or with /mode hunks search/replace hunks",
    "/mode build on   run the build between attempts",
    "/model           what the server offers, or /model NAME to choose",
    "/colors          what each thing is drawn in, and /colors warm light or heading 208 to try another",
    "/stats           tokens, context against the model's ceiling, rounds, attempts",
    "/files           what the last request put in front of the model, and why",
    "/add NAME...     offer these files too, from the next request",
    "/drop NAME...    stop offering these",
    "/rules           what the model may read, edit and run, and what was agreed to",
    "/undo [N]        put back what the last prompt changed, or the last N; /redo takes that back",
    "/monitors        what is watched while this runs, and /monitors stop NAME or start NAME",
    "/skills          instructions for one kind of task: /NAME loads one, with what is typed after it",
    "/compact         have the model put the conversation together in a note, and go on from that",
    "/new             start a fresh conversation: earlier prompts are not sent",
    "/sessions        this project's saved sessions, for --resume ID",
    "",
    "A prompt that starts with a slash is written //like-this.",
    "Enter sends; Shift-Enter, or Ctrl-J, adds a line without sending; Ctrl-U clears it.",
    "Ctrl-W deletes a word, Ctrl-K to the end of the line, and Ctrl-Y puts it back.",
    "Ctrl-A and Ctrl-E go to the ends of the line, Ctrl or Option (Alt) and an arrow by a word.",
    "Up and Down bring back what was sent, to send again or change first.",
    "Tab finishes a command, a model's name or a file's, and then lists what it can be.",
    "Shift-Tab goes from asking, to edits unasked, to auto: commands and builds too, in the sandbox.",
    "With no sandbox and no questions at all it has to be started: --bypass.",
    "Ctrl-B and Ctrl-F, Page Up and Page Down, or the wheel read back; End returns.",
    "To select text, hold fn while dragging (or Shift, or Option: it is the terminal's).",
    "Each prompt carries the ones before it; Escape stops a reply and keeps them.",
    "Anything else is sent to the model; while it works, with its next round, and Up takes it back.",
    "At a question: y is yes, a is yes for this one until /new or you leave, n is no,",
    "and Escape is no to it and the rest.",
    0
};

}

chooser choices(const options& o, const state& s) {
    return [&o, &s](const std::vector<std::string>& before, const std::string& word) {
        std::vector<std::string> out;

        if(before.empty()) {
            // What /help says there is, each once.
            for(const char** p = HELP; *p && **p; p++) {
                const std::string l = *p;

                out.push_back(l.substr(0, l.find_first_of(" ,")));
            }

            out.push_back("/redo");

            if(o.skills)
                for(const skill::skill& k : skill::find(o.root, skill_dirs(o)))
                    if(k.wrong.empty()) out.push_back("/" + k.name);

            return out;
        }

        const std::string& c = before[0];

        if(c == "/model" && before.size() == 1)
            for(const oa::listing& l : s.offered) out.push_back(l.id);

        else if(c == "/mode") {
            if(before.size() == 1) out = { "whole", "hunks", "build", "rounds", "attempts" };
            else if(before.size() == 2 && before[1] == "build") out = { "on", "off" };
            else if(before.size() == 2 && before[1] == "rounds") out = { "none" };
        }

        else if(c == "/colors") {
            if(before.size() == 1) {
                out = colours::sets();

                for(const std::string& p : colours::parts()) out.push_back(p);

                out.insert(out.end(), { "dark", "light" });
            }
            else if(before.size() == 2) {
                const std::vector<std::string> all = colours::parts();

                if(std::find(all.begin(), all.end(), before[1]) == all.end()) out = { "dark", "light" };
                else out = { "preset", "default", "red", "green", "yellow", "blue", "magenta", "cyan", "white", "black", "grey", "orange",
                             "bright-red", "bright-green", "bright-yellow", "bright-blue", "bright-magenta", "bright-cyan", "bright-white", "bright-black" };
            }
        }

        else if(c == "/monitors") {
            if(before.size() == 1) out = { "start", "stop" };
            else if(before.size() == 2) for(const monitor::spec& m : o.monitors) out.push_back(m.name);
        }

        else if(c == "/drop") out = s.names;

        else if(c == "/add") {
            struct stat st;

            // One directory at a time, as a shell does. A name with a space in
            // it is not to be typed here in any case.
            for(const std::string& f : jcode::files_of(o.root)) {
                if(f.compare(0, word.size(), word) != 0 || f.find_first_of(" \t\n") != std::string::npos) continue;

                const std::size_t slash = f.find('/', word.size());

                if(slash != std::string::npos) {
                    if(out.empty() || out.back() != f.substr(0, slash + 1)) out.push_back(f.substr(0, slash + 1));
                }
                else if(::stat((o.root + "/" + f).c_str(), &st) == 0 && S_ISREG(st.st_mode)) out.push_back(f);
            }
        }

        return out;
    };
}

bool is_command(const std::string& line) {
    // `//` is how a prompt says its first character is a slash. Borrowed from
    // IRC because it is the convention people already know, and a coding
    // harness will meet a leading slash the first time someone pastes an
    // absolute path.
    //
    // Which is not to need it: a command is a word on one line, and
    // `/usr/bin/make: ...` is what a compiler said.
    return !line.empty() && line[0] == '/' && line.find('\n') == std::string::npos &&
           line.substr(1, line.find(' ') - 1).find('/') == std::string::npos;
}

std::string together(const std::vector<std::string>& lines) {
    std::string all;

    for(const std::string& l : lines)
        all += (all.empty() ? "" : "\n\n") + (l.compare(0, 2, "//") == 0 ? l.substr(1) : l);

    return all;
}

bool same_file(const std::string& root, const std::string& offered,
               const std::string& typed)
{
    if(offered == typed) return true;

    std::string why;

    const std::string a = offerable(root, offered, why);

    return !a.empty() && a == offerable(root, typed, why);
}

std::string clock_of(std::int64_t microseconds) {
    const std::time_t at = std::time_t(microseconds / 1000000);

    struct tm when;

    ::localtime_r(&at, &when);

    char text[32];

    std::strftime(text, sizeof(text), "%Y-%m-%d %H:%M", &when);

    return text;
}

std::string describe(const session::listed& l) {
    if(!l.error.empty()) return l.id + "  cannot be read: " + l.error;

    std::string first;

    for(const char c : l.first) first += (unsigned char)c < ' ' || c == 0x7f ? ' ' : c;

    const std::string cut = head(first, 60);

    return l.id + "  saved " + clock_of(l.at) + ", " + std::to_string(l.prompts) +
           " prompt(s)" + (l.unfinished ? ", the last cut off" : "") + ": " + cut + (cut == first ? "" : "...");
}

std::string without_userinfo(const std::string& url) {
    const std::size_t from = url.find("://");

    if(from == std::string::npos) return url;

    const std::size_t host = from + 3;
    const std::size_t at = url.substr(0, url.find_first_of("/?#", host)).rfind('@');

    return at == std::string::npos || at < host
               ? url : url.substr(0, host) + url.substr(at + 1);
}

void keep(const session::store* store, const options& o, state& s, transcript& t) {
    // A prompt on its way is one once something has come of it, or with others
    // before it: a first one that never got through is no session.
    const bool answered = std::any_of(s.on_its_way.begin(), s.on_its_way.end(), [](const ai::message& m) { return m.role == "assistant"; });
    const bool on = !s.on_its_way.empty() && (answered || !s.conversation.empty());

    if(!store || (s.conversation.empty() && !on)) return;

    session::saved now;

    now.id = s.session.id;
    now.at = s.session.at;
    now.url = without_userinfo(o.url);
    now.model = s.model;
    now.format = s.mode_name();
    now.loop = s.build;
    now.rounds = s.rounds;
    now.attempts = s.attempts;
    now.names = s.names;
    now.secrets = s.memory.secrets;
    now.waiting = s.queued->all();
    now.conversation = s.conversation;

    if(on) now.conversation.push_back(s.on_its_way);

    now.unfinished = on;

    // The conversation only grows until /new, which starts another session,
    // so its length is whether it has changed.
    const session::saved& was = s.session;

    if(!s.amended && !on && !was.unfinished && !was.id.empty() && now.conversation.size() == was.conversation.size() &&
       now.url == was.url && now.model == was.model && now.format == was.format &&
       now.loop == was.loop && now.rounds == was.rounds &&
       now.attempts == was.attempts && now.names == was.names &&
       now.secrets == was.secrets && now.waiting == was.waiting)
        return;

    try {
        const std::string left = store->save(now);

        if(!left.empty())
            t.add(kind::note, "session " + left + " has been saved by another "
                              "juanaco since, or damaged; this one goes on as " +
                              now.id);

        s.session = now;
        s.unsaved = false;
        s.amended = false;
    }
    catch(std::exception& e) {
        if(!s.unsaved)
            t.add(kind::note, std::string("this session is not being saved: ") + e.what());

        s.unsaved = true;
    }
}

void replay(const std::vector<std::vector<ai::message> >& conversation, transcript& t) {
    for(const std::vector<ai::message>& prompt : conversation) {
        bool first = true;

        for(const ai::message& m : prompt) {
            // After the first, a user's turn is a failed build, sent back.
            std::vector<std::string> events;
            std::string typed;

            if(m.role == "user" && first && jcode::is_noted(m.content))
                t.add(kind::note, "the conversation before this, put together in a note:");
            else if(m.role == "user" && first && monitor::made(m.content, events))
                for(const std::string& l : events) t.add(kind::note, l);
            else if(m.role == "user" && first && skill::made(m.content, typed)) t.add(kind::you, typed);
            else if(m.role == "user" && first) t.add(kind::you, m.content);
            else if(m.role == "user" && jcode::is_meanwhile(m.content, typed)) t.add(kind::you, typed);
            else if(m.role == "user")
                for(const std::string& l : first_lines(m.content, 12))
                    t.add(kind::build, l);
            else if(m.role == "assistant" && !m.content.empty())
                t.add(kind::model, m.content);

            if(m.role == "user") first = false;

            for(const ai::tool_call& c : m.tool_calls)
                t.add(kind::tool, c.name + " " + c.arguments);
        }
    }
}

namespace {

/** What a file is called, for a line on the screen. */
std::string shown(const std::string& name) {
    std::string out = name;

    for(char& c : out) if(static_cast<unsigned char>(c) < ' ' || c == 0x7f) c = '?';

    return out;
}

/** `names`, a few of them. */
std::string some_of(const std::vector<std::string>& names, std::size_t most) {
    std::string out;

    for(std::size_t i = 0; i < names.size() && i < most; i++) out += (i ? ", " : "") + shown(names[i]);

    return out + (names.size() > most ? " and " + std::to_string(names.size() - most) + " more" : "");
}

void say_kept(transcript& t, const undo::plan& p) {
    if(!p.kept.empty())
        t.add(kind::note, "left alone, being changed since by somebody else: " + some_of(p.kept, 8));

    if(p.git_kept)
        t.add(kind::note, "and all that git has, for the same reason: a commit, or something staged");
}

}

void go_back(state& s, transcript& t, int n) {
    undo::plan p;

    try { p = n < 0 ? s.undo->again() : s.undo->back(unsigned(n)); }
    catch(std::exception& e) { t.add(kind::note, e.what()); return; }

    std::vector<std::string> names;

    for(const undo::change& c : p.files) if(c.name.back() != '/') names.push_back(c.name);

    t.add(kind::edit, std::string(n < 0 ? "done again" : "undone") + ": " + undo::spell(p));

    say_kept(t, p);

    for(const std::string& f : p.failed) t.add(kind::note, "not put back: " + shown(f));

    // **Or it goes on as if what it wrote were there.** With what it said of it,
    // which is what it goes by.
    if(!s.conversation.empty() && !s.conversation.back().empty()) {
        ai::message& last = s.conversation.back().back();

        if(last.role == "assistant") {
            last.content += n < 0
                ? "\n\n[The user has since brought back what they had undone: " + some_of(names, 20) + ".]"
                : "\n\n[The user has since undone what was changed for " +
                  (n == 1 ? std::string("this request") : "the last " + std::to_string(p.prompts) + " requests that changed something") +
                  ", so it is not there any more: " + some_of(names, 20) + (p.git ? ", and what git had" : "") + ".]";

            s.amended = true;
        }
    }
}

bool command(const std::string& line, state& s, transcript& t,
             const options& o, const session::store* store)
{
    const std::vector<std::string> w = words(line.substr(1));

    if(w.empty()) { t.add(kind::note, "a slash on its own does nothing"); return true; }

    const std::string& c = w[0];

    if(c == "quit" || c == "q") return false;

    if(c == "help" || c == "h") {
        for(const char** p = HELP; *p; p++) t.add(kind::note, *p);

        return true;
    }

    if(c == "mode") {
        if(w.size() == 1) {
            t.add(kind::note, "edits " + s.mode_name() +
                              ", build " + (s.build ? "on" : "off") +
                              (s.rounds ? ", rounds " + std::to_string(s.rounds)
                                        : std::string(", no limit on rounds")) +
                              ", attempts " + std::to_string(s.attempts) +
                              (o.stream ? ", streaming" : ", whole replies"));

            return true;
        }

        if(w[1] == "whole") { s.edits = jcode::format::whole; t.add(kind::note, "edits whole"); return true; }
        if(w[1] == "hunks") { s.edits = jcode::format::hunks; t.add(kind::note, "edits hunks"); return true; }

        if(w[1] == "build" && w.size() > 2) {
            s.build = w[2] == "on";

            t.add(kind::note, std::string("build ") + (s.build ? "on" : "off"));

            // The build tool exists only when a command was named, so this
            // switch has nothing to switch.  Said here rather than silently
            // doing nothing a request later.
            if(s.build && o.build.empty())
                t.add(kind::note, "but no --build was given, so there is "
                                  "nothing to run");

            return true;
        }

        // By the same rule as the config and the flags (#511): this was
        // atoi's, and `/mode rounds lots` meant none.
        if((w[1] == "rounds" || w[1] == "attempts") && w.size() > 2) {
            options unused;

            const std::string why = apply({ w[1], w[2], "/mode" }, unused, s);

            t.add(kind::note, why.empty() ? w[1] + " " + w[2] : why);

            return true;
        }

        t.add(kind::note, "no such mode: " + w[1]);

        return true;
    }

    if(c == "colors") {
        std::string setting, value;

        if(w.size() > 1) {
            const std::vector<std::string> all = colours::parts();
            const bool one = std::find(all.begin(), all.end(), w[1]) != all.end();

            for(std::size_t i = one ? 2 : 1; i < w.size(); i++) value += (value.empty() ? "" : " ") + w[i];

            setting = one ? "color-" + w[1] : "colors";

            options unused;

            // By the same rule as the config, which is where it stays.
            const std::string why = apply({ setting, value, "/colors" }, unused, s);

            if(!why.empty()) { t.add(kind::note, why); return true; }
        }

        t.add(kind::note, "colors = " + colours::spell(s.colours) + (o.color ? "" : ", and there are none now, by NO_COLOR or `color = off`"));

        static const char* const ABOUT[colours::PARTS] = {
            "what you have typed", "a heading in a reply", "code in a reply", "a tool call", "what a build says", "a file that was written",
            "a note of juanaco's, and the line at the bottom", "a question that waits for you", "every edit is asked about",
            "edits are not asked about", "commands and builds are not either"
        };

        for(std::size_t i = 0; i < colours::PARTS; i++) {
            const auto own = s.colours.own.find(colours::part(i));
            const std::string name = colours::name_of(colours::part(i));

            t.sample(colours::part(i), name + std::string(12 - name.size(), ' ') + ABOUT[i] +
                                       (own == s.colours.own.end() ? std::string() : ", " + colours::spell(own->second)));
        }

        // Nothing here writes to the config, which is somebody's own file.
        if(!setting.empty()) t.add(kind::note, "until you leave. To keep it, in the config: " + setting + " = " + value);

        return true;
    }

    if(c == "model") {
        if(w.size() > 1) {
            const std::string& want = w[1];

            // **Checked against the list when there is one, and refused when
            // it is not on it.** A request naming a model the server does not
            // have is a refusal one prompt later -- or, while #278's
            // admission half is unbuilt, a load that pages -- and the moment
            // to say so is now, while the name is still on the screen.
            if(s.listed) {
                bool there = false;

                for(const oa::listing& l : s.offered)
                    if(l.id == want) there = true;

                if(!there) {
                    t.add(kind::note, "no model called " + want + " at " +
                                      o.url + " -- /model lists them");

                    return true;
                }
            }

            s.model = want;

            // What switching means, said once: the next request goes there,
            // and nothing already in the transcript is reinterpreted -- there
            // is no conversation carried between prompts to reinterpret
            // (#461), and the transcript is a record, not a context.
            t.add(kind::note, "the next request goes to " + want +
                              (s.listed ? std::string()
                                        : " -- not checked: the list did not "
                                          "come back"));

            return true;
        }

        // The list as last fetched, now, and a fresh one asked for -- so the
        // answer is immediate and also not stale for long.
        if(s.listed) {
            if(s.offered.empty()) t.add(kind::note, "the server offers no models");

            for(const oa::listing& l : s.offered)
                t.add(kind::note, std::string(l.id == s.model ? "* " : "  ") +
                                  l.id +
                                  (l.context ? "   context " +
                                                   std::to_string(l.context)
                                             : std::string("   context ?")));

            if(s.model.empty())
                t.add(kind::note, "none chosen, so the server picks; "
                                  "/model NAME to choose");
        }
        else if(!s.list_error.empty())
            t.add(kind::note, "the last attempt to list them failed: " +
                              s.list_error);
        else
            t.add(kind::note, "asking " + o.url + " what it offers");

        s.want_list = true;

        return true;
    }

    if(c == "stats") {
        // **Three kinds of nought, and a user staring at one needs told
        // which.** Nothing sent; sent, but nothing came back counted; or
        // counted. An earlier version tested a field the counts event always
        // set, so the second case said nothing and read as the third.
        if(!s.requests && !s.working) {
            t.add(kind::note, "nothing has been sent yet");

            return true;
        }

        t.add(kind::note, grouped(s.tokens_in) + " tokens in, " +
                          grouped(s.tokens_out) + " out" +
                          (s.spent > 0 ? ", " + dollars(s.spent) +
                                             (s.unpriced ? " and what has no price" : "")
                                       : std::string()) + ", across " +
                          std::to_string(s.requests) + " request(s) in " +
                          std::to_string(s.total_elapsed) + "s");

        // The number that says whether it works (#548).
        if(s.cache_read || s.cache_written)
            t.add(kind::note, "  of those in, " + grouped(s.cache_read) + " were read from the cache (" +
                              std::to_string((100 * s.cache_read + s.tokens_in / 2) / std::max(1ull, s.tokens_in)) + "%) and " +
                              grouped(s.cache_written) + " written to it");

        if(s.warmed || !s.not_warm.empty())
            t.add(kind::note, "  it was read " + std::to_string(s.warmed) + (s.warmed == 1 ? " time" : " times") + " more only to be kept" +
                              (s.warming > 0 ? ", for " + dollars(s.warming) + " of that" : std::string()) +
                              (s.not_warm.empty() ? std::string() : "; the last time it could not be: " + s.not_warm));

        if(!s.counted)
            t.add(kind::note, "  no token count came back -- the server sent "
                              "no usage, so these are not zero, only unknown");

        // **The number #437 is about.** A KV cache grows with the
        // conversation and a load that does not fit succeeds and pages, so
        // "how full" is the early warning rather than decoration -- and it is
        // read against the model's ceiling, not this program's budget.
        const unsigned int top = s.ceiling();

        t.add(kind::note, "  context " + std::to_string(s.context_used) +
                          " of " + (top ? std::to_string(top)
                                        : std::string("? -- the server did not "
                                                      "say")) +
                          (top && s.context_used
                               ? " (" + std::to_string(
                                     (100ull * s.context_used) / top) + "%)"
                               : std::string()));

        t.add(kind::note, "  a prompt may come to " + std::to_string(s.budget) +
                          " tokens, with its files, the conversation and what it "
                          "reads -- see /files");

        if(!s.drift.empty()) t.add(kind::note, "  " + s.drift);

        t.add(kind::note, "  last request: " +
                          std::to_string(s.rounds_used) +
                          (s.rounds ? " of " + std::to_string(s.rounds) : std::string()) +
                          (s.rounds_used == 1 && !s.rounds ? " round, " : " rounds, ") +
                          std::to_string(s.attempts_used) + " of " +
                          std::to_string(s.attempts) + " attempts, " +
                          std::to_string(s.last_elapsed) + "s");

        return true;
    }

    if(c == "add" || c == "drop") {
        // **Between prompts, and said so during one** (#494): the request in
        // flight was laid out when it was sent, from the list as it was then.
        const std::string later = s.working ? "; from the next request" : "";

        if(w.size() == 1) {
            t.add(kind::note, c == "add"
                                  ? "/add names the files to offer, under " + o.root
                                  : "/drop names the files to stop offering; "
                                    "/files lists them");

            return true;
        }

        for(std::size_t i = 1; i < w.size(); i++) {
            const std::string& typed = w[i];

            std::vector<std::string>::iterator there = s.names.begin();

            while(there != s.names.end() && !same_file(o.root, *there, typed))
                ++there;

            if(c == "drop") {
                if(there == s.names.end())
                    t.add(kind::note, "not offered: " + typed);
                else {
                    t.add(kind::note, "dropped " + *there + later);

                    s.names.erase(there);
                }

                continue;
            }

            if(there != s.names.end()) {
                t.add(kind::note, "already offered: " + *there);

                continue;
            }

            std::string why;

            const std::string name = offerable(o.root, typed, why);

            if(name.empty()) {
                t.add(kind::note, "cannot add " + typed + ": " + why);

                continue;
            }

            jcode::source src;

            read_file(o.root, name, src);

            s.names.push_back(name);

            t.add(kind::note, "added " + name + ", about " +
                              std::to_string(jcode::estimate_tokens(src.content)) +
                              " tokens" + later);
        }

        return true;
    }

    if(c == "files") {
        // **What the model actually saw**, which is the question you most
        // want answered when it edits the wrong thing -- and which lay_out()
        // always decided and nothing showed after its one line scrolled away.
        if(!s.laid_out) {
            if(s.names.empty())
                t.add(kind::note, "no files are offered; /add offers one");
            else {
                t.add(kind::note, std::to_string(s.names.size()) +
                                  " file(s) offered under " + o.root +
                                  "; nothing laid out until a request goes out:");

                for(const std::string& n : s.names) t.add(kind::note, "  " + n);
            }

            return true;
        }

        t.add(kind::note, "the last request put " +
                          std::to_string(s.sent.size()) + " file(s) in front "
                          "of the model, about " + std::to_string(s.estimate) +
                          " tokens against a budget of " +
                          std::to_string(s.budget) + ":");

        for(const std::string& n : s.sent) t.add(kind::note, "  sent  " + n);

        if(!s.instructed.empty())
            t.add(kind::note, "  and the project's instructions, from " +
                              s.instructed);

        // Each with its reason, which lay_out() records for exactly this --
        // "the same policy as every other guess".
        for(const std::string& d : s.dropped)
            t.add(kind::note, "  left out  " + d);

        if(s.dropped.empty())
            t.add(kind::note, "  nothing was left out");

        // And the conversation, which competes with the files for the same
        // budget and loses to them by design (#461).
        if(s.carried || s.forgotten)
            t.add(kind::note, "  carried " + std::to_string(s.carried) +
                              " earlier prompt(s), about " +
                              std::to_string(s.carried_cost) + " tokens" +
                              (s.forgotten ? "; the " + std::to_string(s.forgotten) +
                                                 " oldest did not fit"
                                           : std::string()));

        return true;
    }

    if(c == "undo" || c == "redo") {
        if(s.working) {
            t.add(kind::note, "a reply is still coming -- wait for it, or Escape it, and then /" + c);

            return true;
        }

        if(!s.undo) { t.add(kind::note, "nothing is saved for this session, so there is nothing to go back to"); return true; }

        const bool again = c == "redo";

        int n = again ? -1 : 1;

        if(w.size() > (again ? 1 : 2) || (w.size() == 2 && (w[1].find_first_not_of("0123456789") != std::string::npos ||
                                                            w[1].size() > 3 || (n = std::atoi(w[1].c_str())) < 1))) {
            t.add(kind::note, again ? "/redo has nothing after it" : "/undo is for the last prompt that changed something, and /undo 3 for three");

            return true;
        }

        const undo::plan p = again ? s.undo->look_again() : s.undo->look(unsigned(n));

        if(!p.prompts || (again && !s.undo->undone())) {
            t.add(kind::note, again ? "nothing was undone, or something was changed since" :
                              "there is nothing to undo" + (s.undo->missing().empty() ? "" : ": there are no snapshots here, since " + s.undo->missing()));

            return true;
        }

        if(p.empty()) {
            t.add(kind::note, "there is nothing left of it to put back");
            say_kept(t, p);

            return true;
        }

        std::vector<std::string> names[3];

        for(const undo::change& f : p.files) if(f.name.back() != '/') names[int(f.what)].push_back(f.name);

        const char* const what[] = { "to be as it was: ", "to be removed, being new: ", "to come back: " };

        for(int i = 0; i < 3; i++) if(!names[i].empty()) t.add(kind::note, what[i] + some_of(names[i], 12));

        if(p.git) t.add(kind::note, "and what git has: branches, commits and what is staged");

        say_kept(t, p);

        s.undoing = again ? -1 : int(p.prompts);
        s.lasting = false;
        s.question = again ? "bring back what was undone?"
                   : p.prompts == 1 ? "undo what the last prompt changed?"
                                    : "undo what the last " + std::to_string(p.prompts) + " prompts changed?";

        return true;
    }

    if(c == "compact") {
        if(s.working) t.add(kind::note, "a reply is still coming -- wait for it, or Escape it, and then /compact");
        else if(s.conversation.size() < 2) t.add(kind::note, "there is too little of a conversation to put together");
        else s.compact = true;

        return true;
    }

    if(c == "new") {
        // Not while a reply is coming: its turns would arrive after the
        // conversation was emptied and start the new one off.
        if(s.working) {
            t.add(kind::note, "a reply is still coming -- wait for it, or "
                              "Escape it, and then /new");

            return true;
        }

        const std::size_t had = s.conversation.size();

        s.resumed = false;
        s.conversation.clear();

        t.add(kind::note, "a fresh conversation: the " + std::to_string(had) +
                          " earlier prompt(s) will not be sent; the files are "
                          "read afresh either way");

        if(!s.session.id.empty())
            t.add(kind::note, "the one before is saved as " + s.session.id);

        s.session = session::saved();

        // What was read went with it, and so does what was agreed to.
        s.memory = rules::memory();

        return true;
    }

    if(c == "monitors") {
        if(!s.monitors || s.monitors->empty()) {
            t.add(kind::note, "nothing is watched: `monitor = NAME COMMAND` in the config has it run for as long as this does");

            return true;
        }

        if(w.size() == 3 && (w[1] == "start" || w[1] == "stop")) {
            const std::string why = w[1] == "start" ? s.monitors->start(w[2]) : s.monitors->stop(w[2]);

            t.add(kind::note, why.empty() ? w[2] + (w[1] == "start" ? " is running" : " is stopped") : why);

            return true;
        }

        if(w.size() > 1) { t.add(kind::note, "/monitors, or /monitors stop NAME, or start NAME"); return true; }

        for(const std::string& l : s.monitors->describe()) t.add(kind::note, l);

        t.add(kind::note, std::to_string(s.monitors->waiting()) + " waiting; what they say may have " +
                          std::to_string(o.monitor_rounds) + " rounds with nobody typing in between");

        return true;
    }

    if(c == "rules") {
        if(s.bypass) {
            t.add(kind::note, "BYPASS: what you type is done with no sandbox and nothing is asked about; only what says "
                              "deny here holds");
            t.add(kind::note, "all of it is for what a monitor wakes, which is held as it is without --bypass:");
        }
        else t.add(kind::note, "what the model may do; what is higher counts first:");

        for(const std::string& l : gate_of(o).describe()) t.add(kind::note, "  " + l);

        if(o.commands && *o.leave == rules::leave::automatic)
            t.add(kind::note, "  which is one that changes only the project: what is outside of it is asked about");
        else if(o.commands)
            t.add(kind::note, o.box.on && sandbox::missing().empty()
                  ? "  but a command that only reads is not: it can change nothing, has no network, and does "
                    "not see what is asked about here"
                  : "  and so is one that only reads, since nothing would hold it to that");
        else t.add(kind::note, "  the model may run no commands (commands = off)");

        if(o.commands && o.box.on && sandbox::missing().empty())
            t.add(kind::note, "  what cannot work in the sandbox may be asked for outside of it: each is asked about, in auto too, "
                              "unless an `allow = outside ...` names it");

        for(const lend::loan& l : o.loans) {
            std::string names;

            for(const std::string& one : l.names) names += (names.empty() ? "" : ", ") + one;

            t.add(kind::note, "  " + l.program + " is lent " + names + ", and each call is asked about, in auto too, unless a rule allows it");
        }

        for(const std::string& l : lend::missing(o.loans)) t.add(kind::note, "  " + l);
        for(const std::string& l : lend::wide(o.loans)) t.add(kind::note, "  " + l);

        if(o.fetch == fetch::when::off) t.add(kind::note, "  and fetch no pages (fetch = off)");
        else if(o.fetch == fetch::when::ask) t.add(kind::note, "  and each site is asked about, in auto too (fetch = ask)");

        if(!o.build.empty() || o.commands)
            for(const std::string& l : sandbox::describe(o.box)) t.add(kind::note, "  " + l);

        for(const std::string& g : s.memory.granted)
            t.add(kind::note, "  agreed to until /new: " + g);

        for(const std::string& f : s.memory.secrets)
            t.add(kind::note, "  it has read " + f + ", so a build is asked about");

        return true;
    }

    if(c == "sessions") {
        if(!store) {
            t.add(kind::note, "sessions are not being saved");

            return true;
        }

        const std::vector<session::listed> all = store->list();

        if(all.empty())
            t.add(kind::note, "no sessions saved for this project yet");

        for(const session::listed& l : all)
            t.add(kind::note, describe(l) +
                              (l.id == s.session.id ? "  (this one)" : ""));

        return true;
    }

    if(c == "skills") {
        if(!o.skills) { t.add(kind::note, "there are none to be used here (skills = off)"); return true; }

        const std::vector<skill::skill> all = skill::find(o.root, skill_dirs(o));

        for(const skill::skill& k : all) {
            t.add(kind::note, "/" + k.name + "  " + (k.wrong.empty() ? k.description : "cannot be used: " + k.wrong));
            t.add(kind::note, "    from " + k.from + (k.wrong.empty() && !k.offered ? "; only you can load it" : ""));
        }

        if(all.empty()) t.add(kind::note, "there are none");

        std::string places;

        for(const std::string& d : skill_dirs(o)) places += (places.empty() ? "" : ", ") + d;

        t.add(kind::note, "each is a directory with a SKILL.md, in " + places + (places.empty() ? "" : ", or ") +
                          "the project's " + skill::IN_PROJECT + "; the first of a name is the one");

        return true;
    }

    // **After all of the commands**, so that no skill takes the place of one.
    if(o.skills) {
        const std::vector<skill::skill> all = skill::find(o.root, skill_dirs(o));

        if(const skill::skill* const k = skill::named(all, c)) {
            if(s.working) {
                t.add(kind::note, "a reply is still coming -- wait for it, or Escape it, and then /" + c);

                return true;
            }

            const std::size_t end = line.find_first_of(" \t");
            const std::size_t from = end == std::string::npos ? end : line.find_first_not_of(" \t", end);
            const std::string with = from == std::string::npos ? "" : line.substr(from);

            std::string text;

            const std::string wrong = skill::load(*k, with, o.context / 2, text);

            if(wrong.empty()) s.sending = skill::prompt(*k, with, text);
            else t.add(kind::note, "/" + c + " cannot be loaded: " + wrong);

            return true;
        }
    }

    t.add(kind::note, "no such command: /" + c + " -- try /help" + (o.skills ? ", or /skills" : ""));

    return true;
}

}
}
}
