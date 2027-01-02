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

#include <jlib/apps/mail/tui.hh>

#include <jlib/apps/browser/reader.hh>
#include <jlib/apps/browser/typing.hh>
#include <jlib/apps/harness/input.hh>
#include <jlib/apps/mail/account.hh>
#include <jlib/apps/mail/letter.hh>
#include <jlib/apps/mail/listing.hh>
#include <jlib/apps/mail/panes.hh>
#include <jlib/apps/mail/saving.hh>
#include <jlib/apps/mail/writing.hh>

#include <jlib/net/compose.hh>
#include <jlib/net/smtp.hh>

#include <jlib/sys/box.hh>
#include <jlib/sys/cutoff.hh>
#include <jlib/util/page.hh>
#include <jlib/util/util.hh>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <csignal>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iostream>
#include <iterator>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <set>
#include <thread>
#include <tuple>
#include <vector>

#include <fcntl.h>
#include <spawn.h>
#include <unistd.h>
#include <sys/wait.h>

extern char** environ;

namespace jlib {
namespace apps {
namespace mail {

using browser::reader;

namespace {

const char* const HELP =
    "In a list\n"
    "  Down, j          the next                 Up, k          the one before\n"
    "  Space, PgDn      a screen on              b, PgUp        a screen back\n"
    "  g, Home          the newest               G, End         the oldest there is here\n"
    "  Enter, Right     open it; so does a click\n"
    "  /                those with some words in them, which the server looks for\n"
    "  o                the folders\n"
    "  c                check for new mail\n"
    "  d                to the trash, and a to where the account keeps what is done with\n"
    "  U                bring back the last one that went to either\n"
    "  u                mark it as not read, or as read\n"
    "  r, R             answer who wrote it, or everybody\n"
    "  m                write a new one\n"
    "  Left, Escape     back: from what was looked for, or from the folders\n"
    "\n"
    "  Going past the last fetches more that are older.\n"
    "\n"
    "In a mail\n"
    "  Space, PgDn      a screen on              b, PgUp        a screen back\n"
    "  Down             a line on                Up             a line back\n"
    "  g, Home          the top                  G, End         the end\n"
    "  Tab              the next link            Shift-Tab      the one before\n"
    "  Enter            open the link, in jynx; or what is folded\n"
    "  z                open all that is quoted, or close it\n"
    "  i                show the picture that is chosen, if it came with the mail\n"
    "  s, S             save what is chosen of what came with it, or all, in ~/Downloads\n"
    "  t                the plain text of it, or the page that it is\n"
    "  v                what it is made of, all its headers with it, and back\n"
    "  /                words in this mail       n, N           the next, the one before\n"
    "  j, k             the next mail, or the one before, as in the list\n"
    "  d, a, U, u       as in the list; after d and a the next mail is opened\n"
    "  r, R, m          as in the list\n"
    "  >, <             along, for what is too wide\n"
    "  Left, Escape     back to the list\n"
    "\n"
    "Writing\n"
    "  A mail is written with $EDITOR, with who it is for and what about in the first\n"
    "  lines. An Attach: line with the name of a file has that go with it. After that\n"
    "  it is shown as it is going to be, with every address that it goes to.\n"
    "\n"
    "  y                send it\n"
    "  e                go back to it, in the editor\n"
    "  Left, Escape     put it aside: m has a new one again, and r an answer\n"
    "\n"
    "  ?                this                     q              leave\n"
    "\n"
    "A mail that is opened is marked as read. Nothing is ever erased: d is a move to\n"
    "the trash, which the server empties when it likes. Nothing that a mail has\n"
    "somewhere else is fetched. The bottom line has the address a mail says it is\n"
    "from, whatever name is with it, and where a link goes.\n";

/** How many there are at first, and how many more each time. */
const std::size_t SOME = 100;

/** The most that a search shows. */
const std::size_t MOST_FOUND = 500;

volatile std::sig_atomic_t g_leave = 0;

void on_signal(int) { g_leave = 1; }

/** How much is not done yet, whether it is wanted or not. */
std::atomic<int> g_running{0};

/** An error without the names of what it came through on its way here. */
std::string plainly(std::string s) {
    for(const std::string& layer : { "imap4 exception: ", "jlib::net::imap::error: ", "image error: ", "box error: ", "smtp exception: ", "socket exception: " })
        if(s.compare(0, layer.size(), layer) == 0) s.erase(0, layer.size());

    // Where a stream gave up, which says nothing to anybody.
    if(s.find("iostream") != std::string::npos) return "the server hung up, or said nothing for too long";

    return clean(s);
}

/** One of a list, with what it is known by. */
struct item {
    entry is;
    summary says;
};

/** A connection, and what it has open. */
struct connection {
    explicit connection(const util::URL& where) : cut(std::make_shared<sys::cutoff>()), at(where, cut) {}

    const std::shared_ptr<sys::cutoff> cut;
    account at;
    std::string folder;

    /**
     * When it was last known to be there. By the clock on the wall, since the
     * other one stands still while the machine is asleep, and that is when a
     * connection is lost without a word.
     */
    std::time_t heard = std::time(nullptr);

    /** Whether it may be gone by now, so that it is to be asked before it is used. */
    bool doubtful() const { const std::time_t now = std::time(nullptr); return now < heard || now - heard > 10; }
};

/**
 * One thing that is waited for. It is given to the thread that does it, and has
 * what that found in it when it is done. If nobody wants it any more it is cut
 * off, and goes on by itself for as long as it takes to notice.
 */
struct errand {
    std::string what;                       ///< as it is said to who is waiting

    /** Of the boxes. A connection has its own. */
    const std::shared_ptr<sys::cutoff> cut = std::make_shared<sys::cutoff>();

    std::mutex lock;
    std::shared_ptr<connection> on;
    bool done = false;
    std::string error;
    std::function<void()> then;             ///< for the loop to do, with what was found

    // For the thread.
    util::URL where;
    std::string password;

    void drop() {
        cut->cut();

        std::lock_guard<std::mutex> hold(lock);
        if(on) on->cut->cut();
    }

    /** With a folder open: on the connection there is, or on another if it is no good any more. */
    template<typename F>
    void at(const std::string& folder, bool afresh, F f, bool to_change = false) {
        for(bool again = false; ; again = true) {
            std::shared_ptr<connection> c;
            bool old = true;

            {
                std::lock_guard<std::mutex> hold(lock);

                if(!on) { on = std::make_shared<connection>(where); old = false; }
                if(cut->is_cut()) on->cut->cut();
                c = on;
            }

            try {
                if(!old) c->at.open(password);

                // It is a moment for one that is there. One that is not says
                // nothing, and what is asked of it is waited for a minute.
                else if(c->doubtful()) c->at.ask(true);

                if(!folder.empty() && (afresh || c->folder != folder)) {
                    c->folder.clear();
                    c->at.enter(folder, to_change);
                    c->folder = folder;
                }

                f(c->at);
                c->heard = std::time(nullptr);
                return;
            }
            catch(std::exception& x) {
                if(dynamic_cast<net::Imap4::lost*>(&x)) c->at.abandon();

                std::lock_guard<std::mutex> hold(lock);
                on.reset();

                // One that was left alone for a while has been hung up on.
                if(!old || again || cut->is_cut()) throw;
            }
        }
    }

    /**
     * The same, to change something in a folder that is still the one it was.
     * What `f` does is done once, or not at all: if the server goes away in the
     * middle of it nobody knows which, and to do it again might be to do it
     * twice.
     * @param validity what it was, or 0 if that is not known
     */
    template<typename F>
    void change(const std::string& folder, unsigned long validity, F f) {
        std::shared_ptr<connection> c;

        // As above, but it is asked whether it is there before anything counts.
        at(folder, false, [&](account& a) { a.ask(); }, true);

        {
            std::lock_guard<std::mutex> hold(lock);
            c = on;
        }

        try {
            if(validity && c->at.validity() != validity) throw std::runtime_error("this folder is not what it was: c fetches the list again");
            f(c->at);
            c->heard = std::time(nullptr);
        }
        catch(std::exception& x) {
            if(dynamic_cast<net::Imap4::lost*>(&x)) c->at.abandon();

            std::lock_guard<std::mutex> hold(lock);
            on.reset();
            throw;
        }
    }

    /** @param output the most that may come out of it: a page of the most text there may be, or a picture, is well under this */
    elsewhere box(std::size_t output = std::size_t(16) << 20) const {
        return [cut = cut, output](const std::string& name, const std::string& input) {
            sys::box::limits most;
            most.memory = memory_for(input.size());
            most.output = output;

            return sys::box::run(name, input, most, cut.get());
        };
    }
};

/**
 * Something that is to be different on the server. What is waited for ends when
 * somebody presses the next key, and these do not: they are done one after the
 * other, on a connection of their own, and jicama does not leave before them.
 */
struct change {
    std::string what;                       ///< as it is said to who is waiting
    std::string undone;                     ///< and if it did not work

    /**
     * Where, and which validity it is to have, or 0 if that is not known. Asked
     * for on its thread, when what was before it is done: to bring a mail back
     * is to go where that has put it. **Nothing else opens a folder on that
     * connection**: a UID in another folder is another mail.
     */
    std::function<std::pair<std::string, unsigned long>()> where;

    std::function<void(account&)> work;     ///< and there too

    /** Instead of both, for what is no matter of a folder. */
    std::function<void(errand&)> other;

    // And in the loop, one or the other.
    std::function<void()> then;
    std::function<void()> failed;

    /** How long it is waited for before leaving, in seconds. */
    int patience = 15;

    bool done = false;
};

/** A mail that is being written, from the first look at it until it is sent. */
struct writing {
    std::string text;                       ///< as the editor has it
    std::string given;                      ///< as it was before anybody had written anything

    // What it answers, if it does.
    unsigned long uid = 0, validity = 0;
    std::string folder;
    std::string id, references;
    std::string asked;                      ///< where that came from, if answers go somewhere else

    written_mail read;
    std::string before;                     ///< what came of it, if it was to be sent already
    bool sending = false;
};

/** A mail that has gone from the list, and how to have it back. */
struct gone {
    item it;
    std::string from;                       ///< the folder that it was in
    unsigned long from_validity = 0;

    std::string to;                         ///< and is in now, once that is known
    account::moved now;
    bool failed = false;
};

class mailer {
public:
    mailer(const start& from, bool colour, bool mouse) : m_from(from), m_checker(checker_of(from.name)), m_screen(colour, mouse) {}

    int run();

private:
    enum class place { list, folders, letter, source, help, review };
    enum class ask { nothing, search, words };

    /** Have something done, and be told. What was waited for before is not wanted any more. */
    void begin(const std::string& what, std::function<void(errand&)> work);
    void drop();
    void arrived();

    void fetch(const std::string& folder, const std::string& words, bool more = false);
    void fetched(const std::string& folder, const std::string& words, std::vector<item> found, bool more);
    void relist(std::size_t chosen);

    // -- Changes
    void enqueue(change c);
    void next_change();
    void changed();
    bool finish();
    void seen(unsigned long uid, bool is);
    void away(account::use where);
    void bring_back();
    void put_back(const item& it, const std::string& folder, unsigned long validity, bool choose);
    std::size_t find(unsigned long uid) const;
    void folders();
    void open();
    void show(const std::shared_ptr<const std::string>& raw, unsigned long uid, bool html);
    void shown(letter l, const std::shared_ptr<const std::string>& raw, unsigned long uid, bool html);
    void follow();
    void source();
    void look_at(int picture);
    int chosen_file() const;
    void save_files(bool all);
    void browse(const std::string& url);
    int lend(std::vector<std::string> argv, std::string& wrong);

    // -- Writing
    void write(bool answers, bool everybody);
    void edit(const std::shared_ptr<writing>& w);
    void review(const std::shared_ptr<writing>& w);
    void send();
    void key_in_review(int c);
    std::string unsent() const;

    void key(int c);
    bool key_anywhere(int c);
    void key_in_list(int c);
    void key_in_page(int c);
    void key_in_line(int c);
    void click();
    void back();
    void next(int by);
    void asking(ask what);

    listing& list() { return m_at == place::folders ? m_folders : m_mails; }
    /** What is read, if it is not a list. */
    reader& page() { return m_at == place::help ? *m_help : m_at == place::review ? *m_review : m_at == place::source ? *m_source : *m_page; }

    bool in_list() const { return m_at == place::list || m_at == place::folders; }
    void size();
    void draw();
    void say(const std::string& s, bool warns = false) { m_says = s; m_warns = warns; }
    std::string about_picture(int which);

    const start m_from;
    const checker m_checker;                ///< of where a mail is from
    panes m_screen;
    browser::screen::view m_view;

    place m_at = place::list, m_before = place::list;

    std::shared_ptr<connection> m_on;
    std::shared_ptr<errand> m_errand;
    std::chrono::steady_clock::time_point m_since;
    long m_waited = -1;

    // -- The list
    std::string m_folder = "INBOX", m_words;
    unsigned long m_validity = 0;
    std::vector<item> m_items;              ///< the newest first
    std::size_t m_unread = 0;
    std::size_t m_there = 0;                ///< how many the folder has
    listing m_mails, m_folders;
    std::vector<std::string> m_names;       ///< of the folders, as the server has them

    // -- What is being changed. The first is under way if there is an errand.
    std::deque<std::shared_ptr<change> > m_changes;
    std::shared_ptr<errand> m_changing;
    std::shared_ptr<connection> m_changer;
    std::vector<std::shared_ptr<gone> > m_gone;     ///< for U, the last at the end

    /** What a list that was asked for before a change does not know of yet. */
    std::set<std::tuple<std::string, unsigned long, unsigned long> > m_not_here;
    struct mark { bool seen; std::string folder; std::shared_ptr<change> by; };
    std::map<unsigned long, mark> m_marks;
    unsigned long m_keys = 0;               ///< how many have been pressed
    std::string m_changes_say, m_changes_why;       ///< of the one that did not work
    bool m_loaded = false;

    // -- What is being written, by what it answers, and "" for a new one
    std::map<std::string, std::shared_ptr<writing> > m_writing;
    std::shared_ptr<writing> m_draft;       ///< the one that is looked at
    std::shared_ptr<reader> m_review;
    place m_back = place::list;             ///< from there
    std::optional<std::string> m_called;    ///< what they call themselves, once that is known
    bool m_sure = false;                    ///< q was pressed, with one that was not sent

    // -- The mail
    std::shared_ptr<const std::string> m_raw;
    unsigned long m_uid = 0;
    bool m_html = true;
    std::shared_ptr<letter> m_letter;
    std::shared_ptr<reader> m_page, m_help, m_source;      ///< of the mail, if it was asked for

    std::string m_says;
    bool m_warns = false;

    ask m_ask = ask::nothing;
    juanaco::input_history m_searches, m_finds;

    bool m_dirty = true;
    bool m_leave = false;
};

// -- What is waited for

/** Have an errand done on a thread, which it outlives any interest in. */
void launch(const std::shared_ptr<errand>& e, std::function<void(errand&)> work) {
    const auto end = [](errand& e, const std::string& error) {
        std::lock_guard<std::mutex> hold(e.lock);
        e.error = error;
        e.done = true;
    };

    g_running++;

    try {
        std::thread([e, end, work = std::move(work)] {
            std::string error;

            try { work(*e); }
            catch(std::exception& x) { error = plainly(x.what()); if(error.empty()) error = "it did not work"; }

            end(*e, error);
            g_running--;
        }).detach();
    }
    catch(std::exception& x) {
        g_running--;
        end(*e, x.what());
    }
}

bool is_done(const std::shared_ptr<errand>& e) {
    std::lock_guard<std::mutex> hold(e->lock);
    return e->done;
}

void mailer::begin(const std::string& what, std::function<void(errand&)> work) {
    drop();
    say("");

    auto e = std::make_shared<errand>();

    e->what = what;
    e->on = std::move(m_on);
    e->where = m_from.where;
    e->password = m_from.password;
    m_on.reset();

    m_errand = e;
    m_since = std::chrono::steady_clock::now();
    m_waited = -1;

    launch(e, std::move(work));
}

void mailer::drop() {
    if(!m_errand) return;

    m_errand->drop();
    m_errand.reset();
}

void mailer::arrived() {
    const std::shared_ptr<errand> e = std::move(m_errand);
    m_errand.reset();

    m_on = std::move(e->on);

    if(!e->error.empty()) say(e->error, true);
    else if(e->then) e->then();
}

/** @param more those that come before what there is already */
void mailer::fetch(const std::string& folder, const std::string& words, bool more) {
    // What has been done by now, the server knows of when it is asked.
    for(auto i = m_marks.begin(); i != m_marks.end(); ) i = i->second.by->done ? m_marks.erase(i) : std::next(i);

    std::vector<unsigned long> known;

    if(more) {
        for(const item& i : m_items) known.push_back(i.is.uid);
        std::sort(known.begin(), known.end());
        if(known.size() > 50) known.resize(50);
    }

    begin(!words.empty() ? "Looking for " + words : more ? "Fetching more" : "Fetching " + account::spelled(folder), [=, this](errand& e) {
        std::vector<entry> all;
        unsigned long validity = 0;
        std::size_t unread = 0, there = 0;

        e.at(folder, !more, [&](account& a) {
            all = more ? a.before(known, SOME) : words.empty() ? a.last(SOME) : a.with(words, MOST_FOUND);
            validity = a.validity();
            there = a.size();
            if(!more) unread = a.unread();
        });

        std::vector<std::string> heads;
        for(const entry& x : all) heads.push_back(x.head);

        const std::vector<summary> says = summaries(heads, e.box());
        std::vector<item> found;

        for(std::size_t i = 0; i < all.size(); i++) found.push_back({ all[i], says[i] });

        // The loop's from here on, and it is the loop that does it.
        e.then = [=, this] {
            if(more && validity != m_validity) return fetch(folder, words);

            m_validity = validity;

            if(!more) {
                m_there = there;
                m_unread = unread;
            }

            fetched(folder, words, found, more);
        };
    });
}

void mailer::fetched(const std::string& folder, const std::string& words, std::vector<item> found, bool more) {
    const bool same = m_loaded && folder == m_folder && words == m_words;
    const unsigned long was = same && !m_items.empty() ? m_items[m_mails.chosen()].is.uid : 0, last = m_items.empty() ? 0 : m_items.back().is.uid;
    const std::size_t had = m_items.size();
    const bool top = !m_mails.chosen();

    std::set<unsigned long> known;

    if(more) for(const item& i : m_items) known.insert(i.is.uid);
    else m_items.clear();

    for(item& i : found) {
        if(known.count(i.is.uid)) continue;

        // One that is on its way out of here, or was when this was asked for.
        if(m_not_here.count({ folder, m_validity, i.is.uid })) {
            if(!more) {
                if(m_there) m_there--;
                if(!i.is.seen && m_unread) m_unread--;
            }
            continue;
        }

        if(const auto m = m_marks.find(i.is.uid); m != m_marks.end() && m->second.folder == folder && i.is.seen != m->second.seen) {
            i.is.seen = m->second.seen;
            if(!more) m_unread = i.is.seen ? m_unread - std::min<std::size_t>(m_unread, 1) : m_unread + 1;
        }

        m_items.push_back(std::move(i));
    }

    m_folder = folder;
    m_words = words;
    m_loaded = true;
    m_at = place::list;

    // By when they came: one that is brought back has the newest number there is.
    std::stable_sort(m_items.begin(), m_items.end(), [](const item& a, const item& b) {
        return a.is.when != b.is.when ? a.is.when > b.is.when : a.is.uid > b.is.uid;
    });

    std::size_t chosen = same ? m_mails.chosen() : 0;

    // They went past the last, to the first of these.
    if(more) {
        chosen = std::min(find(last) + 1, m_items.empty() ? 0 : m_items.size() - 1);
        if(m_items.size() == had) say("There are no more");
    }

    // The same mail, wherever it is now. But who is at the top stays there, to see what is new.
    else if(was && !top && find(was) < m_items.size()) chosen = find(was);

    relist(chosen);
}

std::size_t mailer::find(unsigned long uid) const {
    return std::size_t(std::find_if(m_items.begin(), m_items.end(), [uid](const item& i) { return i.is.uid == uid; }) - m_items.begin());
}

/** The list that is shown, out of what is known. */
void mailer::relist(std::size_t chosen) {
    std::vector<listing::row> rows;
    const std::time_t now = std::time(nullptr);

    for(const item& x : m_items)
        rows.push_back({ x.says.from.name.empty() ? x.says.from.address : x.says.from.name,
                         x.says.subject.empty() ? "(no subject)" : x.says.subject, when(x.is.when, now), !x.is.seen });

    m_mails.set(std::move(rows), chosen);
}

// -- What is changed

void mailer::enqueue(change c) {
    m_changes.push_back(std::make_shared<change>(std::move(c)));
    next_change();
}

void mailer::next_change() {
    if(m_changing || m_changes.empty()) return;

    const std::shared_ptr<change> c = m_changes.front();

    m_changing = std::make_shared<errand>();
    m_changing->what = c->what;
    m_changing->on = std::move(m_changer);
    m_changing->where = m_from.where;
    m_changing->password = m_from.password;
    m_changer.reset();

    launch(m_changing, [c](errand& e) {
        if(c->other) return c->other(e);

        const auto [folder, validity] = c->where();
        e.change(folder, validity, c->work);
    });
}

/** The first of them is done, or is not going to be. */
void mailer::changed() {
    const std::shared_ptr<errand> e = std::move(m_changing);
    const std::shared_ptr<change> c = m_changes.front();

    m_changing.reset();
    m_changer = std::move(e->on);
    m_changes.pop_front();
    c->done = true;

    if(!e->error.empty()) {
        m_changes_say = c->undone;
        m_changes_why = e->error;
        if(c->failed) c->failed();
        say(m_changes_say + ": " + e->error, true);
    }
    else if(c->then) c->then();

    next_change();
}

/** Before leaving: what somebody has seen go from the list is to be gone. @return whether it all is */
bool mailer::finish() {
    const auto from = std::chrono::steady_clock::now();
    const bool told = g_leave;

    g_leave = 0;

    while(m_changing && !g_leave && std::chrono::steady_clock::now() - from < std::chrono::seconds(told ? 3 : m_changes.front()->patience)) {
        if(is_done(m_changing)) { changed(); continue; }

        m_view.typing = false;
        say("Finishing: " + m_changing->what + "... Ctrl-C leaves without");
        draw();

        m_screen.key();
    }

    return m_changes.empty();
}

/** Mark one as read, or as not, here at once and there as soon as it goes. */
void mailer::seen(unsigned long uid, bool is) {
    const auto set = [this](const std::string& folder, unsigned long validity, unsigned long uid, bool is) {
        const std::size_t at = folder == m_folder && validity == m_validity ? find(uid) : m_items.size();
        if(at == m_items.size() || m_items[at].is.seen == is) return;

        m_items[at].is.seen = is;
        m_unread = is ? m_unread - std::min<std::size_t>(m_unread, 1) : m_unread + 1;
        relist(m_mails.chosen());
    };

    const std::string folder = m_folder;
    const unsigned long validity = m_validity;

    set(folder, validity, uid, is);

    change c;
    c.what = is ? "Marking it as read" : "Marking it as not read";
    c.undone = "Not marked";
    c.where = [=] { return std::pair(folder, validity); };
    c.work = [uid, is](account& a) { a.mark_seen(uid, is); };
    c.failed = [=, this] { m_marks.erase(uid); set(folder, validity, uid, !is); };

    enqueue(std::move(c));
    m_marks[uid] = { is, folder, m_changes.back() };
}

/** The mail that is chosen goes to the trash, or to the archive. */
void mailer::away(account::use where) {
    const std::size_t at = m_at == place::letter ? find(m_uid) : m_mails.chosen();
    if(at >= m_items.size()) return say("There is nothing to move");

    const auto g = std::make_shared<gone>();
    g->it = m_items[at];
    g->from = m_folder;
    g->from_validity = m_validity;

    m_items.erase(m_items.begin() + long(at));
    m_not_here.insert({ g->from, g->from_validity, g->it.is.uid });
    if(m_there) m_there--;
    if(!g->it.is.seen && m_unread) m_unread--;

    const bool older = at < m_items.size();
    relist(at);

    change c;
    c.what = where == account::use::trash ? "Moving it to the trash" : "Archiving it";
    c.undone = where == account::use::trash ? "Not deleted" : "Not archived";
    c.where = [g] { return std::pair(g->from, g->from_validity); };

    c.work = [g, where](account& a) {
        const std::string to = a.place_for(where);

        if(to == g->from)
            throw std::runtime_error(where == account::use::trash ? "it is in the trash already, and jicama erases nothing" : "it is there already");

        g->now = a.move(g->it.is.uid, to);
        g->to = to;
    };

    c.failed = [=, this] {
        g->failed = true;
        m_not_here.erase({ g->from, g->from_validity, g->it.is.uid });
        put_back(g->it, g->from, g->from_validity, false);
    };

    m_gone.push_back(g);
    enqueue(std::move(c));

    // Reading on goes on to the next, and it is there where this one was.
    if(m_at == place::letter) {
        if(older) open();
        else { m_at = place::list; size(); }
    }

    if(!m_errand) say(where == account::use::trash ? "In the trash: U brings it back" : "Archived: U brings it back");
}

/**
 * In the list again, if that is the list that is shown.
 * @param choose whether to go to it, which is not for when somebody is doing
 *               something else by now: their next key would be for this one
 */
void mailer::put_back(const item& it, const std::string& folder, unsigned long validity, bool choose) {
    if(folder != m_folder || (validity && validity != m_validity) || find(it.is.uid) < m_items.size()) return;

    const auto at = std::find_if(m_items.begin(), m_items.end(), [&it](const item& i) { return i.is.when < it.is.when; });
    const std::size_t where = std::size_t(at - m_items.begin()), chosen = m_mails.chosen();

    m_items.insert(at, it);
    m_there++;
    if(!it.is.seen) m_unread++;

    relist(choose && m_at == place::list ? where : where <= chosen && m_items.size() > 1 ? chosen + 1 : chosen);
}

void mailer::bring_back() {
    while(!m_gone.empty() && m_gone.back()->failed) m_gone.pop_back();
    if(m_gone.empty()) return say("There is nothing to bring back");

    const std::shared_ptr<gone> g = m_gone.back();
    m_gone.pop_back();

    // It is not known where to until it has gone there, which is before this.
    const auto now = std::make_shared<account::moved>();

    change c;
    c.what = "Bringing it back";
    c.undone = "Not brought back";

    c.where = [g] {
        if(g->failed) throw std::runtime_error("it has not gone anywhere");
        if(!g->now.uid) throw std::runtime_error("the server did not say which it is now; it is in " + account::spelled(g->to));

        return std::pair(g->to, g->now.validity);
    };

    c.work = [g, now](account& a) { *now = a.move(g->now.uid, g->from); };

    c.then = [=, this, keys = m_keys] {
        item it = g->it;
        it.is.uid = now->uid;

        if(!now->uid) return say("It is back: c shows it");

        put_back(it, g->from, now->validity, keys == m_keys);
        say("It is back" + (g->from == m_folder ? std::string() : " in " + account::spelled(g->from)));
    };

    c.failed = [=, this] { if(!g->failed) m_gone.push_back(g); };

    enqueue(std::move(c));
    say("Bringing it back...");
}

void mailer::folders() {
    begin("Fetching the folders", [this](errand& e) {
        std::vector<std::string> names;
        e.at("", false, [&](account& a) { names = a.folders(); });

        e.then = [names, this] {
            std::vector<listing::row> rows;
            std::size_t here = 0;

            for(std::size_t i = 0; i < names.size(); i++) {
                rows.push_back({ "", clean(account::spelled(names[i])), "", false });
                if(names[i] == m_folder) here = i;
            }

            m_names = names;
            m_folders.set(std::move(rows), here);
            m_at = place::folders;
        };
    });
}

void mailer::open() {
    if(m_items.empty()) return;

    const unsigned long uid = m_items[m_mails.chosen()].is.uid, validity = m_validity;
    const std::string folder = m_folder;
    const bool html = m_html;

    begin("Fetching it", [=, this, by = m_checker](errand& e) {
        std::string raw;

        e.at(folder, false, [&](account& a) {
            // Another mail's, if the folder has been made again since.
            if(a.validity() != validity) throw std::runtime_error("this folder is not what it was: c fetches the list again");
            raw = a.raw(uid);
        });

        const auto kept = std::make_shared<const std::string>(std::move(raw));
        const auto l = std::make_shared<letter>(mail::open(*kept, html, e.box(), by));

        e.then = [=, this] { shown(*l, kept, uid, html); };
    });
}

/** The same one again, as text or as a page. */
void mailer::show(const std::shared_ptr<const std::string>& raw, unsigned long uid, bool html) {
    begin(html ? "Making a page of it" : "Making text of it", [=, this, by = m_checker](errand& e) {
        const auto l = std::make_shared<letter>(mail::open(*raw, html, e.box(), by));

        e.then = [=, this] { shown(*l, raw, uid, html); };
    });
}

void mailer::shown(letter l, const std::shared_ptr<const std::string>& raw, unsigned long uid, bool html) {
    const bool is_new = raw != m_raw;

    m_letter = std::make_shared<letter>(std::move(l));
    if(is_new) m_source.reset();
    m_raw = raw;
    m_uid = uid;
    m_html = html;
    m_page = std::make_shared<reader>(std::shared_ptr<const util::page::content>(m_letter, &m_letter->page));
    m_at = place::letter;
    size();

    // Once, and not when it is made text of, or it could not be marked as not read.
    if(const std::size_t at = find(uid); is_new && at < m_items.size() && !m_items[at].is.seen) seen(uid, true);
}

// -- In a mail

std::string mailer::about_picture(int which) {
    const int part = m_letter->pictures.at(std::size_t(which));

    if(part >= 0) return m_page->is_open(which) ? "i closes the picture" : "i shows the picture, which came with the mail, and s saves it";

    return "This picture is not in the mail, and is not fetched: " + m_letter->page.pictures.at(std::size_t(which)).url;
}

/** What the mail is made of, and from there back to it. */
void mailer::source() {
    // Or what was still on its way would have the mail back by itself.
    drop();

    if(m_at == place::source) m_at = place::letter;
    else {
        if(!m_source) m_source = std::make_shared<reader>(std::make_shared<const util::page::content>(util::page::source(*m_raw)));
        m_at = place::source;
    }

    size();
}

void mailer::look_at(int which) {
    if(m_page->is_open(which)) return m_page->close_picture(which);

    const int part = m_letter->pictures.at(std::size_t(which));
    if(part < 0) return say(about_picture(which));

    begin("Decoding it", [=, this, raw = m_raw, html = m_html, page = m_page](errand& e) {
        // Larger than any window here, and small to be sent back.
        const auto p = std::make_shared<util::image::picture>(mail::picture(*raw, html, part, 400, 300, e.box()));

        e.then = [=] { page->open_picture(which, std::move(*p)); };
    });
}

/** Which of what came with the mail is chosen, or -1. */
int mailer::chosen_file() const {
    if(const int link = m_page->link_number(); link >= 0 && std::size_t(link) < m_letter->files.size()) return m_letter->files[std::size_t(link)];
    if(const int picture = m_page->picture(); picture >= 0) return m_letter->pictures.at(std::size_t(picture));

    return -1;
}

void mailer::save_files(bool all) {
    const std::vector<attachment>& there = m_letter->about.attachments;
    std::vector<int> which;

    if(there.empty()) return say("Nothing came with this mail");

    if(all) for(std::size_t i = 0; i < there.size(); i++) which.push_back(int(i));
    else if(const int one = chosen_file(); one >= 0) which.push_back(one);
    else if(there.size() == 1) which.push_back(0);
    else return say("Tab goes to one of the " + std::to_string(there.size()) + " that came with it, and S saves them all");

    const char* const home = std::getenv("HOME");
    if(!home || !*home) return say("There is no home to save it in", true);

    const std::string directory = std::string(home) + "/Downloads";

    begin(which.size() == 1 ? "Saving it" : "Saving them", [=, this, raw = m_raw, html = m_html](errand& e) {
        std::string last;

        for(const int i : which) {
            const attachment& a = there[std::size_t(i)];
            const std::string bytes = attached(*raw, html, i, e.box(raw->size() + 1024));

            if(e.cut->is_cut()) throw std::runtime_error("stopped");
            if(bytes.size() != a.size) throw std::runtime_error("what came out of the mail is not what it said there is");
            last = save(directory, file_name(a.name, a.type), bytes);
        }

        e.then = [=, this] { say(which.size() == 1 ? "Saved as ~/Downloads" + last.substr(directory.size()) : "Saved all " + std::to_string(which.size()) + " in ~/Downloads"); };
    });
}

/**
 * Have another program have the terminal, until it is done with it.
 * @param argv its name first, which is looked for in PATH if there is no "/" in it
 * @return its exit status, or -1 with what is wrong if it did not run or did not end by itself
 */
int mailer::lend(std::vector<std::string> words, std::string& wrong) {
    int status = 0, failed = 0;

    m_screen.aside([&] {
        // Ctrl-C there is for there.
        struct sigaction ignore = {}, was;
        ignore.sa_handler = SIG_IGN;
        sigaction(SIGINT, &ignore, &was);

        posix_spawnattr_t how;
        posix_spawnattr_init(&how);
        sigset_t all;
        sigemptyset(&all);
        sigaddset(&all, SIGINT);
        posix_spawnattr_setsigdefault(&how, &all);
        posix_spawnattr_setflags(&how, POSIX_SPAWN_SETSIGDEF);

        std::vector<char*> argv;
        for(std::string& w : words) argv.push_back(w.data());
        argv.push_back(nullptr);

        pid_t pid = -1;

        failed = ::posix_spawnp(&pid, argv[0], nullptr, &how, argv.data(), environ);
        posix_spawnattr_destroy(&how);

        if(!failed) while(::waitpid(pid, &status, 0) < 0 && errno == EINTR) {}

        sigaction(SIGINT, &was, nullptr);
    });

    m_screen.layout();
    size();

    if(failed || (WIFEXITED(status) && WEXITSTATUS(status) == 127)) wrong = "there is no " + words[0] + (failed ? ": " + std::string(std::strerror(failed)) : "");
    else if(!WIFEXITED(status)) wrong = words[0] + " did not end by itself";

    return wrong.empty() ? WEXITSTATUS(status) : -1;
}

/** Have jynx have a page, until whoever it is comes back. */
void mailer::browse(const std::string& url) {
    std::string wrong;
    lend({ m_from.browser, url }, wrong);
    if(!wrong.empty()) say("The link is not opened: " + wrong, true);
}

// -- Writing

namespace {

/** A directory of ours, that nobody else can look into, and gone with all that is in it. */
class nook {
public:
    nook() {
        const char* const t = std::getenv("TMPDIR");
        std::string name = std::string(t && *t ? t : "/tmp") + "/jicama-XXXXXX";

        if(!::mkdtemp(name.data())) throw std::runtime_error("no temporary directory: " + std::string(std::strerror(errno)));
        m_name = name;
    }

    ~nook() {
        // With what an editor has left in it.
        std::error_code e;
        std::filesystem::remove_all(m_name, e);
    }

    nook(const nook&) = delete;
    nook& operator=(const nook&) = delete;

    const std::string& name() const { return m_name; }

private:
    std::string m_name;
};

/** One that is to go with a mail. "~/" is the home of whoever writes it. */
std::string contents(const std::string& name) {
    const char* const home = std::getenv("HOME");
    const std::string path = name.compare(0, 2, "~/") == 0 && home ? home + name.substr(1) : name;

    std::error_code e;
    if(!std::filesystem::is_regular_file(path, e)) throw std::runtime_error("there is no such file");
    if(std::filesystem::file_size(path, e) > 100000000) throw std::runtime_error("it is far too large");

    std::ifstream in(path, std::ios::binary);
    std::string s((std::istreambuf_iterator<char>(in)), {});
    if(in.bad() || !in.is_open()) throw std::runtime_error("it cannot be read");

    return s;
}

}

/** @param answers the mail that is open, or chosen; or else a new one */
void mailer::write(bool answers, bool everybody) {
    const std::size_t at = m_at == place::letter ? find(m_uid) : m_mails.chosen();
    if(answers && at >= m_items.size()) return say("There is nothing to answer");

    outgoing out;
    try { out = outgoing_of(m_from.name); }
    catch(std::exception& e) { return say(plainly(e.what()), true); }

    const unsigned long uid = answers ? m_items[at].is.uid : 0, validity = m_validity;
    const std::time_t when = answers ? m_items[at].is.when : 0;
    const std::string folder = m_folder, key = answers ? folder + "\n" + std::to_string(validity) + "\n" + std::to_string(uid) : "";

    // One that was put aside is gone on with.
    if(const auto i = m_writing.find(key); i != m_writing.end()) {
        if(i->second->sending) return say("That one is being sent");
        return edit(i->second);
    }

    const std::shared_ptr<const std::string> have = answers && m_at == place::letter && m_raw && uid == m_uid ? m_raw : nullptr;
    const std::optional<std::string> known = m_called;

    begin(answers ? "Making an answer" : "Making a new one", [=, this](errand& e) {
        std::string raw;

        if(answers && !have) e.at(folder, false, [&](account& a) {
            if(a.validity() != validity) throw std::runtime_error("this folder is not what it was: c fetches the list again");
            raw = a.raw(uid);
        });

        // What they call themselves is in what they have sent. If that is not to
        // be had, they can write it.
        std::string called = known.value_or("");

        if(!known) try {
            std::string sent;
            std::vector<entry> last;

            e.at("", false, [&](account& a) { sent = a.place_for(account::use::sent); });
            e.at(sent, false, [&](account& a) { last = a.last(20); });

            std::vector<std::string> heads;
            for(const entry& x : last) heads.push_back(x.head);

            for(const summary& s : summaries(heads, e.box())) if(!s.from.name.empty() && util::iequals(s.from.address, out.address)) called = s.from.name;
        }
        catch(std::exception&) { if(e.cut->is_cut()) throw; }

        const net::party me{ called, out.address };
        const auto w = std::make_shared<writing>();

        if(answers) {
            const origin o = origin_of(have ? *have : raw, e.box());

            w->given = answer(o, me, everybody, when);
            w->uid = uid;
            w->validity = validity;
            w->folder = folder;
            w->id = o.id;
            w->references = o.references;

            const std::string from = o.from.empty() ? "nobody that it names" : o.from[0].address;
            if(!o.reply_to.empty() && std::none_of(o.reply_to.begin(), o.reply_to.end(), [&](const net::party& p) { return util::iequals(p.address, from); })) w->asked = from;
        }
        else w->given = new_mail(me);

        w->text = w->given;

        e.then = [=, this] {
            m_called = called;
            m_writing[key] = w;
            edit(w);
        };
    });
}

void mailer::edit(const std::shared_ptr<writing>& w) {
    if(m_at != place::review && m_at != place::help) m_back = m_at;

    std::string wrong;
    int status = -1;

    try {
        const nook dir;
        const std::string name = dir.name() + "/mail.eml";

        const int fd = ::open(name.c_str(), O_WRONLY | O_CREAT | O_EXCL, 0600);
        if(fd < 0) throw std::runtime_error("no temporary file: " + std::string(std::strerror(errno)));
        ::close(fd);

        { std::ofstream to(name, std::ios::binary); to << w->text << std::flush; if(!to) throw std::runtime_error("the temporary file could not be written"); }

        // As words, and not by a shell: "emacs -nw" is two.
        const char* const e = std::getenv("EDITOR");
        std::vector<std::string> argv;
        for(const std::string& word : util::tokenize(e ? e : "")) if(!word.empty()) argv.push_back(word);
        if(argv.empty()) argv = { "vi" };
        argv.push_back(name);

        status = lend(argv, wrong);

        if(status == 0) {
            std::ifstream from(name, std::ios::binary);
            if(!from) throw std::runtime_error("the editor has taken the file away");
            w->text = std::string((std::istreambuf_iterator<char>(from)), {});
        }
        else if(wrong.empty()) wrong = argv[0] + " ended with " + std::to_string(status);
    }
    catch(std::exception& e) { wrong = e.what(); }

    const auto forget = [&] { for(auto i = m_writing.begin(); i != m_writing.end(); ) i = i->second == w ? m_writing.erase(i) : std::next(i); };

    if(w->text == w->given) {
        forget();
        if(m_at == place::review) { m_at = m_back; size(); }
        return say(wrong.empty() ? "Nothing was written, and nothing is sent" : "Nothing is sent: " + plainly(wrong), !wrong.empty());
    }

    review(w);
    if(!wrong.empty()) say("This is how it was before: " + plainly(wrong), true);
}

void mailer::review(const std::shared_ptr<writing>& w) {
    w->read = read_written(w->text, contents);

    m_draft = w;
    m_review = std::make_shared<reader>(std::make_shared<const util::page::content>(to_be_sent(w->read, w->asked, w->before)));
    m_at = place::review;
    size();
}

void mailer::send() {
    const std::shared_ptr<writing> w = m_draft;
    if(!w->read.problems.empty()) return say("It cannot be sent like this: e goes back to it", true);

    outgoing out;
    std::string mail, copy;
    std::vector<std::string> to;

    try {
        out = outgoing_of(m_from.name);

        net::draft d = w->read.mail;
        d.answers = w->id;
        d.references = w->references;

        mail = copy = net::compose(d);
        to = w->read.recipients();

        // Who else it went to is in the copy, and nowhere else.
        std::string hidden;
        for(const net::party& p : w->read.bcc) hidden += (hidden.empty() ? "" : ", ") + p.address;
        if(!hidden.empty()) { util::Headers h; h.set("Bcc", hidden); copy = h.str() + mail; }
    }
    catch(std::exception& e) { return say("It cannot be sent like this: " + plainly(e.what()), true); }

    w->sending = true;

    const std::string whom = to[0] + (to.size() > 1 ? " and " + std::to_string(to.size() - 1) + " more" : ""), password = m_from.password, from = w->read.mail.from.address;
    const auto maybe = std::make_shared<bool>(false);

    change c;
    c.what = "Sending it to " + whom;
    c.undone = "Not sent";
    c.patience = 120;

    c.other = [=](errand& e) {
        net::smtp s(out.where);
        s.set_cutoff(e.cut);
        s.open(out.user, password);

        try { s.send(from, to, mail); }
        catch(net::smtp::maybe_sent&) { *maybe = true; throw; }

        s.quit();
    };

    c.then = [=, this] {
        for(auto i = m_writing.begin(); i != m_writing.end(); ) i = i->second == w ? m_writing.erase(i) : std::next(i);
        say("Sent to " + whom);

        if(!out.keeps_a_copy) {
            change k;
            k.what = "Keeping a copy of it";
            k.undone = "It was sent, but there is no copy of it";
            k.other = [copy](errand& e) {
                std::string folder;
                e.at("", false, [&](account& a) { folder = a.place_for(account::use::sent); });
                e.change(folder, 0, [&](account& a) { a.keep(folder, copy); });
            };
            enqueue(std::move(k));
        }

        if(w->uid) {
            change a;
            a.what = "Marking it as answered";
            a.undone = "It was sent, but what it answers is not marked";
            a.where = [w] { return std::pair(w->folder, w->validity); };
            a.work = [w](account& x) { x.mark_answered(w->uid); };
            enqueue(std::move(a));
        }
    };

    c.failed = [=, this] {
        w->sending = false;
        if(*maybe) m_changes_say = "It may have been sent, so look before you send it again";
        w->before = m_changes_say + ": " + m_changes_why + ".";
    };

    enqueue(std::move(c));

    m_at = m_back;
    size();
    say("Sending it to " + whom + "...");
}

/** Whom the first is for that somebody has written and not sent, or "". */
std::string mailer::unsent() const {
    for(const auto& [key, w] : m_writing) if(!w->sending) {
        const written_mail r = read_written(w->text, [](const std::string&) { return std::string(); });
        const std::vector<net::party>& to = r.mail.to.empty() ? r.mail.cc : r.mail.to;
        return to.empty() ? "nobody yet" : to[0].address;
    }

    return "";
}

void mailer::key_in_review(int c) {
    switch(c) {
    case 'y': return send();
    case 'e': return edit(m_draft);

    case terminal::LEFT: case 27: case terminal::BACKSPACE: case 127: case 8:
        m_at = m_back;
        size();
        return say(m_draft->uid ? "Put aside: r on that mail goes on with it" : "Put aside: m goes on with it");

    default: if(c > 32 && c < 127 && c != 'q' && c != '?') say(std::string("Nothing is done by ") + char(c) + ": y sends it, e goes back to it, Escape puts it aside");
    }
}

void mailer::follow() {
    if(m_page->unfold()) return;

    const std::string to = m_page->link();

    if(to.empty()) {
        if(m_page->link_number() >= 0) return say("s saves it in ~/Downloads");
        if(m_page->picture() >= 0) return look_at(m_page->picture());
        return say("Nothing is chosen: Tab goes to the next");
    }

    if(to.compare(0, 8, "https://") == 0 || to.compare(0, 7, "http://") == 0) return browse(to);

    say(to.compare(0, 7, "mailto:") == 0 ? "jicama does not write mail yet: " + to : "That is not something to open: " + to, true);
}

void mailer::next(int by) {
    // What is shown may have moved in the list, or be gone from it.
    for(std::size_t i = 0; i < m_items.size(); i++)
        if(m_items[i].is.uid == m_uid) m_mails.set(m_mails.rows(), i);

    if(m_mails.move(by)) open();
    else say(by > 0 ? "That was the last of them here" : "That was the first of them");
}

// -- Keys

void mailer::back() {
    say("");

    if(m_at == place::help) m_at = m_before;
    else if(m_at == place::source) m_at = place::letter;
    else if(m_at == place::letter) {
        // Or what was still on its way would have it open again.
        drop();
        m_at = place::list;
    }
    else if(m_at == place::folders) { if(m_loaded) m_at = place::list; }
    else if(!m_words.empty()) fetch(m_folder, "");
    else say("q leaves");

    size();
}

void mailer::asking(ask what) {
    m_ask = what;
    m_view.typing = true;
    m_view.asks = what == ask::search ? "Look for, on the server: " : "Look for, in this mail: ";
    m_view.typed.clear();
    m_view.caret = 0;
}

void mailer::key_in_line(int c) {
    std::string& s = m_view.typed;
    juanaco::input_history& past = m_ask == ask::search ? m_searches : m_finds;

    switch(c) {
    case terminal::UP: if(past.back(s)) m_view.caret = s.size(); return;
    case terminal::DOWN: if(past.forward(s)) m_view.caret = s.size(); return;
    case 27: m_view.typing = false; return;
    case '\r': case '\n': case terminal::ENTER: break;
    default: return browser::edit(c, s, m_view.caret);
    }

    m_view.typing = false;

    const std::string words = s;
    if(words.find_first_not_of(' ') == std::string::npos) return;

    past.sent(words);

    if(m_ask == ask::search) return fetch(m_folder, words);

    if(const std::size_t n = page().find(words)) say(std::to_string(page().finding()) + " of " + std::to_string(n) + ": " + words);
    else say("Not in this mail, or in what is folded away: " + words, true);
}

bool mailer::key_anywhere(int c) {
    if(m_at == place::list || m_at == place::letter) {
        const std::size_t at = m_at == place::letter ? find(m_uid) : m_mails.chosen();

        switch(c) {
        case 'd': away(account::use::trash); return true;
        case 'a': away(account::use::archive); return true;
        case 'U': bring_back(); return true;

        case 'r': write(true, false); return true;
        case 'R': write(true, true); return true;
        case 'm': write(false, false); return true;

        case 'u':
            if(at >= m_items.size()) return true;
            seen(m_items[at].is.uid, !m_items[at].is.seen);
            say(m_items[at].is.seen ? "Marked as read" : "Marked as not read");
            return true;
        }
    }

    switch(c) {
    case 'q':
        // What somebody has written is nowhere else.
        if(const std::string to = unsent(); !to.empty() && !m_sure) {
            m_sure = true;
            say("There is a mail to " + to + " that is not sent: q again leaves without it", true);
            return true;
        }

        m_leave = true;
        return true;
    case terminal::LEFT: case terminal::BACKSPACE: case 127: case 8: case 27: back(); return true;

    case '?':
        if(m_at == place::help) return true;
        if(!m_help) m_help = std::make_shared<reader>(std::make_shared<const util::page::content>(util::page::plain(HELP)));
        m_before = m_at;
        m_at = place::help;
        size();
        return true;
    }

    return false;
}

void mailer::key_in_list(int c) {
    // Past the last there are more, if the server has them.
    const auto on = [&](bool moved) {
        if(moved || m_at != place::list || m_items.empty()) return;
        if(m_words.empty() && m_items.size() < m_there) fetch(m_folder, "", true);
        else say("There are no more");
    };

    switch(c) {
    case terminal::DOWN: case 'j': on(list().move(1)); break;
    case terminal::UP: case 'k': list().move(-1); break;
    case ' ': case terminal::PAGE_ON: case 6: on(list().page(1)); break;
    case 'b': case terminal::PAGE_BACK: case 2: list().page(-1); break;
    case 'g': case terminal::HOME: list().home(); break;
    case 'G': case terminal::END: list().end(); break;

    case '\r': case '\n': case terminal::ENTER: case terminal::RIGHT:
        if(m_at == place::list) open();
        else if(!m_names.empty()) fetch(m_names[m_folders.chosen()], "");
        break;

    case '/': if(m_at == place::list) asking(ask::search); break;
    case 'o': if(m_at == place::list) folders(); break;
    case 'c': if(m_at == place::list) fetch(m_folder, m_words); else folders(); break;

    default: if(c > 32 && c < 127) say(std::string("Nothing is done by ") + char(c) + ": ? says what is");
    }
}

void mailer::key_in_page(int c) {
    reader& r = page();

    // In a mail they are for the next mail, as they are in the list. What is no
    // mail has no next, and there they are for a line, as in jynx.
    if(m_at == place::letter && (c == 'j' || c == 'k')) return next(c == 'j' ? 1 : -1);

    switch(c) {
    case ' ': case terminal::PAGE_ON: case 6: r.page(1); return;
    case 'b': case terminal::PAGE_BACK: case 2: r.page(-1); return;
    case 'j': case terminal::DOWN: r.scroll(1); return;
    case 'k': case terminal::UP: r.scroll(-1); return;
    case 'g': case terminal::HOME: r.home(); return;
    case 'G': case terminal::END: r.end(); return;
    case '>': r.sideways(16); return;
    case '<': r.sideways(-16); return;
    }

    if(m_at == place::help) return;
    if(m_at == place::review) return key_in_review(c);

    switch(c) {
    case 'v': return source();
    case '/': return asking(ask::words);

    case 'n': case 'N':
        if(r.again(c == 'n')) say(std::to_string(r.finding()) + " of " + std::to_string(r.found()));
        else say("Nothing is being looked for: / does that");
        return;
    }

    if(m_at == place::source) {
        if(c > 32 && c < 127) say(std::string("Nothing is done here by ") + char(c) + ": Left goes back to the mail");
        return;
    }

    switch(c) {
    case '\t': if(!r.next()) say("No more links"); break;
    case terminal::BACK_TAB: if(!r.previous()) say("No links before this"); break;
    case '\r': case '\n': case terminal::ENTER: follow(); break;
    case 'z': r.unfold_all(); break;
    case 't': show(m_raw, m_uid, !m_html); break;
    case 's': save_files(false); break;
    case 'S': save_files(true); break;

    case 'i':
        if(r.picture() >= 0) look_at(r.picture());
        else say("No picture is chosen: Tab goes to the next");
        break;

    default: if(c > 32 && c < 127) say(std::string("Nothing is done by ") + char(c) + ": ? says what is");
    }
}

void mailer::key(int c) {
    m_keys++;

    if(m_view.typing) return key_in_line(c);

    // Whatever else it would do, there is something to be stopped.
    if(c == 27 && m_errand) {
        drop();
        return say(m_loaded ? "Stopped" : "Stopped: c tries again");
    }

    say("");
    if(c != 'q') m_sure = false;

    if(m_at == place::review && c != 'q' && c != '?') return key_in_page(c);
    if(key_anywhere(c)) return;
    if(in_list()) key_in_list(c);
    else key_in_page(c);
}

void mailer::click() {
    if(m_view.typing) return;

    int row = m_screen.clicked_row(), column = m_screen.clicked_column();

    if(in_list()) {
        const int at = m_screen.row_at(row);
        if(at >= 0 && list().choose(std::size_t(at))) key_in_list('\r');
    }
    else if(m_at == place::letter && m_screen.on_page(row, column, m_view) && m_page->choose(std::size_t(row), std::size_t(column))) follow();
}

// -- The screen

void mailer::size() {
    m_mails.size(m_screen.page_rows());
    m_folders.size(m_screen.page_rows());

    for(const auto& r : { m_page, m_help, m_review, m_source }) if(r) r->size(m_screen.page_columns(false), m_screen.page_rows(), m_screen.page_room(false));
}

void mailer::draw() {
    const std::string folder = clean(account::spelled(m_folder)), name = "  ·  " + clean(m_from.name);
    const std::string where = (m_words.empty() ? "" : "\"" + clean(m_words) + "\" in ") + folder + name;
    const std::size_t all = m_words.empty() ? std::max(m_there, m_items.size()) : m_items.size();
    const item* const one = m_at == place::list && !m_items.empty() ? &m_items[m_mails.chosen()] : nullptr;

    // Whatever somebody calls themselves, this is the address that they give.
    const auto whose = [](const person& p) { return p.address.empty() ? "It does not say who it is from" : p.address; };

    m_view.warns = false;
    m_view.at.clear();

    if(m_errand) m_view.says = clean(m_errand->what) + "... " + std::to_string(std::max(0L, m_waited)) + "s   Escape stops";
    else if(!m_says.empty()) { m_view.says = m_says; m_view.warns = m_warns; }
    else if(one) m_view.says = whose(one->says.from);
    else if(m_at == place::letter) {
        const int picture = m_page->picture();

        m_view.says = m_page->link_number() >= 0 && m_page->link().empty() ? "s saves it in ~/Downloads" : !m_page->link().empty() ? m_page->link() + (picture >= 0 && m_letter->pictures.at(std::size_t(picture)) >= 0 ? "   " + about_picture(picture) : "")
            : picture >= 0 ? about_picture(picture) : whose(m_letter->about.from) + (m_letter->warning.empty() ? "" : "   " + m_letter->warning);
        m_view.warns = !m_letter->warning.empty() && m_page->link_number() < 0 && picture < 0;
    }
    else if(m_at == place::review) {
        const std::size_t n = m_draft->read.problems.empty() ? m_draft->read.recipients().size() : 0;

        m_view.says = n ? "y sends it to " + (n == 1 ? std::string("this address") : "these " + std::to_string(n) + " addresses") + ", e goes back to it, Escape puts it aside"
            : "It cannot be sent like this: e goes back to it, Escape puts it aside";
        m_view.warns = !n;
    }
    else m_view.says = m_at == place::list ? "" : "Left goes back";

    if(in_list()) {
        if(m_at == place::folders) m_view.title = "Folders" + name;
        else if(!m_words.empty()) m_view.title = where + "   " + std::to_string(m_items.size()) + " found";
        else m_view.title = where + (m_loaded ? "   " + std::to_string(m_unread) + " unread" : "");

        if(!list().empty()) m_view.at = std::to_string(list().chosen() + 1) + " of " +
            std::to_string(m_at == place::list ? all : list().rows().size()) + "   ";
        m_view.at += "? help";

        m_screen.draw_list(list(), m_view, m_loaded || m_at == place::folders ? "There is nothing here." : "");
        return;
    }

    const reader& r = page();
    const std::size_t rows = r.rows(), below = r.below();

    // What it is about is at the top of the mail, all of it. Here is which it is.
    m_view.title = m_at == place::help ? "jicama" : m_at == place::review ? "Not sent yet" + name : (m_at == place::source ? "Source   " : "") + where + "   " + std::to_string(m_mails.chosen() + 1) + " of " + std::to_string(all);
    m_view.at = rows <= m_screen.page_rows() ? "" : !below ? "end   " : std::to_string((rows - below) * 100 / rows) + "%   ";
    m_view.at += "? help";

    m_screen.draw(r, m_view);
}

int mailer::run() {
    size();
    fetch(m_folder, "");

    while(!m_leave && !g_leave) {
        if(m_dirty) draw();

        const int c = m_screen.key();

        m_dirty = c != terminal::NONE;

        if(m_errand) {
            bool done;

            {
                std::lock_guard<std::mutex> hold(m_errand->lock);
                done = m_errand->done;
            }

            if(done) {
                arrived();
                m_dirty = true;
            }
            else {
                const long waited = long(std::chrono::duration_cast<std::chrono::seconds>(std::chrono::steady_clock::now() - m_since).count());

                if(waited != m_waited) m_dirty = true;
                m_waited = waited;
            }
        }

        if(m_changing && is_done(m_changing)) {
            changed();
            m_dirty = true;
        }

        if(c == terminal::NONE) continue;

        if(c == terminal::RESIZE) {
            m_screen.layout();
            size();
        }
        else if(c == terminal::WHEEL_UP || c == terminal::WHEEL_DOWN) {
            const int by = m_screen.turned(c);

            if(in_list()) list().move(by);
            else page().scroll(by);
        }
        else if(c == terminal::CLICK) click();
        else key(c);
    }

    drop();

    const bool all = finish();
    const std::size_t left = m_changes.size();

    m_screen.leave();

    if(all) return 0;

    if(m_changing) m_changing->drop();
    std::cerr << "jicama: " << left << (left == 1 ? " change was" : " changes were") << " not finished, and may or may not be done\n";

    return 1;
}

}

int go(const start& from, bool colour, bool mouse) {
    // To be left by the front door, so that the terminal is given back.
    struct sigaction sa = {};
    sa.sa_handler = on_signal;

    for(const int s : { SIGINT, SIGTERM, SIGHUP }) sigaction(s, &sa, 0);

    int status;

    {
        mailer m(from, colour, mouse);
        status = m.run();
    }

    // They have been told to stop, which one that is looking up a name does not
    // hear. It would be using what exit() takes apart, and there is nothing here
    // to be put away.
    for(int i = 0; i < 20 && g_running; i++) std::this_thread::sleep_for(std::chrono::milliseconds(10));

    if(g_running) {
        std::fflush(stdout);
        std::_Exit(status);
    }

    return status;
}

}
}
}
