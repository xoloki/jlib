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

/**
 * jynx -- the web in a terminal, as text (#398).
 *
 *     jynx en.wikipedia.org/wiki/Lynx_(web_browser)
 *     jynx --markdown --main https://docs.python.org/3/library/re.html
 *     curl -s ... | jynx --dump -
 *
 * lynx reads HTML from before HTML5 and has no CSS, so on a page of today it
 * shows the menus, the banners and whatever else the page hides, in an order
 * nobody wrote. This parses a page as a browser does and asks its stylesheets
 * what is shown.
 *
 * ## What it is not
 *
 * Everything a browser is. There are no scripts, so a page that one of them
 * makes has nothing in it, and jynx says so and stops there: a development
 * server's empty `<div id="root">` is that, and `ssh -L` to a real browser is
 * still the answer to it. There is next to no layout, and there are no
 * pictures. Cookies are kept until it ends, and never written down.
 *
 * On a terminal it is something to read in: browser/ is that, and what is here
 * is the options and the printing of one page.
 *
 * ## A page is shown, and may not do anything else
 *
 * No control character of the page's gets here: util::page lets none out. What
 * escapes there are, for bold and for links, are written below.
 */

#include <jlib/apps/browser/browse.hh>
#include <jlib/apps/browser/logins.hh>
#include <jlib/apps/browser/open.hh>
#include <jlib/apps/version.hh>
#include <jlib/net/web.hh>
#include <jlib/sys/box.hh>
#include <jlib/util/page.hh>
#include <jlib/util/utf8.hh>

#include <fcntl.h>
#include <sys/ioctl.h>
#include <unistd.h>

#include <algorithm>
#include <chrono>
#include <cstdlib>
#include <cstring>
#include <iostream>
#include <iterator>
#include <memory>
#include <string>

namespace browser = jlib::apps::browser;
namespace css = jlib::util::css;
namespace page = jlib::util::page;
namespace sys = jlib::sys;
namespace web = jlib::net::web;

namespace {

/** What it says to a shell, for something that wants to know which. */
enum { FINE = 0, FAILED = 1, USAGE = 2, REFUSED = 3, STATUS = 4 };

struct options {
    web::options web;

    std::string what;
    std::size_t width = 0;      ///< 0 for the terminal's, or 80
    std::size_t room = 0;       ///< the same, and as much as there is

    bool dump = false;
    bool markdown = false;
    bool links = false;
    bool plain = false;
    bool mouse = true;
    bool anyway = false;
    bool logins = true;         ///< whether to be whoever one is remembered as
    bool list = false;          ///< of those
    std::string forget;
};

void usage(std::ostream& to) {
    to << "usage: jynx [options] [URL | FILE | -]\n"
          "\n"
          "Shows pages from the web in the terminal, or prints one as text. In the\n"
          "terminal, ? says what the keys do.\n"
          "\n"
          "  --dump          print it, as happens anyway if that is not to a terminal\n"
          "  --markdown      print it as Markdown\n"
          "  --main          only the main part, if it says which that is\n"
          "  --links         print it, number the links, and list where they go\n"
          "  --width N       columns to print; the terminal's up to 100, or 80\n"
          "  --plain         no bold, no colours, no links to click\n"
          "  --no-cookies    keep none; otherwise they are kept until it ends\n"
          "  --no-logins     be nobody, also where L has said to stay logged in\n"
          "  --logins        list the sites that are remembered\n"
          "  --forget SITE   remember one no longer\n"
          "  --no-mouse      leave the mouse to the terminal: dragging selects\n"
          "  --lang LANGS    which languages to ask for, \"en, de;q=0.5\"\n"
          "  --dark          say the screen is dark, for a page that asks\n"
          "  --no-styles     do not fetch stylesheets: faster, and shows more\n"
          "  --own-styles    only stylesheets from the site itself, and nobody else's\n"
          "  --https-only    nothing over plain http, a redirect included\n"
          "  --public-only   nothing on this machine or this network\n"
          "  --timeout N     seconds for a connection and for each read, 20\n"
          "  --max-time N    seconds for all of a page; as long as it takes\n"
          "  --anyway        print a refusal as if it were the page\n"
          "  --help\n"
          "  --version\n"
          "\n"
          "Printing ends with 0; 1 if there was no page; 3 if the site refused; and\n"
          "4 if there was a page and it is an error's, a 404's say.\n";
}

/** Whether there is somebody there to steer. */
bool somebody(const options& o) {
#ifndef JYNX_TUI
    return false;
#endif
    const char* const term = std::getenv("TERM");

    return !o.dump && !o.markdown && !o.links && ::isatty(STDOUT_FILENO) && (o.what == "-" || ::isatty(STDIN_FILENO)) &&
        term && *term && std::strcmp(term, "dumb") != 0;
}

/** @return an exit status, or -1 to go on */
int parse(int argc, char** argv, options& o) {
    for(int i = 1; i < argc; i++) {
        const std::string a = argv[i];

        const auto value = [&](std::string& into) {
            if(i + 1 == argc) {
                std::cerr << "jynx: " << a << " needs a value\n";
                return false;
            }

            into = argv[++i];
            return true;
        };

        const auto number = [&](double least, double& into) {
            std::string s;

            if(!value(s)) return false;

            char* end = nullptr;

            into = std::strtod(s.c_str(), &end);

            if(end == s.c_str() || *end || !(into >= least) || into > 100000) {
                std::cerr << "jynx: " << a << " is a number from " << least << ", and not " << s << "\n";
                return false;
            }

            return true;
        };

        double n = 0;

        if(a == "--help" || a == "-h") { usage(std::cout); return FINE; }
        else if(a == "--version") { jlib::apps::print_version(std::cout, "jynx"); return FINE; }
        else if(a == "--dump") o.dump = true;
        else if(a == "--no-mouse") o.mouse = false;
        else if(a == "--no-cookies") o.web.jar.reset();
        else if(a == "--no-logins") o.logins = false;
        else if(a == "--logins") o.list = true;
        else if(a == "--forget") { if(!value(o.forget)) return USAGE; }
        else if(a == "--markdown") o.markdown = true;
        else if(a == "--main") o.web.main = true;
        else if(a == "--links") o.links = true;
        else if(a == "--plain") o.plain = true;
        else if(a == "--dark") o.web.medium.dark = true;
        else if(a == "--no-styles") o.web.styles = false;
        else if(a == "--own-styles") o.web.own_styles = true;
        else if(a == "--https-only") o.web.https_only = true;
        else if(a == "--public-only") o.web.allow = [](const jlib::sys::address& x) { return x.is_public(); };
        else if(a == "--anyway") o.anyway = true;
        else if(a == "--lang") { if(!value(o.web.languages)) return USAGE; }
        else if(a == "--max-time") { if(!number(0.1, n)) return USAGE; o.web.overall = n; }
        else if(a == "--timeout") { if(!number(0.1, n)) return USAGE; o.web.timeout = n; }
        else if(a == "--width") { if(!number(8, n)) return USAGE; o.width = std::size_t(n); }
        else if(a.size() > 1 && a[0] == '-') {
            std::cerr << "jynx: no such option: " << a << "\n";
            return USAGE;
        }
        else if(!o.what.empty()) {
            std::cerr << "jynx: one page at a time: " << o.what << ", and then " << a << "\n";
            return USAGE;
        }
        else o.what = a;
    }

    if(o.list || !o.forget.empty()) return -1;

    if(o.what.empty() && !somebody(o)) {
        usage(std::cerr);
        return USAGE;
    }

    return -1;
}

std::size_t terminal_width() {
    struct winsize w;

    return ::ioctl(STDOUT_FILENO, TIOCGWINSZ, &w) == 0 && w.ws_col > 0 ? w.ws_col : 80;
}

/** Bytes from stdin, as a page. */
web::page from_stdin(const web::options& o) {
    const std::string bytes((std::istreambuf_iterator<char>(std::cin)), std::istreambuf_iterator<char>());

    return web::read(bytes, "", "stdin:", o);
}

web::page fetch(const options& o) {
    return o.what == "-" ? from_stdin(o.web) : browser::open(browser::as_url(o.what), o.web);
}

bool coloured(const options& o) {
    const char* const no_color = std::getenv("NO_COLOR");

    return !o.plain && !(no_color && *no_color);
}

#ifdef JYNX_TUI
/** The one thing that is done in a box. */
const char* const DECODE = "picture";

int steer(const options& o) {
    browser::start from;
    web::options web = o.web;

    web.source = true;

    // Here and nowhere else: what is printed is the page as anybody has it.
    if(o.web.jar && o.logins) o.web.jar->keep_with(browser::logins());

    sys::box::limits most;

    // A JPEG of as many pixels as one may have, 120 million, wants some 1.6 GB
    // on the way, and what comes back is no larger than a window.
    most.memory = std::size_t(2048) << 20;
    most.output = std::size_t(1) << 20;
    most.time = std::chrono::seconds(20);

    bool boxes = true;

    // Asked before any picture is: where there is no box none is to be fetched,
    // since it could not be shown. Whatever is made of nothing, it was in one.
    try { sys::box::run(DECODE, "", most); }
    catch(const sys::box::unavailable&) { boxes = false; }
    catch(const sys::box::error&) {}

    if(boxes) from.pictures = [most](const std::string& asked, sys::cutoff* cut) {
        return sys::box::run(DECODE, asked, most, cut);
    };

    if(o.what == "-") {
        from.url = "stdin:";
        from.page = std::make_shared<web::page>(from_stdin(web));

        // That was the page, and the keys are the terminal's.
        const int tty = ::open("/dev/tty", O_RDWR);

        if(tty < 0 || ::dup2(tty, STDIN_FILENO) < 0) throw web::error("there is no terminal to read keys from");

        ::close(tty);
    }
    else if(!o.what.empty()) {
        from.url = browser::as_url(o.what);
    }

    return browser::browse(from, web, coloured(o), o.mouse);
}
#endif

/** What is remembered, or one less of them. @return an exit status */
int remembered(const options& o) {
    const std::shared_ptr<jlib::net::cookies::keeper> all = browser::logins();

    if(!all) {
        std::cerr << "jynx: there is nowhere here that is safe to keep a login, so there are none\n";
        return FAILED;
    }

    if(!o.forget.empty()) {
        const std::vector<std::string> before = all->sites();

        if(std::find(before.begin(), before.end(), o.forget) == before.end()) {
            std::cerr << "jynx: " << o.forget << " is not remembered\n";
            return FAILED;
        }

        all->forget(o.forget);
        std::cerr << "jynx: " << o.forget << " is forgotten\n";
    }

    if(o.list) for(const std::string& site : all->sites()) std::cout << site << "\n";

    return FINE;
}

/** Put a number after each link, and give back which number is which. */
std::vector<int> number_links(page::content& c) {
    std::vector<int> order;

    const auto number = [&](page::pieces& all) {
        for(std::size_t i = 0; i < all.size(); i++) {
            const int link = all[i].link;

            if(link < 0 || (i + 1 < all.size() && all[i + 1].link == link)) continue;

            auto at = std::find(order.begin(), order.end(), link);

            if(at == order.end()) at = order.insert(order.end(), link);

            all.insert(all.begin() + long(i) + 1,
                       { "[" + std::to_string(at - order.begin() + 1) + "]", page::PLAIN, -1 });
            i++;
        }
    };

    for(page::block& b : c.blocks) {
        number(b.text);
        for(auto& row : b.rows) for(page::cell& x : row) number(x.text);
    }

    return order;
}

/** Lines, as a terminal draws them. */
void draw(const std::vector<page::line>& all, const page::content& c, std::ostream& to) {
    for(const page::line& l : all) {
        for(const page::piece& p : page::join(l).all) {
            std::string sgr;

            const auto add = [&sgr](const char* s) { sgr += (sgr.empty() ? "" : ";") + std::string(s); };

            if(p.looks & page::BOLD) add("1");
            if(p.looks & page::ITALIC) add("3");
            if(p.looks & page::STRUCK) add("9");
            if(p.looks & page::CODE) add("36");
            if(p.looks & page::PICTURE) add("2");
            if(p.link >= 0) add("4");

            // OSC 8, which a terminal that does not know it draws nothing for.
            if(p.link >= 0) to << "\x1b]8;;" << c.links[std::size_t(p.link)] << "\x1b\\";
            if(!sgr.empty()) to << "\x1b[" << sgr << "m";

            to << p.text;

            if(!sgr.empty()) to << "\x1b[0m";
            if(p.link >= 0) to << "\x1b]8;;\x1b\\";
        }

        to << "\n";
    }
}

}

int main(int argc, char** argv) {
#ifdef JYNX_TUI
    // First of all: in a box this is where it goes another way.
    sys::box::serve(argc, argv, { { DECODE, [](const std::string& asked) { return browser::decoded(asked); } } });
#endif

    options o;

    o.web.jar = std::make_shared<jlib::net::cookies>();

    const int stop = parse(argc, argv, o);

    if(stop >= 0) return stop;

    o.room = o.width ? o.width : terminal_width();

    // A line as long as a wide window is hard to come back from the end of. A
    // box beside the text may have what is left.
    if(o.width == 0) o.width = std::min<std::size_t>(o.room, 100);

    // As many pixels as a browser would make of so many letters, but never so
    // few that a page takes this for a telephone and puts its menu away.
    o.web.medium.width = std::max(1024.0, double(o.width) * 8);

    web::page p;

    try {
        if(o.list || !o.forget.empty()) return remembered(o);

#ifdef JYNX_TUI
        if(somebody(o)) return steer(o);
#endif
        p = fetch(o);
    }
    catch(std::exception& e) {
        std::cerr << "jynx: " << e.what() << "\n";
        return FAILED;
    }

    if(!p.refused.empty() && !o.anyway) {
        std::cerr << "jynx: " << p.url << " refused: " << p.refused << "\n";
        return REFUSED;
    }

    if(p.scripts)
        std::cerr << "jynx: there is next to nothing in this page until its scripts are run, and jynx does not run them\n";

    const std::vector<int> order = o.links && !o.markdown ? number_links(p.content) : std::vector<int>();

    if(o.markdown) {
        std::cout << page::markdown(p.content, 0, std::string::npos, o.links ? page::addresses::numbered
                                    : page::addresses::whole).text;

        // As Markdown has it, for whoever wants to have both.
        if(o.links && !p.content.links.empty()) std::cout << "\n";

        for(std::size_t i = 0; o.links && i < p.content.links.size(); i++)
            if(page::part_of(p.content, p.content.links[i]).empty())
                std::cout << "[" << i + 1 << "]: <" << p.content.links[i] << ">\n";
    }
    else {
        const std::vector<page::line> lines = page::lines(p.content, o.width, o.room);

        if(!coloured(o) || !::isatty(STDOUT_FILENO))
            std::cout << page::text(lines);
        else
            draw(lines, p.content, std::cout);
    }

    if(!order.empty()) {
        std::cout << "\n";

        for(std::size_t i = 0; i < order.size(); i++)
            std::cout << "[" << i + 1 << "] " << p.content.links[std::size_t(order[i])] << "\n";
    }

    std::cout << std::flush;

    if(!std::cout) return FAILED;

    if(p.status >= 400) {
        std::cerr << "jynx: " << p.url << " answered " << p.status << "\n";
        return STATUS;
    }

    return FINE;
}
