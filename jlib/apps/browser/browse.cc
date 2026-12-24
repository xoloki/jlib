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

#include <jlib/apps/browser/browse.hh>
#include <jlib/apps/browser/open.hh>
#include <jlib/apps/browser/reader.hh>
#include <jlib/apps/browser/screen.hh>
#include <jlib/apps/harness/input.hh>

#include <jlib/util/URL.hh>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <csignal>
#include <cstdio>
#include <cstdlib>
#include <exception>
#include <mutex>
#include <thread>
#include <vector>

namespace jlib {
namespace apps {
namespace browser {

namespace page = util::page;
namespace web = net::web;

namespace {

const char* const HELP_URL = "jynx:help";
const char* const START_URL = "jynx:start";

/** One of the two that are ours, and nowhere that anybody has been. */
bool ours(const std::string& url) { return url.compare(0, 5, "jynx:") == 0; }

const char* const HELP =
    "Reading\n"
    "  space, PgDn      a screen on              b, PgUp        a screen back\n"
    "  Down, j          a line on                Up, k          a line back\n"
    "  g, Home          the top                  G, End         the end\n"
    "  >, <             along, for wide code     c              the contents\n"
    "\n"
    "Links and menus\n"
    "  Tab              the next                 Shift-Tab      the one before\n"
    "  Enter            follow the link, or open the menu; so does a click\n"
    "  z                open all the menus, or close them\n"
    "\n"
    "Going places\n"
    "  o                a new address            e              change this one\n"
    "  Left, Backspace  back                     Right          forward\n"
    "  r                again, from the site     Escape         stop waiting for it\n"
    "\n"
    "Looking for something\n"
    "  /                words in this page       n, N           the next, the one before\n"
    "\n"
    "  ?                this                     q              leave\n"
    "\n"
    "A menu, a header or a footer is one row until it is opened. Holding Shift, or\n"
    "Option on a Mac, lets the mouse select text.\n";

/** How far from the one that is shown a page is kept, and not fetched again. */
const std::size_t KEPT = 20;

volatile std::sig_atomic_t g_leave = 0;

void on_signal(int) { g_leave = 1; }

/** How many fetches have not come back, wanted or not. */
std::atomic<int> g_running{0};

/** One fetch, which outlives any interest in it. */
struct errand {
    std::string url;

    std::mutex lock;
    bool done = false;
    web::page page;
    std::string error;
};

/** An error without the names of what it came through on its way here. */
std::string plainly(std::string s) {
    for(const std::string& layer : { "web error: ", "http error: ", "socket exception: " })
        if(s.compare(0, layer.size(), layer) == 0) s.erase(0, layer.size());

    return s;
}

std::shared_ptr<errand> send(const std::string& url, const web::options& o) {
    auto e = std::make_shared<errand>();

    e->url = url;
    g_running++;

    try {
        std::thread([e, o] {
            web::page p;
            std::string error;

            try { p = open(e->url, o); }
            catch(std::exception& x) { error = plainly(x.what()); }

            {
                std::lock_guard<std::mutex> hold(e->lock);

                e->page = std::move(p);
                e->error = std::move(error);
                e->done = true;
            }

            g_running--;
        }).detach();
    }
    catch(std::exception& x) {
        g_running--;
        e->error = x.what();
        e->done = true;
    }

    return e;
}

/** A page of our own, about there not being one. */
web::page about(const std::string& url, const std::string& title, const std::vector<std::string>& says) {
    web::page p;

    p.url = url;
    p.content.where = url;
    p.content.title = title;

    page::block h;
    h.type = page::block::kind::heading;
    h.level = 1;
    h.text.push_back({ title, page::PLAIN, -1 });
    p.content.blocks.push_back(std::move(h));

    for(const std::string& s : says) {
        page::block b;
        b.text.push_back({ s, page::PLAIN, -1 });
        b.apart = true;
        p.content.blocks.push_back(std::move(b));
    }

    return p;
}

std::string host_of(const std::string& url) {
    const std::size_t at = url.find("://");

    if(at == std::string::npos) return url;

    const std::string host = url.substr(at + 3, url.find_first_of("/?#", at + 3) - at - 3);

    return host.empty() ? url : host;
}

std::string without_fragment(const std::string& url) { return url.substr(0, url.find('#')); }

std::string fragment(const std::string& url) {
    const std::size_t at = url.find('#');

    return at == std::string::npos ? "" : url.substr(at + 1);
}

class browser {
public:
    browser(const web::options& o, bool colour, bool mouse) : m_o(o), m_screen(colour, mouse) {}

    int run(const start& from);

private:
    /** Somewhere that has been gone to. */
    struct visit {
        std::string url;
        std::shared_ptr<const web::page> page;  ///< what came; null if let go
        std::shared_ptr<reader> view;
        reader::place at;
        bool refused = false;       ///< view is what we say and not what came
    };

    enum class want { go, again, back };
    enum class ask { nothing, address, words };

    visit made(const std::string& url, web::page p);

    void fetch(const std::string& url, want w, std::size_t which = 0);
    void arrived();
    void go(const std::string& url);
    void push(visit v);
    void forget();
    void to(std::size_t which);
    void follow();
    void anyway();

    void key(int c);
    void key_in_contents(int c);
    void key_in_line(int c);
    void asking(ask what, const std::string& with);
    void answered();
    void open_contents();

    void size();
    void draw();
    void say(const std::string& s, bool warns = false) { m_says = s; m_warns = warns; }

    reader& view() { return *m_visits[m_at].view; }

    web::options m_o;
    screen m_screen;
    screen::view m_view;

    std::vector<visit> m_visits;
    std::size_t m_at = 0;

    std::shared_ptr<errand> m_errand;
    want m_want = want::go;
    std::size_t m_which = 0;
    std::chrono::steady_clock::time_point m_since;
    long m_waited = -1;

    std::string m_says;
    bool m_warns = false;

    ask m_ask = ask::nothing;
    juanaco::input_history m_addresses, m_searches;

    bool m_dirty = true;
    bool m_leave = false;
};

browser::visit browser::made(const std::string& url, web::page p) {
    visit v;

    v.url = p.url.empty() ? url : p.url;
    v.refused = !p.refused.empty();
    v.page = std::make_shared<const web::page>(std::move(p));

    if(v.refused) {
        const web::page says = about(v.url, host_of(v.url) + " refused", {
            "What it says is: " + v.page->refused + ".",
            "Some sites want a browser that runs scripts, or none that is a program. jynx does not pretend to be "
            "another one.",
            "a shows what it sent instead of the page."
        });

        v.view = std::make_shared<reader>(std::make_shared<const page::content>(says.content));
    }
    else {
        // The page's own, and kept for as long as it is.
        v.view = std::make_shared<reader>(std::shared_ptr<const page::content>(v.page, &v.page->content));
    }

    return v;
}

// -- Going to places

void browser::fetch(const std::string& url, want w, std::size_t which) {
    m_errand = send(url, m_o);
    m_want = w;
    m_which = which;
    m_since = std::chrono::steady_clock::now();
    m_waited = -1;
    say("");
}

void browser::push(visit v) {
    // It is for a place in a list that is about to be another list.
    if(m_want != want::go) m_errand.reset();

    if(!m_visits.empty()) {
        m_visits[m_at].at = view().where();
        m_visits.resize(m_at + 1);

        if(ours(m_visits[m_at].url)) m_visits.pop_back();
    }

    m_visits.push_back(std::move(v));
    m_at = m_visits.size() - 1;

    forget();
    size();
}

void browser::forget() {
    for(std::size_t i = 0; i < m_visits.size(); i++) {
        visit& v = m_visits[i];

        if((i > m_at ? i - m_at : m_at - i) <= KEPT || v.url.compare(0, 4, "http") != 0) continue;

        v.page.reset();
        v.view.reset();
    }
}

void browser::arrived() {
    std::shared_ptr<errand> e;
    e.swap(m_errand);

    const std::string name = fragment(e->url);

    if(!e->error.empty()) {
        // Where there is something to go on reading, that is not taken away.
        if(m_visits[m_at].url == START_URL)
            push(made(e->url, about(e->url, "There is no page", { e->error, "r tries again, and o goes somewhere else." })));
        else
            say(e->error, true);

        return;
    }

    visit v = made(e->url, std::move(e->page));

    const bool refused = v.refused;
    const web::page& p = *v.page;

    if(p.scripts) say("There is next to nothing in this page until its scripts are run, and jynx does not run them.", true);
    else if(p.status >= 400 && !refused) say(host_of(v.url) + " answered " + std::to_string(p.status), true);

    if(m_want == want::go) {
        push(std::move(v));

        const std::string at = fragment(m_visits[m_at].url);

        if(!at.empty() && !refused) view().go_to(at);
    }
    else {
        const reader::place at = m_which == m_at && m_visits[m_at].view ? view().where() : m_visits[m_which].at;

        if(m_which != m_at && m_visits[m_at].view) m_visits[m_at].at = view().where();

        m_visits[m_which] = std::move(v);
        m_at = m_which;
        forget();
        size();
        view().go(at);
    }
}

void browser::go(const std::string& url) {
    if(url.empty()) return;

    const std::string scheme = url.substr(0, url.find(':'));

    if(scheme != "http" && scheme != "https" && scheme != "file") {
        say(url + " is not something jynx opens", true);
        return;
    }

    const std::string here = m_visits.empty() ? "" : m_visits[m_at].url;

    if(!here.empty() && url.find('#') != std::string::npos && without_fragment(url) == without_fragment(here) &&
       !m_visits[m_at].refused) {
        visit v = m_visits[m_at];

        v.url = url;
        push(std::move(v));

        if(!view().go_to(fragment(url))) say("There is nothing called " + fragment(url) + " in this page", true);
        return;
    }

    fetch(url, want::go);
}

void browser::to(std::size_t which) {
    m_errand.reset();

    if(!m_visits[which].view) {
        fetch(m_visits[which].url, want::back, which);
        return;
    }

    m_visits[m_at].at = view().where();
    m_at = which;
    forget();
    size();
    view().go(m_visits[m_at].at);
}

void browser::follow() {
    if(view().unfold()) return;

    const std::string to = view().link();

    if(to.empty()) {
        say("No link is chosen: Tab goes to the next");
        return;
    }

    // A page may say where to go next, but not to look on this machine.
    if(to.compare(0, 5, "file:") == 0 && m_visits[m_at].url.compare(0, 5, "file:") != 0) {
        say("That is a file on this machine, and the page is not: " + to, true);
        return;
    }

    go(to);
}

void browser::anyway() {
    visit& v = m_visits[m_at];

    if(!v.refused) return;

    v.refused = false;
    v.view = std::make_shared<reader>(std::shared_ptr<const page::content>(v.page, &v.page->content));
    size();
}

// -- Keys

void browser::asking(ask what, const std::string& with) {
    m_ask = what;
    m_view.typing = true;
    m_view.asks = what == ask::address ? "Go to: " : "Look for: ";
    m_view.typed = with;
    m_view.caret = with.size();
}

void browser::answered() {
    const ask was = m_ask;
    const std::string typed = m_view.typed;

    m_ask = ask::nothing;
    m_view.typing = false;

    if(typed.find_first_not_of(' ') == std::string::npos) return;

    if(was == ask::address) {
        m_addresses.sent(typed);

        // Opened by whoever is typing, a file here as well.
        go(as_url(typed));
        return;
    }

    m_searches.sent(typed);

    if(const std::size_t n = view().find(typed)) say(std::to_string(view().finding()) + " of " + std::to_string(n) + ": " + typed);
    else say("Not in this page, or in what is folded away: " + typed, true);
}

void browser::key_in_line(int c) {
    std::string& s = m_view.typed;
    std::size_t& at = m_view.caret;

    const auto cut = [&](std::size_t from) {
        s.erase(from, at - from);
        at = from;
    };

    const auto before = [&] {
        std::size_t i = at;
        while(i > 0 && (s[--i] & 0xc0) == 0x80) {}
        return i;
    };

    const auto after = [&] {
        std::size_t i = at;
        if(i < s.size()) i++;
        while(i < s.size() && (s[i] & 0xc0) == 0x80) i++;
        return i;
    };

    juanaco::input_history& past = m_ask == ask::address ? m_addresses : m_searches;

    switch(c) {
    case '\r': case '\n': case terminal::ENTER: answered(); break;

    case 27:
        m_ask = ask::nothing;
        m_view.typing = false;
        break;

    case terminal::BACKSPACE: case 127: case 8: cut(before()); break;
    case terminal::DELETE: s.erase(at, after() - at); break;
    case terminal::LEFT: case 2: at = before(); break;
    case terminal::RIGHT: case 6: at = after(); break;
    case terminal::HOME: case 1: at = 0; break;
    case terminal::END: case 5: at = s.size(); break;
    case terminal::WORD_LEFT: at = juanaco::word_left(s, at); break;
    case terminal::WORD_RIGHT: at = juanaco::word_right(s, at); break;
    case terminal::WORD_RUBOUT: cut(juanaco::word_left(s, at)); break;
    case 23: cut(juanaco::rubout_left(s, at)); break;
    case 21: cut(0); break;
    case 11: s.erase(at); break;
    case terminal::UP: if(past.back(s)) at = s.size(); break;
    case terminal::DOWN: if(past.forward(s)) at = s.size(); break;

    default:
        if(c >= 32 && c < 256) s.insert(at++, 1, char(c));
    }
}

void browser::open_contents() {
    m_view.contents = m_view.in_contents = true;
    m_view.heading = std::size_t(std::max(0, view().under()));
    size();
}

void browser::key_in_contents(int c) {
    const std::size_t all = view().headings().size();
    const std::size_t screenful = m_screen.page_rows() > 3 ? m_screen.page_rows() - 2 : 1;
    std::size_t& at = m_view.heading;

    const auto forward = [&](std::size_t by) { at = all ? std::min(all - 1, at + by) : 0; };

    switch(c) {
    case terminal::DOWN: case 'j': forward(1); break;
    case terminal::UP: case 'k': at -= std::min<std::size_t>(at, 1); break;
    case terminal::PAGE_ON: case ' ': forward(screenful); break;
    case terminal::PAGE_BACK: case 'b': at -= std::min(at, screenful); break;
    case terminal::HOME: case 'g': at = 0; break;
    case terminal::END: case 'G': forward(all); break;

    case '\r': case '\n': case terminal::ENTER:
        if(all) view().go_to_heading(at);

        // Beside the page they may stay. In front of it they are in the way.
        m_view.in_contents = false;
        if(!m_screen.beside()) m_view.contents = false;
        size();
        break;

    case '\t':
        if(m_screen.beside()) m_view.in_contents = false;
        break;

    case 'c': case 27: case 'q':
        m_view.contents = m_view.in_contents = false;
        size();
        break;
    }
}

void browser::key(int c) {
    say("");

    switch(c) {
    case ' ': case terminal::PAGE_ON: case 6: view().page(1); break;
    case 'b': case terminal::PAGE_BACK: case 2: view().page(-1); break;
    case 'j': case terminal::DOWN: view().scroll(1); break;
    case 'k': case terminal::UP: view().scroll(-1); break;
    case 'g': case terminal::HOME: view().home(); break;
    case 'G': case terminal::END: view().end(); break;
    case '>': view().sideways(16); break;
    case '<': view().sideways(-16); break;

    case '\t': if(!view().next()) say("No more links"); break;
    case terminal::BACK_TAB: if(!view().previous()) say("No links before this"); break;
    case '\r': case '\n': case terminal::ENTER: follow(); break;
    case 'z': view().unfold_all(); break;
    case 'a': anyway(); break;

    case 'c': open_contents(); break;

    case 'o': asking(ask::address, ""); break;
    case 'e': asking(ask::address, ours(m_visits[m_at].url) ? "" : m_visits[m_at].url); break;
    case '/': asking(ask::words, ""); break;

    case 'n': case 'N':
        if(view().again(c == 'n')) say(std::to_string(view().finding()) + " of " + std::to_string(view().found()));
        else say("Nothing is being looked for: / does that");
        break;

    case terminal::LEFT: case terminal::BACKSPACE: case 127: case 8:
        if(m_at > 0) to(m_at - 1);
        else say("There is nowhere to go back to");
        break;

    case terminal::RIGHT:
        if(m_at + 1 < m_visits.size()) to(m_at + 1);
        else say("There is nowhere to go forward to");
        break;

    case 'r':
        if(!ours(m_visits[m_at].url) && m_visits[m_at].url != "stdin:")
            fetch(m_visits[m_at].url, want::again, m_at);
        break;

    case '?':
        if(m_visits[m_at].url != HELP_URL) {
            web::page p;
            p.url = HELP_URL;
            p.content = page::plain(HELP);
            p.content.title = "jynx";
            push(made(HELP_URL, std::move(p)));
        }
        break;

    case 'q': m_leave = true; break;

    case 27:
        view().choose_none();
        view().find("");
        break;

    default:
        if(c > 32 && c < 127) say(std::string("Nothing is done by ") + char(c) + ": ? says what is");
    }
}

// -- The screen

void browser::size() {
    view().size(m_screen.page_columns(m_view.contents), m_screen.page_rows(), m_screen.page_room(m_view.contents));
}

void browser::draw() {
    const visit& v = m_visits[m_at];
    const std::string title = v.refused ? "" : v.page->content.title;

    m_view.title = title.empty() ? v.url : title;
    m_view.warns = false;

    if(m_view.contents && !m_view.in_contents) m_view.heading = std::size_t(std::max(0, view().under()));

    if(m_errand) m_view.says = host_of(m_errand->url) + "... " + std::to_string(std::max(0L, m_waited)) + "s   Escape stops";
    else if(!m_says.empty()) { m_view.says = m_says; m_view.warns = m_warns; }
    else if(!view().link().empty()) m_view.says = view().link();
    else m_view.says = v.url == HELP_URL ? "Left goes back" : ours(v.url) ? "o goes somewhere, q leaves" : v.url;

    const std::size_t rows = view().rows(), below = view().below();

    m_view.at = rows <= m_screen.page_rows() ? "" : !below ? "end" :
        std::to_string((rows - below) * 100 / rows) + "%";
    m_view.at += m_view.at.empty() ? "? help" : "   ? help";

    m_screen.draw(view(), m_view);
}

int browser::run(const start& from) {
    if(from.page) {
        const std::string name = fragment(from.url);

        push(made(from.url, std::move(*from.page)));
        if(!name.empty()) view().go_to(name);
    }
    else {
        // Something to show until there is a page, and not to come back to.
        push(made(START_URL, about(START_URL, "jynx", { "A text web browser. ? is what the keys do." })));

        if(from.url.empty()) asking(ask::address, "");
        else {
            m_addresses.sent(from.url);
            fetch(from.url, want::go);
        }
    }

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
                const long waited = long(std::chrono::duration_cast<std::chrono::seconds>(
                    std::chrono::steady_clock::now() - m_since).count());

                if(waited != m_waited) m_dirty = true;
                m_waited = waited;
            }
        }

        if(c == terminal::NONE) continue;

        if(c == terminal::RESIZE) {
            m_screen.layout();
            size();
            continue;
        }

        if(c == terminal::WHEEL_UP || c == terminal::WHEEL_DOWN) {
            view().scroll(m_screen.turned(c));
            continue;
        }

        if(c == terminal::CLICK) {
            int row = m_screen.clicked_row(), column = m_screen.clicked_column();

            const int h = m_screen.heading_at(row, column, view(), m_view);

            if(h >= 0) {
                m_view.heading = std::size_t(h);
                key_in_contents('\r');
            }
            else if(m_screen.on_page(row, column, m_view)) {
                m_view.in_contents = false;
                if(view().choose(std::size_t(row), std::size_t(column))) follow();
            }
            continue;
        }

        // Whatever else it would do, there is something to be stopped.
        if(c == 27 && m_errand && !m_view.typing) {
            say("Stopped waiting for " + host_of(m_errand->url));
            m_errand.reset();
            continue;
        }

        if(m_view.typing) key_in_line(c);
        else if(m_view.in_contents) key_in_contents(c);
        else key(c);
    }

    m_screen.leave();

    return 0;
}

}

int browse(const start& from, const web::options& o, bool colour, bool mouse) {
    // To be left by the front door, so that the terminal is given back.
    struct sigaction sa = {};
    sa.sa_handler = on_signal;

    for(const int s : { SIGINT, SIGTERM, SIGHUP }) sigaction(s, &sa, 0);

    int status;

    {
        browser b(o, colour, mouse);
        status = b.run(from);
    }

    // A thread that is still out there would be using what exit() takes apart,
    // and there is nothing here to be put away.
    if(g_running) {
        std::fflush(stdout);
        std::_Exit(status);
    }

    return status;
}

}
}
}
