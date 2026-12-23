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
 * jynx -- a page from the web, as text (#398).
 *
 *     jynx en.wikipedia.org/wiki/Lynx_(web_browser)
 *     jynx --markdown --main https://docs.python.org/3/library/re.html
 *     curl -s ... | jynx -
 *
 * lynx reads HTML from before HTML5 and has no CSS, so on a page of today it
 * shows the menus, the banners and whatever else the page hides, in an order
 * nobody wrote. This parses a page as a browser does and asks its stylesheets
 * what is shown.
 *
 * ## What it is not
 *
 * A browser. There are no scripts, so a page that one of them makes has nothing
 * in it, and jynx says so and stops there: a development server's empty
 * `<div id="root">` is that, and `ssh -L` to a real browser is still the answer
 * to it. There is no layout, no pictures and no cookies. And there is nothing
 * to steer yet. It prints a page and is done.
 *
 * ## A page is printed, and may not do anything else
 *
 * No control character of the page's gets here: util::page lets none out. What
 * escapes there are, for bold and for links, are written below.
 */

#include <jlib/net/web.hh>
#include <jlib/util/page.hh>
#include <jlib/util/utf8.hh>

#include <sys/ioctl.h>
#include <sys/stat.h>
#include <unistd.h>

#include <algorithm>
#include <climits>
#include <cstdlib>
#include <fstream>
#include <iostream>
#include <iterator>
#include <string>

namespace css = jlib::util::css;
namespace page = jlib::util::page;
namespace web = jlib::net::web;

namespace {

/** What it says to a shell, for something that wants to know which. */
enum { FINE = 0, FAILED = 1, USAGE = 2, REFUSED = 3, STATUS = 4 };

struct options {
    web::options web;

    std::string what;
    std::size_t width = 0;      ///< 0 for the terminal's, or 80

    bool markdown = false;
    bool links = false;
    bool plain = false;
    bool anyway = false;
};

void usage(std::ostream& to) {
    to << "usage: jynx [options] URL | FILE | -\n"
          "\n"
          "Prints a page from the web as text.\n"
          "\n"
          "  --dump          print it, which is all there is so far\n"
          "  --markdown      as Markdown\n"
          "  --main          only the main part, if it says which that is\n"
          "  --links         number the links, and list where they go\n"
          "  --width N       columns; the terminal's up to 100, or 80\n"
          "  --plain         no bold, no colours, no links to click\n"
          "  --lang LANGS    which languages to ask for, \"en, de;q=0.5\"\n"
          "  --dark          say the screen is dark, for a page that asks\n"
          "  --no-styles     do not fetch stylesheets: faster, and shows more\n"
          "  --https-only    nothing over plain http, a redirect included\n"
          "  --public-only   nothing on this machine or this network\n"
          "  --timeout N     seconds, 20\n"
          "  --anyway        print a refusal as if it were the page\n"
          "  --help\n"
          "\n"
          "It ends with 0; 1 if there was no page; 3 if the site refused; and\n"
          "4 if there was a page and it is an error's, a 404's say.\n";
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
        else if(a == "--dump") {}
        else if(a == "--markdown") o.markdown = true;
        else if(a == "--main") o.web.main = true;
        else if(a == "--links") o.links = true;
        else if(a == "--plain") o.plain = true;
        else if(a == "--dark") o.web.medium.dark = true;
        else if(a == "--no-styles") o.web.styles = false;
        else if(a == "--https-only") o.web.https_only = true;
        else if(a == "--public-only") o.web.allow = [](const jlib::sys::address& x) { return x.is_public(); };
        else if(a == "--anyway") o.anyway = true;
        else if(a == "--lang") { if(!value(o.web.languages)) return USAGE; }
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

    if(o.what.empty()) {
        usage(std::cerr);
        return USAGE;
    }

    return -1;
}

std::size_t terminal_width() {
    struct winsize w;

    // A line as long as a wide window is hard to come back from.
    if(::ioctl(STDOUT_FILENO, TIOCGWINSZ, &w) == 0 && w.ws_col > 0)
        return std::min<std::size_t>(w.ws_col, 100);

    return 80;
}

/** What somebody typed, which is as often as not without an `https://`. */
std::string as_url(const std::string& what) {
    if(what.find("://") != std::string::npos) return what;

    const std::string host = what.substr(0, what.find_first_of(":/?#"));

    // On this machine there is hardly ever a certificate.
    return (host == "localhost" || host.compare(0, 4, "127.") == 0 || what.compare(0, 5, "[::1]") == 0
            ? "http://" : "https://") + what;
}

web::page fetch(const options& o) {
    std::string bytes;
    std::string where;

    struct stat st;

    if(o.what == "-") {
        bytes.assign(std::istreambuf_iterator<char>(std::cin), std::istreambuf_iterator<char>());
        where = "stdin:";
    }
    else if(::stat(o.what.c_str(), &st) == 0 && S_ISREG(st.st_mode)) {
        std::ifstream in(o.what, std::ios::binary);

        if(!in) throw web::error("cannot read " + o.what);

        bytes.assign(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());

        char full[PATH_MAX];

        where = "file://" + std::string(::realpath(o.what.c_str(), full) ? full : o.what);
    }
    else {
        return web::read(as_url(o.what), o.web);
    }

    return web::read(bytes, "", where, o.web);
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
        for(const page::piece& p : l.text) {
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
    options o;

    const int stop = parse(argc, argv, o);

    if(stop >= 0) return stop;

    if(o.width == 0) o.width = terminal_width();

    // As many pixels as a browser would make of so many letters, but never so
    // few that a page takes this for a telephone and puts its menu away.
    o.web.medium.width = std::max(1024.0, double(o.width) * 8);

    web::page p;

    try {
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

    const std::vector<int> order = o.links ? number_links(p.content) : std::vector<int>();

    if(o.markdown) {
        std::cout << page::markdown(p.content).text;
    }
    else {
        const std::vector<page::line> lines = page::lines(p.content, o.width);

        const char* const no_color = std::getenv("NO_COLOR");

        if(o.plain || !::isatty(STDOUT_FILENO) || (no_color && *no_color))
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
