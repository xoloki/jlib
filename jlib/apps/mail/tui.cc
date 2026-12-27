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

#include <jlib/sys/box.hh>
#include <jlib/sys/cutoff.hh>
#include <jlib/util/page.hh>

#include <atomic>
#include <chrono>
#include <csignal>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <functional>
#include <memory>
#include <mutex>
#include <optional>
#include <set>
#include <thread>
#include <vector>

#include <spawn.h>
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
    "  r                look for new mail\n"
    "  Left, Escape     back: from what was looked for, or from the folders\n"
    "\n"
    "  Going past the last fetches more that are older.\n"
    "\n"
    "In a mail\n"
    "  Space, PgDn      a screen on              b, PgUp        a screen back\n"
    "  Down, j          a line on                Up, k          a line back\n"
    "  g, Home          the top                  G, End         the end\n"
    "  Tab              the next link            Shift-Tab      the one before\n"
    "  Enter            open the link, in jynx; or what is folded\n"
    "  z                open all that is quoted, or close it\n"
    "  i                show the picture that is chosen, if it came with the mail\n"
    "  t                the plain text of it, or the page that it is\n"
    "  /                words in this mail       n, N           the next, the one before\n"
    "  J, K             the next mail in the list, or the one before\n"
    "  >, <             along, for what is too wide\n"
    "  Left, Escape     back to the list\n"
    "\n"
    "  ?                this                     q              leave\n"
    "\n"
    "Nothing is changed on the server, not even what has been read, and nothing\n"
    "that a mail has somewhere else is fetched. The bottom line has the address a\n"
    "mail says it is from, whatever name is with it, and where a link goes.\n";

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
    for(const std::string& layer : { "imap4 exception: ", "jlib::net::imap::error: ", "image error: ", "box error: ", "socket exception: " })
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
    void at(const std::string& folder, bool afresh, F f) {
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

                if(!folder.empty() && (afresh || c->folder != folder)) {
                    c->folder.clear();
                    c->at.enter(folder);
                    c->folder = folder;
                }

                f(c->at);
                return;
            }
            catch(std::exception&) {
                std::lock_guard<std::mutex> hold(lock);
                on.reset();

                // One that was left alone for a while has been hung up on.
                if(!old || again || cut->is_cut()) throw;
            }
        }
    }

    elsewhere box() const {
        return [cut = cut](const std::string& name, const std::string& input) {
            sys::box::limits most;
            most.memory = memory_for(input.size());

            // A page of the most text there may be, or a picture, is well under this.
            most.output = std::size_t(16) << 20;

            return sys::box::run(name, input, most, cut.get());
        };
    }
};

class mailer {
public:
    mailer(const start& from, bool colour, bool mouse) : m_from(from), m_screen(colour, mouse) {}

    int run();

private:
    enum class place { list, folders, letter, help };
    enum class ask { nothing, search, words };

    /** Have something done, and be told. What was waited for before is not wanted any more. */
    void begin(const std::string& what, std::function<void(errand&)> work);
    void drop();
    void arrived();

    void fetch(const std::string& folder, const std::string& words, std::size_t before = 0);
    void fetched(const std::string& folder, const std::string& words, std::vector<item> found, std::size_t before);
    void folders();
    void open();
    void show(const std::shared_ptr<const std::string>& raw, unsigned long uid, bool html);
    void shown(letter l, const std::shared_ptr<const std::string>& raw, unsigned long uid, bool html);
    void follow();
    void look_at(int picture);
    void browse(const std::string& url);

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
    bool in_list() const { return m_at == place::list || m_at == place::folders; }
    void size();
    void draw();
    void say(const std::string& s, bool warns = false) { m_says = s; m_warns = warns; }
    std::string about_picture(int which);

    const start m_from;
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
    bool m_loaded = false;

    // -- The mail
    std::shared_ptr<const std::string> m_raw;
    unsigned long m_uid = 0;
    bool m_html = true;
    std::shared_ptr<letter> m_letter;
    std::shared_ptr<reader> m_page, m_help;

    std::string m_says;
    bool m_warns = false;

    ask m_ask = ask::nothing;
    juanaco::input_history m_searches, m_finds;

    bool m_dirty = true;
    bool m_leave = false;
};

// -- What is waited for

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
    g_running++;

    const auto end = [](errand& e, const std::string& error) {
        std::lock_guard<std::mutex> hold(e.lock);
        e.error = error;
        e.done = true;
    };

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

/** @param before so many there are already, and these are to come after them */
void mailer::fetch(const std::string& folder, const std::string& words, std::size_t before) {
    begin(!words.empty() ? "Looking for " + words : before ? "Fetching more" : "Fetching " + account::spelled(folder), [=, this](errand& e) {
        std::vector<entry> all;
        unsigned long validity = 0;
        std::size_t unread = 0, there = 0;

        e.at(folder, !before, [&](account& a) {
            all = words.empty() ? a.last(SOME, before) : a.with(words, MOST_FOUND);
            validity = a.validity();
            there = a.size();
            if(!before) unread = a.unread();
        });

        std::vector<std::string> heads;
        for(const entry& x : all) heads.push_back(x.head);

        const std::vector<summary> says = summaries(heads, e.box());
        std::vector<item> found;

        for(std::size_t i = all.size(); i-- > 0; ) found.push_back({ all[i], says[i] });

        // The loop's from here on, and it is the loop that does it.
        e.then = [=, this] {
            if(before && validity != m_validity) return fetch(folder, words);

            m_validity = validity;
            m_there = there;
            if(!before) m_unread = unread;
            fetched(folder, words, found, before);
        };
    });
}

void mailer::fetched(const std::string& folder, const std::string& words, std::vector<item> found, std::size_t before) {
    const bool same = m_loaded && folder == m_folder && words == m_words;
    const unsigned long was = same && !m_items.empty() ? m_items[m_mails.chosen()].is.uid : 0;
    const std::size_t had = m_items.size();

    if(before) {
        std::set<unsigned long> known;
        for(const item& i : m_items) known.insert(i.is.uid);
        for(item& i : found) if(!known.count(i.is.uid)) m_items.push_back(std::move(i));
    }
    else m_items = std::move(found);

    m_folder = folder;
    m_words = words;
    m_loaded = true;
    m_at = place::list;

    std::vector<listing::row> rows;
    std::size_t chosen = same ? m_mails.chosen() : 0;
    const std::time_t now = std::time(nullptr);

    for(std::size_t i = 0; i < m_items.size(); i++) {
        const item& x = m_items[i];

        rows.push_back({ x.says.from.name.empty() ? x.says.from.address : x.says.from.name,
                         x.says.subject.empty() ? "(no subject)" : x.says.subject, when(x.is.when, now), !x.is.seen });

        // The same mail, wherever it is now. But who is at the top stays there, to see what is new.
        if(was && x.is.uid == was && (before || m_mails.chosen())) chosen = i;
    }

    // They went past the last, to the first of these.
    if(before) {
        if(m_items.size() > had) chosen = had;
        else say("There are no more");
    }

    m_mails.set(std::move(rows), chosen);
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

    begin("Fetching it", [=, this](errand& e) {
        std::string raw;

        e.at(folder, false, [&](account& a) {
            // Another mail's, if the folder has been made again since.
            if(a.validity() != validity) throw std::runtime_error("this folder is not what it was: r fetches the list again");
            raw = a.raw(uid);
        });

        const auto kept = std::make_shared<const std::string>(std::move(raw));
        const auto l = std::make_shared<letter>(mail::open(*kept, html, e.box()));

        e.then = [=, this] { shown(*l, kept, uid, html); };
    });
}

/** The same one again, as text or as a page. */
void mailer::show(const std::shared_ptr<const std::string>& raw, unsigned long uid, bool html) {
    begin(html ? "Making a page of it" : "Making text of it", [=, this](errand& e) {
        const auto l = std::make_shared<letter>(mail::open(*raw, html, e.box()));

        e.then = [=, this] { shown(*l, raw, uid, html); };
    });
}

void mailer::shown(letter l, const std::shared_ptr<const std::string>& raw, unsigned long uid, bool html) {
    m_letter = std::make_shared<letter>(std::move(l));
    m_raw = raw;
    m_uid = uid;
    m_html = html;
    m_page = std::make_shared<reader>(std::shared_ptr<const util::page::content>(m_letter, &m_letter->page));
    m_at = place::letter;
    size();
}

// -- In a mail

std::string mailer::about_picture(int which) {
    const int part = m_letter->pictures.at(std::size_t(which));

    if(part >= 0) return m_page->is_open(which) ? "i closes the picture" : "i shows the picture, which came with the mail";

    return "This picture is not in the mail, and is not fetched: " + m_letter->page.pictures.at(std::size_t(which)).url;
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

/** Have jynx have the terminal, until whoever it is comes back. */
void mailer::browse(const std::string& url) {
    std::string wrong;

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

        std::string name = m_from.browser, to = url;
        char* argv[] = { name.data(), to.data(), nullptr };
        pid_t pid = -1;

        // Found by PATH if it has no "/" in it.
        const int failed = ::posix_spawnp(&pid, name.c_str(), nullptr, &how, argv, environ);
        posix_spawnattr_destroy(&how);

        int status = 0;

        if(failed) wrong = "there is no jynx to open it with: " + std::string(std::strerror(failed));
        else {
            while(::waitpid(pid, &status, 0) < 0 && errno == EINTR) {}
            if(WIFEXITED(status) && WEXITSTATUS(status) == 127) wrong = "there is no jynx to open it with";
        }

        sigaction(SIGINT, &was, nullptr);
    });

    m_screen.layout();
    size();
    if(!wrong.empty()) say(wrong, true);
}

void mailer::follow() {
    if(m_page->unfold()) return;

    const std::string to = m_page->link();

    if(to.empty()) {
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
    else if(m_at == place::letter) m_at = place::list;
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

    if(const std::size_t n = m_page->find(words)) say(std::to_string(m_page->finding()) + " of " + std::to_string(n) + ": " + words);
    else say("Not in this mail, or in what is folded away: " + words, true);
}

bool mailer::key_anywhere(int c) {
    switch(c) {
    case 'q': m_leave = true; return true;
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
        if(m_words.empty() && m_items.size() < m_there) fetch(m_folder, "", m_items.size());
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
    case 'r': if(m_at == place::list) fetch(m_folder, m_words); else folders(); break;

    default: if(c > 32 && c < 127) say(std::string("Nothing is done by ") + char(c) + ": ? says what is");
    }
}

void mailer::key_in_page(int c) {
    reader& r = m_at == place::help ? *m_help : *m_page;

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

    switch(c) {
    case '\t': if(!r.next()) say("No more links"); break;
    case terminal::BACK_TAB: if(!r.previous()) say("No links before this"); break;
    case '\r': case '\n': case terminal::ENTER: follow(); break;
    case 'z': r.unfold_all(); break;
    case 't': show(m_raw, m_uid, !m_html); break;
    case 'J': next(1); break;
    case 'K': next(-1); break;
    case '/': asking(ask::words); break;

    case 'i':
        if(r.picture() >= 0) look_at(r.picture());
        else say("No picture is chosen: Tab goes to the next");
        break;

    case 'n': case 'N':
        if(r.again(c == 'n')) say(std::to_string(r.finding()) + " of " + std::to_string(r.found()));
        else say("Nothing is being looked for: / does that");
        break;

    default: if(c > 32 && c < 127) say(std::string("Nothing is done by ") + char(c) + ": ? says what is");
    }
}

void mailer::key(int c) {
    if(m_view.typing) return key_in_line(c);

    // Whatever else it would do, there is something to be stopped.
    if(c == 27 && m_errand) {
        drop();
        return say(m_loaded ? "Stopped" : "Stopped: r tries again");
    }

    say("");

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

    for(const auto& r : { m_page, m_help }) if(r) r->size(m_screen.page_columns(false), m_screen.page_rows(), m_screen.page_room(false));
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

        m_view.says = !m_page->link().empty() ? m_page->link() + (picture >= 0 && m_letter->pictures.at(std::size_t(picture)) >= 0 ? "   " + about_picture(picture) : "")
            : picture >= 0 ? about_picture(picture) : whose(m_letter->about.from);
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

    const reader& r = m_at == place::help ? *m_help : *m_page;
    const std::size_t rows = r.rows(), below = r.below();

    // What it is about is at the top of the mail, all of it. Here is which it is.
    m_view.title = m_at == place::help ? "jicama" : where + "   " + std::to_string(m_mails.chosen() + 1) + " of " + std::to_string(all);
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

        if(c == terminal::NONE) continue;

        if(c == terminal::RESIZE) {
            m_screen.layout();
            size();
        }
        else if(c == terminal::WHEEL_UP || c == terminal::WHEEL_DOWN) {
            const int by = m_screen.turned(c);

            if(in_list()) list().move(by);
            else (m_at == place::help ? *m_help : *m_page).scroll(by);
        }
        else if(c == terminal::CLICK) click();
        else key(c);
    }

    drop();
    m_screen.leave();

    return 0;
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
