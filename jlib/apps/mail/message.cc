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
#include <jlib/apps/mail/parts.hh>

#include <jlib/sys/box.hh>

#include <jlib/util/page.hh>
#include <jlib/util/utf8.hh>

#include <algorithm>
#include <map>

namespace jlib {
namespace apps {
namespace mail {

const char* const MESSAGE = "mail-message";
const char* const SUMMARIES = "mail-summaries";

namespace {

namespace page = util::page;

/** One as text, in the box. */
class as_text : public walk {
public:
    explicit as_text(const options& o) : walk(o.html), m_o(o) {}

    message out;

protected:
    void text(const std::string& s, const util::content_type&) override {
        apart();
        out.text += s;
    }

    void inner(const util::Headers& h) override {
        const auto say = [&](const char* name, const std::string& s) { if(!s.empty()) out.text += std::string(name) + ": " + clean(s) + "\n"; };

        apart();
        out.text += "---- a mail in this one ----\n";
        say("From", everybody(h, "From"));
        say("Date", h.text("Date"));
        say("Subject", h.text("Subject"));
    }

    void attached(const net::Email&, const attachment& a) override {
        if(out.attachments.size() < MOST_ATTACHMENTS) out.attachments.push_back(a);
    }

    void html(const std::string& bytes, const std::string& set) override {
        apart();

        page::content c = page_of(bytes, set);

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

private:
    void apart() {
        if(out.text.empty()) return;
        if(out.text.back() != '\n') out.text += '\n';
        out.text += '\n';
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
    unpacked in(asked);

    options o;
    o.width = in.number();
    o.html = in.number() != 0;

    const std::string raw(in.string());
    const util::Headers h(raw);

    as_text t(o);
    t.part(net::Email(raw));

    const message& m = t.out;
    const person from = who(h);

    std::string out;
    for(const std::string& s : { from.address, from.name, everybody(h, "To"), everybody(h, "Cc"),
                                 h.text("Date"), h.text("Subject"), m.text }) put(out, s);

    put(out, m.links.size());
    for(const std::string& s : m.links) put(out, s);

    put(out, m.attachments.size());
    for(const attachment& a : m.attachments) { put(out, a.name); put(out, a.type); put(out, a.size); }

    return out;
}

std::string summaries_in_a_box(const std::string& asked) {
    unpacked in(asked);
    std::string out;

    for(std::size_t n = in.number(); n; n--) {
        const util::Headers h(in.string());
        const person from = who(h);

        put(out, from.address);
        put(out, from.name);
        put(out, h.text("Subject"));
    }

    return out;
}

message read(const std::string& raw, const options& o, const elsewhere& box) {
    std::string asked;
    put(asked, o.width);
    put(asked, std::size_t(o.html));
    put(asked, raw);

    const std::string said = box(MESSAGE, asked);
    unpacked in(said);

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
    unpacked in(said);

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
