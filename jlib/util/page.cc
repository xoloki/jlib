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

// A page taken apart into blocks, and the blocks made into lines or Markdown.
// page.hh says what that is for and what it leaves out.

#include <jlib/util/page.hh>
#include <jlib/util/URL.hh>
#include <jlib/util/utf8.hh>

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <initializer_list>
#include <map>
#include <optional>
#include <set>
#include <string_view>

namespace jlib {
namespace util {
namespace page {

namespace {

typedef html::node node;
typedef css::display display;
typedef block::kind kind;

const char* const NBSP = "\xc2\xa0";

bool one_of(std::string_view s, std::initializer_list<std::string_view> all) {
    return std::find(all.begin(), all.end(), s) != all.end();
}

bool is_space(char c) { return c == ' ' || c == '\t' || c == '\n' || c == '\f' || c == '\r'; }

bool blank(std::string_view s) { return std::all_of(s.begin(), s.end(), is_space); }

std::string lower(std::string s) {
    for(char& c : s) if(c >= 'A' && c <= 'Z') c = char(c + 0x20);

    return s;
}

/**
 * What is not text, and does not come out: see page.hh.
 *
 * The joiners U+200C and U+200D stay, which Persian is misspelled without, and
 * so do variation selectors, which make a character an emoji.
 */
bool unwanted(char32_t c) {
    if(c < 0x20) return c != '\t' && c != '\n';

    return (c >= 0x7F && c <= 0x9F) ||      // C1, which are escapes in one byte
        c == 0xAD ||                        // a soft hyphen, for a line not broken there
        c == 0x61C || c == 0x200B || c == 0x200E || c == 0x200F ||
        (c >= 0x202A && c <= 0x202E) ||     // which way to read
        (c >= 0x2060 && c <= 0x206F) ||
        c == 0x3164 || c == 0xFFA0 ||       // a letter that is drawn as nothing
        c == 0xFEFF || (c >= 0xFFF9 && c <= 0xFFFB) ||
        (c >= 0xE000 && c <= 0xF8FF) ||     // private: a picture, in the page's own font
        c >= 0xE0000;                       // ASCII over again, invisible; and more private ones
}

bool selector_of_variation(char32_t c) { return c >= 0xFE00 && c <= 0xFE0F; }

/** An attribute's text: in one line, and with nothing unwanted in it. */
std::string clean(const std::string& s) {
    std::string out;
    bool space = false;

    for(std::size_t at = 0; at < s.size(); ) {
        const char32_t c = utf8_decode(s, at);

        if(c == ' ' || c == '\t' || c == '\n' || c == '\r' || c == '\f') {
            space = !out.empty();
            continue;
        }

        if(unwanted(c)) continue;

        if(space) out += ' ';
        space = false;
        utf8_append(out, c);
    }

    return out;
}

/** So many characters of it, and a sign that there was more. */
std::string first_of(const std::string& s, std::size_t most) {
    std::size_t at = 0;

    for(std::size_t n = 0; at < s.size(); n++) {
        if(n == most) return s.substr(0, at) + "\xe2\x80\xa6";
        utf8_decode(s, at);
    }

    return s;
}

/** U+00A0 has done its work once a line is made. */
std::string plain_spaces(std::string s) {
    for(std::size_t at = 0; (at = s.find(NBSP, at)) != std::string::npos; at++) s.replace(at, 2, " ");

    return s;
}

/** The text in an element, hidden or not, up to `most` bytes of it. */
std::string all_text(const node* top, std::size_t most) {
    std::string out;

    for(const node* n = top; n && out.size() < most; n = n->after(top))
        if(n->type == node::kind::text) out += n->data;

    return out;
}

/** The digits Unicode has above or below the line, and what goes with them. */
std::string_view script(char c, bool above) {
    static const std::map<char, std::pair<const char*, const char*> > ALL = {
        { '0', { "⁰", "₀" } }, { '1', { "¹", "₁" } }, { '2', { "²", "₂" } },
        { '3', { "³", "₃" } }, { '4', { "⁴", "₄" } }, { '5', { "⁵", "₅" } },
        { '6', { "⁶", "₆" } }, { '7', { "⁷", "₇" } }, { '8', { "⁸", "₈" } },
        { '9', { "⁹", "₉" } }, { '+', { "⁺", "₊" } }, { '-', { "⁻", "₋" } },
        { '=', { "⁼", "₌" } }, { '(', { "⁽", "₍" } }, { ')', { "⁾", "₎" } },
        { 'n', { "ⁿ", "ₙ" } }, { 'i', { "ⁱ", "ᵢ" } }
    };

    const auto i = ALL.find(c);

    return i == ALL.end() ? std::string_view() : above ? i->second.first : i->second.second;
}

/** An `<ol>`'s numbers, as its `type` has them. */
std::string numbered(long n, char type) {
    std::string out;

    if((type == 'a' || type == 'A') && n > 0) {
        for(; n > 0; n = (n - 1) / 26) out.insert(out.begin(), char(type + (n - 1) % 26));
    }
    else if((type == 'i' || type == 'I') && n > 0 && n < 4000) {
        static const std::pair<int, const char*> ROMAN[] = {
            { 1000, "m" }, { 900, "cm" }, { 500, "d" }, { 400, "cd" }, { 100, "c" },
            { 90, "xc" }, { 50, "l" }, { 40, "xl" }, { 10, "x" }, { 9, "ix" },
            { 5, "v" }, { 4, "iv" }, { 1, "i" }
        };

        for(const auto& r : ROMAN) for(; n >= r.first; n -= r.first) out += r.second;

        if(type == 'I') for(char& c : out) c = char(c - 0x20);
    }
    else {
        out = std::to_string(n);
    }

    return out + ".";
}

long number_in(const node* n, std::string_view name, long otherwise) {
    const std::string* const s = n->get(name);

    if(!s) return otherwise;

    char* end = nullptr;
    const long v = std::strtol(s->c_str(), &end, 10);

    return end == s->c_str() ? otherwise : std::max(-1000000000L, std::min(1000000000L, v));
}

// ---------------------------------------------------------------------------

/** Of controls on one page, and of what there is to choose from in them. */
const std::size_t MOST_FIELDS = 10000;
const std::size_t MOST_OPTIONS = 50000;

class reader {
public:
    reader(const html::document& page, const css::computed& styles, const options& o)
        : m_page(page), m_styles(styles), m_base(o.base), m_say_pictures(o.pictures)
    {
        m_out.where = o.base;

        const node* const root = &page.root();
        const node* title = nullptr;
        const node* base = nullptr;
        const std::string* described = nullptr;
        const std::string* shared = nullptr;        // the same, for whoever is sent a link to it

        for(const node* n = root; n; n = n->after(root)) {
            if(!title && n->is("title")) title = n;
            if(n->is("meta") && n->get("content")) {
                if(!described && n->get("name") && lower(*n->get("name")) == "description") described = n->get("content");
                if(!shared && n->get("property") && lower(*n->get("property")) == "og:description") shared = n->get("content");
            }
            if(!base && n->is("base") && n->get("href")) base = n;
            if(n->is("html")) {
                if(const std::string* const l = n->get("lang")) m_out.language = clean(*l);
            }
            if(n->is("body")) break;
        }

        if(title) m_out.title = clean(all_text(title, 4096));
        if(described) m_out.description = first_of(clean(*described), 1000);
        if(shared && m_out.description.empty()) m_out.description = first_of(clean(*shared), 1000);
        if(base) m_base = URL::resolve(m_base, *base->get("href"));

        controls();

        const node* const main = o.main ? main_part() : nullptr;

        m_top = main ? main : root;
        m_sectioned = main != nullptr;
        m_no_menus = main != nullptr;
    }

    content all() {
        const std::size_t before = m_names.size();

        inside(m_top);
        flush();

        // It was all of it navigation, so that is what the page is.
        if(m_no_menus && m_out.blocks.empty()) {
            m_no_menus = false;
            m_names.resize(before);
            inside(m_top);
            flush();
        }

        if(!m_names.empty() && !m_out.blocks.empty()) {
            std::vector<std::string>& last = m_out.blocks.back().names;
            last.insert(last.end(), m_names.begin(), m_names.end());
        }

        return std::move(m_out);
    }

private:
    /** What an element changed, to be put back at the end of it. */
    struct frame {
        const node* n = nullptr;

        unsigned looks = PLAIN;
        int link = -1;
        int field = -1;
        int within = -1;
        int region = -1;
        int box = -1;
        bool sectioned = false;
        int heading = 0;
        char script = 0;

        bool block = false;
        bool apart = false;
        bool code = false;
        bool row = false;
        bool one = false;           ///< all of it is one thing, whatever is in it
        bool list = false;
        bool spaced = false;
        bool heads = false;

        std::string after;          ///< to be said at the end of it
        std::size_t count = 0;      ///< how much had been said before it
    };

    struct list {
        long next = 1;
        long step = 1;
        char type = 0;              ///< 0 for bullets
    };

    /** As if nothing floated, which it does not until enter() says so. */
    css::style style_of(const node* n) const {
        const auto i = m_styles.find(n);

        css::style s = i == m_styles.end() ? css::style() : i->second;
        s.shown = s.otherwise;

        return s;
    }

    /**
     * Whether something that floats is to be a box. There has to be something
     * to it: a first letter, or a number at the end of a line, floats as well.
     */
    bool boxed(const node* n, const css::style& s) const {
        if(s.floats == css::style::side::none || m_box >= 0 || flat() || m_row || m_within >= 0 ||
           m_heading || n->in != html::space::html || !n->first)
            return false;

        const display around = n->parent->type == node::kind::element ? style_of(n->parent).shown : display::block;

        if(one_of(around, { display::flex, display::inline_flex, display::grid, display::inline_grid })) return false;

        std::size_t length = 0, looked_at = 0;

        for(const node* m = n->first; m && ++looked_at <= 2000; ) {
            if(m->type == node::kind::element && !shown(m)) { m = m->past(n); continue; }
            if(m->type == node::kind::text && !blank(m->data)) length += clean(m->data).size() + 1;
            if(length > 80) return true;

            m = m->after(n);
        }

        return false;
    }

    bool shown(const node* n) const {
        return n->type == node::kind::element && style_of(n).shown != display::none;
    }

    /** Whether it takes a line, or several, to itself. */
    static bool block_level(display d) {
        switch(d) {
        case display::none: case display::contents: case display::inline_:
        case display::inline_block: case display::inline_flex: case display::inline_grid:
        case display::inline_table: case display::ruby: case display::ruby_text:
        case display::table_column: case display::table_column_group:
            return false;
        default:
            return true;
        }
    }

    /** `<main>`, or the one `<article>`, if it is there to be seen. */
    const node* main_part() const {
        const node* const root = &m_page.root();
        const node* article = nullptr;
        bool several = false;

        for(const node* n = root; n; ) {
            if(n->type == node::kind::element) {
                if(!shown(n)) { n = n->past(root); continue; }

                const std::string* const role = n->get("role");

                if(n->is("main") || (role && *role == "main")) {
                    if(!blank(all_text(n, std::string::npos))) return n;
                }

                if(n->is("article")) {
                    several = article != nullptr;
                    if(several) break;
                    article = n;

                    // One in another is a comment on it.
                    n = n->past(root);
                    continue;
                }
            }

            n = n->after(root);
        }

        // A <main> is not looked for past a second <article>, which would be a
        // page of several without one.
        if(several)
            for(const node* n = article; n; n = n->after(root))
                if(n->is("main") && shown(n) && !blank(all_text(n, std::string::npos))) return n;

        return article && !several && !blank(all_text(article, std::string::npos)) ? article : nullptr;
    }

    // -- Putting text down

    void raw(std::string_view s, unsigned looks, int link, int field = -1, int picture = -1) {
        const piece as = { std::string(), looks, link, field, picture };

        if(m_text.empty() || !m_text.back().like(as)) m_text.push_back(as);

        m_text.back().text += s;
        m_said += s.size();
    }

    /** What has been put off until it was known that something follows. */
    void owed() {
        const bool first = m_text.empty();

        if(m_break) {
            if(!first) raw("\n", PLAIN, -1);
        }
        else if(m_apiece) {
            if(!first) raw(" · ", PLAIN, -1);
        }
        else if(m_space && !first && !is_space(m_text.back().text.back()) && !m_opened) {
            raw(" ", m_space_looks, m_space_link, m_space_field);
        }

        m_break = m_apiece = m_space = m_opened = false;
    }

    /** A space that is nobody's. */
    void between() {
        if(m_space) return;

        m_space = true;
        m_space_looks = PLAIN;
        m_space_link = -1;
        m_space_field = -1;
    }

    void say(std::string_view s) { say(s, m_looks); }

    void say(std::string_view s, unsigned looks) {
        if(s.empty()) return;

        owed();

        if(!m_script) return raw(s, looks, m_link, m_field, m_picture);

        for(const char& c : s) {
            const std::string_view up = script(c, m_script == '^');
            raw(up.empty() ? std::string_view(&c, 1) : up, looks, m_link, m_field, m_picture);
        }
    }

    /** A text node, with white space as CSS Text 4.1 has it. */
    void text(const std::string& s, const css::style& style) {
        if(!style.visible) return;

        std::string word;
        bool varied = false;

        const auto done = [&] {
            say(word);
            word.clear();
        };

        for(std::size_t at = 0; at < s.size(); ) {
            const std::size_t start = at;
            const char32_t c = utf8_decode(s, at);

            if(c == '\n' || c == ' ' || c == '\t' || c == '\r' || c == '\f') {
                if(c == '\n' ? style.keep_newlines : style.keep_spaces) {
                    if(c == '\n') {
                        done();
                        new_line();
                    }
                    else {
                        // A form feed is a space to html, and to a terminal
                        // is not.
                        word += c == '\t' && m_code ? '\t' : ' ';
                    }
                }
                else {
                    done();

                    // Of a run of them the first is the one there is, and it
                    // is in whatever that was in.
                    if(!m_space) {
                        m_space = true;
                        m_space_looks = m_looks;
                        m_space_link = m_link;
                        m_space_field = m_field;
                    }
                }

                varied = false;
                continue;
            }

            if(unwanted(c)) continue;

            // One is for the character before it. A string of them is somebody
            // writing where nobody can see.
            if(selector_of_variation(c)) {
                if(varied) continue;
                varied = true;
            }
            else {
                varied = false;
            }

            if(c == 0xFFFD) word += "\xef\xbf\xbd";
            else word.append(s, start, at - start);
        }

        done();
    }

    /** One the page asked for: a `<br>`, or a newline that counts. */
    void new_line() {
        // At the start of a paragraph it would be a gap, and there are gaps
        // enough. In code it is a line of it.
        if(m_break) {
            if(!m_text.empty() || m_code) raw("\n", PLAIN, -1);
            m_break = false;
        }

        if(!m_text.empty() || m_code) raw("\n", PLAIN, -1);

        m_space = m_apiece = false;
    }

    // -- Blocks

    /** Whether everything is going into one block whatever it is. */
    bool flat() const { return m_code || m_cell; }

    void emit(block b) {
        b.within = m_within;
        b.region = m_region;
        b.box = m_box;
        b.apart = m_apart && !m_out.blocks.empty();
        b.names.swap(m_names);

        m_apart = false;
        m_out.blocks.push_back(std::move(b));
    }

    /** The end of a paragraph, if there is one. */
    void flush() {
        m_space = m_apiece = false;

        if(flat()) {
            // Only if it is not at one already.
            m_break = m_break || (!m_text.empty() && m_text.back().text.back() != '\n');
            return;
        }

        m_break = false;

        while(!m_text.empty()) {
            std::string& s = m_text.back().text;

            while(!s.empty() && is_space(s.back())) s.pop_back();

            if(!s.empty()) break;

            m_text.pop_back();
        }

        // `&nbsp;`, which is how a page asked for a gap before there was CSS.
        if(std::all_of(m_text.begin(), m_text.end(),
                       [](const piece& p) { return blank(plain_spaces(p.text)); }))
            m_text.clear();

        if(m_text.empty()) {
            m_inline_level = 0;
            return;
        }

        block b;

        b.type = m_heading ? kind::heading : kind::paragraph;
        b.level = m_heading;
        b.text.swap(m_text);

        // One that a stylesheet has put on a line with something else is still
        // a heading, if it is what the line begins with and nearly all of it.
        std::size_t all = 0;
        for(const piece& p : b.text) all += p.text.size();

        const bool headed = !m_heading && m_inline_level && m_inline_end <= all && all - m_inline_end <= 40;

        if(headed) {
            b.type = kind::heading;
            b.level = m_inline_level;
            b.own = m_inline_end < all ? m_inline_end : 0;
            m_apart = true;
        }

        m_inline_level = 0;

        emit(std::move(b));

        if(headed) m_apart = true;
    }

    int contained(container::kind k, const std::string& marker = std::string()) {
        m_out.containers.push_back({ k, marker, m_within });

        return int(m_out.containers.size()) - 1;
    }

    // -- The walk

    /** Everything in `top`, without calling itself: it may be very deep. */
    void inside(const node* top) {
        const std::size_t bottom = m_open.size();

        for(const node* n = top->first; n; ) {
            const bool in = enter(n);

            if(in && n->first) {
                n = n->first;
                continue;
            }

            if(in) leave();

            while(!n->next) {
                n = n->parent;

                if(n == top) {
                    m_open.resize(bottom);
                    return;
                }

                leave();
            }

            n = n->next;
        }
    }

    /** @return whether to go into it, in which case leave() comes after */
    bool enter(const node* n) {
        if(n->type == node::kind::text) {
            text(n->data, style_of(n->parent));
            return false;
        }

        if(n->type != node::kind::element) return false;

        css::style style = style_of(n);

        if(style.shown == display::none) return false;

        if(m_no_menus && landmark(n) == region::kind::navigation) return false;

        // In a row, each is one of the things in it.
        if(!m_open.empty() && m_open.back().row) m_apiece = !m_text.empty();

        for(const char* const name : { "id", "name" }) {
            const std::string* const v = n->get(name);

            if(v && !v->empty() && (name[0] == 'i' || n->is("a"))) m_names.push_back(*v);
        }

        if(n->in == html::space::svg) {
            if(style.visible) picture(n, label(n));
            return false;
        }

        const int outside = m_box;

        if(boxed(n, style)) {
            flush();
            m_out.boxes.push_back({ style.floats == css::style::side::left });
            m_box = int(m_out.boxes.size()) - 1;
            style.shown = m_styles.at(n).shown;
        }

        if(n->in == html::space::html && instead(n, style)) {
            if(m_box != outside) flush();
            m_box = outside;
            return false;
        }

        frame f;

        f.n = n;
        f.box = outside;
        f.looks = m_looks;
        f.link = m_link;
        f.field = m_field;
        f.within = m_within;
        f.region = m_region;
        f.sectioned = m_sectioned;
        f.heading = m_heading;
        f.script = m_script;

        if(n->in == html::space::math) formula(n, f);
        else if(block_level(style.shown) && !m_row) begin_block(n, style, f);
        else begin_inline(n, style, f);

        if(one_of(n->name, { "article", "aside", "main", "nav", "section" })) m_sectioned = true;

        f.count = m_said;
        m_open.push_back(std::move(f));

        return true;
    }

    void leave() {
        frame f = std::move(m_open.back());

        m_open.pop_back();

        if(!f.after.empty()) {
            m_space = false;
            say(f.after, f.looks);
        }

        // A link with nothing in it but a picture of something is called what
        // it says it is called. One to somewhere on this page is the sign
        // beside a heading, and is left alone.
        if(m_link >= 0 && m_link != f.link && m_said == f.count) {
            const std::string* const href = f.n->get("href");

            if(href && !href->empty() && (*href)[0] != '#' && style_of(f.n).visible)
                say(label(f.n));
        }

        if(f.code) end_code();
        if(f.row || f.one) m_row--;
        if(f.list) m_lists.pop_back();
        if(f.block) flush();
        if(f.heads) {
            m_inline_end = 0;
            for(const piece& p : m_text) m_inline_end += p.text.size();
            between();
        }
        if(f.spaced) between();
        if(f.apart) m_apart = true;

        m_looks = f.looks;
        m_link = f.link;
        m_field = f.field;
        m_within = f.within;
        m_region = f.region;
        m_box = f.box;
        m_sectioned = f.sectioned;
        m_heading = f.heading;
        m_script = f.script;
    }

    static bool gap(const node* n) {
        // A list of single paragraphs is a list, whatever wrote it.
        if(n->is("p") && n->parent->is("li")) {
            // Stopping at the first there is, there being perhaps a great many.
            const node* other = n->parent->first;

            while(other && (other == n || other->type != node::kind::element)) other = other->next;

            if(!other) return false;
        }

        return n->in == html::space::html &&
            one_of(n->name, { "p", "h1", "h2", "h3", "h4", "h5", "h6", "pre", "listing", "xmp",
                              "blockquote", "figure", "table", "fieldset", "ul", "ol", "dl",
                              "menu", "dir", "hr" });
    }

    /**
     * Which landmark an element is, by HTML-AAM: its role, or what it is. A
     * `<header>` is a page's only if it is not in something that has its own.
     */
    std::optional<region::kind> landmark(const node* n) const {
        if(n->in != html::space::html) return std::nullopt;

        if(const std::string* const r = n->get("role")) {
            const std::string role = lower(clean(*r));

            if(role == "navigation") return region::kind::navigation;
            if(role == "banner") return region::kind::header;
            if(role == "contentinfo") return region::kind::footer;
            if(role == "complementary") return region::kind::aside;
            if(!role.empty()) return std::nullopt;
        }

        if(n->name == "nav") return region::kind::navigation;
        if(n->name == "aside") return region::kind::aside;
        if(n->name != "header" && n->name != "footer") return std::nullopt;

        if(m_sectioned) return std::nullopt;

        return n->name == "header" ? region::kind::header : region::kind::footer;
    }

    /** What a landmark is called, by itself or by another element for it. */
    std::string called(const node* n) {
        if(const std::string* const v = n->get("aria-label"))
            if(!blank(*v)) return clean(*v);

        const std::string* const by = n->get("aria-labelledby");

        if(!by || blank(*by)) return "";

        // Once for the page, and only for one that does this.
        if(!m_looked)
            for(const node* i = &m_page.root(); i; i = i->after(&m_page.root()))
                if(const std::string* const id = i->get("id")) m_ids.emplace(*id, i);

        m_looked = true;

        const auto i = m_ids.find(clean(*by));

        return i == m_ids.end() ? "" : clean(all_text(i->second, 256));
    }

    void begin_block(const node* n, const css::style& style, frame& f) {
        flush();

        f.block = true;

        if(const auto k = landmark(n); k && !flat()) {
            m_out.regions.push_back({ *k, called(n), m_region });
            m_region = int(m_out.regions.size()) - 1;
        }

        const bool list_ = one_of(n->name, { "ul", "ol", "menu", "dir" }) || n->name == "dl";

        // jlib: by what it is and not by its margins, which are not read. A
        // list in a list is part of it.
        f.apart = gap(n) && !(list_ && !m_lists.empty());

        if(f.apart) m_apart = true;

        if(list_) {
            list l;

            if(n->name == "ol") {
                const std::string* const type = n->get("type");
                const bool backwards = n->get("reversed");

                l.type = type && type->size() == 1 ? (*type)[0] : '1';
                l.step = backwards ? -1 : 1;
                l.next = number_in(n, "start", backwards ? items(n) : 1);
            }

            m_lists.push_back(l);
            f.list = true;
        }

        if(style.shown == display::list_item) item(n, style.marker);
        else if(n->name == "blockquote" && !flat()) m_within = contained(container::kind::quote);
        else if(n->name == "dd" && !flat()) m_within = contained(container::kind::indented);

        if(n->name.size() == 2 && n->name[0] == 'h' && n->name[1] >= '1' && n->name[1] <= '6')
            m_heading = n->name[1] - '0';

        if(one_of(n->name, { "pre", "listing", "xmp", "plaintext" }) && !flat()) {
            m_code = f.code = true;
            m_language = language(n);
        }
        else if(one_of(style.shown, { display::flex, display::grid, display::table_row }) &&
                !flat() && in_a_row(n)) {
            f.row = true;
            m_row++;
        }

        looks_of(n);
        link_of(n);
    }

    static bool one_of(display d, std::initializer_list<display> all) {
        return std::find(all.begin(), all.end(), d) != all.end();
    }

    static bool one_of(std::string_view s, std::initializer_list<std::string_view> all) {
        return page::one_of(s, all);
    }

    void begin_inline(const node* n, const css::style& style, frame& f) {
        // A block, but in a row, where all it can do is not touch the next.
        if(block_level(style.shown)) {
            between();
            f.spaced = true;
        }
        else if(style.shown != display::inline_ && style.shown != display::contents) {
            // Two boxes side by side do not touch either, though there is no
            // space between them.
            const node* const p = n->previous;

            if(p && shown(p) && style_of(p).shown == style.shown) between();
        }

        looks_of(n);
        link_of(n);

        const std::string& name = n->name;

        if(name.size() == 2 && name[0] == 'h' && name[1] >= '1' && name[1] <= '6' && !flat() && !m_row &&
           m_text.empty()) {
            m_inline_level = name[1] - '0';
            f.heads = true;
        }

        if(name == "q") {
            say("“");
            f.after = "”";
        }
        else if(name == "rt" || style.shown == display::ruby_text) {
            say("(");
            f.after = ")";
        }
        else if(name == "button") {
            m_field = control(n);
            say("[");
            m_opened = true;
            f.after = "]";
            f.one = true;
            m_row++;
        }
        else if(name == "sup" || name == "sub") {
            scripted(n, name == "sup");
        }
    }

    /** `x<sup>2</sup>` is not x2. */
    void scripted(const node* n, bool above) {
        const std::string all = all_text(n, 33);
        const std::string word = lower(clean(all));

        if(word.empty() || m_code) return;

        if(all.size() <= 32 && std::all_of(all.begin(), all.end(), [above](char c) { return !script(c, above).empty(); })) {
            m_script = above ? '^' : '_';
            return;
        }

        const char before = m_text.empty() || m_space ? ' ' : m_text.back().text.back();

        // As it would be typed, if it is to do with what it follows: and not
        // for 1st, or a trademark, or a [note].
        if((std::isalnum((unsigned char)before) || before == ')') &&
           std::isalnum((unsigned char)word[0]) &&
           !one_of(word, { "st", "nd", "rd", "th", "er", "e", "o", "a", "tm", "sm", "r" }))
            say(above ? "^" : "_");
    }

    void looks_of(const node* n) {
        const std::string& name = n->name;

        if(one_of(name, { "b", "strong" })) m_looks |= BOLD;
        else if(one_of(name, { "i", "em", "cite", "dfn", "var" })) m_looks |= ITALIC;
        else if(one_of(name, { "code", "kbd", "samp", "tt" }) && !m_code) m_looks |= CODE;
        else if(one_of(name, { "s", "del", "strike" })) m_looks |= STRUCK;
    }

    /**
     * A whole address. Not from clean(): a newline in one is nothing at all,
     * and as a space it would make "java script:" of what a browser runs.
     */
    std::string address(const std::string& s) const {
        std::string out;

        for(std::size_t at = 0; at < s.size(); ) {
            const char32_t c = utf8_decode(s, at);
            if(!unwanted(c)) utf8_append(out, c);
        }

        return URL::resolve(m_base, out);
    }

    void link_of(const node* n) {
        const std::string* const href = n->is("a") ? n->get("href") : nullptr;

        if(!href) return;

        const std::string to = address(*href);
        const std::string scheme = lower(to.substr(0, to.find(':')));

        // Which are things to be done and not places to go.
        if(to.empty() || one_of(scheme, { "javascript", "data", "vbscript", "blob" })) return;

        const auto known = m_links.emplace(to, int(m_out.links.size()));

        if(known.second) m_out.links.push_back(to);

        m_link = known.first->second;
    }

    static long items(const node* n) {
        long all = 0;

        for(const node* c = n->first; c; c = c->next) all += c->is("li");

        return all;
    }

    void item(const node* n, bool marked) {
        std::string marker;

        if(n->is("summary")) {
            marker = "▾";
        }
        else if(n->is("li") && !m_lists.empty() && m_lists.back().type) {
            list& l = m_lists.back();
            const long at = number_in(n, "value", l.next);

            l.next = at + l.step;
            marker = numbered(at, l.type);
        }
        else {
            static const char* const BULLETS[] = { "•", "◦", "▪" };

            marker = BULLETS[std::min<std::size_t>(m_lists.empty() ? 0 : m_lists.size() - 1, 2)];
        }

        // One without is still in something if that is in something, or a
        // table of contents would lose its shape.
        if(!marked) {
            if(!flat() && m_lists.size() > 1) m_within = contained(container::kind::item);
        }
        else if(!flat()) m_within = contained(container::kind::item, marker);
        else if(!m_code) { say(marker); between(); }
    }

    /**
     * What code is in, going by the names highlighters give their classes: on
     * the `<pre>`, on the `<code>` in it, or on what is round it.
     */
    std::string language(const node* n) const {
        const node* first = n->first;

        while(first && first->type != node::kind::element) first = first->next;

        for(const node* const e : { first, n, (const node*)n->parent, (const node*)n->parent->parent }) {
            if(!e || e->type != node::kind::element) continue;

            const std::string* const c = e->get("class");

            if(!c) continue;

            for(const std::string_view with : { "language-", "lang-", "highlight-source-", "highlight-" }) {
                std::size_t at = c->find(with);

                if(at == std::string::npos || (at && !is_space((*c)[at - 1]))) continue;

                std::string out;

                for(at += with.size(); at < c->size(); at++) {
                    const char k = (*c)[at];
                    if(!std::isalnum((unsigned char)k) && k != '+' && k != '#' && k != '-' && k != '_') break;
                    out += k;
                }

                if(!out.empty() && !one_of(out, { "none", "text", "plain", "plaintext", "default", "notranslate" }))
                    return out;
            }
        }

        return "";
    }

    void end_code() {
        m_code = false;
        m_break = m_space = false;

        // The newlines at the end are there for the sake of the </pre>.
        while(!m_text.empty()) {
            std::string& s = m_text.back().text;

            while(!s.empty() && s.back() == '\n') s.pop_back();

            if(!s.empty()) break;

            m_text.pop_back();
        }

        if(std::all_of(m_text.begin(), m_text.end(), [](const piece& p) { return blank(p.text); })) {
            m_text.clear();
            return;
        }

        block b;

        b.type = kind::code;
        b.language = m_language;
        b.text.swap(m_text);

        emit(std::move(b));
    }

    // -- What is not text, but has some

    static std::string label(const node* n) {
        for(const char* const name : { "aria-label", "title", "alt" })
            if(const std::string* const v = n->get(name))
                if(!blank(*v)) return clean(*v);

        if(n->in == html::space::svg)
            for(const node* c = n->first; c; c = c->next)
                if(c->type == node::kind::element && c->name == "title")
                    return clean(all_text(c, 1024));

        return "";
    }

    void picture(const node*, const std::string& says) {
        if(!says.empty()) say(says, m_looks | PICTURE);
    }

    /** What is said for an element rather than going into it. */
    bool instead(const node* n, const css::style& style) {
        const std::string& name = n->name;

        const auto value = [n](const char* a) {
            const std::string* const v = n->get(a);
            return v ? clean(*v) : std::string();
        };

        if(name == "br") {
            if(m_row) between();
            else new_line();
            return true;
        }

        if(name == "wbr") return true;

        // The sign beside a heading that is a link to the heading.
        if(name == "a") {
            const std::string* const href = n->get("href");

            return href && !href->empty() && (*href)[0] == '#' &&
                one_of(clean(all_text(n, 16)), { "¶", "#", "§", "🔗", "∞" });
        }

        if(name == "hr") {
            if(m_row) return true;

            flush();

            if(!flat()) {
                block b;
                b.type = kind::rule;
                m_apart = true;
                emit(std::move(b));
                m_apart = true;
            }
            return true;
        }

        if(one_of(name, { "input", "select", "textarea", "iframe", "video", "audio", "embed",
                          "meter", "progress", "img" }) && !style.visible)
            return true;

        if(name == "img") {
            std::string says = value("alt");

            m_picture = picture_of(n, says);
            if(m_picture >= 0 && says.empty() && m_say_pictures && worth_saying(n)) says = "picture";

            picture(n, says);
            m_picture = -1;
            return true;
        }

        if(one_of(name, { "input", "textarea", "select" })) {
            const int before = m_field;

            m_field = control(n);

            // One too many to keep, on a page that is made of nothing else, is
            // there and cannot be used.
            say(shown_field(m_field >= 0 ? m_out.fields[std::size_t(m_field)] : field_of(n)));
            m_field = before;
            return true;
        }

        if(name == "button") {
            // One with nothing in it but a picture.
            if(!blank(all_text(n, 4096))) return false;

            const std::string says = label(n);

            if(!says.empty() && style.visible) {
                m_field = control(n);
                say("[" + says + "]");
                m_field = -1;
            }
            return true;
        }

        if(one_of(name, { "iframe", "video", "audio", "embed" })) {
            elsewhere(n);
            return true;
        }

        if(one_of(name, { "meter", "progress" })) {
            const std::string v = value("value"), most = value("max");

            if(!v.empty()) say(most.empty() ? v : v + "/" + most);
            return true;
        }

        if(one_of(style.shown, { display::table, display::inline_table }) && !m_row && !flat() &&
           is_data(n)) {
            table(n);
            return true;
        }

        return false;
    }

    // -- Pictures

    /** A number that an attribute says, or none if it says nothing of the kind. */
    static long pixels(const node* n, const char* name) { return number_in(n, name, -1); }

    /**
     * Of what there is in a `srcset`, the smallest that is as wide as anybody
     * here can see, or if it does not say how wide they are, the first.
     */
    static std::string from_set(const std::string& s) {
        std::string best;
        long wide = 0;

        for(std::size_t at = 0; at < s.size(); ) {
            while(at < s.size() && (is_space(s[at]) || s[at] == ',')) at++;

            std::size_t end = at;
            while(end < s.size() && !is_space(s[end])) end++;

            std::string url = s.substr(at, end - at);
            const std::size_t next = std::min(s.size(), s.find(',', end));
            const std::string says = clean(s.substr(end, next - end));

            // One with nothing after it may have the comma at the end of it.
            while(!url.empty() && url.back() == ',') url.pop_back();

            const long w = !says.empty() && says.back() == 'w' ? std::strtol(says.c_str(), nullptr, 10) : 0;

            if(!url.empty() && (best.empty() || (w && (wide < 400 ? w > wide : w >= 400 && w < wide)))) {
                best = url;
                wide = w;
            }

            at = says.empty() && end < s.size() && s[end - 1] == ',' ? end : next;
        }

        return best;
    }

    /** Which picture an `<img>` is, or -1 if it is none that can be had. */
    int picture_of(const node* n, const std::string& says) {
        const long w = pixels(n, "width"), h = pixels(n, "height");

        if((w >= 0 && w <= 2) || (h >= 0 && h <= 2) || m_out.pictures.size() >= MOST_FIELDS) return -1;

        // What is there until a script puts the picture there is not it.
        for(const char* const name : { "src", "data-src", "data-lazy-src", "data-original", "srcset", "data-srcset" }) {
            const std::string* const v = n->get(name);

            if(!v || blank(*v)) continue;

            const bool set = std::string_view(name).ends_with("srcset");
            const std::string url = address(set ? from_set(*v) : clean(*v));
            const std::string scheme = lower(url.substr(0, url.find(':')));

            if(!one_of(scheme, { "http", "https", "file", "cid" })) continue;

            m_out.pictures.push_back({ url, says });

            return int(m_out.pictures.size()) - 1;
        }

        return -1;
    }

    /**
     * Whether one that the page says nothing of is to be seen. `alt=""` is how
     * it says that one is only for looks, which is as often as not said of what
     * has a caption.
     */
    static bool worth_saying(const node* n) {
        const long w = pixels(n, "width"), h = pixels(n, "height");

        if((w >= 0 && w < 48) || (h >= 0 && h < 48)) return false;
        if(!n->get("alt")) return true;

        int up = 0;
        for(const node* p = n->parent; p && up < 6; p = p->parent, up++) if(p->is("figure")) return true;

        return false;
    }

    // -- Forms

    static std::string shown_field(const field& f) { return page::shown(f); }

    int control(const node* n) const {
        const auto i = m_controls.find(n);
        return i == m_controls.end() ? -1 : i->second;
    }

    /** What a control is, but for its form and its label. */
    static field field_of(const node* n, std::size_t most_options = 1000) {
        typedef field::kind kind;

        field f;

        // Not cleaned: it is sent back to whoever wrote it.
        const auto raw = [n](const char* a) {
            const std::string* const v = n->get(a);
            return v ? *v : std::string();
        };

        f.name = raw("name");
        f.value = raw("value");
        f.hint = clean(raw("placeholder"));
        f.disabled = n->get("disabled") != nullptr;
        f.method = lower(raw("formmethod"));

        if(n->name == "textarea") {
            f.type = kind::lines;
            f.value = all_text(n, 1 << 20);
            return f;
        }

        if(n->name == "select") {
            f.type = kind::choice;
            f.several = n->get("multiple") != nullptr;

            bool any = false;

            for(const node* o = n->after(n); o && f.options.size() < most_options; o = o->after(n)) {
                if(!o->is("option")) continue;

                const std::string text = clean(all_text(o, 1024));
                const std::string* const v = o->get("value");

                f.options.push_back({ v ? *v : text, text, o->get("selected") != nullptr, o->get("disabled") != nullptr });

                // Of one that takes one, the last that says so.
                if(f.options.back().on && !f.several && any)
                    for(std::size_t i = 0; i + 1 < f.options.size(); i++) f.options[i].on = false;

                any = any || f.options.back().on;
            }

            if(!any && !f.several)
                for(field::option& o : f.options) if(!o.disabled) { o.on = true; break; }

            return f;
        }

        const std::string type = lower(clean(raw("type")));

        if(n->name == "button") {
            f.type = type == "reset" ? kind::reset : type == "button" ? kind::button : kind::submit;
            f.label = clean(all_text(n, 1024));
            return f;
        }

        static const std::map<std::string, kind> TYPES = {
            { "password", kind::password }, { "hidden", kind::hidden }, { "checkbox", kind::checkbox },
            { "radio", kind::radio }, { "submit", kind::submit }, { "image", kind::image }, { "reset", kind::reset },
            { "button", kind::button }, { "file", kind::file }
        };

        const auto t = TYPES.find(type);

        f.type = t == TYPES.end() ? kind::text : t->second;
        f.on = n->get("checked") != nullptr;

        if((f.type == kind::checkbox || f.type == kind::radio) && !n->get("value")) f.value = "on";

        // One that is said to be a button is what opens a menu without a
        // script, and there is a label beside it. It is not a box to tick.
        if(f.type == kind::checkbox && clean(raw("role")) == "button") f.type = kind::hidden, f.disabled = true;

        if(f.type == kind::submit || f.type == kind::reset || f.type == kind::button || f.type == kind::image) {
            f.label = clean(raw(f.type == kind::image ? "alt" : "value"));

            if(f.label.empty()) f.label = label(n);
            if(f.label.empty() && f.type == kind::submit) f.label = "Submit";
            if(f.label.empty() && f.type == kind::reset) f.label = "Reset";
        }

        return f;
    }

    /** Every form, and every control, wherever they are. */
    void controls() {
        const node* const root = &m_page.root();

        std::map<const node*, int> forms;
        std::map<std::string, int> ids;             // of forms
        std::set<int> searches;                     // and which say that they are one
        std::map<std::string, std::string> labels;  // by what they are for
        std::vector<std::pair<int, std::string> > elsewhere;

        std::size_t options = MOST_OPTIONS;

        // What is in a <fieldset disabled> is as well, up to here.
        const node* off_until = nullptr;
        bool off = false;

        for(const node* n = root; n; n = n->after(root)) {
            if(off && n == off_until) off = false;
            if(n->type != node::kind::element || n->in != html::space::html) continue;

            if(n->name == "form" && m_out.forms.size() < MOST_FIELDS) {
                const auto get = [n](const char* a) {
                    const std::string* const v = n->get(a);
                    return v ? clean(*v) : std::string();
                };

                form f;

                f.action = action(get("action"));
                f.method = lower(get("method"));
                f.encoding = lower(get("enctype"));

                if(f.method.empty()) f.method = "get";

                // Its role, or that of what it is all there is in.
                for(const node* p = n; p && (p == n || p == n->parent); p = p->parent)
                    if(const std::string* const r = p->get("role"); (r && lower(clean(*r)) == "search") || p->is("search"))
                        searches.insert(int(m_out.forms.size()));

                forms.emplace(n, int(m_out.forms.size()));
                if(const std::string* const id = n->get("id")) ids.emplace(*id, int(m_out.forms.size()));
                m_out.forms.push_back(std::move(f));
            }
            else if(n->name == "label") {
                if(const std::string* const f = n->get("for")) labels.emplace(*f, clean(all_text(n, 256)));
            }
            else if(n->name == "fieldset" && n->get("disabled") && !off) {
                off = true;
                off_until = n->past(root);
            }
            else if(one_of(n->name, { "input", "select", "textarea", "button" }) && m_out.fields.size() < MOST_FIELDS) {
                field f = field_of(n, options);

                options -= std::min(options, f.options.size());
                f.disabled = f.disabled || off;

                if(const std::string* const a = n->get("formaction")) f.action = action(clean(*a));

                const int at = int(m_out.fields.size());

                if(const std::string* const by = n->get("form")) elsewhere.push_back({ at, *by });
                else if(const auto i = forms.find(m_page.form_of(n)); i != forms.end()) f.form = i->second;

                m_controls.emplace(n, at);
                m_out.fields.push_back(std::move(f));
            }
        }

        // What may come after what it is about.
        for(const auto& e : elsewhere)
            if(const auto i = ids.find(e.second); i != ids.end()) m_out.fields[std::size_t(e.first)].form = i->second;

        std::map<const node*, std::string> around;

        for(const auto& c : m_controls) {
            field& f = m_out.fields[std::size_t(c.second)];

            if(f.type == field::kind::text && f.form >= 0) {
                const std::string* const type = c.first->get("type");

                // By what it says, or by what they are nearly always called.
                f.search = (type && lower(clean(*type)) == "search") || searches.count(f.form) ||
                    one_of(lower(f.name), { "q", "query", "search", "search_query", "searchterm", "keyword", "keywords",
                                            "terms", "s" });
            }

            if(!f.label.empty() || f.type == field::kind::hidden) continue;

            if(const std::string* const v = c.first->get("aria-label")) f.label = clean(*v);

            if(f.label.empty())
                if(const std::string* const id = c.first->get("id"))
                    if(const auto i = labels.find(*id); i != labels.end()) f.label = i->second;

            // One it is in, if that is near.
            const node* p = c.first->parent;

            for(int up = 0; f.label.empty() && p && up < 8; up++, p = p->parent)
                if(p->is("label")) {
                    // Read once, however many there are in it.
                    const auto known = around.try_emplace(p);
                    if(known.second) known.first->second = clean(all_text(p, 256));
                    f.label = known.first->second;
                }

            if(f.label.empty()) f.label = !f.hint.empty() ? f.hint : label(c.first);
            if(f.label.empty()) f.label = clean(f.name);
        }
    }

    /** Where a form is sent, which if it does not say is here. */
    std::string action(const std::string& s) const {
        return s.empty() ? m_out.where.substr(0, m_out.where.find('#')) : address(s);
    }

    /** A frame or a film: that it is there, and where. */
    void elsewhere(const node* n) {
        const std::string* src = n->get("src");

        for(const node* c = n->first; c && !src; c = c->next) if(c->is("source")) src = c->get("src");

        if(!src || blank(*src) || src->compare(0, 6, "about:") == 0) return;

        const int before = m_link;
        const std::string says = label(n);

        const std::string to = address(*src);
        const std::string scheme = lower(to.substr(0, to.find(':')));

        if(one_of(scheme, { "javascript", "data", "vbscript", "blob" })) return;

        const auto known = m_links.emplace(to, int(m_out.links.size()));

        if(known.second) m_out.links.push_back(to);

        m_link = known.first->second;
        say("[" + (n->name == "iframe" || n->name == "embed" ? std::string("frame") : n->name) +
            (says.empty() ? "" : ": " + says) + "]");
        m_link = before;
    }

    /** MathML, near enough to be read: `a^2`, `(a+b)/c`. */
    void formula(const node* n, frame& f) {
        if(n->name == "math") {
            // Which somebody has written out already, in TeX as a rule.
            return;
        }

        const node* const p = n->parent;

        if(p->in == html::space::math && p->type == node::kind::element) {
            int at = 0;

            for(const node* c = n->previous; c && at < 3; c = c->previous)
                at += c->type == node::kind::element;

            if(at == 1 && p->name == "mfrac") say("/");
            else if(at == 1 && one_of(p->name, { "msup", "mover" })) say("^");
            else if(at == 1 && one_of(p->name, { "msub", "munder", "msubsup", "munderover" })) say("_");
            else if(at == 2 && one_of(p->name, { "msubsup", "munderover" })) say("^");

            if(n->name == "mrow" && n->first != n->last &&
               one_of(p->name, { "mfrac", "msup", "msub", "msubsup", "munder", "mover", "munderover" })) {
                say("(");
                f.after = ")";
            }
        }

        if(n->name == "msqrt" || n->name == "mroot") {
            say("√(");
            f.after = ")";
        }
    }

    // -- Tables, and rows

    /**
     * Whether what is in `n` can go on one line: a menu, a row of buttons.
     *
     * CSS says that things are in a row and not how long the row is, and a page
     * laid out in columns is a row too. So: a few of them, short, and none with
     * more than one block of text in it.
     */
    bool in_a_row(const node* n) const {
        int things = 0;
        std::size_t looked_at = 0;

        // Counted as well, or a page of rows in rows would be read once for
        // each of them.
        const auto says_something = [&looked_at](const node* top) {
            for(const node* m = top; m && ++looked_at <= 2000; m = m->after(top))
                if(m->type == node::kind::text && !blank(m->data)) return true;
            return false;
        };

        for(const node* c = n->first; c; c = c->next) {
            if(c->type == node::kind::text && !blank(c->data)) return false;
            if(!shown(c)) continue;

            std::size_t length = 0;
            int blocks = 0;

            for(const node* m = c; m; ) {
                if(++looked_at > 2000) return false;

                if(m->type == node::kind::text) {
                    if(!blank(m->data)) length += clean(m->data).size() + 1;
                }
                else if(m->type == node::kind::element) {
                    const css::style s = style_of(m);

                    if(s.shown == display::none) { m = m->past(c); continue; }

                    if(m->in == html::space::html &&
                       one_of(m->name, { "table", "pre", "blockquote", "hr", "h1", "h2", "h3", "iframe" }))
                        return false;

                    // Counted where text begins, so that a wrapper round one
                    // thing is still one.
                    if(block_level(s.shown))
                        for(const node* t = m->first; t; t = t->next)
                            if((t->type == node::kind::text && !blank(t->data)) ||
                               (t->type == node::kind::element && !block_level(style_of(t).shown) &&
                                shown(t) && says_something(t))) { blocks++; break; }
                }

                if(length > 60 || blocks > 1) return false;

                m = m->after(c);
            }

            if(length) things++;
        }

        return things > 1;
    }

    /** The rows of a table, and not of any in it. */
    std::vector<const node*> rows(const node* table) const {
        std::vector<const node*> out;

        for(const node* n = table->after(table); n; ) {
            if(n->type == node::kind::element) {
                const display d = style_of(n).shown;

                if(d == display::table_row) out.push_back(n);

                if(d == display::none || d == display::table_row || d == display::table) {
                    n = n->past(table);
                    continue;
                }
            }

            n = n->after(table);
        }

        return out;
    }

    /**
     * Whether a table is a table, and not a page from when that was how one
     * was laid out. It is one if its cells are short and simple.
     */
    bool is_data(const node* t) const {
        const std::string* const role = t->get("role");

        if(role && one_of(*role, { "presentation", "none" })) return false;

        for(const node* n = t->after(t); n; n = n->after(t)) {
            if(n->type != node::kind::element) continue;

            if(n->is("table") || n->is("pre") || n->is("h1") || n->is("h2")) return false;
        }

        std::size_t across = 0;

        const std::vector<const node*> all = rows(t);

        for(const node* r : all) {
            std::size_t cells = 0;

            for(const node* c = r->first; c; c = c->next) {
                if(!shown(c)) continue;

                cells += std::size_t(columns(c));

                if(clean(all_text(c, 1200)).size() > 600) return false;
            }

            across = std::max(across, cells);
        }

        return all.size() > 1 && across > 1 && across <= 64;
    }

    static int columns(const node* cell) {
        return int(std::max(1L, std::min(64L, number_in(cell, "colspan", 1))));
    }

    void table(const node* t) {
        flush();

        m_apart = true;

        // What it is called comes above it, wherever it is.
        for(const node* c = t->first; c; c = c->next)
            if(shown(c) && style_of(c).shown == display::table_caption) {
                inside(c);
                flush();
            }

        block b;

        b.type = kind::table;

        // How many more rows a cell above comes down, by column.
        std::vector<long> down;

        for(const node* r : rows(t)) {
            std::vector<cell> row;
            std::size_t at = 0;

            const auto covered = [&] {
                for(; at < down.size() && down[at] > 0; at++) {
                    down[at]--;
                    row.push_back(cell());
                }
            };

            names_of(r);

            for(const node* c = r->first; c; c = c->next) {
                if(!shown(c)) continue;

                covered();

                cell one;

                one.columns = columns(c);
                one.heading = c->is("th");

                const long rows_down = std::max(1L, std::min(1000L, number_in(c, "rowspan", 1)));

                for(int i = 0; i < one.columns; i++, at++) {
                    if(down.size() <= at) down.resize(at + 1);
                    down[at] = rows_down - 1;
                }

                one.text = cell_text(c);
                row.push_back(std::move(one));
            }

            covered();

            if(std::any_of(row.begin(), row.end(), [](const cell& c) { return !c.text.empty(); }))
                b.rows.push_back(std::move(row));
        }

        if(!b.rows.empty()) emit(std::move(b));

        m_apart = true;
    }

    void names_of(const node* n) {
        if(const std::string* const id = n->get("id")) if(!id->empty()) m_names.push_back(*id);
    }

    pieces cell_text(const node* c) {
        names_of(c);

        // As if it were the only thing there is.
        m_cell = true;
        inside(c);
        m_cell = false;

        m_space = m_break = m_apiece = false;

        while(!m_text.empty()) {
            std::string& s = m_text.back().text;

            while(!s.empty() && is_space(s.back())) s.pop_back();

            if(!s.empty()) break;

            m_text.pop_back();
        }

        pieces out;
        out.swap(m_text);
        return out;
    }

    const html::document& m_page;
    const css::computed& m_styles;
    std::string m_base;
    const node* m_top = nullptr;

    content m_out;
    std::map<std::string, int> m_links;
    std::map<const node*, int> m_controls;      ///< in m_out.fields

    std::vector<frame> m_open;
    std::vector<list> m_lists;

    pieces m_text;                  ///< the paragraph so far
    std::size_t m_said = 0;         ///< bytes of text, over all
    std::vector<std::string> m_names;

    unsigned m_looks = PLAIN;
    int m_link = -1;
    int m_field = -1;
    int m_picture = -1;
    const bool m_say_pictures;
    /** A heading that is not a block: which, and where in m_text it ends. */
    int m_inline_level = 0;
    std::size_t m_inline_end = 0;

    int m_region = -1;
    int m_box = -1;
    bool m_no_menus = false;        ///< whether navigation is left out
    bool m_sectioned = false;       ///< in something with a header of its own
    std::map<std::string, const node*> m_ids;
    bool m_looked = false;
    int m_within = -1;
    int m_heading = 0;
    char m_script = 0;              ///< `^` or `_`, in digits Unicode has up there

    bool m_space = false;           ///< white space, if anything comes after it
    unsigned m_space_looks = PLAIN; ///< and what it was in
    int m_space_link = -1;
    int m_space_field = -1;
    bool m_break = false;           ///< a new line, the same
    bool m_apiece = false;          ///< the next thing in a row, the same
    bool m_opened = false;          ///< just after a bracket, where no space goes
    bool m_apart = false;           ///< a gap above the next block

    int m_row = 0;
    bool m_code = false;
    bool m_cell = false;
    std::string m_language;
};

// ---------------------------------------------------------------------------
// Lines

std::size_t columns_of(const pieces& all) {
    std::size_t n = 0;

    for(const piece& p : all) n += utf8_columns(p.text);

    return n;
}

void add(pieces& to, const std::string& s, const piece& as) {
    if(s.empty()) return;

    if(!to.empty() && to.back().like(as)) to.back().text += s;
    // Not a copy of `as` with its text replaced: that is a paragraph, this a line
    // of it, and a string keeps the room it once had, here for as long as it
    // takes to make all of them.
    else to.push_back({ s, as.looks, as.link, as.field, as.picture });
}

void add(pieces& to, const std::string& s, unsigned looks = PLAIN, int link = -1) { add(to, s, piece{ "", looks, link }); }

/** One character, as far as where a line may end goes. */
struct glyph {
    char32_t c;
    std::uint32_t begin, end;       ///< in its piece
    std::uint32_t in;               ///< which piece
    int columns;
};

/** Whether a line may end after `a`, with `b` to begin the next. */
bool may_end(const glyph* before, const glyph& a, const glyph& b) {
    if(b.columns == 0 || a.c == 0x200D) return false;
    if(a.c == ' ') return b.c != ' ';

    const auto word = [](char32_t c) {
        return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c >= 0xC0;
    };

    if(a.c == '-') return before && word(before->c) && word(b.c);
    if(a.c == 0x2014) return true;

    // Chinese and Japanese end a line anywhere, but not so that the next begins
    // with what closes something, or this one ends with what opens it.
    if(a.columns == 2 || b.columns == 2) {
        if(a.c == 0xA0 || b.c == 0xA0 || b.c == ' ') return false;

        static const std::u32string CLOSES = U"、。，．：；？！）」』】〉》〕］｝〟’”ー々ぁぃぅぇぉっゃゅょァィゥェォッャュョ,.:;?!)]}%";
        static const std::u32string OPENS = U"（「『【〈《〔［｛〝‘“([{$";

        return CLOSES.find(b.c) == std::u32string::npos && OPENS.find(a.c) == std::u32string::npos;
    }

    return false;
}

/** Text in lines of a width, and always at least one. */
std::vector<pieces> wrapped(pieces all, std::size_t width) {
    // What a page says of a picture is told from what it says.
    for(piece& p : all) if(p.looks & PICTURE) p.text = "[" + p.text + "]";

    std::vector<glyph> g;

    for(std::size_t i = 0; i < all.size(); i++) {
        const std::string& s = all[i].text;

        for(std::size_t at = 0; at < s.size(); ) {
            const std::size_t begin = at;
            const char32_t c = utf8_decode(s, at);

            g.push_back({ c, std::uint32_t(begin), std::uint32_t(at), std::uint32_t(i), utf8_columns(c) });
        }
    }

    std::vector<pieces> out;

    const auto line_of = [&](std::size_t from, std::size_t to) {
        while(to > from && g[to - 1].c == ' ') to--;

        pieces one;

        while(from < to) {
            const std::uint32_t in = g[from].in;
            std::size_t last = from;

            while(last < to && g[last].in == in) last++;

            add(one, plain_spaces(all[in].text.substr(g[from].begin, g[last - 1].end - g[from].begin)),
                all[in]);
            from = last;
        }

        out.push_back(std::move(one));
    };

    std::size_t start = 0, chance = 0, columns = 0;

    for(std::size_t i = 0; i < g.size(); ) {
        if(g[i].c == '\n') {
            line_of(start, i);
            start = chance = ++i;
            columns = 0;
            continue;
        }

        if(columns + std::size_t(g[i].columns) > width && i > start && g[i].c != ' ') {
            // At the last place it could, or if there was none, here.
            const std::size_t end = chance > start ? chance : i;

            line_of(start, end);
            start = chance = end;
            columns = 0;

            for(std::size_t k = start; k < i; k++) columns += std::size_t(g[k].columns);

            continue;
        }

        columns += std::size_t(g[i].columns);

        if(i + 1 < g.size() && may_end(i > start ? &g[i - 1] : nullptr, g[i], g[i + 1])) chance = i + 1;

        i++;
    }

    line_of(start, g.size());

    return out;
}

/** What goes down the left of a block. */
class margin {
public:
    /**
     * @param quote    what is down the side of a quotation
     * @param indented what something merely indented has on its first line
     * @param dashes   whether every bullet is a dash, as Markdown has them
     */
    margin(const content& c, const std::string& quote, const std::string& indented, bool dashes)
        : m_c(&c), m_quote(quote), m_indented(indented), m_dashes(dashes),
          m_shown(c.containers.size())
    {}

    struct sides {
        std::string first;          ///< of its first line, markers and all
        std::string rest;
        std::string gap;            ///< of the empty line above it
        bool begins = false;        ///< whether there is a marker in `first`
    };

    /** @param most how wide it may be. Past that, the outermost are left out */
    sides of(int within, std::size_t most) {
        std::vector<int> chain;

        for(int i = within; i >= 0; i = m_c->containers[std::size_t(i)].within) chain.push_back(i);

        std::size_t wide = 0, keep = 0;

        for(; keep < chain.size(); keep++) {
            wide += utf8_columns(mark(m_c->containers[std::size_t(chain[keep])]));
            if(wide > most) break;
        }

        sides s;

        for(std::size_t k = chain.size(); k-- > 0; ) {
            const std::size_t i = std::size_t(chain[k]);
            const container& c = m_c->containers[i];
            const bool seen = m_shown[i];

            m_shown[i] = true;

            if(k >= keep) continue;

            if(c.type == container::kind::quote) {
                s.first += m_quote;
                s.rest += m_quote;
                if(seen) s.gap += m_quote;
                continue;
            }

            const std::string spaces(utf8_columns(mark(c)), ' ');

            s.first += seen ? spaces : mark(c);
            s.rest += spaces;
            if(seen) s.gap += spaces;
            s.begins = s.begins || !seen;
        }

        while(!s.gap.empty() && s.gap.back() == ' ') s.gap.pop_back();

        return s;
    }

private:
    std::string mark(const container& c) const {
        if(c.type == container::kind::quote) return m_quote;
        if(c.type == container::kind::indented) return m_indented;

        // An item of a list that has no markers, in another list.
        if(c.marker.empty()) return m_dashes ? "- " : "  ";

        // A number ends in a full stop, and a bullet does not.
        return (m_dashes && c.marker.back() != '.' ? "-" : c.marker) + " ";
    }

    const content* m_c;
    std::string m_quote, m_indented;
    bool m_dashes;
    std::vector<bool> m_shown;
};

/** How wide each column of a table is to be, or nothing if it cannot be. */
std::vector<std::size_t> column_widths(const block& b, std::size_t width) {
    std::vector<std::size_t> want;

    for(const std::vector<cell>& row : b.rows) {
        std::size_t at = 0;

        for(const cell& c : row) {
            if(want.size() < at + std::size_t(c.columns)) want.resize(at + std::size_t(c.columns));

            if(c.columns == 1)
                for(const pieces& l : wrapped(c.text, std::string::npos))
                    want[at] = std::max(want[at], columns_of(l));

            at += std::size_t(c.columns);
        }
    }

    // One across several is made to fit them, as far as it can be: they have to
    // have room for its longest word.
    for(const std::vector<cell>& row : b.rows) {
        std::size_t at = 0;

        for(const cell& c : row) {
            const std::size_t end = at + std::size_t(c.columns);

            if(c.columns > 1) {
                std::size_t word = 0, longest = 0, have = 2 * (end - at - 1);

                for(const piece& p : c.text)
                    for(std::size_t k = 0; k < p.text.size(); ) {
                        const char32_t ch = utf8_decode(p.text, k);
                        word = ch == ' ' || ch == '\n' ? 0 : word + std::size_t(utf8_columns(ch));
                        longest = std::max(longest, word);
                    }

                for(std::size_t k = at; k < end; k++) have += want[k];

                if(longest > have) want[end - 1] += longest - have;
            }

            at = end;
        }
    }

    const std::size_t between = 2 * (want.size() - 1);

    std::size_t sum = 0;

    for(const std::size_t w : want) sum += w;

    if(sum + between <= width) return want;
    if(between >= width) return {};

    // The narrow ones have what they want, and the wide ones share the rest.
    std::size_t left = width - between, cap = 0;
    std::vector<std::size_t> sorted = want;

    std::sort(sorted.begin(), sorted.end());

    for(std::size_t i = 0; i < sorted.size(); i++) {
        cap = left / (sorted.size() - i);

        if(sorted[i] > cap) break;

        left -= sorted[i];
    }

    if(cap < 8) return {};

    for(std::size_t& w : want) w = std::min(w, cap);

    return want;
}

bool all_headings(const std::vector<cell>& row) {
    bool any = false;

    for(const cell& c : row) {
        if(!c.heading && !c.text.empty()) return false;
        any = any || c.heading;
    }

    return any;
}

std::string repeated(const std::string& s, std::size_t n) {
    std::string out;

    for(std::size_t i = 0; i < n; i++) out += s;

    return out;
}

std::vector<pieces> table_lines(const block& b, std::size_t width) {
    std::vector<pieces> out;

    if(b.rows.empty()) return out;

    const std::vector<std::size_t> widths = column_widths(b, width);

    if(widths.empty()) {
        // Each row as a list of what is in it, under what the columns are
        // called.
        const bool titled = all_headings(b.rows[0]);

        for(std::size_t r = titled ? 1 : 0; r < b.rows.size(); r++) {
            if(!out.empty()) out.emplace_back();

            std::size_t at = 0;

            for(const cell& c : b.rows[r]) {
                pieces one;

                std::size_t k = 0;

                if(titled)
                    for(const cell& h : b.rows[0]) {
                        if(k == at && !h.text.empty() && !c.text.empty()) {
                            for(const piece& p : h.text) add(one, p.text, p.looks | BOLD);
                            add(one, ": ");
                        }
                        k += std::size_t(h.columns);
                    }

                one.insert(one.end(), c.text.begin(), c.text.end());
                at += std::size_t(c.columns);

                if(!c.text.empty()) for(pieces& l : wrapped(one, width)) out.push_back(std::move(l));
            }
        }

        return out;
    }

    for(std::size_t r = 0; r < b.rows.size(); r++) {
        std::vector<std::vector<pieces> > cells;
        std::vector<std::size_t> across;
        std::size_t tall = 1, at = 0;

        for(const cell& c : b.rows[r]) {
            std::size_t w = 2 * std::size_t(c.columns - 1);

            for(int i = 0; i < c.columns; i++) w += widths[at++];

            pieces text = c.text;

            if(c.heading) for(piece& p : text) p.looks |= BOLD;

            cells.push_back(wrapped(text, std::max<std::size_t>(w, 1)));
            across.push_back(w);
            tall = std::max(tall, cells.back().size());
        }

        for(std::size_t l = 0; l < tall; l++) {
            pieces one;

            for(std::size_t k = 0; k < cells.size(); k++) {
                std::size_t used = 0;

                if(l < cells[k].size()) {
                    for(const piece& p : cells[k][l]) add(one, p.text, p);
                    used = columns_of(cells[k][l]);
                }

                if(k + 1 < cells.size()) add(one, std::string(across[k] + 2 - std::min(used, across[k]), ' '));
            }

            // Nothing to be seen at the end of a line, so nothing there.
            while(!one.empty() && one.back().looks == PLAIN && blank(one.back().text)) one.pop_back();

            out.push_back(std::move(one));
        }

        if(r == 0 && b.rows.size() > 1 && all_headings(b.rows[0])) {
            std::string under;

            for(const std::size_t w : across)
                under += (under.empty() ? "" : "  ") + repeated("─", w);

            out.push_back({ { under, PLAIN, -1 } });
        }
    }

    return out;
}

// ---------------------------------------------------------------------------
// Lines, with a box beside them

/** The lines the page asked for, each a list of pieces of its own. */
std::vector<pieces> split_lines(const pieces& all) {
    std::vector<pieces> out(1);

    for(const piece& p : all) {
        std::size_t at = 0;

        for(;;) {
            const std::size_t end = p.text.find('\n', at);

            add(out.back(), p.text.substr(at, end == std::string::npos ? end : end - at), p);

            if(end == std::string::npos) break;

            out.emplace_back();
            at = end + 1;
        }
    }

    return out;
}

/** A line of code in as many as it takes, wherever that breaks it. */
std::vector<pieces> cut_up(const pieces& all, std::size_t width) {
    std::vector<pieces> out(1);
    std::size_t column = 0;

    for(const piece& p : all) {
        std::size_t from = 0;

        for(std::size_t at = 0; at < p.text.size(); ) {
            const std::size_t before = at;
            const std::size_t wide = std::size_t(utf8_columns(utf8_decode(p.text, at)));

            if(column && column + wide > width) {
                add(out.back(), p.text.substr(from, before - from), p);
                out.emplace_back();
                from = before;
                column = 0;
            }

            column += wide;
        }

        add(out.back(), p.text.substr(from), p);
    }

    return out;
}

/** How wide a box may be, and what text there has to be room for next to it. */
const std::size_t WIDEST_BOX = 44;
const std::size_t LEAST_TEXT = 40;

/** What is hardly there is not worth a column. */
const std::size_t LEAST_BOX = 5;

/** Between a box and the text: a space, its edge, and another. */
const std::size_t EDGE = 3;

std::size_t widest(const std::vector<line>& all, std::size_t from = 0) {
    std::size_t most = 0;

    for(std::size_t i = from; i < all.size(); i++) most = std::max(most, columns_of(all[i].text));

    return most;
}

class layout {
public:
    layout(const content& c, std::size_t width, std::size_t room)
        : m_c(c), m_width(width), m_room(room), m_side(c, "│ ", "    ", false) {}

    std::vector<line> all() {
        bool gap = false;

        for(std::size_t i = 0; i < m_c.blocks.size(); ) {
            if(m_c.blocks[i].box >= 0 && (i == 0 || m_c.blocks[i].box != m_c.blocks[i - 1].box)) {
                if(const std::size_t next = beside(i)) {
                    i = next;
                    gap = true;
                    continue;
                }
            }

            lay(i++, m_width, m_side, m_out, gap);
            gap = false;
        }

        return std::move(m_out);
    }

private:
    /**
     * Put the box that begins at a block beside what comes after it.
     *
     * @return the block to go on from, or 0 if it cannot be
     */
    std::size_t beside(std::size_t first) {
        const std::vector<block>& b = m_c.blocks;

        std::size_t text = first;

        while(text < b.size() && b[text].box == b[first].box) text++;

        // Not with two in a row.
        if(text == b.size() || b[text].box >= 0 || m_room < LEAST_TEXT + EDGE + 8) return 0;

        // Tried on copies, since it may come to nothing.
        margin side = m_side;
        std::vector<line> box, rest;

        const std::size_t most = std::min(WIDEST_BOX, m_room * 2 / 5);

        for(std::size_t i = first; i < text; i++) lay(i, most, side, box);

        const std::size_t wide = widest(box);

        if(box.size() < LEAST_BOX || wide > most || m_room - wide - EDGE < LEAST_TEXT) return 0;

        const std::size_t width = std::min(m_width, m_room - wide - EDGE);

        std::size_t i = text;

        // Until the next would begin below the box, where there is all the room.
        while(i < b.size() && rest.size() + (b[i].apart && !rest.empty()) < box.size()) {
            const std::size_t before = rest.size();

            lay(i++, width, side, rest);

            // Code, which is not folded and would be under the box.
            if(widest(rest, before) > width) return 0;
        }

        // If next to nothing follows, it is the box that is the page.
        if(rest.size() * 2 < box.size()) return 0;

        if((b[first].apart || b[text].apart) && !m_out.empty()) {
            m_out.emplace_back();
            m_out.back().from = text;
        }

        const bool left = m_c.boxes[std::size_t(b[first].box)].left;

        for(std::size_t r = 0; r < std::max(box.size(), rest.size()); r++) {
            line one;

            if(r < rest.size()) one = std::move(rest[r]);
            else one.from = i - 1;

            one.text_at = left ? wide + EDGE : 0;

            if(r < box.size()) {
                one.boxed = true;
                one.beside = std::move(box[r].text);
                one.beside_from = box[r].from;
                one.beside_at = left ? 0 : width + EDGE;
            }

            m_out.push_back(std::move(one));
        }

        m_side = side;

        return i;
    }

    /** The lines of one block, after those there are. */
    void lay(std::size_t i, std::size_t width, margin& side, std::vector<line>& out, bool gapped = false) const {
        const block& b = m_c.blocks[i];
        const margin::sides s = side.of(b.within, width / 2);
        const std::size_t room = width - std::max(utf8_columns(s.first), utf8_columns(s.rest));

        if((b.apart || gapped) && !out.empty()) {
            line gap;
            add(gap.text, s.gap);
            gap.from = i;
            out.push_back(std::move(gap));
        }

        std::vector<pieces> all;
        std::vector<char> goes_on;

        switch(b.type) {
        case kind::paragraph:
            all = wrapped(b.text, room);
            break;

        case kind::heading: {
            pieces text = b.text;

            for(piece& p : text) p.looks |= BOLD;

            all = wrapped(text, room);

            if(b.level <= 2) {
                std::size_t wide = 0;

                for(const pieces& l : all) wide = std::max(wide, columns_of(l));

                all.push_back({ { repeated(b.level == 1 ? "═" : "─", wide), PLAIN, -1 } });
            }
            break;
        }

        case kind::code:
            for(const pieces& l : split_lines(b.text)) {
                pieces one;
                std::size_t at = 0;

                for(const piece& p : l) {
                    std::string s2;

                    // A tab goes to the next eighth column, as it did where it
                    // was typed.
                    for(std::size_t k = 0; k < p.text.size(); ) {
                        const char32_t ch = utf8_decode(p.text, k);

                        if(ch == '\t') {
                            const std::size_t n = 8 - at % 8;
                            s2.append(n, ' ');
                            at += n;
                        }
                        else {
                            utf8_append(s2, ch);
                            at += std::size_t(utf8_columns(ch));
                        }
                    }

                    const piece as = { std::string(), p.looks | CODE, p.link, p.field, p.picture };
                    add(one, plain_spaces(s2), as);
                }

                if(b.folds) {
                    const std::size_t side_of_it = width - room;

                    for(pieces& some : cut_up(one, std::max<std::size_t>(m_room, side_of_it + 8) - side_of_it)) {
                        all.push_back(std::move(some));
                        goes_on.push_back(1);
                    }

                    goes_on.back() = 0;
                    continue;
                }

                all.push_back(std::move(one));
            }
            break;

        case kind::table:
            all = table_lines(b, room);
            break;

        case kind::rule:
            all.push_back({ { repeated("─", room), PLAIN, -1 } });
            break;

        case kind::space:
            all.resize(std::size_t(std::max(b.level, 0)));
            break;
        }

        for(std::size_t l = 0; l < all.size(); l++) {
            line one;

            one.from = i;
            one.goes_on = l < goes_on.size() && goes_on[l];
            add(one.text, l ? s.rest : s.first);
            for(const piece& p : all[l]) add(one.text, p.text, p);

            out.push_back(std::move(one));
        }
    }

    const content& m_c;
    const std::size_t m_width, m_room;
    margin m_side;
    std::vector<line> m_out;
};

// ---------------------------------------------------------------------------
// Markdown

std::size_t longest_run(const std::string& s, char c) {
    std::size_t most = 0, now = 0;

    for(const char x : s) most = std::max(most, now = x == c ? now + 1 : 0);

    return most;
}

std::string escaped(const std::string& s) {
    std::string out;

    for(const char c : s) {
        if(c == '*' || c == '`') out += '\\';
        out += c;
    }

    return out;
}

/** One stretch of the same look, with what marks it. */
std::string marked(const piece& p, bool bold) {
    std::string s = plain_spaces(p.text);

    if(p.looks & PICTURE) return "[image: " + escaped(s) + "]";

    const std::size_t begin = s.find_first_not_of(' ');

    if(begin == std::string::npos) return s;

    // A mark has to touch what it marks.
    const std::size_t end = s.find_last_not_of(' ') + 1;
    const std::string before = s.substr(0, begin), after = s.substr(end);

    s = s.substr(begin, end - begin);

    if(p.looks & CODE) {
        const std::string ticks(longest_run(s, '`') + 1, '`');
        const std::string pad = s.front() == '`' || s.back() == '`' ? " " : "";

        s = ticks + pad + s + pad + ticks;
    }
    else {
        s = escaped(s);
    }

    if(p.looks & STRUCK) s = "~~" + s + "~~";
    if(p.looks & ITALIC) s = "*" + s + "*";
    if((p.looks & BOLD) && bold) s = "**" + s + "**";

    return before + s + after;
}

std::string inline_markdown(const pieces& all, const content& c, addresses links, bool bold = true) {
    std::string out;

    for(std::size_t i = 0; i < all.size(); ) {
        std::size_t end = i;
        std::string inside, bare;

        while(end < all.size() && all[end].link == all[i].link) {
            inside += marked(all[end], bold);
            bare += all[end].text;
            end++;
        }

        if(all[i].link < 0 || blank(inside)) {
            out += inside;
        }
        else {
            std::string to = c.links[std::size_t(all[i].link)];

            const std::string part = part_of(c, to);

            if(!part.empty()) to = part;

            const std::size_t first = inside.find_first_not_of(' ');
            const std::size_t last = inside.find_last_not_of(' ') + 1;

            out += inside.substr(0, first);

            if(bare == to) {
                out += "<" + to + ">";
            }
            else if(links == addresses::numbered) {
                const std::string text = inside.substr(first, last - first);

                out += part.empty() ? "[" + text + "][" + std::to_string(all[i].link + 1) + "]" : text;
            }
            else {
                out += "[" + inside.substr(first, last - first) + "](" +
                    (to.find_first_of("() ") == std::string::npos ? to : "<" + to + ">") + ")";
            }

            out += inside.substr(last);
        }

        i = end;
    }

    return out;
}

/** What would begin a line as something other than a paragraph. */
std::string not_a_block(const std::string& s) {
    const std::size_t digits = s.find_first_not_of("0123456789");
    const std::size_t hashes = s.find_first_not_of('#');

    const auto space_at = [&s](std::size_t i) { return i < s.size() && s[i] == ' '; };

    if((s[0] == '#' && space_at(hashes)) || (std::string_view("-+>").find(s[0]) != std::string::npos && space_at(1)) ||
       s.compare(0, 3, "---") == 0 || s.compare(0, 3, "~~~") == 0)
        return "\\" + s;

    if(digits != std::string::npos && digits > 0 && digits < 10 && (s[digits] == '.' || s[digits] == ')') &&
       space_at(digits + 1))
        return s.substr(0, digits) + "\\" + s.substr(digits);

    return s;
}

std::vector<std::string> markdown_lines(const block& b, const content& c, addresses links) {
    std::vector<std::string> out;

    switch(b.type) {
    case kind::rule:
        return { "---" };

    case kind::space:
        return {};

    case kind::code: {
        std::string all;
        for(const piece& p : b.text) all += p.text;

        const std::string fence(std::max<std::size_t>(3, longest_run(all, '`') + 1), '`');

        out.push_back(fence + b.language);

        for(std::size_t at = 0; ; ) {
            const std::size_t end = all.find('\n', at);

            out.push_back(all.substr(at, end == std::string::npos ? end : end - at));

            if(end == std::string::npos) break;
            at = end + 1;
        }

        out.push_back(fence);
        return out;
    }

    case kind::heading: {
        std::string one;

        for(const pieces& l : split_lines(b.text)) one += (one.empty() ? "" : " ") + inline_markdown(l, c, links, false);

        return { std::string(std::size_t(b.level), '#') + " " + one };
    }

    case kind::table: {
        std::size_t across = 0;

        for(const auto& row : b.rows) {
            std::size_t n = 0;
            for(const cell& x : row) n += std::size_t(x.columns);
            across = std::max(across, n);
        }

        const auto line = [&](const std::vector<cell>& row, bool heading) {
            std::string s = "|";
            std::size_t n = 0;

            for(const cell& x : row) {
                std::string in;

                for(const pieces& l : split_lines(x.text))
                    in += (in.empty() ? "" : "<br>") + inline_markdown(l, c, links, !(heading && x.heading));

                for(std::size_t at = 0; (at = in.find('|', at)) != std::string::npos; at += 2) in.insert(at, "\\");

                s += in.empty() ? " |" : " " + in + " |";
                for(int i = 1; i < x.columns; i++) s += " |";
                n += std::size_t(x.columns);
            }

            for(; n < across; n++) s += " |";

            return s;
        };

        // It has to have a line of headings, if only an empty one.
        const bool titled = all_headings(b.rows[0]);

        out.push_back(titled ? line(b.rows[0], true) : "|" + repeated(" |", across));
        out.push_back("|" + repeated(" --- |", across));

        for(std::size_t r = titled ? 1 : 0; r < b.rows.size(); r++) out.push_back(line(b.rows[r], false));

        return out;
    }

    case kind::paragraph:
        break;
    }

    const std::vector<pieces> all = split_lines(b.text);

    for(std::size_t i = 0; i < all.size(); i++) {
        const std::string s = inline_markdown(all[i], c, links);

        // Two spaces at the end are a new line.
        out.push_back((s.empty() ? s : not_a_block(s)) + (i + 1 < all.size() && !s.empty() ? "  " : ""));
    }

    return out;
}

}

// ---------------------------------------------------------------------------

content read(const html::document& page, const css::computed& styles, const options& o) {
    return reader(page, styles, o).all();
}

std::string shown(const field& f) {
    typedef field::kind kind;

    // As much of it as is there to be recognised by.
    const auto some = [](const std::string& s) {
        std::string out;
        std::size_t n = 0;

        for(std::size_t at = 0; at < s.size(); ) {
            utf8_append(out, utf8_decode(s, at));
            if(++n == 40 && at < s.size()) return out + "…";
        }

        return out;
    };

    switch(f.type) {
    case kind::hidden:      return "";
    case kind::checkbox:    return f.on ? "[x]" : "[ ]";
    case kind::radio:       return f.on ? "(•)" : "( )";
    case kind::file:        return "[file]";

    case kind::submit: case kind::image: case kind::reset: case kind::button:
        return f.label.empty() ? "" : "[" + f.label + "]";

    case kind::choice: {
        std::string all;

        for(const field::option& o : f.options) if(o.on) all += (all.empty() ? "" : ", ") + o.text;

        return "[" + some(all) + " ▾]";
    }

    case kind::text: case kind::password: case kind::lines:
        break;
    }

    std::string s = clean(f.value);

    if(f.type == kind::password && !s.empty()) {
        std::size_t n = 0;
        for(std::size_t at = 0; at < s.size(); n++) utf8_decode(s, at);
        s.assign(n, '*');
    }

    return "[" + (!s.empty() ? some(s) : !f.hint.empty() ? some(f.hint) : std::string("____")) + "]";
}

/** One name or value, as the URL Standard's urlencoded serializer has it. */
static std::string urlencoded(const std::string& s, bool lines = false) {
    static const char* const HEX = "0123456789ABCDEF";

    std::string out;

    for(std::size_t i = 0; i < s.size(); i++) {
        const unsigned char c = (unsigned char)s[i];

        if(c == ' ') out += '+';
        else if((c >= '0' && c <= '9') || (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '*' || c == '-' ||
                c == '.' || c == '_')
            out += char(c);
        // "Normalize newlines", which over a wire are two characters.
        else if(lines && (c == '\r' || c == '\n')) {
            out += "%0D%0A";
            if(c == '\r' && i + 1 < s.size() && s[i + 1] == '\n') i++;
        }
        else {
            out += '%';
            out += HEX[c >> 4];
            out += HEX[c & 15];
        }
    }

    return out;
}

submission submit(const content& c, const std::vector<field>& fields, int form, int pressed) {
    typedef field::kind kind;

    submission s;

    if(form < 0 || std::size_t(form) >= c.forms.size()) {
        s.problem = "it is not in a form, and is for a script to do something with";
        return s;
    }

    const page::form& f = c.forms[std::size_t(form)];
    const field* const button = pressed >= 0 ? &fields.at(std::size_t(pressed)) : nullptr;

    const std::string method = button && !button->method.empty() ? button->method : f.method;

    s.url = button && !button->action.empty() ? button->action : f.action;
    s.post = method == "post";

    if(method == "dialog") {
        s.problem = "it only closes a dialog, which a script has to have opened";
        return s;
    }

    // Whatever else it says is the ordinary one.
    if(s.post && (f.encoding == "multipart/form-data" || f.encoding == "text/plain")) {
        s.problem = "it wants to be sent as " + f.encoding + ", which jlib does not do";
        return s;
    }

    std::string all;

    const auto add = [&all](const std::string& name, const std::string& value) {
        all += (all.empty() ? "" : "&") + urlencoded(name, true) + "=" + urlencoded(value, true);
    };

    for(std::size_t i = 0; i < fields.size(); i++) {
        const field& one = fields[i];

        if(one.form != form || one.disabled) continue;

        switch(one.type) {
        case kind::reset: case kind::button: case kind::file:
            continue;

        case kind::image:
            // Where it was pressed, which is nowhere in particular.
            if(int(i) == pressed) {
                add(one.name.empty() ? "x" : one.name + ".x", "0");
                add(one.name.empty() ? "y" : one.name + ".y", "0");
            }
            continue;

        case kind::submit:
            if(int(i) != pressed) continue;
            break;

        case kind::checkbox: case kind::radio:
            if(!one.on) continue;
            break;

        case kind::choice:
            if(!one.name.empty())
                for(const field::option& o : one.options) if(o.on && !o.disabled) add(one.name, o.value);
            continue;

        case kind::text: case kind::password: case kind::lines: case kind::hidden:
            break;
        }

        if(!one.name.empty()) add(one.name, one.value);
    }

    s.url.erase(std::min(s.url.size(), s.url.find('#')));

    if(s.post) s.body = all;
    else s.url = s.url.substr(0, s.url.find('?')) + "?" + all;

    return s;
}

content plain(const std::string& text, const std::string& language) {
    std::string out;

    for(std::size_t at = 0; at < text.size(); ) {
        const char32_t c = utf8_decode(text, at);

        if(!unwanted(c)) utf8_append(out, c);
    }

    while(!out.empty() && out.back() == '\n') out.pop_back();

    content all;

    if(blank(out)) return all;

    block b;

    b.type = kind::code;
    b.language = language;
    b.text.push_back({ std::move(out), PLAIN, -1 });
    all.blocks.push_back(std::move(b));

    return all;
}

content source(const std::string& text, std::size_t most) {
    content all;
    block b;

    b.type = kind::code;
    b.folds = true;

    std::string some;
    std::size_t at = 0, shown = 0;
    unsigned looks = PLAIN;

    const auto put = [&](const std::string& s, unsigned as) {
        if(as != looks && !some.empty()) {
            b.text.push_back({ std::move(some), looks, -1 });
            some.clear();
        }

        looks = as;
        some += s;
        shown += s.size();
    };

    while(at < text.size() && shown < most) {
        const char32_t c = utf8_decode(text, at);

        // As every line of a mail ends, and many a page's.
        if(c == '\r' && at < text.size() && text[at] == '\n') continue;

        if(!unwanted(c)) {
            std::string one;
            utf8_append(one, c);
            put(one, PLAIN);

            // A line takes that much more to show, if there is nothing in it.
            if(c == '\n') shown += 64;
            continue;
        }

        char name[16];
        std::snprintf(name, sizeof(name), "<U+%04lX>", (unsigned long)(c));
        put(name, BOLD);
    }

    // The end of the last line is not another line.
    if(at == text.size() && looks == PLAIN && !some.empty() && some.back() == '\n') some.pop_back();

    if(!some.empty()) b.text.push_back({ std::move(some), looks, -1 });
    if(!b.text.empty()) all.blocks.push_back(std::move(b));

    if(at < text.size()) {
        block rest;

        rest.apart = true;
        rest.text.push_back({ "And " + std::to_string(text.size() - at) + " more bytes, which are not shown.", BOLD, -1 });
        all.blocks.push_back(std::move(rest));
    }

    return all;
}

std::vector<line> lines(const content& c, std::size_t width, std::size_t room) {
    width = std::max<std::size_t>(width, 8);

    return layout(c, width, std::max(width, room)).all();
}

joined join(const line& l) {
    joined j;

    const auto text = [&] {
        j.text = j.all.size();
        j.all.insert(j.all.end(), l.text.begin(), l.text.end());
        j.text_end = j.all.size();
    };

    const auto box = [&] {
        j.beside = j.all.size();
        j.all.insert(j.all.end(), l.beside.begin(), l.beside.end());
        j.beside_end = j.all.size();
    };

    // By themselves, so that neither runs into what is on either side.
    const auto space = [&](std::size_t to, std::size_t have, const char* edge) {
        const std::string s = std::string(to > have ? to - have : 0, ' ') + edge;

        if(!s.empty()) j.all.push_back({ s, PLAIN, -1 });
    };

    if(!l.boxed) {
        space(l.text_at, 0, "");
        text();
    }
    else if(l.beside_at > l.text_at) {
        text();
        space(l.beside_at - 2, columns_of(l.text), "│ ");
        box();
    }
    else {
        box();
        space(l.text_at - 2, columns_of(l.beside), "│ ");
        text();
    }

    return j;
}

std::string text(const std::vector<line>& all) {
    std::string out;

    for(const line& l : all) {
        std::string one;

        for(const piece& p : join(l).all) one += p.text;

        while(!one.empty() && one.back() == ' ') one.pop_back();

        out += one + "\n";
    }

    return out;
}

std::string part_of(const content& c, const std::string& link) {
    const std::size_t hash = link.find('#');

    return hash != std::string::npos && hash > 0 && link.compare(0, hash, c.where, 0, c.where.find('#')) == 0
        ? link.substr(hash) : "";
}

portion markdown(const content& c, std::size_t from, std::size_t most, addresses links) {
    portion out;

    margin side(c, "> ", ": ", true);

    // So that an item gone on with is not begun again.
    for(std::size_t i = 0; i < from && i < c.blocks.size(); i++)
        side.of(c.blocks[i].within, std::string::npos);

    for(std::size_t i = from; i < c.blocks.size(); i++) {
        const block& b = c.blocks[i];
        const margin::sides s = side.of(b.within, 200);

        std::string one;

        // One item after another needs nothing between. Anything else would
        // run into what is above it.
        if(!out.text.empty() && (b.apart || !s.begins)) one = s.gap + "\n";

        const std::vector<std::string> all = markdown_lines(b, c, links);

        for(std::size_t l = 0; l < all.size(); l++) {
            std::string line = (l ? s.rest : s.first) + all[l];

            // But for code, where a space at the end is somebody's.
            if(b.type != kind::code && blank(all[l])) while(!line.empty() && line.back() == ' ') line.pop_back();

            one += line + "\n";
        }

        if(!out.text.empty() && out.text.size() + one.size() > most) {
            out.next = i;
            break;
        }

        out.text += one;
    }

    return out;
}

}
}
}
