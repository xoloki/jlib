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

#include <jlib/util/encoding.hh>
#include <jlib/util/encoding_labels.hh>
#include <jlib/util/utf8.hh>

#include <iconv.h>

#include <algorithm>
#include <cerrno>
#include <cstring>
#include <iterator>
#include <map>
#include <optional>
#include <set>

namespace jlib {
namespace util {
namespace encoding {

namespace {

bool is_space(char c) { return c == '\t' || c == '\n' || c == '\f' || c == '\r' || c == ' '; }

bool is_alpha(char c) { return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z'); }

char lower(char c) { return c >= 'A' && c <= 'Z' ? char(c + 0x20) : c; }

std::string lower(std::string_view s) {
    std::string out(s);
    for(char& c : out) c = lower(c);
    return out;
}

/** "Extracting a character encoding from a meta element", which reads `content`. */
std::string from_content(const std::string& given) {
    const std::string s = lower(given);

    for(std::size_t at = 0; (at = s.find("charset", at)) != std::string::npos; ) {
        at += 7;

        while(at < s.size() && is_space(s[at])) at++;

        if(at == s.size() || s[at] != '=') continue;

        at++;

        while(at < s.size() && is_space(s[at])) at++;

        if(at == s.size()) return "";

        if(s[at] == '"' || s[at] == '\'') {
            const std::size_t end = s.find(s[at], at + 1);

            return end == std::string::npos ? "" : named(s.substr(at + 1, end - at - 1));
        }

        std::size_t end = at;

        while(end < s.size() && !is_space(s[end]) && s[end] != ';') end++;

        return named(s.substr(at, end - at));
    }

    return "";
}

/** "Prescan a byte stream to determine its encoding", and its "get an attribute". */
class prescan {
public:
    explicit prescan(std::string_view s) : m_s(s) {}

    std::string run() {
        for(; m_at < m_s.size(); m_at++) {
            if(m_s[m_at] != '<') continue;

            if(ahead("<!--")) {
                // The two dashes that open it may be the two that close it.
                const std::size_t end = m_s.find("-->", m_at + 2);

                if(end == std::string_view::npos) return "";

                m_at = end + 2;
            }
            else if(ahead("<meta") && m_at + 5 < m_s.size() &&
                    (is_space(m_s[m_at + 5]) || m_s[m_at + 5] == '/')) {
                m_at += 5;

                const std::string name = meta();

                if(!name.empty()) return name;
            }
            else if(m_at + 1 < m_s.size() &&
                    (is_alpha(m_s[m_at + 1]) ||
                     (m_s[m_at + 1] == '/' && m_at + 2 < m_s.size() && is_alpha(m_s[m_at + 2])))) {
                while(m_at < m_s.size() && !is_space(m_s[m_at]) && m_s[m_at] != '>') m_at++;
                while(attribute()) {}
            }
            else if(ahead("<!") || ahead("</") || ahead("<?")) {
                m_at = m_s.find('>', m_at);

                if(m_at == std::string_view::npos) return "";
            }
        }

        return "";
    }

private:
    bool ahead(std::string_view what) const {
        return m_s.size() - m_at >= what.size() && lower(m_s.substr(m_at, what.size())) == what;
    }

    std::string meta() {
        std::set<std::string> seen;
        std::optional<bool> need_pragma;
        std::string charset;
        bool got_pragma = false;

        while(attribute()) {
            if(!seen.insert(m_name).second) continue;

            if(m_name == "http-equiv") {
                got_pragma = m_value == "content-type";
            }
            else if(m_name == "content") {
                const std::string c = from_content(m_value);

                if(!c.empty() && charset.empty()) {
                    charset = c;
                    need_pragma = true;
                }
            }
            else if(m_name == "charset") {
                charset = named(m_value);
                need_pragma = false;
            }
        }

        if(!need_pragma || (*need_pragma && !got_pragma)) return "";

        // It has been read this far a byte at a time, so it is not that.
        if(charset.compare(0, 6, "UTF-16") == 0) return "UTF-8";
        if(charset == "x-user-defined") return "windows-1252";

        return charset;
    }

    bool attribute() {
        while(m_at < m_s.size() && (is_space(m_s[m_at]) || m_s[m_at] == '/')) m_at++;

        if(m_at >= m_s.size() || m_s[m_at] == '>') return false;

        m_name.clear();
        m_value.clear();

        for(;; m_at++) {
            if(m_at >= m_s.size()) return false;

            const char c = m_s[m_at];

            if(c == '=' && !m_name.empty()) break;
            if(c == '/' || c == '>') return true;

            if(is_space(c)) {
                while(m_at < m_s.size() && is_space(m_s[m_at])) m_at++;

                if(m_at >= m_s.size()) return false;
                if(m_s[m_at] != '=') return true;

                break;
            }

            m_name += lower(c);
        }

        m_at++;

        while(m_at < m_s.size() && is_space(m_s[m_at])) m_at++;

        if(m_at >= m_s.size()) return false;

        const char quote = m_s[m_at];

        if(quote == '"' || quote == '\'') {
            for(m_at++; m_at < m_s.size(); m_at++) {
                if(m_s[m_at] == quote) {
                    m_at++;
                    return true;
                }

                m_value += lower(m_s[m_at]);
            }

            return false;
        }

        for(; m_at < m_s.size(); m_at++) {
            if(is_space(m_s[m_at]) || m_s[m_at] == '>') return true;

            m_value += lower(m_s[m_at]);
        }

        return false;
    }

    std::string_view m_s;
    std::size_t m_at = 0;
    std::string m_name, m_value;
};

/** By its byte order mark, and how long that is. */
std::pair<std::string, std::size_t> marked(std::string_view s) {
    if(s.substr(0, 3) == "\xef\xbb\xbf") return { "UTF-8", 3 };
    if(s.substr(0, 2) == "\xfe\xff") return { "UTF-16BE", 2 };
    if(s.substr(0, 2) == "\xff\xfe") return { "UTF-16LE", 2 };

    return { "", 0 };
}

/**
 * What iconv calls it, where that is not what the standard does, or where the
 * standard means something wider than it says.
 */
std::string for_iconv(const std::string& name) {
    static const std::map<std::string, std::string> OTHER = {
        { "GBK", "GB18030" }, { "gb18030", "GB18030" }, { "Big5", "BIG5-HKSCS" },
        { "Shift_JIS", "CP932" }, { "EUC-KR", "CP949" }, { "IBM866", "CP866" },
        { "ISO-8859-8-I", "ISO-8859-8" }, { "windows-874", "CP874" },
        { "x-mac-cyrillic", "MACCYRILLIC" }, { "macintosh", "MACINTOSH" }
    };

    const auto i = OTHER.find(name);

    return i == OTHER.end() ? name : i->second;
}

/** iconv(3), whose second argument is const on some systems. */
struct argument {
    char** p;

    operator char**() const { return p; }
    operator const char**() const { return const_cast<const char**>(p); }
};

}

std::string named(std::string_view label) {
    while(!label.empty() && is_space(label.front())) label.remove_prefix(1);
    while(!label.empty() && is_space(label.back())) label.remove_suffix(1);

    const std::string l = lower(label);

    const auto i = std::lower_bound(std::begin(LABELS), std::end(LABELS), l,
                                    [](const auto& e, const std::string& s) { return e.label < s; });

    return i != std::end(LABELS) && l == i->label ? i->name : "";
}

std::string declared(std::string_view html) {
    const std::string mark = marked(html).first;

    return mark.empty() ? prescan(html).run() : mark;
}

std::string of_page(std::string_view html, std::string_view label) {
    const std::string mark = marked(html).first;

    if(!mark.empty()) return mark;

    const std::string sent = named(label);

    if(!sent.empty()) return sent;

    const std::string said = declared(html);

    if(!said.empty()) return said;

    return utf8_valid(html) ? "UTF-8" : "windows-1252";
}

std::string to_utf8(std::string_view bytes, const std::string& name) {
    const auto mark = marked(bytes);

    if(mark.first == name) bytes.remove_prefix(mark.second);

    std::string out;

    // Read in any case, so that what comes of this is UTF-8 whatever went in.
    if(name == "UTF-8" || name.empty()) {
        if(utf8_valid(bytes)) return std::string(bytes);

        for(std::size_t at = 0; at < bytes.size(); ) utf8_append(out, utf8_decode(bytes, at));

        return out;
    }

    // An encoding the standard has only so that nothing is ever read in it.
    if(name == "replacement") return bytes.empty() ? "" : "\xef\xbf\xbd";

    const iconv_t with = ::iconv_open("UTF-8", for_iconv(name).c_str());

    if(with == iconv_t(-1)) {
        for(const char c : bytes) utf8_append(out, (unsigned char)c < 0x80 ? char32_t(c) : 0xFFFD);

        return out;
    }

    std::string in(bytes);
    char* from = in.data();
    std::size_t left = in.size();

    while(left > 0) {
        char some[4096];
        char* to = some;
        std::size_t room = sizeof some;

        const std::size_t r = ::iconv(with, argument{ &from }, &left, argument{ &to }, &room);
        const int why = errno;

        out.append(some, std::size_t(to - some));

        // Out of room is only that. Anything else is a byte that means nothing
        // here, or half a character at the end.
        if(r == std::size_t(-1) && why != E2BIG && left > 0) {
            // But for this one, which every browser knows and iconv does not.
            const bool euro = *from == '\x80' && (name == "GBK" || name == "gb18030");

            out += euro ? "€" : "\xef\xbf\xbd";
            from++;
            left--;
        }
    }

    ::iconv_close(with);

    return out;
}

}
}
}
