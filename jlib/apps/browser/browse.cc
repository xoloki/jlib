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
#include <jlib/apps/browser/outside.hh>
#include <jlib/apps/browser/pictures.hh>
#include <jlib/apps/browser/reader.hh>
#include <jlib/apps/browser/screen.hh>
#include <jlib/apps/browser/typing.hh>
#include <jlib/apps/harness/input.hh>

#include <jlib/net/cookies.hh>
#include <jlib/util/URL.hh>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <csignal>
#include <cstdio>
#include <cstdlib>
#include <exception>
#include <functional>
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
const char* const SOURCE_URL = "jynx:source";

/** One of those that are ours, and nowhere that anybody has been. */
bool ours(const std::string& url) { return url.compare(0, 5, "jynx:") == 0; }

const char* const HELP =
    "Reading\n"
    "  space, PgDn      a screen on              b, PgUp        a screen back\n"
    "  Down, j          a line on                Up, k          a line back\n"
    "  g, Home          the top                  G, End         the end\n"
    "  >, <             along, for wide code     c              the contents\n"
    "  v                what the page is made of, and back\n"
    "\n"
    "Links and menus\n"
    "  Tab              the next                 Shift-Tab      the one before\n"
    "  Enter            follow the link, or open the menu; so does a click\n"
    "                   In a form: type into it, tick it, choose from it, press it\n"
    "  z                open all the menus, or close them\n"
    "  i                show the picture that is chosen, or in the link that is\n"
    "\n"
    "Going places\n"
    "  o                a new address            e              change this one\n"
    "  Left, Backspace  back                     Right          forward\n"
    "  r                again, from the site     Escape         stop waiting for it\n"
    "  O                open this page in the browser that this machine has\n"
    "\n"
    "Looking for something\n"
    "  /                words in this page       n, N           the next, the one before\n"
    "  s                the whole site, if it has a search box of its own\n"
    "\n"
    "Being logged in\n"
    "  L                stay logged in to this site, the next time as well; or not\n"
    "  K                forget all cookies, and so whoever one has logged in as\n"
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
    std::shared_ptr<const std::string> body;    ///< of a form, to be sent there

    /** Which picture this is for, of what page, or none. */
    int picture = -1;
    std::shared_ptr<reader> view;
    util::image::picture pixels;

    /** To end it with, if nobody wants it any more. */
    const std::shared_ptr<sys::cutoff> cut = std::make_shared<sys::cutoff>();

    std::mutex lock;
    bool done = false;
    web::page page;
    std::string error;
};

/** An error without the names of what it came through on its way here. */
std::string plainly(std::string s) {
    for(const std::string& layer : { "web error: ", "image error: ", "http error: ", "socket exception: ", "keychain error: " })
        if(s.compare(0, layer.size(), layer) == 0) s.erase(0, layer.size());

    return s;
}

std::shared_ptr<errand> send(const std::string& url, const web::options& o,
                             std::shared_ptr<const std::string> body = nullptr)
{
    auto e = std::make_shared<errand>();

    e->url = url;
    e->body = std::move(body);
    g_running++;

    try {
        web::options mine = o;
        mine.cut = e->cut;

        std::thread([e, o = std::move(mine)] {
            web::page p;
            std::string error;

            try { p = e->body ? web::send(e->url, *e->body, o) : open(e->url, o); }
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

/** As send(), of a picture in a page. */
std::shared_ptr<errand> send_for(int which, std::shared_ptr<const web::page> page, std::shared_ptr<reader> view,
                                 const web::options& o, const elsewhere& decoder)
{
    auto e = std::make_shared<errand>();

    e->url = page->content.pictures[std::size_t(which)].url;
    e->picture = which;
    e->view = std::move(view);

    g_running++;

    web::options mine = o;
    mine.cut = e->cut;

    try {
        std::thread([e, page, o = std::move(mine), decoder] {
            util::image::picture p;
            std::string error;

            try {
                // Larger than any window here, and small to be sent back.
                p = decode(browser::picture(e->url, *page, o).bytes, 400, 300, decoder, e->cut.get());
            }
            catch(std::exception& x) { error = plainly(x.what()); }

            {
                std::lock_guard<std::mutex> hold(e->lock);

                e->pixels = std::move(p);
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
    browser(const web::options& o, const elsewhere& pictures, bool colour, bool mouse)
        : m_o(o), m_pictures(pictures), m_screen(colour, mouse)
    {
        m_o.pictures = true;
        m_o.sheets = std::make_shared<web::shelf>();
    }

    int run(const start& from);

private:
    /** Somewhere that has been gone to. */
    struct visit {
        std::string url;
        std::shared_ptr<const web::page> page;  ///< what came; null if let go
        std::shared_ptr<reader> view;
        reader::place at;
        bool refused = false;       ///< view is what we say and not what came
        bool sent = false;          ///< it is the answer to a form, and not to be asked for again
    };

    enum class want { go, again, back, picture };
    enum class ask { nothing, address, words, text, choice };

    visit made(const std::string& url, web::page p);

    void fetch(const std::string& url, want w, std::size_t which = 0, const std::string& from = "",
               std::shared_ptr<const std::string> body = nullptr);
    void arrived();
    void go(const std::string& url, const std::string& from = "");
    void push(visit v);
    void forget();
    void drop();
    void to(std::size_t which);
    void follow();
    void anyway();
    void source();
    void outside();

    void look_at(int picture);
    std::string about_picture(int picture, bool in_link);

    void use(int field);
    void submit(int form, int pressed);
    void typed(const std::string& s);
    void chose(const std::string& s);
    void show_choice();
    std::string about_field(int field);

    void key(int c);
    void key_in_contents(int c);
    void key_in_line(int c);
    void key_in_question(int c);
    void asking(ask what, const std::string& with);
    void answered();
    void open_contents();

    void stay();
    void forget_cookies();
    void sure(const std::string& what, std::function<void(bool yes)> then);

    void size();
    void draw();
    void say(const std::string& s, bool warns = false) { m_says = s; m_warns = warns; }

    reader& view() { return *m_visits[m_at].view; }

    web::options m_o;
    const elsewhere m_pictures;
    screen m_screen;
    screen::view m_view;

    std::vector<visit> m_visits;
    std::size_t m_at = 0;

    std::shared_ptr<handed> m_handed;       ///< to the browser that is not this one
    std::shared_ptr<errand> m_errand;
    want m_want = want::go;
    std::size_t m_which = 0;
    std::chrono::steady_clock::time_point m_since;
    long m_waited = -1;

    std::string m_says;
    bool m_warns = false;

    ask m_ask = ask::nothing;
    int m_filling = -1;             ///< which field, of what is asked
    bool m_searching = false;       ///< and whether to send it whatever else there is
    std::size_t m_choice = 0;       ///< and which of what there is to choose from
    std::function<void(bool yes)> m_sure;   ///< a question of yes or no, and what is done then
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
            "a shows what it sent instead of the page, and O opens it in your browser."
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

void browser::fetch(const std::string& url, want w, std::size_t which, const std::string& from,
                    std::shared_ptr<const std::string> body)
{
    web::options o = m_o;

    o.from = from;
    o.afresh = w == want::again;
    drop();
    m_errand = send(url, o, std::move(body));
    m_want = w;
    m_which = which;
    m_since = std::chrono::steady_clock::now();
    m_waited = -1;
    say("");
}

void browser::push(visit v) {
    // It is for a place in a list that is about to be another list.
    if(m_want != want::go) drop();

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

/** Not wait for what is being waited for, nor have it go on by itself. */
void browser::drop() {
    if(m_errand) m_errand->cut->cut();

    m_errand.reset();
}

void browser::forget() {
    for(std::size_t i = 0; i < m_visits.size(); i++) {
        visit& v = m_visits[i];

        if((i > m_at ? i - m_at : m_at - i) <= KEPT || v.sent || v.url.compare(0, 4, "http") != 0) continue;

        v.page.reset();
        v.view.reset();
    }
}

/** A question to be answered with y, or n, or by going back to what one was doing. */
void browser::sure(const std::string& what, std::function<void(bool yes)> then) {
    m_sure = std::move(then);
    say(what);
}

void browser::key_in_question(int c) {
    std::function<void(bool yes)> then;
    then.swap(m_sure);

    if(c != 'y' && c != 'Y' && c != 'n' && c != 'N') return say("Nothing is changed");

    try { then(c == 'y' || c == 'Y'); }
    catch(std::exception& x) { say(plainly(x.what()), true); }
}

/** Remember that one is logged in here, or do not any more (#596). */
void browser::stay() {
    const visit& v = m_visits[m_at];

    if(!m_o.jar) return say("No cookies are kept");
    if(!m_o.jar->keeps()) return say("There is nowhere here that is safe to keep a login, so jynx does not", true);
    if(v.url.compare(0, 8, "https://") != 0) return say("Only a site that is reached by https can be remembered", true);

    const std::string host = host_of(v.url), url = v.url;
    const std::string site = net::cookies::site(host.substr(0, host.find(':')));

    try {
        const std::vector<std::string> all = m_o.jar->remembered();

        if(std::find(all.begin(), all.end(), site) != all.end())
            return sure(site + " is remembered. Forget it, and be logged out? y or n", [this, site](bool yes) {
                if(!yes) return say(site + " is still remembered");

                m_o.jar->forget(site);
                say(site + " is forgotten");
            });

        sure("Stay logged in to " + site + ", with its cookies in the Keychain? y or n", [this, site, url](bool yes) {
            if(!yes) return say("Nothing is kept");

            if(const std::size_t n = m_o.jar->remember(url))
                say(site + " is remembered: " + std::to_string(n) + (n == 1 ? " cookie" : " cookies") + " in the Keychain. L forgets it");
            else say(site + " has given no cookies, so there is nothing to remember", true);
        });
    }
    catch(std::exception& x) { say("The Keychain could not be asked: " + plainly(x.what()), true); }
}

void browser::forget_cookies() {
    if(!m_o.jar) return say("No cookies are kept");

    // Those that are in memory go whatever becomes of the rest: whoever pressed
    // this wants to be nobody here, and now.
    const auto here = [this](const std::string& and_then, bool warns = false) {
        const std::size_t n = m_o.jar->clear();
        say((n ? std::to_string(n) + (n == 1 ? " cookie" : " cookies") + " forgotten" : "There are no cookies") + and_then, warns);
    };

    std::vector<std::string> all;

    try { all = m_o.jar->remembered(); }
    catch(std::exception& x) { return here(", but the Keychain could not be asked what is remembered: " + plainly(x.what()), true); }

    if(all.empty()) return here("");

    const std::string them = all.size() == 1 ? all[0] + ", which is remembered" : "the " + std::to_string(all.size()) + " sites that are remembered";

    sure("Forget " + them + ", as well? y, or n for what is only in memory", [this, all, here](bool yes) {
        if(!yes) return here(", and what is remembered still is");

        std::string trouble;

        for(const std::string& site : all) {
            try { m_o.jar->forget(site); }
            catch(std::exception& x) { trouble = ", but " + site + " is still remembered: " + plainly(x.what()); }
        }

        here(trouble.empty() ? ", and nothing is remembered" : trouble, !trouble.empty());
    });
}

void browser::arrived() {
    std::shared_ptr<errand> e;
    e.swap(m_errand);

    // That was about another page, or cannot be seen any more.
    m_sure = nullptr;

    // Last, since it is about whether one is anybody there.
    struct telling {
        browser& b;
        ~telling() {
            const std::string s = b.m_o.jar ? b.m_o.jar->trouble() : "";
            if(!s.empty()) b.say(s, true);
        }
    } tell{ *this };

    if(e->picture >= 0) {
        if(!e->error.empty()) say("No picture: " + e->error, true);
        else e->view->open_picture(e->picture, std::move(e->pixels));

        return;
    }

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

    // Unless it led somewhere, which is where the answer is then.
    v.sent = e->body && without_fragment(v.url) == without_fragment(e->url);

    const bool refused = v.refused;
    const web::page& p = *v.page;

    if(p.scripts) say("There is next to nothing in this page until its scripts are run. O opens it in your browser.", true);
    else if(p.status >= 400 && !refused) say(host_of(v.url) + " answered " + std::to_string(p.status), true);

    if(m_want == want::go) {
        push(std::move(v));

        const std::string at = fragment(m_visits[m_at].url);

        if(!at.empty() && !refused) view().go_to(at);

        // A page that is nothing but a picture is there for that.
        if(p.type.compare(0, 6, "image/") == 0) view().next();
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

void browser::go(const std::string& url, const std::string& from) {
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

    fetch(url, want::go, 0, from);
}

void browser::to(std::size_t which) {
    drop();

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

/** What Enter would do to a field. */
std::string browser::about_field(int which) {
    typedef page::field::kind kind;

    const visit& v = m_visits[m_at];
    const page::field& f = view().fields().at(std::size_t(which));

    if(f.disabled) return "This is turned off";

    switch(f.type) {
    case kind::text: case kind::password: case kind::lines: return "Enter types into it: " + f.label;
    case kind::checkbox: return "Enter ticks it, or not: " + f.label;
    case kind::radio:    return "Enter chooses it: " + f.label;
    case kind::choice:   return "Enter chooses from it: " + f.label;
    case kind::reset:    return "Enter empties the form";
    case kind::file:     return "jynx does not send files";
    case kind::hidden:   return "";
    case kind::button:   return "This is for a script to do something with, and jynx does not run them";
    case kind::submit: case kind::image: break;
    }

    const page::submission s = page::submit(v.page->content, view().fields(), f.form, which);

    if(!s.problem.empty()) return "This cannot be sent: " + s.problem;

    // Where it goes is the page's idea, and may not be where the page is.
    return std::string("Enter sends it to ") + host_of(s.url) +
        (s.url.compare(0, 7, "http://") == 0 ? ", NOT ENCRYPTED" : "");
}

void browser::use(int which) {
    typedef page::field::kind kind;

    page::field f = view().fields().at(std::size_t(which));

    if(f.disabled) return say(about_field(which));

    switch(f.type) {
    case kind::text: case kind::password: case kind::lines:
        m_searching = false;
        m_filling = which;
        asking(ask::text, f.value);
        m_view.asks = (f.label.empty() ? "Text" : f.label.substr(0, 40)) + ": ";
        m_view.secret = f.type == kind::password;
        break;

    case kind::choice:
        if(f.options.empty()) return say("There is nothing to choose from");

        m_filling = which;
        m_choice = 0;
        for(std::size_t i = 0; i < f.options.size(); i++) if(f.options[i].on) { m_choice = i; break; }
        asking(ask::choice, "");
        show_choice();
        break;

    case kind::checkbox:
        f.on = !f.on;
        view().fill(which, f);
        break;

    case kind::radio:
        view().press(which);
        break;

    case kind::reset:
        view().reset(f.form);
        break;

    case kind::submit: case kind::image:
        submit(f.form, which);
        break;

    case kind::button: case kind::file: case kind::hidden:
        say(about_field(which), true);
    }
}

void browser::submit(int form, int pressed) {
    const visit& v = m_visits[m_at];
    const page::submission s = page::submit(v.page->content, view().fields(), form, pressed);

    if(!s.problem.empty()) return say("This cannot be sent: " + s.problem, true);

    if(s.url.compare(0, 7, "http://") != 0 && s.url.compare(0, 8, "https://") != 0)
        return say("This cannot be sent to " + (s.url.empty() ? "nowhere" : s.url), true);

    fetch(s.url, want::go, 0, v.url, s.post ? std::make_shared<const std::string>(s.body) : nullptr);
}

/** What was typed into a field; and if that is all there is to the form, off it goes. */
void browser::typed(const std::string& s) {
    typedef page::field::kind kind;

    const int which = m_filling;
    page::field f = view().fields().at(std::size_t(which));

    f.value = s;
    view().fill(which, f);

    if(f.form < 0 || f.type == kind::lines) return;

    int others = 0, button = -1;

    for(std::size_t i = 0; i < view().fields().size(); i++) {
        const page::field& o = view().fields()[i];

        if(o.form != f.form || o.disabled) continue;

        if(o.type == kind::text || o.type == kind::password || o.type == kind::lines) others += int(i) != which;
        if(button < 0 && (o.type == kind::submit || o.type == kind::image)) button = int(i);
    }

    // jlib: a browser sends it whatever else there is to fill in, if there is a
    // button. Here nobody has seen the rest of it at once.
    if(!others || m_searching) submit(f.form, button);
    else view().next();
}

void browser::show_choice() {
    const page::field& f = view().fields().at(std::size_t(m_filling));

    m_view.asks = f.options[m_choice].text + "   (" + std::to_string(m_choice + 1) + " of " + std::to_string(f.options.size()) +
        ", Up and Down, or type some of it) ";
}

void browser::chose(const std::string&) {
    page::field f = view().fields().at(std::size_t(m_filling));

    if(f.options[m_choice].disabled) return say("That one cannot be chosen", true);

    if(f.several) f.options[m_choice].on = !f.options[m_choice].on;
    else for(std::size_t i = 0; i < f.options.size(); i++) f.options[i].on = i == m_choice;

    view().fill(m_filling, f);
}

std::string browser::about_picture(int which, bool in_link) {
    if(view().is_open(which)) return in_link ? "i closes the picture" : "Enter closes the picture";

    const visit& v = m_visits[m_at];
    const std::string& url = v.page->content.pictures.at(std::size_t(which)).url;

    // Whose it is, before it is asked for: they are told of whoever does.
    const auto site = [](const std::string& u) {
        const std::string h = host_of(u);
        return net::cookies::site(h.substr(0, h.rfind(':')));
    };

    const bool theirs = site(url) != site(v.url);

    return std::string(in_link ? "i" : "Enter") + " shows the picture, from " + host_of(url) + (theirs ? ", ANOTHER SITE" : "");
}

/** Have a picture shown, or put away if it is. */
void browser::look_at(int which) {
    if(view().is_open(which)) return view().close_picture(which);

    if(!m_pictures) return say("There is no way to decode a picture safely here, so jynx does not", true);

    const visit& v = m_visits[m_at];

    drop();
    m_errand = send_for(which, v.page, v.view, m_o, m_pictures);
    m_want = want::picture;
    m_since = std::chrono::steady_clock::now();
    m_waited = -1;
}

void browser::follow() {
    if(view().unfold()) return;
    if(view().field() >= 0) return use(view().field());
    if(view().link().empty() && view().picture() >= 0) return look_at(view().picture());

    const std::string to = view().link();

    if(to.empty()) {
        say("Nothing is chosen: Tab goes to the next");
        return;
    }

    // A page may say where to go next, but not to look on this machine.
    if(to.compare(0, 5, "file:") == 0 && m_visits[m_at].url.compare(0, 5, "file:") != 0) {
        say("That is a file on this machine, and the page is not: " + to, true);
        return;
    }

    go(to, m_visits[m_at].url);
}

void browser::anyway() {
    visit& v = m_visits[m_at];

    if(!v.refused) return;

    v.refused = false;
    v.view = std::make_shared<reader>(std::shared_ptr<const page::content>(v.page, &v.page->content));
    size();
}

/** What the page is made of, and from there back to it. */
void browser::source() {
    const visit& v = m_visits[m_at];

    if(v.url == SOURCE_URL) return to(m_at - 1);
    if(ours(v.url)) return say("This is jynx's own, and there is nothing more to it");
    if(v.page->source.empty()) return say(v.page->type.compare(0, 6, "image/") == 0 ? "This is a picture, and not a page" : "There is nothing in it");

    web::page p;

    p.url = SOURCE_URL;
    p.content = page::source(v.page->source);
    p.content.title = "Source of " + v.url;
    push(made(SOURCE_URL, std::move(p)));
}

/** Give this page to the browser that this machine has, which is somebody else there. */
void browser::outside() {
    // Its source is of the page before it.
    const visit& v = m_visits[m_visits[m_at].url == SOURCE_URL ? m_at - 1 : m_at];

    if(ours(v.url)) return say("This is jynx's own, and no page of the web");
    if(v.sent) return say("This is the answer to a form, which your browser has not sent", true);

    try {
        m_handed = open_outside(v.url);
        say("Opened in your browser: " + host_of(v.url));
    }
    catch(std::exception& x) { say(x.what(), true); }
}

// -- Keys

void browser::asking(ask what, const std::string& with) {
    m_ask = what;
    m_view.typing = true;
    m_view.asks = what == ask::address ? "Go to: " : "Look for: ";
    m_view.typed = with;
    m_view.caret = with.size();
    m_view.secret = false;
}

void browser::answered() {
    const ask was = m_ask;
    const std::string typed = m_view.typed;

    m_ask = ask::nothing;
    m_view.typing = false;

    // Which may be nothing, if that is what is to be there.
    if(was == ask::text) return this->typed(typed);
    if(was == ask::choice) return chose(typed);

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

    if(m_ask == ask::choice && (c == terminal::UP || c == terminal::DOWN)) {
        const std::size_t all = view().fields().at(std::size_t(m_filling)).options.size();

        m_choice = (m_choice + (c == terminal::DOWN ? 1 : all - 1)) % all;
        s.clear();
        at = 0;
        show_choice();
        return;
    }

    // What was typed into a page is not kept: it may be anything.
    juanaco::input_history none;
    juanaco::input_history& past = m_ask == ask::address ? m_addresses : m_ask == ask::words ? m_searches : none;

    switch(c) {
    case '\r': case '\n': case terminal::ENTER: answered(); break;

    case 27:
        m_ask = ask::nothing;
        m_view.typing = false;
        break;

    case terminal::UP: if(past.back(s)) at = s.size(); break;
    case terminal::DOWN: if(past.forward(s)) at = s.size(); break;

    default: edit(c, s, at);
    }

    if(m_ask != ask::choice || s.empty()) return;

    // The first that begins with what has been typed, or if none does, has it.
    const std::vector<page::field::option>& all = view().fields().at(std::size_t(m_filling)).options;

    const auto lower = [](std::string x) {
        for(char& k : x) if(k >= 'A' && k <= 'Z') k = char(k + 0x20);
        return x;
    };

    const std::string some = lower(s);
    std::size_t best = all.size();

    for(std::size_t i = 0; i < all.size(); i++) {
        const std::size_t found = lower(all[i].text).find(some);

        if(found == 0) { best = i; break; }
        if(found != std::string::npos && best == all.size()) best = i;
    }

    if(best < all.size()) m_choice = best;
    show_choice();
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

    case 'i':
        if(view().picture() >= 0) look_at(view().picture());
        else say("No picture is chosen: Tab goes to the next");
        break;
    case 'a': anyway(); break;
    case 'v': source(); break;
    case 'O': outside(); break;

    case 'c': open_contents(); break;

    case 'o': asking(ask::address, ""); break;
    case 'e': asking(ask::address, ours(m_visits[m_at].url) ? "" : m_visits[m_at].url); break;
    case '/': asking(ask::words, ""); break;

    case 's':
        if(const int f = view().search(); f < 0 || m_visits[m_at].refused) {
            say("This page has no search box");
        }
        else {
            use(f);
            m_searching = true;
            m_view.asks = "Search " + host_of(m_visits[m_at].url) + ": ";
        }
        break;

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
        if(m_visits[m_at].sent) say("This is the answer to a form, and asking again would send that again");
        else if(!ours(m_visits[m_at].url) && m_visits[m_at].url != "stdin:")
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

    case 'L': stay(); break;
    case 'K': forget_cookies(); break;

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
    else if(view().field() >= 0) m_view.says = about_field(view().field());
    else if(!view().link().empty())
        // Whose the picture is comes first, since the end is what is cut off.
        m_view.says = (view().picture() >= 0 ? about_picture(view().picture(), true) + "   " : "") + view().link();
    else if(view().picture() >= 0) m_view.says = about_picture(view().picture(), false);
    else m_view.says = v.url == HELP_URL || v.url == SOURCE_URL ? "Left goes back" : ours(v.url) ? "o goes somewhere, q leaves" : v.url;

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

        if(m_handed) {
            std::unique_lock<std::mutex> hold(m_handed->lock);

            if(m_handed->done) {
                const std::string wrong = m_handed->wrong;
                hold.unlock();
                m_handed.reset();
                if(!wrong.empty()) { say(wrong, true); m_dirty = true; }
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
            m_sure = nullptr;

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
            drop();
            continue;
        }

        if(m_sure) key_in_question(c);
        else if(m_view.typing) key_in_line(c);
        else if(m_view.in_contents) key_in_contents(c);
        else key(c);
    }

    drop();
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
        browser b(o, from.pictures, colour, mouse);
        status = b.run(from);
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
