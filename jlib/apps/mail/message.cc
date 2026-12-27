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

#include <jlib/apps/mail/message.hh>

#include <jlib/net/Email.hh>
#include <jlib/net/address.hh>

#include <jlib/sys/box.hh>

#include <jlib/util/content_type.hh>
#include <jlib/util/css.hh>
#include <jlib/util/encoded_word.hh>
#include <jlib/util/encoding.hh>
#include <jlib/util/html.hh>
#include <jlib/util/page.hh>
#include <jlib/util/utf8.hh>
#include <jlib/util/util.hh>

#include <algorithm>
#include <map>
#include <stdexcept>

namespace jlib {
namespace apps {
namespace mail {

const char* const MESSAGE = "mail-message";
const char* const SUMMARIES = "mail-summaries";

namespace {

namespace encoding = util::encoding;
namespace page = util::page;

/** A header as long as this is nobody's subject. */
const std::size_t LONGEST_LINE = 2000;

/** Of one mail's headers, for a list. */
const std::size_t LONGEST_HEAD = 16384;

/** Of a From or a To, to be read as addresses: some hundreds of them. */
const std::size_t LONGEST_FIELD = 65536;

const std::size_t MOST_ATTACHMENTS = 1000;
const std::size_t MOST_LINKS = 5000;

/*
 * Both ways through the box: each string is its length in four octets, and
 * then itself.  A list is how many there are, in four octets too.
 */

void put(std::string& to, std::size_t n) {
    for(int i = 24; i >= 0; i -= 8) to += char(n >> i & 255);
}

void put(std::string& to, std::string_view s) {
    put(to, s.size());
    to += s;
}

/** What put() wrote, or what somebody would like to be taken for it. */
class reader {
public:
    explicit reader(std::string_view s) : m_s(s) {}

    std::size_t number() {
        if(m_s.size() < 4) wrong();

        std::size_t n = 0;
        for(const char c : m_s.substr(0, 4)) n = n << 8 | (unsigned char)c;
        m_s.remove_prefix(4);

        return n;
    }

    std::string_view string() {
        const std::size_t n = number();
        if(n > m_s.size()) wrong();

        const std::string_view s = m_s.substr(0, n);
        m_s.remove_prefix(n);

        return s;
    }

    std::string line() { return clean(string().substr(0, LONGEST_LINE)); }

    /** How many of something, none of which can be less than four octets. */
    std::size_t count(std::size_t most) {
        const std::size_t n = number();
        if(n > most || n > m_s.size() / 4) wrong();

        return n;
    }

    void end() const { if(!m_s.empty()) wrong(); }

private:
    [[noreturn]] static void wrong() { throw std::runtime_error("what took the mail apart did not say what was asked"); }

    std::string_view m_s;
};

bool blank(char c) { return c == ' ' || c == '\t'; }

/** Without a name for it: UTF-8 if that is what it is, and else what most of the rest is. */
std::string guessed(std::string_view s) {
    return util::utf8_valid(s) ? std::string(s) : encoding::to_utf8(s, "windows-1252");
}

/**
 * A header's words as UTF-8, RFC 2047.
 *
 * util::Headers has them decoded and not converted, and has one character set
 * for a header that may have several.  Two words of the same one are joined
 * before they are converted: there are programs that break a line in the middle
 * of a character.
 */
std::string words(std::string_view s) {
    std::string out, held, in;

    const auto let_go = [&] {
        if(!in.empty()) {
            const std::string known = encoding::named(in);
            out += known.empty() ? guessed(held) : encoding::to_utf8(held, known);
        }

        held.clear();
        in.clear();
    };

    for(std::size_t at = 0; at < s.size(); ) {
        std::size_t word = at;
        while(word < s.size() && blank(s[word])) word++;

        std::size_t end = word;
        while(end < s.size() && !blank(s[end])) end++;

        std::vector<std::string> sets;
        const std::string decoded = util::rfc2047::decode(s.substr(word, end - word), sets);

        if(sets.size() == 1) {
            // Between two of them a space is not part of the text.
            if(in.empty()) out += s.substr(at, word - at);
            if(util::lower(sets[0]) != in) { let_go(); in = util::lower(sets[0]); }
            held += decoded;
        }
        else {
            let_go();
            out += guessed(s.substr(at, end - at));
        }

        at = end;
    }

    let_go();

    return out;
}

/** What is before the text, unfolded and otherwise as it came. The first of each, by its name in small letters. */
std::map<std::string, std::string> fields(std::string_view raw) {
    std::map<std::string, std::string> all;
    std::string* last = nullptr;
    std::string repeated;

    while(!raw.empty()) {
        const std::size_t end = std::min(raw.find('\n'), raw.size());
        std::string_view line = raw.substr(0, end);
        raw.remove_prefix(std::min(end + 1, raw.size()));

        if(!line.empty() && line.back() == '\r') line.remove_suffix(1);
        if(line.empty()) break;

        if(blank(line[0])) {
            if(last) *last += line;
            continue;
        }

        const std::size_t colon = line.find(':');
        last = nullptr;
        if(colon == line.npos) continue;

        const auto made = all.emplace(util::lower(util::trim(std::string(line.substr(0, colon)))),
                                      util::trim(std::string(line.substr(colon + 1))));
        last = made.second ? &made.first->second : &repeated;
    }

    return all;
}

/**
 * Those that a From or a To names, or none if it cannot be read.
 *
 * The addresses are read before the names are decoded, and not after: a name
 * may decode to an address.  And while they are, each encoded word is something
 * else, that is one atom.  Many have a "." in them, which RFC 2047 does not
 * allow there and which is where the parser would take a name apart.
 */
std::vector<person> people(const std::string& field) {
    if(field.size() > LONGEST_FIELD) return {};

    std::string mark = "=w", rest;
    while(field.find(mark) != field.npos) mark += 'w';

    std::vector<std::string> hidden;

    for(std::size_t at = 0; at < field.size(); ) {
        std::size_t end = field.npos;

        if(field.compare(at, 2, "=?") == 0) {
            const std::size_t set = field.find('?', at + 2), how = set == field.npos ? set : field.find('?', set + 1);
            end = how == field.npos ? how : field.find("?=", how + 1);
            if(end != field.npos && field.substr(at, end - at).find_first_of(" \t") != field.npos) end = field.npos;
        }

        if(end == field.npos) { rest += field[at++]; continue; }

        rest += mark + std::to_string(hidden.size()) + "=";
        hidden.push_back(field.substr(at, end + 2 - at));
        at = end + 2;
    }

    std::vector<person> all;

    try {
        for(const net::mailbox& m : net::mailbox::parse_list(rest, net::lenient())) {
            const auto shown = [&](std::string s) {
                for(std::size_t at = 0; (at = s.find(mark, at)) != s.npos; ) {
                    const std::size_t from = at + mark.size(), end = s.find('=', from);
                    if(end == s.npos) break;

                    const std::string& was = hidden.at(std::stoul(s.substr(from, end - from)));
                    s.replace(at, end + 1 - at, was);
                    at += was.size();
                }

                return s;
            };

            all.push_back({ shown(m.addr().str()), words(shown(m.name())) });
        }
    }
    catch(std::exception&) { return {}; }

    return all;
}

person who(const std::string& field) {
    const std::vector<person> all = people(field);
    return all.empty() ? person{ words(field), "" } : all[0];
}

std::string everybody(const std::string& field) {
    const std::vector<person> all = people(field);
    std::string s;

    for(const person& p : all) s += (s.empty() ? "" : ", ") + p.address + (p.name.empty() ? "" : " (" + p.name + ")");

    return all.empty() ? words(field) : s;
}

/**
 * What can be read of a Content-Type, or of a Content-Disposition: without what
 * comes after the first ";" if it is that which is wrong.  A program is still a
 * program if its name is nonsense, and not some text to be shown.
 */
util::content_type as_far_as(const std::string& field, util::content_type (*parse)(std::string_view)) {
    for(const std::string& s : { field, field.substr(0, field.find(';')) }) {
        try { return parse(s); }
        catch(std::exception&) {}
    }

    return util::content_type();
}

/** Taking one apart, in the box. */
class taken {
public:
    explicit taken(const options& o) : m_o(o) {}

    void part(const net::Email& e) {
        const util::content_type type = as_far_as(e.find("CONTENT-TYPE"), util::content_type::parse);
        const util::content_type how = as_far_as(e.find("CONTENT-DISPOSITION"), util::content_type::parse_disposition);

        if(type.is("multipart", "alternative") && !e.empty()) {
            if(const net::Email* const one = chosen(e)) part(*one);
            return;
        }

        if(type.is("multipart") || type.is("message", "rfc822")) {
            if(type.is("message") && !e.empty()) {
                const std::map<std::string, std::string> h = fields(e.begin()->raw());
                const auto say = [&](const char* name, const std::string& s) { if(!s.empty()) out.text += std::string(name) + ": " + clean(s) + "\n"; };
                const auto of = [&](const char* name) { const auto i = h.find(name); return i == h.end() ? "" : i->second; };

                apart();
                out.text += "---- a mail in this one ----\n";
                say("From", everybody(of("from")));
                say("Date", words(of("date")));
                say("Subject", words(of("subject")));
            }

            for(const net::Email& in : e) part(in);
            return;
        }

        std::string set = how.charset_of("filename"), name = how.get("filename");
        if(name.empty()) { name = type.get("name"); set = type.charset_of("name"); }

        const bool text = type.type().empty() || type.is("text", "plain") || type.is("text", "html");

        if(!text || how.is("attachment") || !name.empty()) {
            if(out.attachments.size() < MOST_ATTACHMENTS) {
                const std::string known = encoding::named(set);
                out.attachments.push_back({ known.empty() ? words(name) : encoding::to_utf8(name, known), type.essence(), e.data().size() });
            }
            return;
        }

        apart();

        if(type.is("text", "html")) html(e.data(), type.get("charset"));
        else {
            const std::string known = encoding::named(type.get("charset"));
            // One that says it is ASCII, or nothing, is often neither.
            out.text += util::utf8_valid(e.data()) || known.empty() ? guessed(e.data()) : encoding::to_utf8(e.data(), known);
        }
    }

    message out;

private:
    /** The text or the HTML of one that is the same twice, and else the last, which is meant to be the best. */
    const net::Email* chosen(const net::Email& e) const {
        const net::Email* one = nullptr;

        for(const net::Email& in : e) {
            const bool text = in.is("text/plain") && in.data().find_first_not_of(" \t\r\n") != std::string::npos;
            const bool page = in.is("text/html") || in.is("multipart/related");

            if(m_o.html ? page : text) return &in;
            if(text || page || in.is("multipart")) one = &in;
        }

        return one;
    }

    void apart() {
        if(out.text.empty()) return;
        if(out.text.back() != '\n') out.text += '\n';
        out.text += '\n';
    }

    void html(const std::string& bytes, const std::string& set) {
        const util::html::document d = util::html::parse(encoding::to_utf8(bytes, encoding::of_page(bytes, set)));

        util::css::styles styles;
        for(const util::css::source& s : util::css::sources(d)) if(s.href.empty() && util::css::applies(s.media, util::css::medium())) styles.add(s.text);

        page::content c = page::read(d, styles.of(d));

        // From one part of a mail to the next, "[3]" is the third there is.
        std::map<int, std::size_t> numbers;

        const auto number = [&](page::pieces& all) {
            for(std::size_t i = 0; i < all.size(); i++) {
                const int link = all[i].link;
                if(link < 0 || std::size_t(link) >= c.links.size() || (i + 1 < all.size() && all[i + 1].link == link)) continue;

                if(!numbers.count(link)) {
                    if(out.links.size() == MOST_LINKS) continue;
                    out.links.push_back(c.links[std::size_t(link)]);
                    numbers[link] = out.links.size();
                }

                page::piece n;
                n.text = "[" + std::to_string(numbers[link]) + "]";
                all.insert(all.begin() + long(i) + 1, n);
                i++;
            }
        };

        for(page::block& b : c.blocks) {
            number(b.text);
            for(auto& row : b.rows) for(page::cell& x : row) number(x.text);
        }

        for(const page::line& l : page::lines(c, m_o.width)) {
            for(const page::piece& p : page::join(l).all) out.text += p.text;
            out.text += '\n';
        }
    }

    const options& m_o;
};

/** Neither here nor there: a character that is not for reading, but for the one that reads. */
bool acts(char32_t c) {
    return c < 0x20 || (c >= 0x7F && c < 0xA0) || c == 0x061C || c == 0x200E || c == 0x200F ||
           (c >= 0x2028 && c <= 0x202E) || (c >= 0x2066 && c <= 0x2069) || c == 0xFEFF;
}

}

std::string clean(std::string_view s, bool lines) {
    std::string out;

    for(std::size_t at = 0; at < s.size(); ) {
        const char32_t c = util::utf8_decode(s, at);

        if(lines && (c == '\n' || c == '\t')) out += char(c);
        else if(c == '\n' || c == '\t' || c == 0x2028 || c == 0x2029) out += ' ';
        else if(!acts(c)) util::utf8_append(out, c);
    }

    return out;
}

std::size_t memory_for(std::size_t input) {
    const std::size_t MB = 1 << 20;
    return std::min(256 * MB + 10 * input, 1024 * MB);
}

std::string message_in_a_box(const std::string& asked) {
    reader in(asked);

    options o;
    o.width = in.number();
    o.html = in.number() != 0;

    const std::string raw(in.string());
    const std::map<std::string, std::string> h = fields(raw);
    const auto of = [&](const char* name) { const auto i = h.find(name); return i == h.end() ? "" : i->second; };

    taken t(o);
    t.part(net::Email(raw));

    const message& m = t.out;
    const person from = who(of("from"));

    std::string out;
    for(const std::string& s : { from.address, from.name, everybody(of("to")), everybody(of("cc")),
                                 words(of("date")), words(of("subject")), m.text }) put(out, s);

    put(out, m.links.size());
    for(const std::string& s : m.links) put(out, s);

    put(out, m.attachments.size());
    for(const attachment& a : m.attachments) { put(out, a.name); put(out, a.type); put(out, a.size); }

    return out;
}

std::string summaries_in_a_box(const std::string& asked) {
    reader in(asked);
    std::string out;

    for(std::size_t n = in.number(); n; n--) {
        const std::map<std::string, std::string> h = fields(in.string());
        const auto of = [&](const char* name) { const auto i = h.find(name); return i == h.end() ? "" : i->second; };
        const person from = who(of("from"));

        put(out, from.address);
        put(out, from.name);
        put(out, words(of("subject")));
    }

    return out;
}

message read(const std::string& raw, const options& o, const elsewhere& box) {
    std::string asked;
    put(asked, o.width);
    put(asked, std::size_t(o.html));
    put(asked, raw);

    const std::string said = box(MESSAGE, asked);
    reader in(said);

    message m;
    m.from.address = in.line();
    m.from.name = in.line();
    m.to = in.line();
    m.cc = in.line();
    m.date = in.line();
    m.subject = in.line();
    m.text = clean(in.string(), true);

    for(std::size_t n = in.count(MOST_LINKS); n; n--) m.links.push_back(clean(in.string()));

    for(std::size_t n = in.count(MOST_ATTACHMENTS); n; n--) {
        attachment a;
        a.name = in.line();
        a.type = in.line();
        a.size = in.number();
        m.attachments.push_back(a);
    }

    in.end();

    return m;
}

static std::vector<summary> together(const std::vector<std::string>& heads, const elsewhere& box) {
    std::string asked;
    put(asked, heads.size());
    for(const std::string& s : heads) put(asked, std::string_view(s).substr(0, LONGEST_HEAD));

    const std::string said = box(SUMMARIES, asked);
    reader in(said);

    std::vector<summary> all;

    for(std::size_t n = heads.size(); n; n--) {
        summary s;
        s.from.address = in.line();
        s.from.name = in.line();
        s.subject = in.line();
        all.push_back(s);
    }

    in.end();

    return all;
}

std::vector<summary> summaries(const std::vector<std::string>& heads, const elsewhere& box) {
    if(heads.empty()) return {};

    try { return together(heads, box); }
    catch(const sys::box::unavailable&) { throw; }
    catch(std::exception&) {}

    std::vector<summary> all;

    for(const std::string& s : heads) {
        try { all.push_back(together({ s }, box).at(0)); }
        catch(std::exception&) { all.push_back({ { "", "" }, "(this one could not be read)" }); }
    }

    return all;
}

}
}
}
