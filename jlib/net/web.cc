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

#include <jlib/net/web.hh>

#include <jlib/util/URL.hh>
#include <jlib/util/content_type.hh>
#include <jlib/util/encoding.hh>
#include <jlib/util/html.hh>
#include <jlib/util/utf8.hh>
#include <jlib/util/util.hh>

#include <algorithm>
#include <chrono>
#include <cstdlib>
#include <initializer_list>
#include <map>
#include <memory>
#include <set>

namespace jlib {
namespace net {
namespace web {

namespace {

namespace css = util::css;
namespace html = util::html;

/** How many stylesheets a page may have, and how deep one may import another. */
const int MOST_SHEETS = 40;
const int DEEPEST_IMPORT = 4;

std::string lower(std::string s) {
    for(char& c : s) if(c >= 'A' && c <= 'Z') c = char(c + 0x20);

    return s;
}

bool one_of(const std::string& s, std::initializer_list<const char*> all) {
    return std::any_of(all.begin(), all.end(), [&s](const char* x) { return s == x; });
}

std::string without_fragment(const std::string& url) { return url.substr(0, url.find('#')); }

/** Requests, and what they have in common. */
class session {
public:
    explicit session(const options& o) : m_o(o), m_until(clock::now() + seconds(o.timeout)) {}

    struct answer {
        std::string url;
        http::Response response;
    };

    /** Follow a URL to where it leads, with something to send to it or not. */
    answer get(const std::string& given, const std::string& accept, std::size_t most, bool page,
               const std::string* body = nullptr)
    {
        std::string at = given;

        for(unsigned int hop = 0; ; hop++) {
            http::Response r = once(at, accept, most, page, body);

            const std::string to = r.fields().get("Location");

            if(!one_of(std::to_string(r.status()), { "301", "302", "303", "307", "308" }) || to.empty())
                return { at, std::move(r) };

            if(hop >= m_o.redirects)
                throw error("more than " + std::to_string(m_o.redirects) + " redirects, the last to " + to);

            // What a redirect does not say about a fragment stays as it was.
            const std::size_t hash = at.find('#');
            std::string next = util::URL::resolve(without_fragment(at), to);

            if(hash != std::string::npos && next.find('#') == std::string::npos) next += at.substr(hash);

            // 303 is for this, and 301 and 302 are taken for it. The others say
            // to do the same again.
            if(r.status() < 307) body = nullptr;
            else if(body && origin_of(next) != origin_of(at))
                throw error("what was sent to " + at + " is to be sent again to " + next + ", which is another site");

            at = next;

            // From here on it is somebody else's idea.
            m_theirs = true;
        }
    }

    /** What comes after was asked for by what has come so far. */
    void led_on() { m_theirs = true; }

    /** Enough of stylesheets: a page can be read without. */
    bool late() const { return m_o.timeout > 0 && clock::now() > m_until; }
    void give(double more) { m_until = clock::now() + seconds(more); }

private:
    typedef std::chrono::steady_clock clock;

    static clock::duration seconds(double s) {
        return std::chrono::duration_cast<clock::duration>(std::chrono::duration<double>(s));
    }

    static util::URL parsed(const std::string& at) {
        util::URL url;

        try {
            url.parse(without_fragment(at));
        }
        catch(std::exception&) {
            throw error("not a URL: " + at);
        }

        return url;
    }

    static std::string origin_of(const util::URL& url) {
        return url.get_protocol() + "://" + url.get_host() + ":" + url.get_port();
    }

    /** As it is written in a request: without a port that goes without saying. */
    static std::string as_origin(const util::URL& url) {
        const std::string port = url.get_port(), scheme = url.get_protocol();

        return scheme + "://" + url.get_host() +
            (port.empty() || port == (scheme == "https" ? "443" : "80") ? "" : ":" + port);
    }

    static std::string origin_of(const std::string& at) { return origin_of(parsed(at)); }

    http::Response once(const std::string& at, const std::string& accept, std::size_t most, bool page,
                        const std::string* body)
    {
        http::Response r = exchange(at, accept, most, page, body);

        // From each on the way as well: the one that says who somebody is comes
        // with a redirect, as a rule.
        if(page && m_o.jar) m_o.jar->take(at, r.fields());

        return r;
    }

    http::Response exchange(const std::string& at, const std::string& accept, std::size_t most, bool page,
                            const std::string* body)
    {
        const util::URL url = parsed(at);

        const std::string scheme = url.get_protocol();

        if(scheme != "https" && (scheme != "http" || m_o.https_only))
            throw error("not a URL that can be fetched: " + at);

        const std::string origin = origin_of(url);

        http::fields send;

        send.add("Accept", accept);
        if(!m_o.languages.empty()) send.add("Accept-Language", m_o.languages);

        if(page && m_o.jar) {
            const std::string all = m_o.jar->give(at, { body != nullptr, m_o.from });

            if(!all.empty()) send.add("Cookie", all);
        }

        // One connection for a site's stylesheets, however many there are.
        std::unique_ptr<http::connection>& c = m_open[origin];

        // But not one from before there was anything to be careful of. A new
        // one is asked about, and an old one would not be.
        if(m_theirs && m_outside && m_inside.erase(origin)) c.reset();

        // On one of its own, or if it failed it might be for having been open too
        // long, and it could not be tried again to find out.
        if(body) {
            send.add("Content-Type", "application/x-www-form-urlencoded");

            // Which is how a site knows that a form was its own.
            if(m_o.from.compare(0, 4, "http") == 0) send.add("Origin", as_origin(parsed(m_o.from)));

            c = connect(url, origin, most);

            return c->request("POST", url, send, *body);
        }

        const bool again = c && c->live();

        if(!c) c = connect(url, origin, most);

        try {
            return c->request("GET", url, send);
        }
        catch(std::exception&) {
            // The server may have hung up since the last one, as it is free to.
            if(!again) throw;
        }

        c = connect(url, origin, most);

        return c->request("GET", url, send);
    }

    std::unique_ptr<http::connection> connect(const util::URL& url, const std::string& origin, std::size_t most) {
        http::options o;

        o.timeout = m_o.timeout;
        o.max_body = most;
        o.user_agent = m_o.user_agent;
        o.url_proxy = false;

        o.allow = [this, origin](const sys::address& a) {
            if(m_o.allow && !m_o.allow(a)) return false;

            // See web.hh: what comes from outside leads only outside.
            const bool outside = m_o.outside && m_o.outside(a);

            if(m_theirs && m_outside && !outside) return false;

            if(outside) m_outside = true;
            else        m_inside.insert(origin);

            return true;
        };

        return std::unique_ptr<http::connection>(new http::connection(url, o));
    }

    const options& m_o;

    std::map<std::string, std::unique_ptr<http::connection> > m_open;

    /** Whether a URL is now a page's idea, and whether a page was from outside. */
    bool m_theirs = false;
    bool m_outside = false;

    /** The origins that turned out to be on this machine or this network. */
    std::set<std::string> m_inside;

    clock::time_point m_until;
};

/** A page's stylesheets, and what they import, in the order that counts. */
class sheets {
public:
    sheets(session& s, const options& o, css::styles& into) : m_s(s), m_o(o), m_into(into), m_left(o.most) {}

    void all(const html::document& page, const std::string& base) {
        for(const css::source& from : css::sources(page)) add(from, base, 0);
    }

private:
    void add(const css::source& from, const std::string& base, int depth) {
        if(!css::applies(from.media, m_o.medium)) return;

        std::string text = from.text, where = base;

        if(!from.href.empty() && !fetch(from.href, text, where)) return;

        if(depth < DEEPEST_IMPORT)
            for(const css::source& in : css::imports(text, m_o.medium)) add(in, where, depth + 1);

        m_into.add(text);
    }

    bool fetch(const std::string& href, std::string& text, std::string& where) {
        const std::string url = util::URL::resolve(where, href);

        if(!m_o.styles || m_asked == MOST_SHEETS || m_left == 0 || m_s.late() || !m_seen.insert(url).second)
            return false;

        m_asked++;

        // Without a stylesheet the page has more in it than it means to, and
        // that is better than not having the page.
        try {
            session::answer a = m_s.get(url, "text/css,*/*;q=0.1", m_left, false);

            if(!a.response.ok()) return false;

            const std::string& body = a.response.body();

            m_left -= std::min(m_left, body.size());

            std::string charset;

            const std::string type = a.response.fields().get("Content-Type");

            if(util::content_type::valid(type)) {
                const util::content_type t = util::content_type::parse(type);

                // A page about there being no such stylesheet, sent as if there
                // were one.
                if(!t.is("text", "css")) return false;

                charset = util::encoding::named(t.get("charset"));
            }

            text = util::encoding::to_utf8(body, charset.empty() ? "UTF-8" : charset);
            where = a.url;

            return true;
        }
        catch(std::exception&) {
            return false;
        }
    }

    session& m_s;
    const options& m_o;
    css::styles& m_into;

    std::size_t m_left;
    int m_asked = 0;
    std::set<std::string> m_seen;
};

/** All the words of a page, up to a point. */
std::string words(const util::page::content& c, std::size_t most) {
    std::string out;

    const auto add = [&out](const util::page::pieces& all) {
        for(const util::page::piece& p : all) out += p.text;
        out += " ";
    };

    for(const util::page::block& b : c.blocks) {
        add(b.text);
        for(const auto& row : b.rows) for(const util::page::cell& x : row) add(x.text);
        if(out.size() >= most) break;
    }

    return out;
}

/**
 * Whether a page is a refusal, and what kind.
 *
 * By what the common ones say, seen on six sites of forty when #398 was
 * measured. Only of a short page, because one *about* bot checks says all this
 * as well; and by what anybody might say only if the page is called that, or
 * was not sent as a plain 200.
 */
std::string refusal(int status, const http::fields& sent, const std::string& title, const std::string& text) {
    std::string called = lower(title), said = called + "\n" + lower(text);

    for(std::string* const s : { &called, &said })
        for(std::size_t at = 0; (at = s->find("\xe2\x80\x99", at)) != std::string::npos; ) s->replace(at, 3, "'");

    const auto has = [](const std::string& in, std::initializer_list<const char*> any) {
        return std::any_of(any.begin(), any.end(),
                           [&in](const char* s) { return in.find(s) != std::string::npos; });
    };

    std::string kind;

    if(!sent.get("cf-mitigated").empty()) kind = "a bot check";

    if(kind.empty() && text.size() < 3000 &&
       (has(said, { "enable javascript and cookies to continue", "prove your humanity",
                    "making sure you're not a bot", "select all squares containing",
                    "attention required! | cloudflare", "pardon our interruption",
                    "access to this page has been denied" }) ||
        has(status == 200 ? called : said,
            { "just a moment...", "oh noes!", "verify you are human", "verifying you are human",
              "are you a robot", "not a robot", "checking your browser", "unusual traffic", "captcha",
              "ddos protection by" })))
        kind = "a bot check";

    if(kind.empty()) {
        switch(status) {
        case 401: kind = "it wants a password"; break;
        case 402: kind = "it wants to be paid"; break;
        case 403: kind = "it is forbidden"; break;
        case 407: kind = "a proxy wants a password"; break;
        case 429: kind = "too many requests"; break;
        case 451: kind = "for legal reasons"; break;
        default: return "";
        }
    }

    return status ? kind + ", " + std::to_string(status) : kind;
}

/** Bytes, and what they were sent as, made into something to read. */
page made_of(session& s, const std::string& bytes, const std::string& sent_as, const std::string& where,
             const options& o)
{
    page out;

    out.url = where;

    std::string charset;

    if(util::content_type::valid(sent_as)) {
        const util::content_type t = util::content_type::parse(sent_as);

        out.type = t.essence();
        charset = t.get("charset");
    }

    if(out.type.empty()) {
        const std::size_t first = bytes.find_first_not_of(" \t\r\n\xef\xbb\xbf");

        out.type = first != std::string::npos && bytes[first] == '<' ? "text/html" :
            bytes.find('\0') == std::string::npos ? "text/plain" : "application/octet-stream";
    }

    if(!one_of(out.type, { "text/html", "application/xhtml+xml" })) {
        const std::string sub = out.type.substr(out.type.find('/') + 1);

        const bool data = one_of(sub, { "json", "javascript", "xml", "yaml", "x-yaml", "toml", "x-sh" }) ||
            sub.ends_with("+json") || (sub.ends_with("+xml") && sub != "svg+xml");

        if(out.type.compare(0, 5, "text/") != 0 && !data)
            throw error(where + " is " + out.type + ", " + std::to_string(bytes.size()) + " bytes, and not something to read");

        const std::string name = util::encoding::named(charset);

        out.content = util::page::plain(
            util::encoding::to_utf8(bytes, !name.empty() ? name : util::utf8_valid(bytes) ? "UTF-8" : "windows-1252"),
            sub == "plain" ? "" : sub.compare(0, 2, "x-") == 0 ? sub.substr(2) : sub);
        out.content.where = where;

        return out;
    }

    html::options h;
    h.scripting = o.medium.scripting;

    const html::document d = html::parse(util::encoding::to_utf8(bytes, util::encoding::of_page(bytes, charset)), h);

    // Where its stylesheets are is up to its <base>, as its links are.
    std::string base = where;
    std::size_t scripts = 0;

    for(const html::node* n = &d.root(); n; n = n->after(&d.root())) {
        if(n->is("base") && n->get("href") && base == where) base = util::URL::resolve(where, *n->get("href"));
        if(n->is("script")) scripts++;
    }

    css::styles styles(o.medium);

    s.led_on();
    sheets(s, o, styles).all(d, base);

    util::page::options p;
    p.base = where;
    p.main = o.main;

    out.content = util::page::read(d, styles.of(d), p);

    // Not told by what is not there alone: a page may be short.
    out.scripts = scripts > 0 && words(out.content, 300).size() < 200;

    return out;
}

/** Where a page sends whoever reads it, if it does so at once. */
std::string refresh(const std::string& bytes, const std::string& where) {
    if(bytes.size() > 65536) return "";

    const html::document d = html::parse(bytes);

    for(const html::node* n = &d.root(); n; n = n->after(&d.root())) {
        if(!n->is("meta") || !n->get("http-equiv") || !n->get("content") ||
           lower(*n->get("http-equiv")) != "refresh")
            continue;

        // "0; url=there", and nobody closes the quotes.
        const std::string c = *n->get("content");
        const std::size_t at = lower(c).find("url=");

        if(at == std::string::npos || std::atoi(c.c_str()) > 5) return "";

        std::string to = util::trim(c.substr(at + 4));

        if(!to.empty() && (to[0] == '\'' || to[0] == '"')) to = to.substr(1, to.find(to[0], 1) - 1);

        return to.empty() ? "" : util::URL::resolve(where, to);
    }

    return "";
}

}

static page fetched(const std::string& url, const std::string* body, const options& o) {
    session s(o);

    std::string at = url;

    for(unsigned int hop = 0; ; hop++) {
        session::answer a;

        try {
            a = s.get(at, "text/html,application/xhtml+xml,text/*;q=0.8,*/*;q=0.5", o.most, true, hop ? nullptr : body);
        }
        catch(error&) {
            throw;
        }
        catch(std::exception& e) {
            throw error(e.what());
        }

        const std::string type = a.response.fields().get("Content-Type");

        // In a page that is only there to say so.
        if(hop < o.redirects && a.response.ok() && lower(type).find("html") != std::string::npos) {
            const std::string to = refresh(a.response.body(), a.url);

            if(!to.empty() && without_fragment(to) != without_fragment(a.url)) {
                at = to;
                s.led_on();
                continue;
            }
        }

        // The stylesheets have as long again as one answer may take, and no
        // more between them.
        s.give(o.timeout);

        page p = made_of(s, a.response.body(), type, a.url, o);

        p.status = a.response.status();
        p.refused = refusal(p.status, a.response.fields(), p.content.title, words(p.content, 4000));

        return p;
    }
}

page read(const std::string& url, const options& o) { return fetched(url, nullptr, o); }

page send(const std::string& url, const std::string& body, const options& o) { return fetched(url, &body, o); }

page read(const std::string& bytes, const std::string& type, const std::string& where, const options& o) {
    session s(o);

    s.give(o.timeout);

    return made_of(s, bytes, type, where, o);
}

}
}
}
