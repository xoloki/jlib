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

#include <jlib/apps/mail/letter.hh>
#include <jlib/apps/mail/parts.hh>

#include <jlib/apps/browser/pictures.hh>

#include <jlib/util/util.hh>

#include <algorithm>
#include <cstring>
#include <map>
#include <string_view>

namespace jlib {
namespace apps {
namespace mail {

const char* const LETTER = "mail-letter";
const char* const PICTURE = "mail-picture";
const char* const ATTACHMENT = "mail-attachment";

namespace {

namespace page = util::page;

/** As much text as anybody reads. What is longer is a log, or is meant to be long. */
const std::size_t MOST_TEXT = 2000000;

const std::size_t MOST_BLOCKS = 100000;

/** Quoted in what is quoted, and lists in lists. Deeper is in the last of them. */
const int DEEPEST = 40;

/** Less than this of what is quoted is there to be read with the answer to it. */
const std::size_t LONG_QUOTE = 600;

/** That one row of a table can say it has, more than it has cells. */
const std::size_t MOST_COLUMNS = 1000;

const char* const NBSP = "\xc2\xa0";

/** How many names a server may go by: more than any has. */
const std::size_t MOST_IDS = 16;

page::block paragraph(const std::string& s, bool apart = true) {
    page::block b;
    b.text.push_back({ s, page::PLAIN, -1 });
    b.apart = apart;
    return b;
}

std::string how_large(std::size_t n) {
    if(n < 1000) return std::to_string(n) + " bytes";

    const bool m = n >= 1000000;
    const std::size_t tenths = n / (m ? 100000 : 100);

    return (tenths < 100 ? std::to_string(tenths / 10) + "." + std::to_string(tenths % 10) : std::to_string(tenths / 10)) + (m ? " MB" : " kB");
}

/** RFC 2392: a Content-ID in a URL has what a URL cannot as %XX. */
std::string unescaped(const std::string& s) {
    const auto digit = [](char c) { return c >= '0' && c <= '9' ? c - '0' : (c | 32) >= 'a' && (c | 32) <= 'f' ? (c | 32) - 'a' + 10 : -1; };
    std::string out;

    for(std::size_t i = 0; i < s.size(); i++) {
        const int a = s[i] == '%' && i + 2 < s.size() ? digit(s[i + 1]) : -1, b = a < 0 ? -1 : digit(s[i + 2]);

        out += b < 0 ? s[i] : char(a * 16 + b);
        if(b >= 0) i += 2;
    }

    return out;
}

/** Whether there is a decoder for it. */
bool is_picture(const attachment& a) {
    for(const char* const t : { "image/png", "image/jpeg", "image/jpg", "image/gif", "image/webp" }) if(util::iequals(a.type, t)) return true;

    return false;
}

template<typename F>
void pieces_of(page::block& b, F f) {
    f(b.text);
    for(auto& row : b.rows) for(page::cell& c : row) f(c.text);
}

std::size_t length(page::block& b) {
    std::size_t n = 0;
    pieces_of(b, [&n](const page::pieces& all) { for(const page::piece& p : all) n += p.text.size(); });
    return n;
}

/** One as a page, in the box. */
class as_page : public walk {
public:
    explicit as_page(bool html) : walk(html) {}

    page::content out;
    std::vector<attachment> attachments;
    std::vector<int> pictures;

    /** Once there is no more of it: which picture is which, and what is quoted. */
    void finish() {
        for(page::picture& p : out.pictures) {
            int which = -1;

            if(p.url.compare(0, 4, "cid:") == 0) {
                const auto i = m_names.find(unescaped(p.url.substr(4)));
                if(i != m_names.end()) which = i->second;
            }

            pictures.push_back(which);
        }

        fold();
    }

protected:
    void text(const std::string& s, const util::content_type& type) override {
        if(full(0)) return;

        const bool flowed = util::iequals(type.get("format"), "flowed"), all = m_size + s.size() <= MOST_TEXT;

        // As much of it as there is room for. A log is one paragraph.
        add(written(all ? s : s.substr(0, s.rfind('\n', MOST_TEXT - m_size) + 1), flowed));

        if(!all) full(MOST_TEXT);
    }

    void html(const std::string& bytes, const std::string& set) override {
        if(full(0)) return;

        page::options o;
        o.pictures = true;

        add(page_of(bytes, set, o));
    }

    void inner(const util::Headers& h) override {
        page::content c;
        c.blocks.push_back({});
        c.blocks.back().type = page::block::kind::rule;

        // Each on a line, and not on two if there is a line break in what it says.
        std::string says = "A mail in this one\nFrom: " + clean(everybody(h, "From"));
        for(const char* const name : { "Date", "Subject" }) if(!h.text(name).empty()) says += "\n" + std::string(name) + ": " + clean(h.text(name));

        c.blocks.push_back(paragraph(says));
        add(std::move(c));
    }

    void attached(const net::Email& e, const attachment& a) override {
        if(attachments.size() == MOST_ATTACHMENTS) return;

        std::string id = util::trim(e.find("CONTENT-ID"));
        if(id.size() > 2 && id.front() == '<' && id.back() == '>') m_names.emplace(id.substr(1, id.size() - 2), int(attachments.size()));

        attachments.push_back(a);
    }

private:
    bool full(std::size_t more) {
        if(m_full) return true;
        if(m_size + more <= MOST_TEXT && out.blocks.size() < MOST_BLOCKS) return false;

        out.blocks.push_back(paragraph("This is not all of it: there is more than is shown here. jmail has all of it, with read."));

        return m_full = true;
    }

    /** What another part has, after what there is: what it counts from 0 goes on from here. */
    void add(page::content c) {
        const int containers = int(out.containers.size()), regions = int(out.regions.size()),
            links = int(out.links.size()), pictures = int(out.pictures.size());

        const auto on = [](int& i, int by) { if(i >= 0) i += by; };

        for(page::container& x : c.containers) { on(x.within, containers); out.containers.push_back(std::move(x)); }
        for(page::region& x : c.regions) { on(x.within, regions); out.regions.push_back(std::move(x)); }
        for(std::string& x : c.links) out.links.push_back(std::move(x));
        for(page::picture& x : c.pictures) out.pictures.push_back(std::move(x));

        bool first = !out.blocks.empty();

        for(page::block& b : c.blocks) {
            const std::size_t n = length(b);
            if(full(n)) return;
            m_size += n;

            on(b.within, containers);
            on(b.region, regions);
            b.box = -1;
            b.names.clear();
            if(first) b.apart = true;
            first = false;

            pieces_of(b, [&](page::pieces& all) {
                for(page::piece& p : all) {
                    on(p.link, links);
                    on(p.picture, pictures);
                }
            });

            out.blocks.push_back(std::move(b));
        }
    }

    bool quoted(const page::block& b) const {
        for(int i = b.within; i >= 0; i = out.containers[std::size_t(i)].within)
            if(out.containers[std::size_t(i)].type == page::container::kind::quote) return true;

        return false;
    }

    /** A region of each long one, unless it is in something that folds already. */
    void fold() {
        for(std::size_t i = 0; i < out.blocks.size(); ) {
            std::size_t end = i, n = 0;

            while(end < out.blocks.size() && out.blocks[end].region < 0 && quoted(out.blocks[end])) n += length(out.blocks[end++]);

            if(n > LONG_QUOTE) {
                out.regions.push_back({ page::region::kind::quotation, "", -1 });
                for(; i < end; i++) out.blocks[i].region = int(out.regions.size()) - 1;
            }

            i = std::max(i + 1, end);
        }
    }

    std::map<std::string, int> m_names;     ///< by Content-ID, which attachment
    std::size_t m_size = 0;
    bool m_full = false;
};

/** Without which field each is of, if there is a form: it is to be read, and nothing is sent. */
void put_pieces(std::string& to, const page::pieces& all) {
    put(to, all.size());

    for(const page::piece& p : all) {
        put(to, p.text);
        put(to, std::size_t(p.looks));
        put(to, std::size_t(p.link + 1));
        put(to, std::size_t(p.picture + 1));
    }
}

/** What letter_in_a_box() wrote of a page, held to what it is to be. */
class arrived {
public:
    explicit arrived(unpacked& in) : m_in(in) {}

    page::content page;

    void read(std::size_t attachments, std::vector<int>& pictures) {
        const std::size_t ANY = std::size_t(-1);

        std::vector<int> deep;

        for(std::size_t n = m_in.count(ANY); n; n--) {
            page::container c;
            c.type = kind(page::container::kind::indented);
            c.marker = m_in.line();
            c.within = within(page.containers, deep);
            page.containers.push_back(c);
        }

        deep.clear();

        for(std::size_t n = m_in.count(ANY); n; n--) {
            page::region r;
            r.type = kind(page::region::kind::quotation);
            r.label = m_in.line();
            r.within = within(page.regions, deep);
            page.regions.push_back(r);
        }

        for(std::size_t n = m_in.count(ANY); n; n--) page.links.push_back(clean(m_in.string()));

        for(std::size_t n = m_in.count(ANY); n; n--) {
            page::picture p;
            p.url = clean(m_in.string());
            p.text = m_in.line();
            page.pictures.push_back(p);
            pictures.push_back(m_in.index(attachments));
        }

        for(std::size_t n = m_in.count(ANY); n; n--) {
            page::block b;
            b.type = kind(page::block::kind::rule);
            b.level = int(std::min<std::size_t>(m_in.number(), 6));
            b.within = m_in.index(page.containers.size());
            b.region = m_in.index(page.regions.size());
            b.apart = m_in.number() != 0;
            b.own = m_in.number();
            b.text = pieces(b.type == page::block::kind::code);

            for(std::size_t rows = m_in.count(ANY); rows; rows--) {
                b.rows.emplace_back();

                // Of all of a row, since there is a width for each.
                std::size_t left = MOST_COLUMNS;

                for(std::size_t cells = m_in.count(ANY); cells; cells--) {
                    page::cell c;
                    c.columns = int(std::max<std::size_t>(std::min(m_in.number(), left), 1));
                    left -= std::min(left, std::size_t(c.columns));
                    c.heading = m_in.number() != 0;
                    c.text = pieces(false);
                    b.rows.back().push_back(std::move(c));
                }
            }

            page.blocks.push_back(std::move(b));
        }
    }

private:
    template<typename E>
    E kind(E last) {
        const std::size_t n = m_in.number();
        if(n > std::size_t(last)) m_in.wrong();

        return E(n);
    }

    /** One that is there already, so that none is in itself, and not too deep. */
    template<typename T>
    int within(const std::vector<T>& all, std::vector<int>& deep) {
        int in = m_in.index(all.size());

        if(in >= 0 && deep[std::size_t(in)] >= DEEPEST) in = all[std::size_t(in)].within;
        deep.push_back(in < 0 ? 0 : deep[std::size_t(in)] + 1);

        return in;
    }

    /** @param tabs whether they are for whoever lays it out, who knows of them only in code */
    page::pieces pieces(bool tabs) {
        page::pieces all;

        for(std::size_t n = m_in.count(std::size_t(-1)); n; n--) {
            page::piece p;
            p.text = clean(m_in.string(), true);
            if(!tabs) std::replace(p.text.begin(), p.text.end(), '\t', ' ');
            p.looks = unsigned(m_in.number()) & unsigned(page::BOLD | page::ITALIC | page::CODE | page::STRUCK | page::PICTURE);
            p.link = m_in.index(page.links.size());
            p.picture = m_in.index(page.pictures.size());
            all.push_back(std::move(p));
        }

        return all;
    }

    unpacked& m_in;
};

/** What is before a mail's own words, and after. Here and not in the box, whose word it would be. */
void around(letter& l, const checker& by) {
    const message& m = l.about;
    const std::string domain = domain_of(m.from.address), of = domain.empty() ? "whom it says" : domain;
    const std::string sent = l.origin.by.empty() ? "" : " It was sent by " + l.origin.by + ".";
    std::vector<page::block> above;
    std::string note;

    const auto warn = [&](const std::string& what, const std::string& more) {
        page::block b = paragraph(what, false);
        b.text.front().looks = page::BOLD;
        b.text.push_back({ sent + " " + more, page::PLAIN, -1 });
        above.push_back(std::move(b));
    };

    switch(l.origin.is) {
    case origin_is::unsaid: case origin_is::confirmed: break;

    case origin_is::denied:
        l.warning = by.name + " says that it is not from there";
        warn(by.name + " says that this is not from " + of + ".", "Somebody else may have written it. Or it came by a mailing list, or was "
             "forwarded, and was changed on the way.");
        break;

    case origin_is::another:
        l.warning = "NOT what " + by.name + " has checked";
        warn("This may not be from " + of + ".", "What " + by.name + " has checked is another sender than the one that is shown here.");
        break;

    case origin_is::unconfirmed: note = by.name + " could not confirm that this is from " + of + "." + (sent.empty() ? "" : "\n" + sent.substr(1)); break;
    case origin_is::unchecked: note = by.name + " does not say whether this is from " + of + "."; break;
    }

    page::block subject;
    subject.type = page::block::kind::heading;
    subject.level = 1;
    subject.text.push_back({ m.subject.empty() ? "(no subject)" : m.subject, page::PLAIN, -1 });

    std::string says = "From: " + (m.from.name.empty() ? m.from.address : m.from.name + " <" + m.from.address + ">");
    for(const auto& [name, s] : { std::pair("To", &m.to), std::pair("Cc", &m.cc), std::pair("Date", &m.date) })
        if(!s->empty()) says += "\n" + std::string(name) + ": " + *s;

    page::block rule;
    rule.type = page::block::kind::rule;

    if(!l.page.blocks.empty()) l.page.blocks.front().apart = true;
    above.insert(above.end(), { subject, paragraph(says) });
    if(!note.empty()) above.back().text.push_back({ "\n" + note, page::ITALIC, -1 });
    above.push_back(rule);
    if(above.size() > 3) above[1].apart = true;
    l.page.blocks.insert(l.page.blocks.begin(), above.begin(), above.end());
    l.page.title = subject.text.front().text;

    // All that there are now go where the mail says.
    l.files.assign(l.page.links.size(), -1);

    bool first = true;

    for(std::size_t i = 0; i < m.attachments.size(); i++) {
        const attachment& a = m.attachments[i];
        const bool shown = std::find(l.pictures.begin(), l.pictures.end(), int(i)) != l.pictures.end();

        // One that is in the text, and has no name to be known by.
        if(shown && a.name.empty()) continue;

        if(first) l.page.blocks.push_back(rule);

        const std::string name = a.name.empty() ? "(no name)" : a.name;
        page::block b = paragraph("Attached: ", first);

        b.text.push_back({ name, page::PLAIN, -1 });

        if(is_picture(a)) {
            b.text.back().picture = int(l.page.pictures.size());
            l.page.pictures.push_back({ "cid:", name });
            l.pictures.push_back(int(i));
        }
        else {
            b.text.back().link = int(l.page.links.size());
            l.page.links.push_back("");
            l.files.push_back(int(i));
        }

        b.text.push_back({ ", " + a.type + ", " + how_large(a.size), page::PLAIN, -1 });
        l.page.blocks.push_back(std::move(b));
        first = false;
    }
}

/** Where the next URL in some text begins, or npos. */
std::size_t url_begin(const std::string& s, std::size_t from) {
    for(std::size_t at = from; (at = s.find("://", at)) != std::string::npos; at += 3)
        for(const std::string_view scheme : { "https", "http" })
            if(at >= from + scheme.size() && std::string_view(s).substr(at - scheme.size(), scheme.size()) == scheme) return at - scheme.size();

    return std::string::npos;
}

/** How far a URL in some text goes. The full stop after it is the sentence's, and so is a bracket that it did not open. */
std::size_t url_end(const std::string& s, std::size_t from) {
    std::size_t end = s.find_first_of(" \t\n<>\"", from);
    if(end == std::string::npos) end = s.size();
    end = from + std::min(end - from, std::string_view(s).substr(from, end - from).find(NBSP));

    while(end > from) {
        const char c = s[end - 1];

        if(c == ')' || c == ']') {
            const char open = c == ')' ? '(' : '[';
            if(std::count(s.begin() + long(from), s.begin() + long(end), c) <= std::count(s.begin() + long(from), s.begin() + long(end), open)) break;
        }
        else if(!std::strchr(".,;:!?'*", c)) break;

        end--;
    }

    return end;
}

}

page::content written(const std::string& text, bool flowed) {
    page::content c;
    std::vector<int> chain;                 ///< the quotation that each depth is now
    std::map<std::string, int> known;

    std::string words;
    int depth = 0;
    bool apart = false, soft = false;

    const auto link = [&](const std::string& url) {
        const auto [i, is_new] = known.emplace(url, int(c.links.size()));
        if(is_new) c.links.push_back(url);
        return i->second;
    };

    const auto end_paragraph = [&] {
        if(words.empty()) return;

        page::block b;
        b.within = depth ? chain[std::size_t(depth) - 1] : -1;
        b.apart = apart;

        for(std::size_t at = 0; at < words.size(); ) {
            const std::size_t next = c.links.size() < MOST_LINKS ? url_begin(words, at) : std::string::npos;

            if(next == std::string::npos) { b.text.push_back({ words.substr(at), page::PLAIN, -1 }); break; }

            const std::size_t end = url_end(words, next);
            const bool all = words.find("://", next) + 3 >= end;     // and nothing after it

            if(next > at) b.text.push_back({ words.substr(at, next - at), page::PLAIN, -1 });

            const std::string url = words.substr(next, end - next);
            b.text.push_back({ url, page::PLAIN, all ? -1 : link(url) });
            at = end;
        }

        c.blocks.push_back(std::move(b));
        words.clear();
        apart = false;
    };

    for(std::size_t at = 0; at < text.size(); ) {
        std::size_t end = text.find('\n', at);
        if(end == std::string::npos) end = text.size();

        std::string_view line = std::string_view(text).substr(at, end - at);
        at = end + 1;
        while(!line.empty() && line.back() == '\r') line.remove_suffix(1);

        // ">> " and "> > " are the same.
        int deep = 0;
        std::size_t from = 0;

        while(from < line.size() && line[from] == '>') {
            deep = std::min(deep + 1, DEEPEST);
            from++;
            if(from + 1 < line.size() && line[from] == ' ' && line[from + 1] == '>') from++;
        }

        if((deep || flowed) && from < line.size() && line[from] == ' ') from++;
        line.remove_prefix(from);

        if(deep != depth) {
            end_paragraph();
            if(!c.blocks.empty()) apart = true;
            soft = false;
        }

        chain.resize(std::min(chain.size(), std::size_t(deep)));

        while(chain.size() < std::size_t(deep)) {
            page::container q;
            q.type = page::container::kind::quote;
            q.within = chain.empty() ? -1 : chain.back();
            chain.push_back(int(c.containers.size()));
            c.containers.push_back(q);
        }

        depth = deep;

        if(line.find_first_not_of(" \t") == std::string_view::npos) {
            end_paragraph();
            apart = !c.blocks.empty();
            soft = false;
            continue;
        }

        if(!words.empty() && !soft) words += '\n';

        // RFC 3676: a line that ends in a space goes on in the next. But for
        // what comes before a signature.
        soft = flowed && line.back() == ' ' && line != "-- ";

        // What is lined up with spaces stays so.
        std::size_t column = 0;

        for(std::size_t i = 0; i < line.size(); i++) {
            const char x = line[i];

            if(x == '\t') { do { words += NBSP; } while(++column % 8); continue; }

            const bool beside = i == 0 || line[i - 1] == ' ' || line[i - 1] == '\t' || (i + 1 < line.size() && line[i + 1] == ' ');

            if(x == ' ' && beside && i + 1 < line.size()) words += NBSP;
            else words += x;

            column++;
        }
    }

    end_paragraph();

    return c;
}

std::string letter_in_a_box(const std::string& asked) {
    unpacked in(asked);

    const bool html = in.number() != 0;

    checker by;
    by.always = in.number() != 0;
    by.own = in.string();
    for(std::size_t n = in.count(MOST_IDS); n; n--) by.ids.emplace_back(in.string());

    const std::string raw(in.string());
    const util::Headers h(raw);

    as_page t(html);
    t.part(net::Email(raw));
    t.finish();

    const person from = who(h);
    const page::content& c = t.out;

    std::string out;
    for(const std::string& s : { from.address, from.name, everybody(h, "To"), everybody(h, "Cc"), h.text("Date"), h.text("Subject") }) put(out, s);

    const sender where = looked_into(h, by);
    put(out, std::size_t(where.is));
    put(out, where.by);

    put(out, t.attachments.size());
    for(const attachment& a : t.attachments) { put(out, a.name); put(out, a.type); put(out, a.size); }

    put(out, c.containers.size());
    for(const page::container& x : c.containers) { put(out, std::size_t(x.type)); put(out, x.marker); put(out, std::size_t(x.within + 1)); }

    put(out, c.regions.size());
    for(const page::region& x : c.regions) { put(out, std::size_t(x.type)); put(out, x.label); put(out, std::size_t(x.within + 1)); }

    put(out, c.links.size());
    for(const std::string& x : c.links) put(out, x);

    put(out, c.pictures.size());
    for(std::size_t i = 0; i < c.pictures.size(); i++) {
        put(out, c.pictures[i].url);
        put(out, c.pictures[i].text);
        put(out, std::size_t(t.pictures[i] + 1));
    }

    put(out, c.blocks.size());
    for(const page::block& b : c.blocks) {
        for(const std::size_t n : { std::size_t(b.type), std::size_t(std::max(b.level, 0)), std::size_t(b.within + 1), std::size_t(b.region + 1),
                                    std::size_t(b.apart), b.own }) put(out, n);
        put_pieces(out, b.text);
        put(out, b.rows.size());

        for(const auto& row : b.rows) {
            put(out, row.size());
            for(const page::cell& x : row) { put(out, std::size_t(std::max(x.columns, 1))); put(out, std::size_t(x.heading)); put_pieces(out, x.text); }
        }
    }

    return out;
}

letter open(const std::string& raw, bool html, const elsewhere& box, const checker& by) {
    std::string asked;
    put(asked, std::size_t(html));
    put(asked, std::size_t(by.always));
    put(asked, by.own);
    put(asked, by.ids.size());
    for(const std::string& s : by.ids) put(asked, s);
    put(asked, raw);

    const std::string said = box(LETTER, asked);
    unpacked in(said);

    letter l;
    message& m = l.about;

    m.from.address = in.line();
    m.from.name = in.line();
    m.to = in.line();
    m.cc = in.line();
    m.date = in.line();
    m.subject = in.line();

    const std::size_t is = in.number();
    if(is > std::size_t(origin_is::another)) in.wrong();
    l.origin.is = origin_is(is);
    l.origin.by = in.line();
    if(!is_domain(l.origin.by)) l.origin.by.clear();

    for(std::size_t n = in.count(MOST_ATTACHMENTS); n; n--) {
        attachment a;
        a.name = in.line();
        a.type = in.line();
        a.size = in.number();
        m.attachments.push_back(a);
    }

    arrived all(in);
    all.read(m.attachments.size(), l.pictures);
    in.end();

    l.page = std::move(all.page);
    around(l, by);

    return l;
}

namespace {

/** The bytes of one that came with it, in the box. */
class the_one : public walk {
public:
    the_one(bool html, std::size_t which) : walk(html), m_left(which) {}

    std::string bytes;

protected:
    void text(const std::string&, const util::content_type&) override {}
    void html(const std::string&, const std::string&) override {}
    void inner(const util::Headers&) override {}

    void attached(const net::Email& e, const attachment&) override { if(m_left-- == 0) bytes = e.data(); }

private:
    std::size_t m_left;
};

}

std::string picture_in_a_box(const std::string& asked) {
    unpacked in(asked);

    // One after the other: in a call, which is read first is nobody's to say.
    const bool html = in.number() != 0;
    const std::size_t which = in.number();

    the_one t(html, which);
    const std::string how_large(in.string());
    t.part(net::Email(std::string(in.string())));

    return browser::decoded(how_large + t.bytes);
}

std::string attachment_in_a_box(const std::string& asked) {
    unpacked in(asked);

    const bool html = in.number() != 0;
    const std::size_t which = in.number();

    the_one t(html, which);
    t.part(net::Email(std::string(in.string())));

    return t.bytes;
}

std::string attached(const std::string& raw, bool html, int which, const elsewhere& box) {
    std::string asked;
    put(asked, std::size_t(html));
    put(asked, std::size_t(which));
    put(asked, raw);

    return box(ATTACHMENT, asked);
}

util::image::picture picture(const std::string& raw, bool html, int which, std::size_t width, std::size_t height, const elsewhere& box) {
    // Decoded in the same box that finds it, so what is asked for has no bytes.
    return browser::decode("", width, height, [&](const std::string& size, sys::cutoff*) {
        std::string asked;
        put(asked, std::size_t(html));
        put(asked, std::size_t(which));
        put(asked, size);
        put(asked, raw);

        return box(PICTURE, asked);
    });
}

}
}
}
