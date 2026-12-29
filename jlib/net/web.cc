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
#include <jlib/util/image.hh>
#include <jlib/util/utf8.hh>
#include <jlib/util/util.hh>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdlib>
#include <initializer_list>
#include <map>
#include <memory>
#include <set>
#include <system_error>
#include <thread>

namespace jlib {
namespace net {
namespace web {

namespace {

namespace css = util::css;
namespace html = util::html;

/** How many stylesheets a page may have, and how deep one may import another. */
const std::size_t MOST_SHEETS = 40;
const int DEEPEST_IMPORT = 4;

/** How many to fetch at once, which is what browsers do to a site. */
const std::size_t AT_ONCE = 6;

std::string lower(std::string s) {
    for(char& c : s) if(c >= 'A' && c <= 'Z') c = char(c + 0x20);

    return s;
}

bool one_of(const std::string& s, std::initializer_list<const char*> all) {
    return std::any_of(all.begin(), all.end(), [&s](const char* x) { return s == x; });
}

std::string without_fragment(const std::string& url) { return url.substr(0, url.find('#')); }

/** Whose a URL is, or empty if it is nobody's: a file, say. */
std::string site_of(const std::string& url) {
    try {
        util::URL u;
        u.parse(without_fragment(url));

        return cookies::site(lower(u.get_host()));
    }
    catch(std::exception&) {
        return "";
    }
}

/** Ends what a cutoff is for when its time has come, if it is still there. */
class deadline {
public:
    deadline(double seconds, std::shared_ptr<sys::cutoff> cut) : m_cut(std::move(cut)) {
        if(seconds <= 0) return;

        m_thread = std::thread([this, seconds] {
            std::unique_lock<std::mutex> hold(m_lock);

            if(m_ended.wait_for(hold, std::chrono::duration<double>(seconds), [this] { return m_done; })) return;

            m_passed = true;
            m_cut->cut();
        });
    }

    ~deadline() {
        {
            std::lock_guard<std::mutex> hold(m_lock);
            m_done = true;
        }

        m_ended.notify_all();
        if(m_thread.joinable()) m_thread.join();
    }

    deadline(const deadline&) = delete;
    deadline& operator=(const deadline&) = delete;

    bool passed() const {
        std::lock_guard<std::mutex> hold(m_lock);
        return m_passed;
    }

private:
    std::shared_ptr<sys::cutoff> m_cut;
    mutable std::mutex m_lock;
    std::condition_variable m_ended;
    bool m_done = false, m_passed = false;
    std::thread m_thread;
};

/** Whether something is sent as a picture of a kind that util::image reads. */
bool as_picture(const std::string& sent_as) {
    return util::content_type::valid(sent_as) &&
        one_of(util::content_type::parse(sent_as).essence(), { "image/png", "image/jpeg", "image/jpg", "image/webp" });
}

/** Requests, and what they have in common. */
class session {
public:
    session(const options& o, std::shared_ptr<sys::cutoff> cut)
        : m_o(o), m_cut(std::move(cut)), m_until(clock::now() + seconds(o.timeout)) {}

    /**
     * Another for the same page, with connections of its own, since each is one
     * thread's. What it asks for is that page's idea.
     */
    session(const session& of, bool outside) : m_o(of.m_o), m_cut(of.m_cut), m_theirs(true), m_outside(outside), m_site(of.m_site), m_until(of.m_until) {}

    session(const session&) = delete;
    session& operator=(const session&) = delete;

    struct answer {
        std::string url;
        http::Response response;
    };

    /** Whether anything so far was from outside: see options::outside. */
    bool outside() const { return m_outside; }
    void outside(bool b) { m_outside = b; }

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

    /** Whether it was ended, and what has come may not be all there was. */
    bool cut() const { return m_cut->is_cut(); }

    /** Have nothing but pages from anywhere but here: options::own_styles. */
    void only(const std::string& site) { m_site = site; }

    /** Let go of every connection there is. */
    void hang_up() { m_open.clear(); }

    /** What comes after was asked for by what has come so far. */
    void led_on() { m_theirs = true; }

    /** Enough of stylesheets: a page can be read without. */
    bool late() const { return cut() || (m_o.timeout > 0 && clock::now() > m_until); }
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

        // Where a redirect leads as well, or it would be a way round.
        if(!page && m_o.own_styles && site_of(at) != m_site) throw error("not at the page's own site: " + at);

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

        m_page = page;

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
        o.gzip = m_o.gzip;
        o.user_agent = m_o.user_agent;
        o.url_proxy = false;
        o.cut = m_cut;

        // What is a picture and not a page is fetched when it is asked for.
        if(m_o.pictures) o.reads = [this](const http::Response& r) {
            return !m_page || !r.ok() || !as_picture(r.fields().get("Content-Type"));
        };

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
    const std::shared_ptr<sys::cutoff> m_cut;

    std::map<std::string, std::unique_ptr<http::connection> > m_open;

    /** Whether what is being fetched is a page. */
    bool m_page = false;

    /** Whether a URL is now a page's idea, and whether a page was from outside. */
    bool m_theirs = false;
    bool m_outside = false;

    std::string m_site;

    /** The origins that turned out to be on this machine or this network. */
    std::set<std::string> m_inside;

    clock::time_point m_until;
};

/**
 * A page's stylesheets, and what they import.
 *
 * Fetched several at a time and in no order: first all that the page has, then
 * all that those import, and so on. And then read in the order that counts.
 */
class sheets {
public:
    sheets(session& s, const options& o, css::styles& into) : m_s(s), m_o(o), m_into(into), m_left(o.most) {}

    /** @param where the page's own URL, and `base` what its links are from */
    void all(const html::document& page, const std::string& where, const std::string& base) {
        m_site = site_of(where);
        m_s.only(m_site);

        std::vector<source> top;

        for(css::source& from : css::sources(page)) {
            source one;

            one.is = std::move(from);
            if(one.is.href.empty()) one.imports = css::imports(one.is.text, m_o.medium);

            top.push_back(std::move(one));
        }

        if(m_o.styles) {
            std::vector<job> now;

            for(const source& s : top) {
                if(!css::applies(s.is.media, m_o.medium)) continue;

                want(s.is, base, m_s.outside(), now);
                for(const css::source& in : s.imports) want(in, base, m_s.outside(), now);
            }

            for(int depth = 0; !now.empty(); depth++) {
                fetch(now);

                std::vector<job> next;

                if(depth < DEEPEST_IMPORT)
                    for(const job& j : now)
                        if(j.got) for(const css::source& in : j.got->imports) want(in, j.got->where, j.got->outside, next);

                for(job& j : now) m_got[j.url] = std::move(j.got);

                now.swap(next);
            }
        }

        for(const source& s : top) {
            if(!css::applies(s.is.media, m_o.medium)) continue;

            if(!s.is.href.empty()) add(s.is, base, 0);
            else {
                for(const css::source& in : s.imports) add(in, base, 1);
                m_into.add(s.is.text);
            }
        }
    }

private:
    struct source {
        css::source is;
        std::vector<css::source> imports;       ///< of one that is in the page
    };

    struct job {
        std::string url;
        bool outside;                           ///< whether what asks for it is
        std::shared_ptr<const sheet> got;
    };

    void want(const css::source& from, const std::string& base, bool outside, std::vector<job>& into) {
        if(from.href.empty() || !css::applies(from.media, m_o.medium) || m_got.size() == MOST_SHEETS) return;

        const std::string url = util::URL::resolve(base, from.href);

        if(!own(url)) return;

        if(m_got.emplace(url, nullptr).second) into.push_back({ url, outside, nullptr });
    }

    bool own(const std::string& url) const { return !m_o.own_styles || (!m_site.empty() && site_of(url) == m_site); }

    /** In the order that they count, each where it is first asked for. */
    void add(const css::source& from, const std::string& base, int depth) {
        if(!css::applies(from.media, m_o.medium)) return;

        const auto i = m_got.find(util::URL::resolve(base, from.href));

        if(i == m_got.end() || !i->second || !m_used.insert(i->first).second) return;

        const std::shared_ptr<const sheet> s = i->second;

        if(s->text.size() > m_left) return;

        m_left -= s->text.size();

        if(depth < DEEPEST_IMPORT) for(const css::source& in : s->imports) add(in, s->where, depth + 1);

        m_into.add(s->text);
    }

    /**
     * All of them, with as many connections as there may be from the start. For
     * a few small ones that is some tenths of a second lost, in making the
     * connections, and for twenty it is seconds saved.
     */
    void fetch(std::vector<job>& all) {
        std::atomic<std::size_t> next{0};

        const auto work = [&](session& s) {
            for(std::size_t i; (i = next++) < all.size(); ) all[i].got = one(s, all[i]);
        };

        std::vector<std::thread> others;

        std::mutex lock;
        std::condition_variable ended;
        std::size_t running = 0;

        // Not for what is on the shelf, which this thread is done with sooner.
        const std::size_t asked = std::size_t(std::count_if(all.begin(), all.end(), [this](const job& j) { return !kept(j); }));

        for(std::size_t n = 1; n < std::min(asked, AT_ONCE); n++) {
            try {
                {
                    std::lock_guard<std::mutex> hold(lock);
                    running++;
                }

                others.emplace_back([&] {
                    {
                        session s(m_s, false);
                        work(s);
                    }

                    std::lock_guard<std::mutex> hold(lock);
                    running--;
                    ended.notify_all();
                });
            }
            catch(std::system_error&) {
                // As many as there may be, then.
                std::lock_guard<std::mutex> hold(lock);
                running--;
                break;
            }
        }

        // This thread is one of them, with the connection that the page came by.
        const bool outside = m_s.outside();

        work(m_s);
        m_s.outside(outside);

        // A small server may see to one connection at a time, and be waiting for
        // this one to say something while the others wait for it.
        {
            std::unique_lock<std::mutex> hold(lock);
            if(!ended.wait_for(hold, std::chrono::milliseconds(500), [&] { return running == 0; })) m_s.hang_up();
        }

        for(std::thread& t : others) t.join();
    }

    std::shared_ptr<const sheet> kept(const job& j) const {
        if(!m_o.sheets || m_o.afresh) return nullptr;

        const std::shared_ptr<const sheet> s = m_o.sheets->find(j.url);

        // What was had by somebody here may not be told to somebody there.
        return s && (s->outside || !j.outside) && own(s->where) ? s : nullptr;
    }

    /**
     * One stylesheet, or null. Without it the page has more in it than it means
     * to, and that is better than not having the page.
     */
    std::shared_ptr<const sheet> one(session& s, const job& j) const {
        if(const std::shared_ptr<const sheet> k = kept(j)) return k;

        if(s.late()) return nullptr;

        try {
            s.outside(j.outside);

            const session::answer a = s.get(j.url, "text/css,*/*;q=0.1", m_o.most, false);

            // Half of one could hide what the rest of it shows.
            if(!a.response.ok() || s.cut()) return nullptr;

            std::string charset;

            const std::string type = a.response.fields().get("Content-Type");

            if(util::content_type::valid(type)) {
                const util::content_type t = util::content_type::parse(type);

                // A page about there being no such stylesheet, sent as if there
                // were one.
                if(!t.is("text", "css")) return nullptr;

                charset = util::encoding::named(t.get("charset"));
            }

            const auto made = std::make_shared<sheet>();

            made->text = util::encoding::to_utf8(a.response.body(), charset.empty() ? "UTF-8" : charset);
            made->where = a.url;
            made->imports = css::imports(made->text, m_o.medium);
            made->outside = s.outside();

            if(m_o.sheets) m_o.sheets->put(j.url, made);

            return made;
        }
        catch(std::exception&) {
            return nullptr;
        }
    }

    session& m_s;
    const options& m_o;
    css::styles& m_into;

    std::string m_site;
    std::size_t m_left;
    std::map<std::string, std::shared_ptr<const sheet> > m_got;     ///< null for one that there was not
    std::set<std::string> m_used;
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

/** A page with nothing in it but a picture, which is what is there. */
page made_of_picture(const std::string& where, const std::string& type, unsigned long long size) {
    page out;

    out.url = where;
    out.type = type;
    out.content.where = where;

    std::string name = without_fragment(where);
    name = name.substr(0, name.find('?'));
    name = util::uri::decode(name.substr(name.rfind('/') + 1));

    // It is somebody's, and for a terminal.
    name = util::page::text(util::page::lines(util::page::plain(util::utf8_valid(name) ? name : "", ""), 200));
    for(char& c : name) if(c == '\n') c = ' ';
    name = util::trim(name);

    if(name.empty()) name = "picture";

    out.content.title = name;
    out.content.pictures.push_back({ without_fragment(where), name });

    util::page::block b;
    util::page::piece p;

    p.text = name;
    p.picture = 0;
    b.text.push_back(p);
    out.content.blocks.push_back(b);

    p.text = type;
    if(size) p.text += ", " + (size < 1000000 ? std::to_string((size + 999) / 1000) + " kB" : std::to_string((size + 500000) / 1000000) + " MB");
    p.picture = -1;
    b.text.assign(1, p);
    out.content.blocks.push_back(b);

    return out;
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

        std::string text = util::encoding::to_utf8(bytes, !name.empty() ? name : util::utf8_valid(bytes) ? "UTF-8" : "windows-1252");

        out.content = util::page::plain(text,
            sub == "plain" ? "" : sub.compare(0, 2, "x-") == 0 ? sub.substr(2) : sub);
        out.content.where = where;
        if(o.source) out.source = std::move(text);

        return out;
    }

    html::options h;
    h.scripting = o.medium.scripting;

    std::string text = util::encoding::to_utf8(bytes, util::encoding::of_page(bytes, charset));
    const html::document d = html::parse(text, h);

    if(o.source) out.source = std::move(text);

    // Where its stylesheets are is up to its <base>, as its links are.
    std::string base = where;
    std::size_t scripts = 0;

    for(const html::node* n = &d.root(); n; n = n->after(&d.root())) {
        if(n->is("base") && n->get("href") && base == where) base = util::URL::resolve(where, *n->get("href"));
        if(n->is("script")) scripts++;
    }

    css::styles styles(o.medium);

    s.led_on();
    sheets(s, o, styles).all(d, where, base);

    util::page::options p;
    p.base = where;
    p.main = o.main;
    p.pictures = o.pictures;

    out.content = util::page::read(d, styles.of(d), p);

    // Not told by what is not there alone: a page may be short.
    out.scripts = scripts > 0 && words(out.content, 300).size() < 200;

    return out;
}

/**
 * Put what a page says of itself into it, if there is next to nothing else in
 * it. Not if that is one of the few things there are, or if it is not the page.
 */
void describe(page& p) {
    const std::string& said = p.content.description;

    if(!p.scripts || !p.refused.empty() || said.empty() || words(p.content, 4000).find(said) != std::string::npos) return;

    util::page::block b;
    util::page::piece all;

    all.text = "This page says of itself: " + said;
    b.apart = true;
    b.text.push_back(all);
    p.content.blocks.push_back(b);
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
    const std::shared_ptr<sys::cutoff> cut = o.cut ? o.cut : std::make_shared<sys::cutoff>();

    const deadline limit(o.overall, cut);
    session s(o, cut);

    const auto ended = [&] {
        return limit.passed() ? error(url + " took more than " + std::to_string(long(o.overall + 0.5)) + " seconds")
            : error(url + " was stopped");
    };

    std::string at = url;

    for(unsigned int hop = 0; ; hop++) {
        session::answer a;

        try {
            a = s.get(at, "text/html,application/xhtml+xml,text/*;q=0.8,*/*;q=0.5", o.most, true, hop ? nullptr : body);
        }
        catch(error&) {
            if(cut->is_cut()) throw ended();
            throw;
        }
        catch(std::exception& e) {
            if(cut->is_cut()) throw ended();
            throw error(e.what());
        }

        // What had no length is as long as the connection was, and that was ended.
        if(cut->is_cut()) throw ended();

        const std::string type = a.response.fields().get("Content-Type");

        if(o.pictures && a.response.ok() && as_picture(type)) {
            page p = made_of_picture(a.url, util::content_type::parse(type).essence(),
                                     std::strtoull(a.response.fields().get("Content-Length").c_str(), nullptr, 10));

            p.status = a.response.status();
            p.outside = s.outside();

            return p;
        }

        // In a page that is only there to say so.
        if(hop < o.redirects && a.response.ok() && lower(type).find("html") != std::string::npos) {
            const std::string to = refresh(a.response.body(), a.url);

            if(!to.empty() && without_fragment(to) != without_fragment(a.url)) {
                at = to;
                s.led_on();
                continue;
            }
        }

        const bool outside = s.outside();

        // The stylesheets have as long again as one answer may take, and no
        // more between them.
        s.give(o.timeout);

        page p = made_of(s, a.response.body(), type, a.url, o);

        p.status = a.response.status();
        p.outside = outside;
        p.refused = refusal(p.status, a.response.fields(), p.content.title, words(p.content, 4000));

        describe(p);

        return p;
    }
}

std::shared_ptr<const sheet> shelf::find(const std::string& url, clock::time_point now) {
    std::lock_guard<std::mutex> hold(m_lock);

    const auto i = m_all.find(url);

    if(i == m_all.end()) return nullptr;

    if(now - i->second.since >= std::chrono::minutes(10)) {
        m_bytes -= i->second.what->text.size();
        m_all.erase(i);

        return nullptr;
    }

    i->second.used = ++m_count;

    return i->second.what;
}

void shelf::put(const std::string& url, std::shared_ptr<const sheet> s, clock::time_point now) {
    std::lock_guard<std::mutex> hold(m_lock);

    if(s->text.size() > m_most) return;

    one& o = m_all[url];

    if(o.what) m_bytes -= o.what->text.size();

    m_bytes += s->text.size();
    o = { std::move(s), now, ++m_count };

    while(m_bytes > m_most) {
        const auto old = std::min_element(m_all.begin(), m_all.end(), [](const auto& a, const auto& b) {
            return a.second.used < b.second.used;
        });

        m_bytes -= old->second.what->text.size();
        m_all.erase(old);
    }
}

std::size_t shelf::size() const {
    std::lock_guard<std::mutex> hold(m_lock);

    return m_all.size();
}

page read(const std::string& url, const options& o) { return fetched(url, nullptr, o); }

page send(const std::string& url, const std::string& body, const options& o) { return fetched(url, &body, o); }

file picture(const std::string& url, const page& from, const options& o) {
    const std::shared_ptr<sys::cutoff> cut = o.cut ? o.cut : std::make_shared<sys::cutoff>();

    const deadline limit(o.overall, cut);

    // Not of the page's own site alone, whatever the stylesheets are to be:
    // somebody has asked for this one, and was told whose it is.
    options mine = o;
    mine.own_styles = false;
    mine.gzip = false;

    session s(mine, cut);

    s.led_on();
    s.outside(from.outside);

    try {
        session::answer a = s.get(url, "image/png,image/jpeg;q=0.9,image/webp;q=0.8", o.most_picture, false);

        if(cut->is_cut()) throw error(limit.passed() ? url + " took too long" : url + " was stopped");
        if(!a.response.ok()) throw error(url + " answered " + std::to_string(a.response.status()));

        file f;

        f.url = a.url;
        f.bytes = a.response.body();

        const std::string type = a.response.fields().get("Content-Type");
        if(util::content_type::valid(type)) f.type = util::content_type::parse(type).essence();

        return f;
    }
    catch(error&) {
        throw;
    }
    catch(std::exception& e) {
        throw error(cut->is_cut() ? url + (limit.passed() ? " took too long" : " was stopped") : std::string(e.what()));
    }
}

page read(const std::string& bytes, const std::string& type, const std::string& where, const options& o) {
    if(o.pictures && type.empty()) {
        const std::string kind = util::image::kind(bytes);

        if(one_of(kind, { "png", "jpeg", "webp" })) return made_of_picture(where, "image/" + kind, bytes.size());
    }

    const std::shared_ptr<sys::cutoff> cut = o.cut ? o.cut : std::make_shared<sys::cutoff>();

    const deadline limit(o.overall, cut);
    session s(o, cut);

    s.give(o.timeout);

    page p = made_of(s, bytes, type, where, o);

    describe(p);

    return p;
}

}
}
}
