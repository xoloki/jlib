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

#include <jlib/net/http_server.hh>
#include <jlib/net/packed_cache.hh>

#include <jlib/util/abnf.hh>
#include <jlib/util/deflate.hh>
#include <jlib/util/MimeType.hh>

#include <algorithm>
#include <cerrno>
#include <vector>

#include <limits.h>
#include <sys/stat.h>
#include <fcntl.h>
#include <unistd.h>
#include <stdlib.h>

#include <cstring>
#include <cstdlib>

#include <jlib/sys/await.hh>

#include <exception>

#include <jlib/util/URL.hh>
#include <jlib/util/util.hh>

#include <ctime>
#include <sstream>

namespace jlib {
namespace net {
namespace http {

/** "jlib/" and the release.  See net::http::default_user_agent. */
std::string default_server_name() { return "jlib/" JLIB_RELEASE_STRING; }

namespace {

    /**
     * One chunk, as RFC 9112 7.1 spells it: the size in hex, CRLF, the octets,
     * CRLF.
     *
     * Lower-case hex and no chunk extensions -- both are what the grammar in
     * rfc9112.hh accepts, and this server's own reader parses what this writes
     * with `chunk-size` out of that same grammar.  Writing something its
     * reader would refuse is the failure mode worth ruling out by
     * construction.
     */
    std::string chunk(const std::string& piece) {
        std::ostringstream o;

        o << std::hex << piece.size() << "\r\n" << piece << "\r\n";

        return o.str();
    }

    /** The terminating zero-length chunk, and an empty trailer section. */
    std::string last_chunk() { return "0\r\n\r\n"; }

}

namespace {

    /** RFC 9110 5.6.7's IMF-fixdate, which is fixed-format and never localised. */
    int month_of(const std::string& name) {
        static const char* const MON[] = { "Jan", "Feb", "Mar", "Apr", "May",
                                           "Jun", "Jul", "Aug", "Sep", "Oct",
                                           "Nov", "Dec" };

        for(int i = 0; i < 12; i++) {
            if(name == MON[i]) return i;
        }

        return -1;
    }

    /** Digits the grammar has already vouched for. */
    long number(const std::string& s) {
        return std::strtol(s.c_str(), 0, 10);
    }

    /**
     * Parse an HTTP-date, against RFC 9110 5.6.7's grammar.
     *
     * **All three forms**, because the grammar is pasted in rfc9110.hh and
     * says so: IMF-fixdate, and the two obsolete ones a recipient MUST still
     * accept -- RFC 850's `Sunday, 06-Nov-94` and asctime's `Sun Nov  6`.
     *
     * The first version of this counted characters -- `s[3] != ','`,
     * `s.compare(25, 4, " GMT")` -- and accepted only the modern form, with a
     * note explaining why the other two were a safe thing to get wrong.  That
     * note was unnecessary: the grammar was already in the tree, already
     * compiled into util::http::grammar(), and reading it is both more correct
     * and less code than the offsets were.
     *
     * The three alternatives are tried separately rather than through the
     * `HTTP-date` rule above them, because their captures do not line up: a
     * two-digit year has no rule of its own in `date2`, and asctime keeps its
     * day inside `date3`.  Each branch below takes what its own shape names.
     */
    bool parse_http_date(const std::string& s, std::time_t& out) {
        const util::abnf::grammar& g = util::http::grammar();

        std::tm tm;

        std::memset(&tm, 0, sizeof tm);

        long year = -1;
        long day = -1;

        const util::abnf::parse_result imf = g.at("IMF-fixdate").try_parse(s);

        if(imf) {
            const util::abnf::match m = imf.root();

            day = number(m["day"].str());
            year = number(m["year"].str());
            tm.tm_mon = month_of(m["month"].str());
            tm.tm_hour = int(number(m["hour"].str()));
            tm.tm_min = int(number(m["minute"].str()));
            tm.tm_sec = int(number(m["second"].str()));
        }
        else {
            const util::abnf::parse_result old = g.at("rfc850-date").try_parse(s);

            if(old) {
                const util::abnf::match m = old.root();
                const std::string d2 = m["date2"].str();

                // `date2 = day "-" month "-" 2DIGIT`, and that last 2DIGIT is
                // the one piece of any of these with no rule to name it.  Taken
                // from the end of a string the grammar has already shaped,
                // which is a different thing from indexing into input nobody
                // has checked.
                if(d2.size() < 2) return false;

                day = number(m["day"].str());
                tm.tm_mon = month_of(m["month"].str());
                tm.tm_hour = int(number(m["hour"].str()));
                tm.tm_min = int(number(m["minute"].str()));
                tm.tm_sec = int(number(m["second"].str()));

                const long two = number(d2.substr(d2.size() - 2));

                // RFC 6265 5.1.1's rule, which is the only one anybody wrote
                // down: a two-digit year is 20xx below 70 and 19xx otherwise.
                year = two < 70 ? 2000 + two : 1900 + two;
            }
            else {
                const util::abnf::parse_result asc = g.at("asctime-date").try_parse(s);

                if(!asc) return false;

                const util::abnf::match m = asc.root();
                const std::string d3 = m["date3"].str();

                // `date3 = month SP ( 2DIGIT / ( SP DIGIT ) )` -- the day is
                // whatever follows the month and a space, with the single-digit
                // form padded rather than shortened.
                const std::size_t sp = d3.find(' ');

                if(sp == std::string::npos) return false;

                day = number(d3.substr(sp + 1));
                year = number(m["year"].str());
                tm.tm_mon = month_of(m["month"].str());
                tm.tm_hour = int(number(m["hour"].str()));
                tm.tm_min = int(number(m["minute"].str()));
                tm.tm_sec = int(number(m["second"].str()));
            }
        }

        if(tm.tm_mon < 0 || day < 1 || day > 31 || year < 1900) return false;

        tm.tm_mday = int(day);
        tm.tm_year = int(year) - 1900;

        const std::time_t when = ::timegm(&tm);

        if(when == std::time_t(-1)) return false;

        out = when;

        return true;
    }

    /** Split a field value on commas, trimming each part. */
    std::vector<std::string> comma_list(const std::string& v) {
        std::vector<std::string> out;
        std::string cur;

        for(std::size_t i = 0; i <= v.size(); i++) {
            if(i == v.size() || v[i] == ',') {
                std::size_t a = 0, b = cur.size();

                while(a < b && (cur[a] == ' ' || cur[a] == '\t')) a++;
                while(b > a && (cur[b - 1] == ' ' || cur[b - 1] == '\t')) b--;

                if(b > a) out.push_back(cur.substr(a, b - a));

                cur.clear();
            }
            else {
                cur += v[i];
            }
        }

        return out;
    }

    /**
     * RFC 9110 8.8.3.2, the weak comparison, which is the one If-None-Match
     * uses: `W/"x"` and `"x"` are the same entity-tag for this purpose.
     *
     * Only If-Match and If-Range want the strong one, and neither is here.
     */
    bool same_etag_weakly(const std::string& a, const std::string& b) {
        const std::string x = a.compare(0, 2, "W/") == 0 ? a.substr(2) : a;
        const std::string y = b.compare(0, 2, "W/") == 0 ? b.substr(2) : b;

        return x == y;
    }

    /**
     * Should this response become a 304?  RFC 9110 13.1.
     *
     * If-None-Match wins outright where both are present -- 13.1.3 says a
     * recipient MUST ignore If-Modified-Since when If-None-Match is there,
     * because an entity-tag says more than a second-resolution timestamp can.
     */
    bool not_modified(const util::http::Request& q,
                      const server::response& r)
    {
        if(q.fields().has("If-None-Match")) {
            const std::string want = q.fields().get("If-None-Match");

            // "*" means "if any representation exists", and one does: this is
            // being asked about a response the handler has already produced.
            if(util::http::fold(want) == "*") return true;

            if(!r.fields().has("ETag")) return false;

            const std::string have = r.fields().get("ETag");

            for(const std::string& one : comma_list(want)) {
                if(same_etag_weakly(one, have)) return true;
            }

            return false;
        }

        if(q.fields().has("If-Modified-Since") && r.fields().has("Last-Modified")) {
            std::time_t since = 0;
            std::time_t last = 0;

            if(!parse_http_date(q.fields().get("If-Modified-Since"), since))
                return false;

            if(!parse_http_date(r.fields().get("Last-Modified"), last))
                return false;

            // Not *newer* than: equal counts as unmodified, which is what
            // makes a second request with the value just handed out a 304.
            return last <= since;
        }

        return false;
    }

    /**
     * Turn a response into a 304, keeping only what one may carry.
     *
     * RFC 9110 15.4.5: a 304 has no content, and sends the metadata that would
     * have gone with a 200 -- the validators above all, because a client that
     * got a 304 and lost its ETag would have to ask again without one.
     */
    void make_not_modified(server::response& r) {
        r.status(304).body(std::string());
    }

    std::string http_date(std::time_t when) {
        static const char* const DAY[] = { "Sun", "Mon", "Tue", "Wed", "Thu",
                                           "Fri", "Sat" };
        static const char* const MONTH[] = { "Jan", "Feb", "Mar", "Apr", "May",
                                             "Jun", "Jul", "Aug", "Sep", "Oct",
                                             "Nov", "Dec" };

        const std::time_t now = when;

        std::tm tm;

        // Spelled out rather than strftime, because strftime's %a and %b are
        // whatever the locale says and RFC 9110 requires these exact names.
        if(::gmtime_r(&now, &tm) == 0) return std::string();

        char buf[64];

        std::snprintf(buf, sizeof buf, "%s, %02d %s %04d %02d:%02d:%02d GMT",
                      DAY[tm.tm_wday % 7], tm.tm_mday, MONTH[tm.tm_mon % 12],
                      tm.tm_year + 1900, tm.tm_hour, tm.tm_min, tm.tm_sec);

        return buf;
    }

    /**
     * The media type for a name, by extension.
     *
     * **Not util::MimeType**, which exists and is the obvious thing to reach
     * for -- it runs file(1) as a subprocess.  That is right for classifying
     * an attachment somebody mailed you and wrong for answering a request:
     * a fork and an exec per file, on a path where the answer is already
     * determined by three characters at the end of the name.
     *
     * Content sniffing is also less accurate here rather than more.  An empty
     * .js is "inode/x-empty" to file(1) and application/javascript to a
     * browser, and the browser is the one being answered.
     *
     * Unknown means application/octet-stream, which is the one answer that
     * cannot be wrong in a dangerous direction: a browser will not execute it.
     */
    std::string type_by_extension(const std::string& name) {
        static const struct { const char* ext; const char* type; } TABLE[] = {
            { ".html", "text/html; charset=utf-8" },
            { ".htm",  "text/html; charset=utf-8" },
            { ".css",  "text/css; charset=utf-8" },
            { ".js",   "application/javascript; charset=utf-8" },
            { ".mjs",  "application/javascript; charset=utf-8" },
            { ".json", "application/json" },
            { ".txt",  "text/plain; charset=utf-8" },
            { ".md",   "text/markdown; charset=utf-8" },
            { ".xml",  "application/xml" },
            { ".svg",  "image/svg+xml" },
            { ".png",  "image/png" },
            { ".jpg",  "image/jpeg" },
            { ".jpeg", "image/jpeg" },
            { ".gif",  "image/gif" },
            { ".webp", "image/webp" },
            { ".ico",  "image/vnd.microsoft.icon" },
            { ".woff", "font/woff" },
            { ".woff2","font/woff2" },
            { ".wasm", "application/wasm" },
            { ".pdf",  "application/pdf" },
            { ".wav",  "audio/wav" },
            { ".mp3",  "audio/mpeg" },
            { ".mp4",  "video/mp4" }
        };

        const std::size_t dot = name.find_last_of('.');

        if(dot != std::string::npos) {
            const std::string ext = util::http::fold(name.substr(dot));

            for(std::size_t i = 0; i < sizeof TABLE / sizeof TABLE[0]; i++) {
                if(ext == TABLE[i].ext) return TABLE[i].type;
            }
        }

        return "application/octet-stream";
    }

    /**
     * A validator from what stat() knows.
     *
     * **Weak, and that is not timidity.**  RFC 9110 8.8.1: a strong validator
     * changes whenever the bytes do.  Modification time at one-second
     * resolution and a size do not: a generated file rewritten twice in the
     * same second to the same length has the same pair and different content.
     * nginx and Apache send this as strong anyway; jlib says what it can
     * actually promise, which is equivalence rather than identity.
     *
     * Weak costs nothing here.  If-None-Match compares weakly (8.8.3.2), which
     * is what this is for.  It would matter for If-Range, which needs a strong
     * one -- and If-Range is not implemented, so when it is, this is where the
     * conversation about hashing starts.
     */
    std::string etag_for(const struct stat& st, bool gzipped = false) {
        std::ostringstream o;

        o << "W/\"" << std::hex << static_cast<long long>(st.st_mtime) << "-"
          << std::hex << static_cast<long long>(st.st_size)
          << (gzipped ? "-gz" : "") << "\"";

        return o.str();
    }

    /** Below this there is little to gain, above it packing takes too long. */
    const long long GZIP_LEAST = 256;
    const long long GZIP_MOST = 4 << 20;

    /** One for the process, so that what it holds is bounded for the process. */
    packed_cache& gzipped_files() {
        static packed_cache cache(16 << 20, 2);

        return cache;
    }

    packed_cache::key packed_key(const struct stat& st) {
#ifdef __APPLE__
        const struct timespec m = st.st_mtimespec, c = st.st_ctimespec;
#else
        const struct timespec m = st.st_mtim, c = st.st_ctim;
#endif

        return { static_cast<long long>(st.st_dev),
                 static_cast<long long>(st.st_ino),
                 static_cast<long long>(st.st_size),
                 static_cast<long long>(m.tv_sec), m.tv_nsec,
                 static_cast<long long>(c.tv_sec), c.tv_nsec };
    }

    bool compressible(const std::string& type) {
        return type.compare(0, 5, "text/") == 0 ||
            type.compare(0, 22, "application/javascript") == 0 ||
            type == "application/json" || type == "application/xml" ||
            type == "image/svg+xml";
    }

    /**
     * RFC 9110 12.5.3: gzip is taken if it is named, or if `*` is and it is
     * not, and in either case not with a weight of nothing.
     */
    bool accepts_gzip(const util::http::Request& q) {
        if(!q.fields().has("Accept-Encoding")) return false;

        bool any = false;

        for(const std::string& one : comma_list(q.fields().get("Accept-Encoding"))) {
            std::string said;

            for(const char c : util::http::fold(one)) {
                if(c != ' ' && c != '\t') said += c;
            }

            const std::size_t semi = said.find(';');
            const std::string name = said.substr(0, semi);
            bool wanted = true;

            if(semi != std::string::npos && said.compare(semi + 1, 2, "q=") == 0)
                wanted = said.find_first_not_of("0.", semi + 3) != std::string::npos;

            if(name == "gzip" || name == "x-gzip") return wanted;
            if(name == "*") any = wanted;
        }

        return any;
    }

    /** All of an open file, or false if it is no longer as long as it was. */
    bool slurp(int fd, long long size, std::string& out) {
        out.resize(static_cast<std::size_t>(size));

        long long at = 0;

        while(at < size) {
            const ssize_t got = ::pread(fd, &out[at], std::size_t(size - at), off_t(at));

            if(got <= 0) return false;

            at += got;
        }

        return true;
    }

    /** 404 for everything, deliberately; see server::files. */
    void nothing_there(server::response& r) {
        r.status(404).type("text/plain").body("not found\n");
    }

    /**
     * What a client asked for, once the arithmetic is done.
     *
     * `first` and `last` are inclusive, as they are on the wire: RFC 9110 14.1
     * counts `bytes=0-0` as one octet, not none.
     */
    struct byte_range {
        long long first = 0;
        long long last = 0;

        long long length() const { return last - first + 1; }
    };

    enum range_outcome {
        range_absent,        // no Range, or one deliberately ignored
        range_ok,            // 206, and `out` says which octets
        range_unsatisfiable  // 416
    };

    /**
     * Read a Range against RFC 9110 14.1's grammar and work out what it means.
     *
     * ## What is deliberately ignored, and why that is allowed
     *
     * 14.2: "A server MAY ignore the Range header field."  Three things are
     * ignored here, and each becomes a plain 200 rather than an error:
     *
     *   - a unit that is not `bytes`.  There are no others in practice and
     *     `other-range` exists in the grammar precisely because the RFC
     *     declines to define any.
     *   - **more than one range.**  Answering two means multipart/byteranges,
     *     a whole body format with its own boundaries, to save a round trip
     *     for a client that could have asked twice.  The cost is not in
     *     proportion to the benefit and the RFC's permission is explicit.
     *   - anything the grammar refuses.
     *
     * ## What is not ignored
     *
     * A single satisfiable range is answered, and a single *unsatisfiable* one
     * is refused with 416 rather than quietly answered with the whole file --
     * 14.4 requires that, and it is the difference between a client learning
     * its offset is past the end and a client silently re-reading everything.
     *
     * A zero-length file has no satisfiable range at all, which is why the
     * suffix case tests it separately.
     */
    range_outcome decide_range(const util::http::Request& q, long long size,
                               byte_range& out)
    {
        if(!q.fields().has("Range")) return range_absent;

        const util::abnf::grammar& g = util::http::grammar();
        const std::string value = q.fields().get("Range");

        const util::abnf::parse_result p =
            g.at("ranges-specifier").try_parse(value);

        if(!p) return range_absent;

        const util::abnf::match m = p.root();

        if(util::http::fold(m["range-unit"].str()) != "bytes")
            return range_absent;

        // One only.  A comma in the set means the client asked for several,
        // and the answer to that is the whole representation.
        if(m["range-set"].str().find(',') != std::string::npos)
            return range_absent;

        const std::string spec = m["range-spec"].str();

        if(spec.empty()) return range_absent;

        if(spec[0] == '-') {
            // suffix-range: the last N octets.  N of zero asks for nothing,
            // which is unsatisfiable rather than empty -- 14.1.2.
            const long long want = number(spec.substr(1));

            if(want <= 0 || size == 0) return range_unsatisfiable;

            out.first = want >= size ? 0 : size - want;
            out.last = size - 1;

            return range_ok;
        }

        const std::size_t dash = spec.find('-');

        if(dash == std::string::npos) return range_absent;

        out.first = number(spec.substr(0, dash));

        const std::string tail = spec.substr(dash + 1);

        // "first-" means to the end.  Clamped rather than refused when the
        // client asks past it, because 14.1.2 says a last-pos beyond the
        // representation is the representation's end.
        out.last = tail.empty() ? size - 1 : number(tail);

        if(out.last >= size) out.last = size - 1;

        // A first-pos past the end lands here rather than in a test of its
        // own: clamping has already pulled last-pos back to the last octet, so
        // it is now below first-pos.  An explicit `first >= size` check was
        // written and could not be broken -- this line had caught every case
        // it was meant to.
        if(out.last < out.first) return range_unsatisfiable;

        return range_ok;
    }

    /**
     * Does If-Range allow the range to be answered?  RFC 9110 13.1.5.
     *
     * **Strong comparison, which is the whole point of the field.**  A client
     * sends the validator it holds and asks for a piece only if the thing has
     * not changed underneath it; a weak tag says two representations are
     * equivalent for display, which is not good enough to staple half of one
     * onto half of another.
     *
     * A consequence worth stating plainly: `files()` sends `W/"mtime-size"`,
     * deliberately, because mtime at second resolution and a size cannot
     * promise the bytes are identical.  A weak tag can never satisfy strong
     * comparison, so **a conditional range against a served file always gets
     * the whole file back**.  That is correct and conservative -- the client
     * re-reads rather than splicing two different files together -- and it is
     * the cost of the honest validator.  Plain Range, which is what a media
     * player seeking actually sends, is unaffected.
     */
    bool range_still_current(const util::http::Request& q,
                             const server::response& r)
    {
        if(!q.fields().has("If-Range")) return true;

        const std::string want = q.fields().get("If-Range");

        // A date, not an entity-tag.  Compared exactly: 13.1.5 allows it only
        // when the origin can be sure the representation has not changed
        // within the second, and equality is the strongest thing available
        // here.
        if(!want.empty() && want[0] != '"' && want.compare(0, 2, "W/") != 0) {
            std::time_t asked = 0;
            std::time_t have = 0;

            if(!parse_http_date(want, asked)) return false;

            if(!r.fields().has("Last-Modified")) return false;

            if(!parse_http_date(r.fields().get("Last-Modified"), have))
                return false;

            return asked == have;
        }

        if(!r.fields().has("ETag")) return false;

        const std::string have = r.fields().get("ETag");

        // **Strong comparison, as one test rather than two.**  Written as a
        // check per side at first, and neither could be broken on its own:
        // a weak tag differs from a strong one by the `W/` it carries, so the
        // exact compare below already separates those.  What the compare
        // cannot catch is two *weak* tags that are equal -- which is precisely
        // the files() case, and precisely what 8.8.3.2 says must not authorise
        // a range.  One condition, one thing it is for.
        if(want.compare(0, 2, "W/") == 0 || have.compare(0, 2, "W/") == 0)
            return false;

        return want == have;
    }

    /**
     * Apply a Range to a response a handler has already produced.
     *
     * **Range is not only for files.**  A buffered handler has its whole body
     * in hand, so answering a range is slicing it -- and a client seeking in
     * something generated has the same right to ask as one seeking in a file.
     * `files()` does not come through here: it seeks instead of slicing, which
     * is the point of streaming it.
     *
     * Only for a 200 with a body, and only for a safe method, for the reason
     * 13.1 gives about conditional requests generally: a range of a 404 is not
     * a thing, and a range of a POST's answer is not a meaning the RFC
     * defines.
     */
    void apply_range(const util::http::Request& q, server::response& r) {
        if(r.status() != 200) return;

        const long long size = static_cast<long long>(r.body().size());

        if(size == 0) return;

        if(!range_still_current(q, r)) return;

        byte_range span;

        const range_outcome what = decide_range(q, size, span);

        if(what == range_absent) return;

        if(what == range_unsatisfiable) {
            std::ostringstream cr;

            cr << "bytes */" << size;

            r = server::response();

            r.status(416).type("text/plain")
             .field("Content-Range", cr.str())
             .field("Accept-Ranges", "bytes")
             .body("that range is not satisfiable\n");

            return;
        }

        std::ostringstream cr;

        cr << "bytes " << span.first << "-" << span.last << "/" << size;

        // The body is replaced, and the Content-Length with it -- which is
        // computed from the body at serialisation, so slicing is enough.
        r.status(206)
         .field("Content-Range", cr.str())
         .body(r.body().substr(std::size_t(span.first),
                               std::size_t(span.length())));
    }

    /** How much of a file is held at once.  See stream_file. */
    const std::size_t FILE_BLOCK = 64 * 1024;

    /**
     * A descriptor that closes itself.
     *
     * Local and minimal because jlib has no such type and this is the only
     * place that wants one.  Movable so `located` can hold it and be returned
     * into; not copyable, because two owners of one descriptor is the bug this
     * exists to prevent.
     */
    class open_file {
    public:
        open_file() : m_fd(-1) {}
        explicit open_file(int fd) : m_fd(fd) {}

        open_file(open_file&& o) : m_fd(o.m_fd) { o.m_fd = -1; }

        open_file& operator=(open_file&& o) {
            if(this != &o) { reset(); m_fd = o.m_fd; o.m_fd = -1; }

            return *this;
        }

        open_file(const open_file&) = delete;
        open_file& operator=(const open_file&) = delete;

        ~open_file() { reset(); }

        int fd() const { return m_fd; }
        bool ok() const { return m_fd >= 0; }

        void reset() { if(m_fd >= 0) ::close(m_fd); m_fd = -1; }

    private:
        int m_fd;
    };

    struct located {
        std::string real;
        struct stat st;

        // What the response is actually made of.  Everything else here was
        // decided *from* this descriptor, which is the point: a name can be
        // re-pointed between two syscalls and an open descriptor cannot.
        open_file file;
    };

    /**
     * Resolve a request into a file under the root, or refuse.
     *
     * Containment is decided by realpath, not by inspecting the path: a string
     * check catches ".." and misses a symlink, and resolving first catches
     * both because what comes back is where the kernel would actually go.
     */
    /**
     * The requested remainder as the filesystem would spell it: empty and "."
     * segments dropped, nothing else changed.
     *
     * `realpath` drops those too, so without this a legitimate
     * `/static/./page.html` or `/static//page.html` would not match its own
     * resolved name and would be refused as a case variant.
     */
    std::string tidy_path(const std::string& rest) {
        std::string out;

        std::string::size_type at = 0;

        while(at <= rest.size()) {
            const std::string::size_type slash = rest.find('/', at);
            const std::string piece =
                rest.substr(at, slash == std::string::npos ? std::string::npos
                                                           : slash - at);

            if(!piece.empty() && piece != ".") {
                if(!out.empty()) out += "/";

                out += piece;
            }

            if(slash == std::string::npos) break;

            at = slash + 1;
        }

        return out;
    }

    bool locate(const std::string& root, const std::string& rest, located& f) {
        const std::string candidate = root + "/" + rest;

        // **Open first, and bind every later answer to what was opened.**
        //
        // This used to be realpath, then stat, then open by name -- three
        // lookups of a name that can mean something different each time
        // (#234).  The realistic damage was not disclosure but a Content-Length
        // measured on one file and a body read from its replacement, which for
        // a counted body is a truncated or over-long response: a framing bug
        // rather than a leak.
        //
        // O_NONBLOCK because opening before checking the type reintroduces a
        // hazard the old order did not have: a FIFO inside the root would
        // otherwise block the open until somebody wrote to it, and the whole
        // point of this open is that it happens before we know what the file
        // is.  O_NOCTTY for the same reason one step further out.  Neither
        // affects a regular file, which is the only thing that survives the
        // check below.
        const int fd = ::open(candidate.c_str(),
                              O_RDONLY | O_NONBLOCK | O_NOCTTY | O_CLOEXEC);

        if(fd < 0) return false;

        f.file = open_file(fd);

        // Regular files only, from the descriptor rather than from the name.
        // This is also what refuses the prefix itself: an empty rest resolves
        // to the root, which is a directory, so there is no listing and no
        // index.html -- both being decisions a caller should make out loud
        // rather than ones this makes quietly.
        if(::fstat(fd, &f.st) != 0 || !S_ISREG(f.st.st_mode)) return false;

        char resolved[PATH_MAX];

        if(::realpath(candidate.c_str(), resolved) == 0) return false;

        f.real = resolved;

        // Under the root, or the root itself.  The trailing separator matters:
        // without it "/srv/wwwroot-evil" is inside "/srv/www".
        if(f.real != root &&
           f.real.compare(0, root.size() + 1, root + "/") != 0) {
            return false;
        }

        // **And that contained name is this descriptor.**  Without this, the
        // two checks above are still about a name: a symlink pointed outside
        // the root when we opened it and back inside before the realpath
        // passes both, and we would serve what we opened.  Comparing the
        // device and inode of the resolved name against the descriptor's makes
        // the containment decision and the bytes the same file.
        //
        // A hard link inside the root to a file outside it still passes, and
        // that is not a regression -- it passed before too, and no check made
        // from a path can say otherwise, because the inode genuinely is inside
        // the root by every name the filesystem has for it.
        struct stat named;

        if(::stat(f.real.c_str(), &named) != 0) return false;

        if(named.st_dev != f.st.st_dev || named.st_ino != f.st.st_ino)
            return false;

        // **And the name asked for must be the name on disk, in the case it
        // is on disk.**
        //
        // macOS and Windows have case-insensitive filesystems.  Every check
        // above this line -- and every check *before* this function, including
        // `protect()` -- compares path text case-sensitively, because that is
        // what an HTTP path is.  The filesystem does not agree, and where they
        // disagree the filesystem wins, because it is the one that opens the
        // file.
        //
        // That is an authentication bypass, and it was measured rather than
        // imagined: with `protect("/static/private/*")` over
        // `files("/static/*")`, a request for `/static/PRIVATE/key.txt` missed
        // the guard, matched the route, and returned 200 with the guarded
        // file in it.  `/static/private/key.txt` correctly returned 401.
        //
        // `realpath` resolves to the canonical on-disk spelling, so comparing
        // its tail against what was asked for catches exactly this.  The
        // comparison is deliberately narrow: only a difference that vanishes
        // under case folding is refused.  Anything else that differs is a
        // symlink -- which `files()` supports on purpose, and whose target
        // legitimately has another name.
        //
        // On a case-sensitive filesystem the two are always identical and this
        // costs a compare.
        const std::string want = tidy_path(rest);
        const std::string got = f.real.size() > root.size() + 1
                              ? f.real.substr(root.size() + 1)
                              : std::string();

        if(want != got && util::http::fold(want) == util::http::fold(got))
            return false;

        return true;
    }

    /**
     * Whether `rest` names a directory under `root`.
     *
     * Asked by opening rather than by looking at the name, so it agrees with
     * what locate() would have opened. O_NONBLOCK for the reason locate()
     * gives: a FIFO in the root would otherwise block this.
     */
    bool is_directory(const std::string& root, const std::string& rest) {
        const std::string candidate = root + "/" + rest;
        const int fd = ::open(candidate.c_str(),
                              O_RDONLY | O_NONBLOCK | O_NOCTTY | O_CLOEXEC);

        if(fd < 0) return false;

        struct stat st;
        const bool dir = ::fstat(fd, &st) == 0 && S_ISDIR(st.st_mode);

        ::close(fd);

        return dir;
    }

    /**
     * locate(), plus the directory rules Apache's mod_dir implements.
     *
     * Two of them, and the second is easy to leave out and wrong to:
     *
     * - A directory is served by the first name in `index` that exists under
     *   it. Resolved by calling locate() again with a longer `rest`, so the
     *   index file goes through the same open-then-fstat-then-realpath-then-
     *   inode containment as any other -- an index resolved by some other path
     *   would be a way around all of it.
     *
     * - A directory asked for **without a trailing slash** is a 301 to the
     *   same path with one. Not cosmetic: every relative link in the page that
     *   comes back is resolved against the request target, so `<img src="a.png">`
     *   inside `/sub` fetches `/a.png` rather than `/sub/a.png`. Serving the
     *   index directly at `/sub` returns a page whose links are all broken.
     *
     * @param moved  set to where a 301 should point, when one should
     * @return whether `f` holds a file to serve
     */
    bool locate_or_index(const std::string& root, const std::string& rest,
                         const std::vector<std::string>& index,
                         const std::string& target, located& f,
                         std::string& moved)
    {
        if(locate(root, rest, f)) return true;

        // Only a directory gets a second chance. Anything else -- missing,
        // a FIFO, outside the root -- was already decided by locate().
        if(index.empty() || !is_directory(root, rest)) return false;

        // **Decided from the target, not from `rest`.**  `rest` has already
        // been through tidy_path, which drops a trailing separator -- so
        // "sub/" and "sub" arrive here identical, and testing `rest` sent
        // "/sub/" to "/sub//", then to "/sub///", forever.  What the client
        // asked for is the only string that still knows.
        //
        // The query is dropped from the Location: it belongs to the request,
        // and the client puts it back on the redirected one.  Carrying it
        // would reflect attacker-chosen bytes into a header, which is the
        // shape #240 spent a round removing.
        //
        // And with one slash at its front, or "//evil.example" would be a
        // Location on another host.
        const std::string here = server::origin_form(target);
        const std::string::size_type q = here.find('?');
        const std::string asked = q == std::string::npos ? here
                                                         : here.substr(0, q);

        if(asked.empty() || asked[asked.size() - 1] != '/') {
            moved = asked + "/";

            return false;
        }

        // `rest` lost its separator to tidy_path, so put one back rather than
        // joining "sub" to "index.html".
        std::string base = rest;

        if(!base.empty() && base[base.size() - 1] != '/') base += "/";

        for(std::size_t i = 0; i < index.size(); i++) {
            if(locate(root, base + index[i], f)) return true;
        }

        // A directory with no index is a 404, not a listing. Saying "there is
        // nothing here" about a directory that exists is the deliberate
        // answer: the alternative publishes its contents.
        return false;
    }

    /**
     * Everything that can fail, and everything that shapes the head, before a
     * byte goes out.
     *
     * A streaming response gives up the promise the buffered one makes -- that
     * a handler which fails is still answered -- because the status has
     * already gone.  For a file that promise is kept anyway by deciding first:
     * the path resolves or it does not, the validators come from `stat()`
     * rather than from the body, and the range arithmetic needs only the size.
     * So 404, 304, 416 and 206 are all still decided here.
     *
     * **The response is built once, at the end.**  The first version of this
     * set Content-Length while building a 200 head and then set it again for a
     * 206 -- and `fields::add` appends, so that response carried two
     * Content-Lengths that disagreed, which is exactly the shape
     * `util::http::decide_framing` refuses as a smuggling primitive.  The
     * server would have been emitting what its own reader throws out.
     *
     * @param cache what to send as `Cache-Control`, or empty for none.  It
     *              goes on the 304 as well as the 200 and the 206, because
     *              RFC 9110 15.4.5 says a 304 carries the fields a 200 would
     *              have and freshness is one of them -- a client that gets a
     *              bare 304 has to revalidate again next time.
     * @param span  which octets to stream; the whole file unless a range said
     *              otherwise
     * @param gzip  whether this may compress
     * @param packed the body, if it is to be sent compressed in place of the
     *              octets `span` says; otherwise left empty
     * @return      false if `r` is the whole answer and nothing should follow
     */
    bool file_decided(const std::string& root, const std::string& cache,
                      const std::string& rest,
                      const std::vector<std::string>& index,
                      const util::http::Request& q, located& f,
                      server::response& r, byte_range& span,
                      bool gzip, packed_cache::value& packed)
    {
        std::string moved;

        if(!locate_or_index(root, rest, index, q.target(), f, moved)) {
            if(!moved.empty()) r.status(301).field("Location", moved);
            else               nothing_there(r);

            return false;
        }

        const long long size = static_cast<long long>(f.st.st_size);

        // Which of the two representations this is has to be known before the
        // conditions, since each has its own ETag.  A range is of the file as
        // it is.
        const bool packable = gzip && size >= GZIP_LEAST && size <= GZIP_MOST &&
            compressible(type_by_extension(f.real));
        bool pack = packable && !q.fields().has("Range") && accepts_gzip(q);

        // The validators alone, for the two conditional questions below.  They
        // are also what a 304 has to carry, which is why this is the object
        // that becomes one.
        server::response probe;

        probe.field("Last-Modified", http_date(f.st.st_mtime))
             .field("ETag", etag_for(f.st, pack));

        // A cache must not give one client's representation to another.
        if(packable) probe.field("Vary", "Accept-Encoding");

        // Carried by whichever answer this becomes.  `probe` is copied into
        // `r` on the 304 path and discarded on the others, which rebuild from
        // scratch, so this has to be repeated below rather than set once.
        if(!cache.empty()) probe.field("Cache-Control", cache);

        // **Before the range**, because 13.1 orders them that way and because
        // the answers differ: a client whose copy is current wants a 304, not
        // a piece of something it already has.
        if(not_modified(q, probe)) {
            r = probe;

            make_not_modified(r);

            return false;
        }

        span.first = 0;
        span.last = size > 0 ? size - 1 : 0;

        bool partial = false;

        // If-Range says "only if it has not changed".  A no turns the request
        // back into a plain one for the whole representation rather than an
        // error -- 13.1.5.
        if(range_still_current(q, probe)) {
            byte_range asked;

            const range_outcome what = decide_range(q, size, asked);

            if(what == range_unsatisfiable) {
                std::ostringstream cr;

                // 14.4's unsatisfied-range form, which tells the client how
                // long the representation actually is so its next ask can be
                // right.
                cr << "bytes */" << size;

                r = server::response();

                r.status(416).type("text/plain")
                 .field("Content-Range", cr.str())
                 .field("Accept-Ranges", "bytes")
                 .body("that range is not satisfiable\n");

                return false;
            }

            if(what == range_ok) {
                span = asked;
                partial = true;
            }
        }

        if(pack) {
            packed = gzipped_files().get(packed_key(f.st), [&]() {
                std::string whole;

                if(!slurp(f.file.fd(), size, whole)) return packed_cache::value();

                return std::make_shared<const std::string>(
                    util::deflate::gzip(whole));
            });

            // Not now: it goes as it is, and is described as it goes.
            if(!packed) pack = false;
        }

        std::ostringstream len;

        if(pack) len << packed->size();
        else     len << (partial ? span.length() : size);

        r = server::response();

        r.status(partial ? 206 : 200)
         .type(type_by_extension(f.real))
         .field("Content-Length", len.str())
         .field("Last-Modified", http_date(f.st.st_mtime))
         .field("ETag", etag_for(f.st, pack))

         // **The header that makes the line above mean something.**
         //
         // `type_by_extension` decides from three characters at the end of a
         // name, and its own comment leans on the consequence: unknown means
         // application/octet-stream, "the one answer that cannot be wrong in
         // a dangerous direction: a browser will not execute it."
         //
         // That is true only with this. Without it a browser may sniff past
         // the declared type and decide for itself -- which is exactly the
         // decision the fallback exists to take away from it. A .txt holding
         // markup, an upload with a harmless extension, a file whose name
         // says one thing and whose first bytes say another: sniffing turns
         // any of those into script in the origin's own context.
         //
         // Sent only where a type was guessed, which is here. A handler that
         // sets its own Content-Type knows what it is serving and can say so
         // itself; imposing a policy header on every response a route builds
         // would be the library deciding something that belongs to whoever
         // wrote the route.
         .field("X-Content-Type-Options", "nosniff");

        // RFC 9110 14.3: advertised where a client looks before deciding
        // whether seeking is possible at all.  Not of a compressed body, which
        // a range would not be a part of.
        if(pack) r.field("Content-Encoding", "gzip");
        else     r.field("Accept-Ranges", "bytes");

        if(packable) r.field("Vary", "Accept-Encoding");

        if(!cache.empty()) r.field("Cache-Control", cache);

        if(partial) {
            std::ostringstream cr;

            cr << "bytes " << span.first << "-" << span.last << "/" << size;

            r.field("Content-Range", cr.str());
        }

        return size > 0;
    }

    const char* reason_for(int status) {
        switch(status) {
        case 100: return "Continue";
        case 200: return "OK";
        case 201: return "Created";
        case 204: return "No Content";
        case 301: return "Moved Permanently";
        case 302: return "Found";
        case 303: return "See Other";
        case 304: return "Not Modified";
        case 400: return "Bad Request";
        case 401: return "Unauthorized";
        case 403: return "Forbidden";
        case 404: return "Not Found";
        case 405: return "Method Not Allowed";
        case 408: return "Request Timeout";
        case 429: return "Too Many Requests";
        case 503: return "Service Unavailable";
        case 413: return "Content Too Large";
        case 414: return "URI Too Long";
        case 426: return "Upgrade Required";
        case 431: return "Request Header Fields Too Large";
        case 500: return "Internal Server Error";
        case 501: return "Not Implemented";
        case 505: return "HTTP Version Not Supported";
        default:  return "";
        }
    }

}

// ------------------------------------------------------------------ response

server::response& server::response::status(int code, const std::string& reason) {
    m_status = code;
    m_reason = reason.empty() ? reason_for(code) : reason;

    return *this;
}

server::response& server::response::field(std::string name, std::string value) {
    m_fields.add(std::move(name), std::move(value));

    return *this;
}

server::response& server::response::type(const std::string& content_type) {
    return field("Content-Type", content_type);
}

server::response& server::response::body(std::string body) {
    m_body = std::move(body);

    return *this;
}

std::string server::response::head(const std::string& server_name,
                                   bool chunked, bool persist) const
{
    return serialise(server_name, false, persist, chunked);
}

std::string server::response::str(const std::string& server_name,
                                  bool persist) const
{
    return serialise(server_name, true, persist) + m_body;
}

std::string server::response::without_body(const std::string& server_name,
                                           bool persist) const
{
    return serialise(server_name, true, persist);
}

std::string server::response::serialise(const std::string& server_name,
                                        bool with_length, bool persist,
                                        bool chunked) const
{
    std::ostringstream o;

    const std::string reason = m_reason.empty() ? reason_for(m_status) : m_reason;

    o << "HTTP/1.1 " << m_status << " " << reason << "\r\n";

    // Supplied unless the handler said otherwise, so a handler that wants to
    // lie about Content-Length -- which no correct one does -- has to say so.
    if(!m_fields.has("Date")) {
        const std::string when = http_date(std::time(0));

        if(!when.empty()) o << "Date: " << when << "\r\n";
    }

    if(!m_fields.has("Server") && !server_name.empty())
        o << "Server: " << server_name << "\r\n";

    // Omitted entirely when the body is not yet known -- a streaming response
    // is framed by Transfer-Encoding or by the close instead.  See
    // responder::begin.
    // RFC 9110 15.3.5 and 15.4.5: a 204 and a 304 have no content, and a
    // Content-Length on one is a promise of a body that is not coming -- which
    // on a reused connection is the next response being read as that body.
    const bool no_content = m_status == 204 || m_status == 304 ||
                            (m_status >= 100 && m_status < 200);

    if(with_length && !no_content && !m_fields.has("Content-Length"))
        o << "Content-Length: " << m_body.size() << "\r\n";

    // RFC 9112 6.1 forbids both at once and util::http::decide_framing refuses
    // a message carrying them, so a server that emitted both would be writing
    // what its own reader would throw out.  They are mutually exclusive above
    // and here by construction, not by checking.
    if(chunked && !m_fields.has("Transfer-Encoding"))
        o << "Transfer-Encoding: chunked\r\n";

    // Unless the handler said otherwise, and then what the caller decided.
    // Stated rather than left out: keep-alive is the HTTP/1.1 default, so
    // saying nothing would also mean persist, but a reader of a capture should
    // not have to know the version to know what this connection is doing.
    if(!m_fields.has("Connection"))
        o << "Connection: " << (persist ? "keep-alive" : "close") << "\r\n";

    for(const fields::value_type& f : m_fields) {
        // Checked on the way out, against the grammar rather than a blocklist.
        // A CR or an LF in a value is how one response becomes two, and a
        // handler builds these from whatever it was given.
        const std::string line = f.first + ": " + f.second;

        if(!util::http::grammar().at("field-line").try_parse(line))
            throw error("a handler produced a header field that cannot be sent: "
                        "\"" + line + "\"");

        o << f.first << ": " << f.second << "\r\n";
    }

    o << "\r\n";

    return o.str();
}

// -------------------------------------------------------------------- server

server::server(unsigned short port, const std::string& host,
               const sys::tls_context& tls, const sys::server::policy& p,
               const options& o)
    : m_options(o),
      m_tls(!tls.empty())
{
    m_otherwise = [](const Request&, response& r) {
        r.status(404).type("text/plain").body("not found\n");
    };

    m_transport.reset(new sys::server(
        sys::listener(port, host),
        [this](sys::socketstream& s, const sys::peer& from) { serve(s, from); },
        tls, p));
}

server::server(std::vector<sys::server::bound> ports,
               const sys::server::policy& p, const options& o)
    : m_options(o),
      // The first listener's, so port() and tls() describe the same one.
      m_tls(!ports.empty() && !ports[0].tls.empty())
{
    m_otherwise = [](const Request&, response& r) {
        r.status(404).type("text/plain").body("not found\n");
    };

    m_transport.reset(new sys::server(
        std::move(ports),
        [this](sys::socketstream& s, const sys::peer& from) { serve(s, from); },
        p));
}

server::server(async_t, std::vector<sys::server::bound> ports,
               const sys::server::policy& p, const options& o)
    : m_options(o),
      m_tls(!ports.empty() && !ports[0].tls.empty()),
      m_async(true),
      m_request_timeout(p.io_timeout)
{
    m_otherwise = [](const Request&, response& r) {
        r.status(404).type("text/plain").body("not found\n");
    };

    m_transport.reset(new sys::server(
        std::move(ports),
        sys::server::async_handler(
            [this](sys::server::connection& c, const sys::peer& from)
                -> sys::task<void> {
                co_await serve_async(c, from);
            }),
        p));
}

server::~server() = default;

unsigned short server::port() const { return m_transport->port(); }

bool server::tls() const { return m_tls; }

std::vector<unsigned short> server::ports() const { return m_transport->ports(); }

void server::redirect_insecure(unsigned short from, unsigned short to) {
    m_redirect[from] = to;
}

/**
 * Where an insecure request should have gone, or that it cannot go.
 *
 * `authority` is what authority_of() decided -- folded, and with any port
 * already stripped -- so this works for every site on the listener without
 * being told which they are.
 */
server::redirect server::redirected(const sys::peer& from,
                                    const std::string& authority,
                                    const std::string& target) const
{
    redirect out;

    // Nothing to do: no listener redirects, or this one is already TLS.
    if(m_redirect.empty() || from.secure) return out;

    const std::map<unsigned short, unsigned short>::const_iterator i =
        m_redirect.find(from.local_port);

    // A plaintext listener with no marker genuinely serves. Not every
    // insecure port is a redirect port, which is why m_redirect is a map.
    if(i == m_redirect.end()) return out;

    // A request with no authority at all -- HTTP/1.0 without Host -- has
    // nowhere to be sent.  Still not guessed at: a Location naming the wrong
    // host is worse than no redirect, and that reasoning has not changed.
    //
    // What changed is the third answer.  This used to return "" and be served
    // like any other request, which is the one thing this listener was
    // configured never to do -- content over cleartext, and a guarded path
    // reaching protect() with the password to follow (#388).  It is refused
    // instead.
    //
    // 426 rather than 400 because the request is not malformed: HTTP/1.0 does
    // not require a Host, so a client sending none is obeying its own version
    // of the protocol.  What is wrong is the protocol, and 426 says exactly
    // that where 400 would say something untrue.
    if(authority.empty()) {
        out.what = redirect::answer::upgrade;

        return out;
    }

    std::string where = "https://" + authority;

    // 443 is the default for the scheme, so naming it would be noise in every
    // address bar.  Any other port has to be said.
    if(i->second != 443) where += ":" + std::to_string(i->second);

    out.what = redirect::answer::moved;
    out.where = where + origin_form(target);

    return out;
}

std::string server::url(const std::string& path) const {
    std::ostringstream o;

    // localhost rather than 127.0.0.1 for the TLS form, because a certificate
    // covers a name and the test ones cover that one.
    o << (m_tls ? "https://localhost:" : "http://127.0.0.1:") << port() << path;

    return o.str();
}

void server::route(const std::string& method, const std::string& path, handler h) {
    entry e;

    e.method = method;
    e.path = path;
    e.run = std::move(h);

    compile_route(e);

    m_routes.push_back(std::move(e));
}

void server::route(const std::string& method, const std::string& path,
                   stream_handler h)
{
    entry e;

    e.method = method;
    e.path = path;
    e.stream = std::move(h);

    compile_route(e);

    m_routes.push_back(std::move(e));
}

void server::files(const std::string& pattern, const std::string& root,
                   const std::string& cache_control)
{
    // Checked here rather than on the way out of a response, because a value
    // with a newline in it is a program bug and this is where the program is.
    // Deferring it would turn one wrong registration into a throw on every
    // request it ever serves, at a point with no caller to blame.  Empty
    // passes -- `field-value = *field-content` matches it, and empty is the
    // documented way to ask for no directive at all.
    if(!util::http::grammar().at("field-value").try_parse(cache_control)) {
        throw error("cannot serve \"" + pattern + "\": \"" + cache_control +
                    "\" is not a usable Cache-Control value");
    }

    // Resolved once, at registration: a root that does not exist is a mistake
    // in the program rather than a 404 repeated per request, and resolving it
    // here is also what makes the containment check a string compare against
    // something already canonical.
    char resolved[PATH_MAX];

    if(::realpath(root.c_str(), resolved) == 0) {
        throw error("cannot serve files from \"" + root + "\": " +
                    std::strerror(errno));
    }

    const std::string real_root(resolved);

    // Copied into both lambdas at registration, because options are fixed at
    // construction and a route should not reach back into the server for
    // something that cannot change.
    const std::vector<std::string> index = m_options.index;
    const bool gzip = m_options.gzip;

    // **Both kinds on one route**, which is why the two serves refuse the
    // other's handler only when their own is missing.  A file is streamed
    // either way and the two servers stream differently, so one registration
    // has to carry one of each or `files()` would work on whichever server the
    // caller did not have.
    entry e;

    e.method = "GET";
    e.path = pattern;

    e.param_stream =
        [real_root, cache_control, index, gzip](const Request& q, const params& p,
                                                responder& out) {
            located f;
            response head;
            byte_range span;
            packed_cache::value packed;

            if(!file_decided(real_root, cache_control, p.rest(), index, q, f,
                             head, span, gzip, packed)) {
                out.send(head);

                return;
            }

            out.begin(head);

            if(packed) {
                // A block at a time, as a file goes.
                for(std::size_t at = 0; at < packed->size() && out.live();
                    at += FILE_BLOCK) {
                    out.write(packed->substr(at, FILE_BLOCK));
                }

                return;
            }

            std::vector<char> block(FILE_BLOCK);

            // One block is held at a time rather than the file, so what a
            // request costs is FILE_BLOCK and not st_size.
            //
            // **Read the descriptor `locate()` opened**, never the name again.
            // pread carries the offset per call, which is both how a range
            // costs the range rather than a read-and-discard, and how this
            // needs no seek whose result would have to be checked.
            long long at = span.first;
            long long left = span.length();

            while(left > 0) {
                const std::size_t want =
                    static_cast<std::size_t>(
                        std::min<long long>(left,
                                            static_cast<long long>(block.size())));

                const ssize_t got =
                    ::pread(f.file.fd(), &block[0], want, off_t(at));

                if(got <= 0) break;

                out.write(std::string(&block[0], std::size_t(got)));

                at += got;
                left -= got;

                // Nobody is reading; stop producing.  A large file to a client
                // that has gone is otherwise read in full for nothing.
                if(!out.live()) return;
            }
        };

    e.async_param_stream =
        [real_root, cache_control, index, gzip](const Request& q, const params& p,
                                   async_responder& out) -> sys::task<void> {
            located f;
            response head;
            byte_range span;

            // **Decided on a worker, not on the reactor.**
            //
            // file_decided opens, fstats, realpaths and stats -- four
            // filesystem calls, and on a slow mount every one of them stalls
            // the single thread carrying every other connection.  The reads
            // below already hop for exactly this reason; the *decision* did
            // not, and #250 recorded that as a cost rather than the defect it
            // is.  Nothing blocking belongs here.
            //
            // Two hops per request, including for a 404, which is the price.
            // A stalled reactor costs every connection at once.
            bool decided = false;
            packed_cache::value packed;

            co_await sys::on_pool(out.pool());

            decided = file_decided(real_root, cache_control, p.rest(), index,
                                   q, f, head, span, gzip, packed);

            co_await sys::on_reactor(out.reactor());

            if(!decided) {
                co_await out.send(head);

                co_return;
            }

            co_await out.begin(head);

            if(packed) {
                for(std::size_t at = 0; at < packed->size(); at += FILE_BLOCK) {
                    co_await out.write(packed->substr(at, FILE_BLOCK));
                }

                co_return;
            }

            std::vector<char> block(FILE_BLOCK);

            // See the blocking half: the descriptor, and an offset per read.
            long long at = span.first;
            long long left = span.length();

            while(left > 0) {
                // **Read on a worker, write on the reactor.**  A file read is
                // microseconds when the page is cached and a disk seek when it
                // is not, and the reactor's thread is the wrong place to find
                // out which.  This is what the pool is for -- short work with
                // a syscall in it -- as against a generation, which gets a
                // thread of its own; see sys::relay.
                const std::size_t want =
                    static_cast<std::size_t>(
                        std::min<long long>(left,
                                            static_cast<long long>(block.size())));

                co_await sys::on_pool(out.pool());

                const ssize_t got =
                    ::pread(f.file.fd(), &block[0], want, off_t(at));

                co_await sys::on_reactor(out.reactor());

                if(got <= 0) break;

                co_await out.write(std::string(&block[0], std::size_t(got)));

                at += got;
                left -= got;
            }
        };

    compile_route(e);

    m_routes.push_back(std::move(e));
}

void server::on_request(std::function<void(const access&)> h) {
    m_on_request = std::move(h);
}

void server::note(const util::http::Request& q, const sys::peer& from,
                  const std::string& user, const std::string& host, int status,
                  std::size_t bytes, const std::string& reason) const
{
    if(!m_on_request) return;

    access a;

    a.peer = from.address;
    a.peer_port = from.port;
    a.user = user;
    a.host = host;
    a.method = q.method();
    a.target = q.target();
    a.version = q.version();
    a.referer = q.fields().get("Referer");
    a.user_agent = q.fields().get("User-Agent");
    a.status = status;
    a.bytes = bytes;

    // From the peer, which sys::server filled after accept(): the only channel
    // that reaches both kinds of handler, and therefore the only place these
    // could have come from.
    a.local_port = from.local_port;
    a.secure = from.secure;

    a.reason = reason;

    // Raw and undecoded.  See on_request(): escaping here would make the
    // record fit for a log and nothing else, and the server does not know
    // which log.
    m_on_request(a);
}

server::site server::site_of(const std::string& name) {
    if(name.empty()) {
        throw error("site_of(\"\") means any site, which is what the server's "
                    "own route(), files() and protect() already do");
    }

    // Lowercased here so a caller may write it however they like: the
    // authority it is compared against has already been folded, and a site
    // registered as "A.Example" that never matched would be a silent misfire.
    return site(*this, util::http::fold(name));
}

/**
 * Every `site` method is the server's own, with the host stamped on after.
 *
 * **This rests on each of them pushing exactly one thing**, which is true and
 * is worth saying because it would not survive somebody quietly making
 * `files()` register twice -- it carries a blocking and an async handler on
 * *one* entry precisely so that it does not.
 */
void server::site::route(const std::string& method, const std::string& path,
                         handler h)
{
    m_s->route(method, path, std::move(h));
    m_s->m_routes.back().host = m_name;
}

void server::site::route(const std::string& method, const std::string& path,
                         stream_handler h)
{
    m_s->route(method, path, std::move(h));
    m_s->m_routes.back().host = m_name;
}

void server::site::route(const std::string& method, const std::string& path,
                         async_stream_handler h)
{
    m_s->route(method, path, std::move(h));
    m_s->m_routes.back().host = m_name;
}

void server::site::route(const std::string& method, const std::string& path,
                         param_handler h)
{
    m_s->route(method, path, std::move(h));
    m_s->m_routes.back().host = m_name;
}

void server::site::route(const std::string& method, const std::string& path,
                         param_stream_handler h)
{
    m_s->route(method, path, std::move(h));
    m_s->m_routes.back().host = m_name;
}

void server::site::route(const std::string& method, const std::string& path,
                         async_param_stream_handler h)
{
    m_s->route(method, path, std::move(h));
    m_s->m_routes.back().host = m_name;
}

void server::site::files(const std::string& pattern, const std::string& root,
                         const std::string& cache_control)
{
    m_s->files(pattern, root, cache_control);
    m_s->m_routes.back().host = m_name;
}

void server::site::protect(const std::string& pattern,
                           const std::string& challenge, verifier v)
{
    m_s->protect(pattern, challenge, std::move(v));
    m_s->m_guards.back().host = m_name;
}

void server::otherwise(handler h) {
    if(h) m_otherwise = std::move(h);
}

bool server::serve_one(double timeout) { return m_transport->serve_one(timeout); }

void server::run() { m_transport->run(); }

void server::stop(bool drain) { m_transport->stop(drain); }

void server::join() { m_transport->join(); }

sys::server& server::transport() { return *m_transport; }

void server::responder::send(const response& r) {
    if(m_started)
        throw error("a responder sent a whole response after it had begun "
                    "streaming one");

    m_started = true;
    m_status = r.status();
    m_wrote = m_no_body ? 0 : r.body().size();

    *m_s << r.str(m_name) << std::flush;
}

void server::responder::suppress_body() { m_no_body = true; }

void server::async_responder::suppress_body() { m_no_body = true; }

void server::responder::framing(bool chunked) {
    if(m_started)
        throw error("a responder was told how to frame a response it has "
                    "already begun");

    m_chunked = chunked;
}

void server::responder::begin(const response& head) {
    if(m_started)
        throw error("a responder began a response twice");

    m_started = true;
    m_status = head.status();

    // **A handler that knows the length says so, and then nothing needs
    // chunking.**  A body with a Content-Length already has an end; chunking
    // one would frame it twice and cost a header per piece for nothing.  This
    // is what lets a file be streamed and still tell the client how big it is.
    if(head.fields().has("Content-Length")) m_chunked = false;

    // The blocking server closes after one response whatever happens, so
    // persist is false here and chunked buys only the terminator -- which is
    // what tells a client the difference between a body that ended and a
    // server that died.  See the responder class comment.
    *m_s << head.head(m_name, m_chunked, false) << std::flush;

    // Nothing follows a HEAD, including the terminating chunk: the head said
    // how the body *would* have been framed, and then there is no body.
    if(m_no_body) m_ended = true;
}

void server::responder::write(const std::string& piece) {
    if(!m_started)
        throw error("a responder wrote a body piece before begin()");

    // A zero-length chunk is the terminator, so writing one here would end the
    // body early and the client would believe it complete.  Nothing to send.
    if(m_no_body || piece.empty()) return;

    m_wrote += piece.size();

    if(m_chunked) *m_s << chunk(piece) << std::flush;
    else          *m_s << piece << std::flush;
}

void server::responder::end() {
    if(!m_started || m_ended) return;

    m_ended = true;

    if(m_chunked) *m_s << last_chunk() << std::flush;
}

bool server::responder::live() const { return m_s && bool(*m_s); }

/**
 * The request target as a path, or a reason it is not one.
 *
 * Shared by the blocking and the suspending serve, because a difference
 * between them here is a *routing* difference -- one server reaching a handler
 * the other refuses -- and that is the last place two implementations should
 * be allowed to drift.
 *
 * @return whether it decoded; `why` carries the 400's body if not
 */
/**
 * Which authority a request names, and what to refuse.
 *
 * **Nothing read `Host` until now** -- the server matched a method and a path
 * and never looked -- so three ways of being ambiguous about it went
 * unnoticed. That is fine for a server with one site. It stops being fine the
 * moment anything *routes* on the field, because you cannot route on a value
 * that has more than one answer.
 *
 * RFC 9112 3.2 makes two of these a MUST, and the server met neither:
 *
 *   - **No Host on HTTP/1.1** is a 400. Measured before this: 200.
 *   - **More than one Host** is a 400. Measured: 200. This is the one that
 *     matters most, and not for tidiness -- two Host lines is a routing
 *     ambiguity of exactly the shape request smuggling exploits, where a front
 *     end believes one and a back end the other.
 *
 * And 3.2.2 settles the third: when the request target is in **absolute form**
 * the authority in it is what counts and `Host` **must be ignored**. Measured
 * before this: `GET http://evil/x` with `Host: good` answered 200 having read
 * neither. Harmless while nothing routes on it; a host-confusion bug the
 * moment something does.
 *
 * The authority is returned lowercased with any port removed, because that is
 * what a comparison wants: DNS names are case-insensitive, and `example.com`
 * and `example.com:8080` are the same site on a server that knows its own
 * port.
 *
 * @param into  the authority, or empty for HTTP/1.0 with no Host
 * @return      false if the message must be refused, with `why` set
 */
bool server::authority_of(const util::http::Request& q, std::string& into,
                          std::string& why)
{
    into.clear();

    // Absolute form wins, whatever Host says, and without comparing them:
    // 3.2.2 says to ignore Host rather than to check it agrees, and a server
    // that refused a disagreement would be refusing something the RFC permits.
    try {
        util::URL u;

        const std::string& t = q.target();

        u.parse_reference(!t.empty() && t[0] == '/' ? origin_form(t) : t);

        const std::string from_target = util::http::fold(u.get_host());

        if(!from_target.empty()) { into = from_target; return true; }
    }
    catch(std::exception&) {
        // Not a target at all.  path_of says so, in its own words.
        return true;
    }

    const util::http::fields::size_type n = q.fields().count("Host");

    if(n > 1) {
        why = "more than one Host\n";

        return false;
    }

    if(n == 0) {
        // HTTP/1.0 did not have Host and is still spoken by things that do not
        // know better; the MUST is 1.1's.
        if(q.version() == "HTTP/1.1") { why = "no Host\n"; return false; }

        return true;
    }

    std::string host = util::http::fold(q.fields().get("Host"));

    // A trailing ":port", removed -- but not the colons inside an IPv6
    // literal, which is why this looks for the last one and checks it is
    // outside any brackets.
    const std::string::size_type colon = host.rfind(':');
    const std::string::size_type close = host.rfind(']');

    if(colon != std::string::npos &&
       (close == std::string::npos || colon > close))
    {
        host.erase(colon);
    }

    // **A trailing dot is the same name**, and must go after the port rather
    // than before it -- `draconism.org.:443` carries both.
    //
    // RFC 1034 3.1 makes "example.com." the fully qualified form of
    // "example.com": one name, and a resolver treats them as one. A browser
    // sends whichever the user typed, and a client that qualifies names
    // itself sends the dot.
    //
    // Without this it matched no site, so the request fell through to a route
    // carrying no host -- which on a server with a default root is **another
    // site's content under this site's name**. Over TLS that is worse: SNI
    // picked the certificate for the name asked for, so a valid certificate
    // for draconism.org sat in front of the default site's pages.
    //
    // One dot, not a loop. "example.com.." is not a name with two roots, it
    // is a name with an empty label and matches nothing -- stripping until it
    // looked reasonable would fold several distinct strings onto one site,
    // which is the same class of mistake in the other direction.
    if(host.size() > 1 && host[host.size() - 1] == '.')
        host.erase(host.size() - 1);

    into = host;

    return true;
}

/**
 * A target that begins with "/" is a path, whatever follows (RFC 9112 3.2.1).
 *
 * As a *reference*, which is what URL reads and what a browser makes of a
 * Location, "//evil.example/x" is something else: the host evil.example. So
 * `GET //evil.example/x` was a request for that site, and both redirects this
 * server makes sent whoever had followed such a link there.
 */
std::string server::origin_form(const std::string& target) {
    std::string::size_type at = 0;

    // Any other has something before its path: a scheme, and an authority if
    // there are two slashes after that.
    if(target.empty() || target[0] != '/') {
        const std::string::size_type scheme = target.find("://");

        at = std::min(target.find_first_of("/?#", scheme == std::string::npos ? 0 : scheme + 3), target.size());
    }

    while(at < target.size() && target[at] == '/') at++;

    return "/" + target.substr(at);
}

bool server::path_of(const std::string& target, std::string& path,
                     std::string& why)
{
    std::string encoded;

    try {
        util::URL u;

        u.parse_reference(!target.empty() && target[0] == '/' ? origin_form(target) : target);

        encoded = u.get_path();
    }
    catch(std::exception&) {
        why = "not a request target\n";

        return false;
    }

    // An encoded separator is refused rather than decoded: decoding one would
    // change how many segments the path has, which is the shape of a traversal
    // bug.  Everything else is decoded, because RFC 3986 2.1 makes "%65" and
    // "e" the same character.
    //
    // **The path, not the target** (#320).  This used to run over the whole
    // target, before the query was split off -- which refused every request
    // whose *query* contained an encoded slash, and that is an ordinary thing
    // for a query to contain. RFC 3986 2.2 makes "/" a sub-delimiter there, so
    // "%2F" in a query means a literal slash inside a value and has no
    // separator meaning to strip.
    //
    // Found in production, from a scanner of all things: it sent the same
    // WordPress endpoint as `?rest_route=/batch/v1` and as
    // `?rest_route=%2Fbatch%2Fv1` and got 405 for one and 400 for the other.
    // What it would break for a real caller is an OAuth redirect_uri, an API
    // taking a URL as a parameter, or a search for anything with a slash in
    // it.
    //
    // The defence is unchanged: the path is still checked, still before it is
    // decoded, and a traversal still cannot get through.
    // **A request target names an absolute path, or it is not one** (#268).
    //
    // Found by the coverage-guided fuzzer in under two minutes, from the
    // five bytes `sud:7`. RFC 3986 lets an absolute-URI carry a rootless
    // path -- `scheme ":" path-rootless` -- so `sud:7` parses cleanly and
    // get_path() hands back `7`, with no leading slash. Nothing here used to
    // object, and split_path() drops empty segments, so `sud:7` was routed
    // exactly as `/7` and answered 200.
    //
    // Nothing downstream was unsafe: locate() joins with its own separator,
    // and the realpath and dev/ino containment checks decide what may be
    // served regardless of what this returns. guard_for() splits the same way
    // route_for() does, so a protected prefix stayed protected. What was
    // wrong is narrower and still worth fixing -- a malformed target was
    // answered rather than refused, and this function's whole contract is
    // that what it returns is a path.
    //
    // The empty path is the one case that is not malformed: absolute-form
    // `http://example.com` has no path component and means the root, which is
    // what every other server makes of it.
    if(encoded.empty()) {
        encoded = "/";
    }
    else if(encoded[0] != '/') {
        // **Name the form when it is one** (#360's message half). RFC 9112
        // 3.2 gives a request-target four forms and this server implements
        // two: origin-form and absolute-form. The other two are valid HTTP
        // and simply not implemented here, so "not an absolute path" tells an
        // operator what the target is *not* rather than what arrived.
        //
        // Production had `CONNECT azenv.nethttp:443` from a proxy probe
        // refused as "not an absolute path". The target is a perfectly good
        // authority-form; what is true is that this server is not a proxy.
        // Against `target`, not `encoded`: the latter is what parse_reference
        // made of the path, and for `azenv.net:443` that is "443" -- which is
        // indeed not an absolute path, and says nothing about the form the
        // client actually sent.
        if(util::http::grammar().at("authority-form").try_parse(target)) {
            why = "an authority-form request target, which is only for "
                  "CONNECT and this server is not a proxy\n";
        }
        else if(util::http::grammar().at("asterisk-form").try_parse(target)) {
            why = "an asterisk-form request target, which this server does "
                  "not implement\n";
        }
        else {
            why = "a request target that is not an absolute path\n";
        }

        return false;
    }

    const std::string lowered = util::http::fold(encoded);

    if(lowered.find("%2f") != std::string::npos ||
       lowered.find("%5c") != std::string::npos) {
        why = "an encoded path separator in the request target\n";

        return false;
    }

    path = util::uri::decode(encoded);

    // **A decoded control character is refused, and NUL is why.**
    //
    // Everything above works on std::string, which holds a NUL happily; every
    // filesystem call below takes c_str(), which stops at one.  So
    // `/static/page.html%00.jpg` is one name to the router and a different,
    // shorter name to open() -- the router matched a route, decided a guard,
    // and chose a content type for a name that was never opened.  Measured:
    // it returned 200 and the contents of page.html.
    //
    // Nothing else in a path needs a control character either, so the rule is
    // the wider one rather than a NUL check that the next such bug walks
    // around.  DEL is included: it is not printable and has no business in a
    // target.
    for(std::size_t i = 0; i < path.size(); i++) {
        const unsigned char c = static_cast<unsigned char>(path[i]);

        if(c < 0x20 || c == 0x7F) {
            why = "a control character in the request target\n";

            return false;
        }
    }

    return true;
}

bool server::params::has(const std::string& name) const {
    for(std::size_t i = 0; i < m_named.size(); i++) {
        if(m_named[i].first == name) return true;
    }

    return false;
}

std::string server::params::get(const std::string& name) const {
    for(std::size_t i = 0; i < m_named.size(); i++) {
        if(m_named[i].first == name) return m_named[i].second;
    }

    return std::string();
}

std::vector<std::string> server::split_path(const std::string& path) {
    std::vector<std::string> out;
    std::string seg;

    // Empty segments are dropped, so "/a//b/" and "/a/b" are the same route.
    // That is a choice rather than an obligation -- RFC 3986 says the two are
    // different resources -- and it is made because the alternative is a table
    // where a trailing slash silently 404s.
    for(std::size_t i = 0; i <= path.size(); i++) {
        if(i == path.size() || path[i] == '/') {
            if(!seg.empty()) out.push_back(seg);

            seg.clear();
        }
        else {
            seg += path[i];
        }
    }

    return out;
}

void server::compile_route(entry& e) {
    const std::vector<std::string> parts = split_path(e.path);

    for(std::size_t i = 0; i < parts.size(); i++) {
        const std::string& s = parts[i];

        segment seg;

        if(s == "*") {
            // Only last, because anything after it could never be reached --
            // and a pattern with unreachable parts is a mistake worth refusing
            // at registration, where the caller is, rather than at match time.
            if(i + 1 != parts.size())
                throw error("a route pattern has * before its end: \"" +
                            e.path + "\"");

            seg.what = segment::rest;
            e.wild = true;
        }
        else if(s.size() > 1 && s.front() == '{' && s.back() == '}') {
            seg.what = segment::named;
            seg.text = s.substr(1, s.size() - 2);

            if(seg.text.empty())
                throw error("a route pattern has an unnamed parameter: \"" +
                            e.path + "\"");
        }
        else {
            // A stray brace is a typo that would otherwise route nothing and
            // say nothing about why.
            if(s.find('{') != std::string::npos ||
               s.find('}') != std::string::npos) {
                throw error("a route pattern has a brace in a literal "
                            "segment: \"" + e.path + "\"");
            }

            seg.what = segment::literal;
            seg.text = s;

            e.literals++;
        }

        e.segs.push_back(seg);
    }
}

bool server::matches(const entry& e, const std::vector<std::string>& parts,
                     params& into)
{
    params got;

    for(std::size_t i = 0; i < e.segs.size(); i++) {
        const segment& seg = e.segs[i];

        if(seg.what == segment::rest) {
            // Everything left, joined back up.  Zero segments is a match: an
            // application serving /static/* should answer /static the way it
            // answers /static/, and refusing here would make that a 404 the
            // caller cannot see the reason for.
            std::string rest;

            for(std::size_t j = i; j < parts.size(); j++) {
                if(!rest.empty()) rest += "/";

                rest += parts[j];
            }

            got.m_rest = rest;

            into = got;

            return true;
        }

        if(i >= parts.size()) return false;

        if(seg.what == segment::literal) {
            if(seg.text != parts[i]) return false;
        }
        else {
            got.m_named.push_back(std::make_pair(seg.text, parts[i]));
        }
    }

    // A pattern with no * must account for every segment, or /a would match
    // /a/b and a prefix would have been registered by accident.
    if(parts.size() != e.segs.size()) return false;

    into = got;

    return true;
}

/**
 * Compare two tokens the way RFC 9110 compares an auth-scheme: ASCII
 * case-insensitively.  `Basic`, `basic` and `BASIC` are one scheme.
 */
static bool same_scheme(const std::string& a, const std::string& b) {
    if(a.size() != b.size()) return false;

    for(std::size_t i = 0; i < a.size(); i++) {
        const char x = a[i] | 0x20;
        const char y = b[i] | 0x20;

        if(x != y) return false;
    }

    return true;
}

/**
 * Take an `Authorization` value apart, or say it is not one.
 *
 * Read by the grammar rather than by find(":") and substr(), which is the
 * house norm and here also the difference between accepting `Basic x` and
 * accepting anything with a space in it.  The rules had to be reordered to
 * make this possible at all; see rfc9110.hh at `credentials`.
 */
static bool read_credentials(const std::string& value,
                             server::credentials& into)
{
    const util::abnf::parse_result r =
        util::http::grammar().at("credentials").try_parse(value);

    if(!r) return false;

    const util::abnf::match m = r.root();

    into.scheme = m["auth-scheme"].str();
    into.token = m["token68"].str();

    // Basic is base64 of user:pass, and the decode is the strict one.
    // base64::decode is deliberately lenient -- RFC 2045 says to ignore
    // characters outside the alphabet so that MIME line breaks work -- and
    // that leniency is wrong for a credential: it would quietly accept
    // `dXNl cjpw YXNz` and, worse, drop a short final group rather than
    // refusing it.  A password is not a MIME body.
    if(same_scheme(into.scheme, "Basic") && !into.token.empty()) {
        bool clean = true;

        const std::string flat = util::base64::decode(into.token, clean);

        if(!clean) return false;

        const std::string::size_type colon = flat.find(':');

        // RFC 7617 2: the user-id cannot contain a colon, so the first one is
        // the separator and everything after it is the password, colons and
        // all.  No colon at all is not a Basic credential.
        if(colon == std::string::npos) return false;

        into.user = flat.substr(0, colon);
        into.password = flat.substr(colon + 1);
    }

    return true;
}

/**
 * What a client is told when its message could not be framed.
 *
 * **Deliberately says nothing.**  The exceptions from `util::http` build
 * useful messages by quoting the offending value -- `Content-Length is not a
 * number: "..."` -- and sending one back reflects attacker-chosen bytes into a
 * response body.  Measured during #240: a request with
 * `Content-Length: REFLECT<script>alert(1)</script>ME` had all of it returned
 * verbatim.  `text/plain` makes that hard to weaponise in a modern browser and
 * "hard" is not the standard for something this cheap to not do.
 *
 * The status is still sent, and the connection still closes, so a client
 * learns it sent something unframeable -- which is the part the comment at the
 * catch site was protecting.  What it does not learn is which of its own bytes
 * caused it, and a legitimate client already knows what it sent.
 *
 * The diagnosis is lost to the operator too, which is a real cost and not an
 * oversight: a log is the place for it, and jhttpd (#239) is where logging
 * belongs rather than in a library that does not know where its output goes.
 */
static const char* const UNFRAMABLE = "bad request\n";

/** A 429, carrying the delay that says when to come back. */
static void too_many_requests(server::response& r, long retry_after) {
    r = server::response();

    r.status(429).type("text/plain")
     // RFC 9110 10.2.3 allows delay-seconds or an HTTP-date.  Seconds,
     // because the client wants a duration and a date makes it subtract two
     // clocks that disagree.
     .field("Retry-After", std::to_string(retry_after))
     .body("too many requests\n");
}

/** A 401, carrying the challenge that says what would have worked. */
static void unauthorized(server::response& r, const std::string& challenge) {
    r = server::response();

    r.status(401).type("text/plain")
     .field("WWW-Authenticate", challenge)
     .body("authentication required\n");
}

void server::limiter::configure(double per_second, double burst) {
    std::lock_guard<std::mutex> hold(m_lock);

    m_rate = per_second > 0 ? per_second : 0;

    // At least one, or a bucket can never hold a whole token and every request
    // is refused -- a limit of "none" spelled as if it were a number.
    m_burst = burst >= 1 ? burst : 1;

    // Configuring clears: the buckets describe the old rate, and carrying them
    // across would let a client's credit from a loose limit spend against a
    // tight one.
    m_buckets.clear();
}

std::size_t server::limiter::tracked() const {
    std::lock_guard<std::mutex> hold(m_lock);

    return m_buckets.size();
}

void server::limiter::sweep(std::chrono::steady_clock::time_point now) {
    // Pass one, exact: a full bucket says nothing a fresh one would not.
    for(std::map<std::string, bucket>::iterator i = m_buckets.begin();
        i != m_buckets.end(); )
    {
        const double idle =
            std::chrono::duration<double>(now - i->second.when).count();

        if(i->second.tokens + idle * m_rate >= m_burst) i = m_buckets.erase(i);
        else ++i;
    }

    // Down to three quarters, not to the bound, so the next request does
    // not pay for this again.
    const std::size_t keep = max_tracked - max_tracked / 4;

    if(m_buckets.size() <= keep) return;

    // Pass two, lossy and bounded.  Nothing above was full, so every eviction
    // here hands back an allowance -- take it from whoever was closest to
    // having one, which is the least that can be given away.
    std::vector<std::pair<double, const std::string*> > order;

    order.reserve(m_buckets.size());

    for(std::map<std::string, bucket>::const_iterator i = m_buckets.begin();
        i != m_buckets.end(); ++i)
    {
        const double idle =
            std::chrono::duration<double>(now - i->second.when).count();

        order.push_back(std::make_pair(i->second.tokens + idle * m_rate,
                                       &i->first));
    }

    const std::size_t drop = m_buckets.size() - keep;

    // **nth_element, not sort.**  Only the `drop` fullest buckets are wanted
    // and their order among themselves never matters, so a full ordering is
    // work done and thrown away -- O(n log n) where O(n) will do.
    //
    // This runs inside `allow()`'s critical section, which runs on the reactor
    // thread, which carries every connection. Measured at 4096 tracked
    // addresses, one sweep:
    //
    //     std::sort          264us
    //     std::nth_element   see the figure in the class comment
    //
    // The median call is 0.17us either way; this is entirely about the tail,
    // and on a reactor the tail is the part that shows.
    std::nth_element(order.begin(), order.begin() + drop, order.end(),
                     [](const std::pair<double, const std::string*>& a,
                        const std::pair<double, const std::string*>& b) {
                         return a.first > b.first;
                     });

    // Collected first, erased after: erasing invalidates nothing else in a
    // map, but the keys above are pointers into it and dropping one frees the
    // string the next comparison would have read.
    std::vector<std::string> doomed;

    doomed.reserve(drop);

    for(std::size_t i = 0; i < drop && i < order.size(); i++)
        doomed.push_back(*order[i].second);

    for(std::size_t i = 0; i < doomed.size(); i++) m_buckets.erase(doomed[i]);
}

bool server::limiter::allow(const std::string& who, long& retry_after) {
    std::lock_guard<std::mutex> hold(m_lock);

    if(m_rate <= 0) return true;

    const std::chrono::steady_clock::time_point now =
        std::chrono::steady_clock::now();

    if(m_buckets.size() > max_tracked) sweep(now);

    std::map<std::string, bucket>::iterator i = m_buckets.find(who);

    if(i == m_buckets.end()) {
        // An address not seen before starts full, which is what makes the
        // sweep above exact.
        bucket fresh;

        fresh.tokens = m_burst;
        fresh.when = now;

        i = m_buckets.insert(std::make_pair(who, fresh)).first;
    }
    else {
        const double idle =
            std::chrono::duration<double>(now - i->second.when).count();

        i->second.tokens = std::min(m_burst, i->second.tokens + idle * m_rate);
        i->second.when = now;
    }

    if(i->second.tokens >= 1) {
        i->second.tokens -= 1;

        return true;
    }

    // Rounded up, and never zero: a Retry-After of 0 invites an immediate
    // retry that cannot succeed, which costs both ends a round trip to learn
    // nothing.
    const double wait = (1 - i->second.tokens) / m_rate;

    retry_after = long(wait) + (wait > double(long(wait)) ? 1 : 0);

    if(retry_after < 1) retry_after = 1;

    return false;
}

void server::rate_limit(double per_second, double burst) {
    m_limits.configure(per_second, burst);
}

bool server::within_rate(const sys::peer& from, response& r) {
    long retry_after = 1;

    if(m_limits.allow(from.address, retry_after)) return true;

    too_many_requests(r, retry_after);

    return false;
}

void server::protect(const std::string& pattern, const std::string& challenge,
                     verifier v)
{
    // Empty first, and separately, because `WWW-Authenticate` is
    // `[ challenge *( ... ) ]` -- the whole field is optional, so the empty
    // string parses.  A 401 carrying an empty challenge is a refusal that
    // says nothing about what would work, which is precisely what the field
    // exists to prevent, so the grammar cannot be the only check.
    if(challenge.empty()) {
        throw error("cannot protect \"" + pattern +
                    "\": a challenge is required, and an empty one tells a "
                    "client nothing");
    }

    if(!util::http::grammar().at("WWW-Authenticate").try_parse(challenge)) {
        throw error("cannot protect \"" + pattern + "\": \"" + challenge +
                    "\" is not a usable challenge");
    }

    if(!v) throw error("cannot protect \"" + pattern + "\": no verifier");

    guard g;

    // Method is not part of a guard: a protected prefix is protected for every
    // method, including the ones no route answers.  `entry::method` is left
    // empty and `matches()` never reads it.
    g.where.path = pattern;
    g.challenge = challenge;
    g.check = std::move(v);

    compile_route(g.where);

    m_guards.push_back(std::move(g));
}

const server::guard* server::guard_for(const std::string& path,
                                       const std::string& site) const
{
    const std::vector<std::string> parts = split_path(path);

    const guard* best = 0;

    for(const guard& g : m_guards) {
        params ignored;

        if(!g.host.empty() && g.host != site) continue;

        if(!matches(g.where, parts, ignored)) continue;

        // Site first and then literals, exactly as route_for decides -- so
        // /admin/api/* can carry a different challenge from /admin/*, and a
        // site's own guard beats a server-wide one for the same path.
        const bool mine = !g.host.empty();
        const bool best_mine = best && !best->host.empty();

        if(best == 0 || (mine && !best_mine) ||
           (mine == best_mine && g.where.literals > best->where.literals))
        {
            best = &g;
        }
    }

    return best;
}

bool server::allowed_through(const util::http::Request& q,
                             const std::string& path, const std::string& site,
                             response& r, std::string& who) const
{
    const guard* g = guard_for(path, site);

    if(g == 0) return true;

    const std::string sent = q.fields().get("Authorization");

    if(sent.empty()) {
        unauthorized(r, g->challenge);

        return false;
    }

    credentials c;

    // Unparseable and wrong are the same answer on purpose.  Telling a client
    // *why* its credentials were rejected is telling an attacker which half to
    // keep working on.
    if(!read_credentials(sent, c) || !g->check(c)) {
        unauthorized(r, g->challenge);

        return false;
    }

    // Combined's third field.  Basic has a user-id; Bearer does not, and a
    // token is not one -- logging it would put a credential into a file that
    // exists to be read by other people.
    who = c.user;

    return true;
}

const server::entry* server::route_for(const std::string& method,
                                       const std::string& path,
                                       const std::string& site,
                                       params& into,
                                       std::vector<std::string>& allowed) const
{
    const std::vector<std::string> parts = split_path(path);

    const entry* best = 0;
    params best_params;

    for(const entry& e : m_routes) {
        params got;

        // **A route for another site is not a route.**  Exact, against an
        // authority already folded and stripped of its port by authority_of.
        if(!e.host.empty() && e.host != site) continue;

        if(!matches(e, parts, got)) continue;

        if(e.method != method) {
            // The path exists, for something else.  Collected rather than
            // returned, because a later route may still match the method --
            // and because Allow is a list.
            bool seen = false;

            for(std::size_t i = 0; i < allowed.size(); i++) {
                if(allowed[i] == e.method) seen = true;
            }

            if(!seen) allowed.push_back(e.method);

            continue;
        }

        // **Site first, then path.**
        //
        // A route registered for this name beats one registered for any name,
        // whatever the paths look like -- otherwise a global `files("/*")`
        // would shadow a site's own, since both have nothing literal in them
        // and the global one was registered first.
        //
        // Within one of those two groups, most literal segments wins, which is
        // the rule that was already here.
        const bool mine = !e.host.empty();
        const bool best_mine = best && !best->host.empty();

        if(best == 0 || (mine && !best_mine) ||
           (mine == best_mine && e.literals > best->literals))
        {
            best = &e;
            best_params = got;
        }
    }

    // **A HEAD is a GET that stops at the headers** -- RFC 9110 9.3.2 -- so a
    // table with a GET route and no HEAD one answers HEAD with it.  A route
    // registered for HEAD explicitly still wins, because it was found above.
    if(best == 0 && method == "HEAD") {
        for(const entry& e : m_routes) {
            params got;

            if(!e.host.empty() && e.host != site) continue;

            if(e.method != "GET" || !matches(e, parts, got)) continue;

            if(best == 0 || e.literals > best->literals) {
                best = &e;
                best_params = got;
            }
        }
    }

    // And Allow says HEAD wherever it says GET, for the same reason: a client
    // told the path takes GET and not HEAD would be told something untrue.
    for(std::size_t i = 0; i < allowed.size(); i++) {
        if(allowed[i] == "GET") {
            allowed.push_back("HEAD");
            break;
        }
    }

    if(best != 0) into = best_params;

    // `allowed` is deliberately *not* cleared here.  It is meaningful only
    // when this returns null -- that is the contract, and it is written on the
    // declaration -- and clearing it would be a guard with nothing behind it:
    // every caller tests the return first, so a stale list cannot be read.
    // Tried as a break; nothing failed, which is what dead code looks like.
    return best;
}

/**
 * 405, with the Allow a client is owed.
 *
 * RFC 9110 15.5.6 requires Allow on a 405 -- a bare one tells a client the
 * path exists and nothing about what to do instead, which is worse than the
 * 404 it replaces.
 */
static void method_not_allowed(server::response& r,
                               const std::string& method,
                               const std::vector<std::string>& allowed)
{
    std::string list;

    for(std::size_t i = 0; i < allowed.size(); i++) {
        if(!list.empty()) list += ", ";

        list += allowed[i];
    }

    r.status(405).field("Allow", list).type("text/plain")
     .body("that path does not take " + method + "; it takes " + list + "\n");
}

void server::serve(sys::socketstream& s, const sys::peer& from) {
    response r;

    Request q;

    // What the access record will say.  Set beside each answer rather than at
    // one exit, because there are a dozen exits and a log line that appears
    // only on the paths somebody remembered is a log nobody can count.
    //
    // A forgotten one is visible rather than silent: the record goes out with
    // status 0, which is also what a connection that died before being
    // answered produces, and the tests assert a line per status they expect.
    int         noted_status = 0;
    std::size_t noted_bytes = 0;
    std::string noted_user;
    std::string noted_site;
    std::string noted_reason;

    // Noted however this returns, **including by throwing** -- a 500 is the
    // line an operator most wants and the one an early return is most likely
    // to lose.
    struct noting {
        const server*      self;
        const Request*     q;
        const sys::peer*   from;
        const std::string* user;
        const std::string* host;
        const int*         status;
        const std::size_t* bytes;
        const std::string* reason;

        ~noting() {
            self->note(*q, *from, *user, *host, *status, *bytes, *reason);
        }
    } note_on_exit{ this, &q, &from, &noted_user, &noted_site, &noted_status,
                    &noted_bytes, &noted_reason };

    try {
        // **A peer that says nothing has not sent a broken message.**
        //
        // A connection opened and closed without a byte on it is a browser's
        // speculative preconnect, a health check, or a scanner knocking. It
        // used to throw, which made it a 400 written down a socket that had
        // already gone, plus a line in the *error* log for something that is
        // not an error.
        //
        // Answered the way Apache answers it, which is 408 rather than 400:
        // nothing malformed arrived, nothing arrived at all, and "the server
        // did not receive a complete request message within the time that it
        // was prepared to wait" is what RFC 9110 15.5.9 is for.
        //
        // The access-log line stays. Apache keeps it too, and it is the only
        // record that somebody is knocking -- twenty-five of them in a day on
        // this tree's own server, from two addresses, which is a fact worth
        // being able to see.
        if(!util::http::read_request_head_if_any(s, q, m_options.max_head)) {
            noted_status = 408;

            return;
        }

        // RFC 9110 10.1.1.  curl sends this for any POST over about a kilobyte
        // and then waits for it; a server that ignores it makes every such
        // client wait out its own timeout before sending the body.
        if(util::http::fold(q.fields().get("Expect")) == "100-continue") {
            s << "HTTP/1.1 100 Continue\r\n\r\n" << std::flush;
        }

        q.set_body(util::http::read_body(s, q.body_framing(), q.content_length(),
                                         m_options.max_body));
    }
    catch(util::http::error& e) {
        // A message this cannot read at all.  Answer, so a client learns
        // something rather than seeing a bare close, and stop.
        //
        // The status comes off the exception rather than being 400 always
        // (#361): a head over the cap is 431 and a body over it is 413, which
        // are not bad requests but well-formed ones larger than this server
        // will read. The body stays generic either way -- the diagnosis is
        // the operator's, below.
        r.status(e.status()).type("text/plain").body(UNFRAMABLE);

        // The diagnosis goes to the operator instead of to the client, which
        // is the only reason withholding it from the client costs nothing.
        m_transport->report(e, from);

        noted_status = r.status();
        noted_bytes = r.body().size();

        s << r.str(m_options.server_name) << std::flush;

        return;
    }

    // The path, without the query.  parse_reference is what learned to read one
    // of these two branches ago.
    std::string path;
    std::string why;

    if(!path_of(q.target(), path, why)) {
        r.status(400).type("text/plain").body(why);

        // **Told to the operator as well as the client** (#312). The client
        // is the one that sent it and learns nothing; the operator is the one
        // who wants to know a traversal was tried, and until now the only
        // record was a 400 in the access log with no cause beside it.
        noted_reason = why;

        noted_status = r.status();
        noted_bytes = r.body().size();

        s << r.str(m_options.server_name) << std::flush;

        return;
    }

    // Beside path_of, because they are the same kind of refusal: a message
    // whose *target* cannot be read, and one whose *site* cannot be.
    if(!authority_of(q, noted_site, why)) {
        r.status(400).type("text/plain").body(why);

        noted_reason = why;

        noted_status = r.status();
        noted_bytes = r.body().size();

        s << r.str(m_options.server_name) << std::flush;

        return;
    }

    // **Before protect()**, so a 429 is reachable without credentials.  A
    // rate limit that only applied to requests which got past authentication
    // would be no protection for the thing most worth protecting.
    {
        response slow;

        if(!within_rate(from, slow)) {
            noted_status = slow.status();
            noted_bytes = slow.body().size();

            s << slow.str(m_options.server_name) << std::flush;

            return;
        }
    }

    // **Before the guards, after the limiter.**
    //
    // Before, because `Basic` is base64 and a 401 on a plaintext port asks for
    // a password anyone on the path can read -- redirecting first means the
    // challenge only ever goes out over TLS.  After the limiter, so a flood
    // still meets the cheap defence before this one.
    //
    // Before routing too, so this does not depend on the target existing: a
    // 404 over cleartext would be a worse answer than a redirect to the same
    // path over TLS, and an attacker could otherwise map the site on port 80.
    {
        const redirect r = redirected(from, noted_site, q.target());

        if(r.what == redirect::answer::moved) {
            response moved;

            moved.status(301).field("Location", r.where);

            noted_status = moved.status();
            noted_bytes = moved.body().size();

            s << moved.str(m_options.server_name) << std::flush;

            return;
        }

        if(r.what == redirect::answer::upgrade) {
            response upgrade;

        // RFC 9110 15.5.22 requires an Upgrade field on a 426, and 7.8
        // requires an "Upgrade" connection option beside it so an
        // intermediary does not forward a hop-by-hop field.  `close` rides in
        // the same list because this connection has nothing further to do:
        // whatever the client upgrades to, it will not be answered here.
        //
        // No client acts on the invitation -- RFC 2817's in-band TLS upgrade
        // was never implemented by a browser, and this library's own client
        // ignores Upgrade too.  The refusal is the point; the field is what
        // makes the refusal say something true.
            upgrade.status(426)
                   .field("Upgrade", "TLS/1.0, HTTP/1.1")
                   .field("Connection", "Upgrade, close");

            noted_status = upgrade.status();
            noted_bytes = upgrade.body().size();

            s << upgrade.str(m_options.server_name) << std::flush;

            return;
        }
    }

    // **Before routing**, so a protected path that does not exist answers 401
    // rather than 404.  Routing first would make the status a directory
    // listing for anyone willing to ask twice.
    {
        response denied;

        if(!allowed_through(q, path, noted_site, denied, noted_user)) {
            noted_status = denied.status();
            noted_bytes = denied.body().size();

            s << denied.str(m_options.server_name) << std::flush;

            return;
        }
    }

    params captured;
    std::vector<std::string> allowed;

    const entry* chosen = route_for(q.method(), path, noted_site, captured, allowed);

    // The path is known, for other methods.  405 rather than 404, because the
    // two say different things and a client can act on only one of them.
    if(chosen == 0 && !allowed.empty()) {
        response r;

        method_not_allowed(r, q.method(), allowed);

        noted_status = r.status();
        noted_bytes = r.body().size();

        s << r.str(m_options.server_name) << std::flush;

        return;
    }

    // A streaming route takes a different path entirely, because the promise
    // the buffered one makes -- that a handler which throws is still answered
    // -- cannot be kept once bytes have gone.
    // Registered for an async server, reached on a blocking one.  Refused
    // where it is reached, so one route table can be built for both modes.
    // **Only when there is no blocking one beside it.**  A route may carry a
    // handler of each kind -- server::files registers both, so one
    // registration serves either server -- and refusing because the other kind
    // exists would make carrying both useless.
    if(chosen && (chosen->async_stream || chosen->async_param_stream) &&
       !(chosen->stream || chosen->param_stream)) {
        response oops;

        oops.status(500).type("text/plain")
            .body("that route has a suspending handler and this server is "
                  "blocking\n");

        noted_status = oops.status();
        noted_bytes = oops.body().size();

        s << oops.str(m_options.server_name) << std::flush;

        return;
    }

    const bool head_only = q.method() == "HEAD";

    if(chosen && (chosen->stream || chosen->param_stream)) {
        responder out(s, m_options.server_name);

        // A streaming route's answer is not a response object, so the record
        // comes from the responder when this returns -- by pointer, because
        // `out` outlives neither the branch nor the guard above it.
        struct from_responder {
            responder*   out;
            int*         status;
            std::size_t* bytes;

            ~from_responder() {
                if(out->status() != 0) *status = out->status();

                *bytes = out->wrote();
            }
        } take{ &out, &noted_status, &noted_bytes };

        if(head_only) out.suppress_body();

        // Chunked for an HTTP/1.1 client, the close for anything older.  This
        // server closes after one response either way, so what chunked buys
        // here is only the terminator -- and that is not nothing: without it a
        // client cannot tell a body that ended from a server that died.
        out.framing(q.version() == "HTTP/1.1");

        try {
            if(chosen->param_stream) chosen->param_stream(q, captured, out);
            else                     chosen->stream(q, out);
        }
        catch(...) {
            if(!out.started()) {
                response oops;

                oops.status(500).type("text/plain").body("internal error\n");

                noted_status = oops.status();
                noted_bytes = oops.body().size();

                s << oops.str(m_options.server_name) << std::flush;
            }

            // Otherwise there is nothing to say: the status went out long ago
            // and the client sees the close as a truncated body.  Rethrown
            // either way, so sys::server::on_error still learns of it.
            throw;
        }

        // A handler that produced nothing at all is a bug in the handler, and
        // a bare close would look like a crash.
        if(!out.started()) {
            response oops;

            oops.status(500).type("text/plain")
                .body("the handler produced no response\n");

            noted_status = oops.status();
            noted_bytes = oops.body().size();

            s << oops.str(m_options.server_name) << std::flush;
        }
        else {
            // **Only on this path.**  A handler that threw took the catch
            // above and was rethrown out of this function, so it never reaches
            // here and its body is never terminated -- which is exactly what
            // tells the client the response is unfinished.
            out.end();
        }

        return;
    }

    // Nothing has reached the socket yet, so a handler that throws can still be
    // answered -- which is the whole reason a response is accumulated rather
    // than streamed.
    //
    // Serialising it is inside the try as well, and that is not fussiness:
    // str() refuses a field a handler built that cannot be sent, and without
    // this the client would get a bare close, which is indistinguishable from
    // a crash.  A refused field is the server's fault and 500 is what says so.
    std::string answer;

    try {
        if(chosen && chosen->param_run) chosen->param_run(q, captured, r);
        else (chosen ? chosen->run : m_otherwise)(q, r);

        // **After the handler, because only then is there anything to
        // compare.**  A handler sets ETag or Last-Modified describing what it
        // produced; whether the client already has that is a question about
        // the pair, and nothing the handler should have to ask.
        //
        // Only for a safe method and only for a 200: a 404 with an ETag is not
        // a thing a client is holding, and turning a POST's answer into a 304
        // would be inventing a meaning RFC 9110 13.1 does not give it.
        if((q.method() == "GET" || q.method() == "HEAD") &&
           r.status() == 200 && not_modified(q, r)) {
            make_not_modified(r);
        }

        // After the conditional, because 13.1 orders them that way: a client
        // whose copy is current wants a 304 rather than a piece of what it
        // already has.
        if(q.method() == "GET" || q.method() == "HEAD") apply_range(q, r);

        noted_status = r.status();
        noted_bytes = head_only ? 0 : r.body().size();

        answer = head_only ? r.without_body(m_options.server_name)
                           : r.str(m_options.server_name);
    }
    catch(...) {
        response oops;

        oops.status(500).type("text/plain").body("internal error\n");

        noted_status = oops.status();
        noted_bytes = oops.body().size();

        s << oops.str(m_options.server_name) << std::flush;

        // Rethrown, so sys::server::on_error sees it: answering the client is
        // not the same as the failure having been dealt with.
        throw;
    }

    s << answer << std::flush;
}


// ---------------------------------------------------------- the async server

sys::task<void> server::async_responder::send(const response& r) {
    if(m_started)
        throw error("a responder sent a whole response after it had begun "
                    "streaming one");

    m_started = true;
    m_status = r.status();
    m_wrote = m_no_body ? 0 : r.body().size();

    // **A whole response carries its own length, so it can be followed.**
    // This used to serialise with str()'s default, which is close -- so every
    // route that could stream but answered whole shut the connection, and
    // jicuna's non-streaming completions did exactly that.  Found by pointing
    // curl at two of them and watching the second say close.
    m_persist = m_want_persist;

    co_await m_writer->write(m_no_body ? r.without_body(m_name, m_persist)
                                       : r.str(m_name, m_persist));
}

sys::task<void> server::async_responder::send_serialised(const std::string& wire) {
    if(m_started)
        throw error("a responder sent a whole response after it had begun "
                    "streaming one");

    m_started = true;

    co_await m_writer->write(wire);
}

void server::async_responder::framing(bool chunked, bool persist) {
    if(m_started)
        throw error("a responder was told how to frame a response it has "
                    "already begun");

    m_chunked = chunked;

    // Recorded, not resolved.  Whether the connection can carry another
    // request depends on how *this* response turns out to be framed, and that
    // is not known until the handler chooses between begin() and send():
    // a streamed body needs chunked to have an end, a whole one has a
    // Content-Length and needs nothing.
    m_want_persist = persist;
}

sys::task<void> server::async_responder::begin(const response& head) {
    if(m_started) throw error("a responder began a response twice");

    m_started = true;
    m_begun = true;
    m_status = head.status();

    // See responder::begin: a length the handler already knows beats chunking.
    const bool counted = head.fields().has("Content-Length");

    if(counted) m_chunked = false;

    // Only now: a streamed body is followable exactly when it has an end, and
    // it has one either from the chunked terminator or from a Content-Length.
    // framing() deliberately does not decide this.
    m_persist = m_want_persist && (m_chunked || counted);

    co_await m_writer->write(head.head(m_name, m_chunked, m_persist));

    // See responder::begin: a HEAD gets the head and stops there.
    if(m_no_body) m_ended = true;
}

sys::task<void> server::async_responder::write(const std::string& piece) {
    if(!m_started)
        throw error("a responder wrote a body piece before begin()");

    // A zero-length chunk is the terminator; see the note on the declaration.
    if(m_no_body || piece.empty()) co_return;

    m_wrote += piece.size();

    co_await m_writer->write(m_chunked ? chunk(piece) : piece);
}

sys::task<void> server::async_responder::end() {
    // **begun(), not started().**  send() also marks a responder started, and
    // a whole response has already ended -- terminating it again would put a
    // zero-length chunk after a body with a Content-Length, which the next
    // response on the connection would then be read as starting inside.
    //
    // That was live and invisible: the same bug that made send() say close
    // also guaranteed nothing came after the stray chunk to be corrupted by it.
    if(!m_begun || m_ended) co_return;

    m_ended = true;

    if(m_chunked) co_await m_writer->write(last_chunk());
}

server::server(async_t, unsigned short port, const std::string& host,
               const sys::tls_context& tls, const sys::server::policy& p,
               const options& o)
    : m_options(o),
      m_tls(!tls.empty()),
      m_async(true),
      m_request_timeout(p.io_timeout)
{
    m_otherwise = [](const Request&, response& r) {
        r.status(404).type("text/plain").body("not found\n");
    };

    m_transport.reset(new sys::server(
        sys::listener(port, host),
        sys::server::async_handler(
            [this](sys::server::connection& c, const sys::peer& from)
                -> sys::task<void> {
                co_await serve_async(c, from);
            }),
        tls, p));
}

void server::route(const std::string& method, const std::string& path,
                   async_stream_handler h)
{
    entry e;

    e.method = method;
    e.path = path;
    e.async_stream = std::move(h);

    compile_route(e);

    m_routes.push_back(std::move(e));
}

void server::route(const std::string& method, const std::string& path,
                   param_handler h)
{
    entry e;

    e.method = method;
    e.path = path;
    e.param_run = std::move(h);

    compile_route(e);

    m_routes.push_back(std::move(e));
}

void server::route(const std::string& method, const std::string& path,
                   param_stream_handler h)
{
    entry e;

    e.method = method;
    e.path = path;
    e.param_stream = std::move(h);

    compile_route(e);

    m_routes.push_back(std::move(e));
}

void server::route(const std::string& method, const std::string& path,
                   async_param_stream_handler h)
{
    entry e;

    e.method = method;
    e.path = path;
    e.async_param_stream = std::move(h);

    compile_route(e);

    m_routes.push_back(std::move(e));
}

namespace {

    /**
     * The request deadline, disarmed however the request ends.
     *
     * cancel() is called explicitly partway through, because a deadline on
     * *reading the request* must not still be running while a slow handler
     * produces the answer.  That call was here before this and was sufficient,
     * because every path that got past the read reached it.
     *
     * Keep-alive adds paths that do not.  A connection can now end *inside*
     * the read -- a client saying goodbye between requests -- and that is the
     * ordinary way a persistent connection finishes rather than an edge case.
     * A timer left behind there sits in the reactor holding a copy of the
     * token for the rest of its bound, once for every connection a client ever
     * walked away from.
     *
     * Hence a destructor, and an idempotent cancel() for the path that still
     * wants to disarm early.  Between them no timer outlives the request that
     * armed it on any path the reactor's thread takes, which is what keeps
     * sys::deadline's own warning -- that an uncancelled timer fires "into the
     * *next* operation on the same token" -- unreachable on a connection that
     * now *has* a next operation.
     *
     * The exception, and it is not a small one, is in cancel() below: a
     * destructor can run on a thread that must not touch the reactor, and
     * there the timer is abandoned rather than cancelled.
     */
    class armed_deadline {
    public:
        explicit armed_deadline(sys::reactor& r) : m_reactor(&r) {}

        ~armed_deadline() { cancel(); }

        armed_deadline(const armed_deadline&) = delete;
        armed_deadline& operator=(const armed_deadline&) = delete;

        /** Replaces whatever was armed before; seconds <= 0 arms nothing. */
        void arm(double seconds, sys::cancel_token t) {
            cancel();

            if(seconds > 0) {
                m_timer = sys::deadline(
                    *m_reactor,
                    std::chrono::duration_cast<std::chrono::nanoseconds>(
                        std::chrono::duration<double>(seconds)),
                    t);
            }
        }

        void cancel() {
            if(m_timer == sys::reactor::timer_token::none) return;

            // **Only ever from the reactor's own thread**, and this guard is
            // the whole reason a destructor here is safe at all.
            //
            // A destructor runs wherever the frame is destroyed, and one of
            // the paths that destroys this frame is a cancellation: stop()
            // ends a parked connection by requesting its token, and it does
            // that on the *calling* thread, so the coroutine unwinds there
            // while the reactor thread is still running a pass.
            // reactor::cancel() mutates two containers with no lock, so
            // cancelling from that unwind is a data race -- and the symptom is
            // heap corruption a long way from the cause, which is how this was
            // found rather than reasoned about.
            //
            // Abandoning the timer instead is safe and cheap: it fires later
            // into a token that has already been requested, and requesting a
            // requested token does nothing.  That is also exactly what the
            // code before this class did on the same path, by not cancelling
            // at all.
            if(m_reactor->on_reactor_thread()) m_reactor->cancel(m_timer);

            m_timer = sys::reactor::timer_token::none;
        }

    private:
        sys::reactor*             m_reactor;
        sys::reactor::timer_token m_timer = sys::reactor::timer_token::none;
    };

}

sys::task<void> server::serve_async(sys::server::connection& c,
                                    const sys::peer& from)
{
    // **Keep-alive, and why the blocking server does not get it.**
    //
    // A persistent connection spends most of its life idle, waiting for a
    // request that may never come.  In serve() that idle time would be a
    // *thread*: a handful of clients holding connections open would occupy
    // every worker in the pool and the server would stop accepting -- so
    // keep-alive there is a denial of service a server performs on itself.
    // Here an idle connection is a suspended coroutine and a registration in
    // the reactor.  It holds a descriptor and no thread.
    //
    // So this is something the asynchronous server can do and the blocking one
    // cannot, rather than a feature missing from the blocking one.  It is also
    // the first thing in this tree that is *only* worth having because of #4.
    std::size_t served = 0;

    while(co_await serve_request_async(c, from, served)) {
        ++served;
    }
}

sys::task<bool> server::serve_request_async(sys::server::connection& c,
                                            const sys::peer& from,
                                            std::size_t served)
{
    // What the access record will say.  Unlike the blocking half, nearly
    // everything here goes out through `out`, so the responder is the record
    // -- the exception is send_serialised(), which takes bytes somebody else
    // framed and therefore knows neither the status nor the body's length.
    int         noted_status = 0;
    std::size_t noted_bytes = 0;
    std::string noted_user;
    std::string noted_site;
    std::string noted_reason;

    /**
     * Suppress the access record entirely (#330).
     *
     * `serve_request_async` is called in a loop and writes one record per
     * *call*, not per request -- so the call that discovers the connection has
     * ended produces a record for a request that never happened. On six live
     * sites that was 105 of 117 408s: one per keepalive connection, which made
     * every ordinary visit look like it ended in a timeout.
     *
     * A status cannot express "nothing to report" -- that was the `"-" 0 0`
     * line, a status HTTP does not have -- so this is a flag rather than a
     * sentinel value.
     */
    bool noted_nothing = false;

    async_responder out(c.writer(), m_options.server_name, c.reactor(),
                        c.pool(), &c);

    // **The slow-loris bound.**  Every piece of this existed before and
    // nothing armed it: the connection is a coroutine carrying a token, the
    // token now ends a wait rather than merely marking it (#212), and a
    // deadline is a timer that requests one.  This is what uses them.
    //
    // Over the whole request read, not per operation -- which is the
    // difference from the blocking server's SO_RCVTIMEO, and is what makes a
    // client sending one octet every twenty-nine seconds a dropped connection
    // here and an indefinite one there.
    //
    // **Waiting for a request to start is a different question from reading
    // one, and they get different answers.**  Three of them:
    //
    //   a new connection, silent           initial_idle_timeout   5s
    //   a request, once it has started     io_timeout            30s
    //   a reused connection, between       idle_timeout          60s
    //
    // The middle one is the only one that is really a *request* timeout; the
    // other two bound silence at two points where silence means different
    // things.  A client that has just connected is about to speak, so five
    // seconds is generous.  A client that polls every fifteen seconds has a
    // perfectly good reason to be quiet, and a five second bound there would
    // hand it a new connection every time and make keep-alive an elaborate way
    // of changing nothing.
    //
    // Collapsing any two of these means one of them is wrong: an earlier draft
    // used a single timer per request and so applied the *idle* bound to the
    // whole of every request after the first, which gave a large second POST
    // five seconds where the first got thirty.
    armed_deadline limit(c.reactor());

    Request q;

    // Noted however this returns, including by throwing.  `out` is consulted
    // last: it holds the truth for every path that answered through it, and
    // the locals above cover the one that did not.
    struct noting {
        const server*         self;
        const Request*        q;
        const sys::peer*      from;
        const std::string*    user;
        const std::string*    host;
        const int*            status;
        const std::size_t*    bytes;
        const async_responder* out;
        const std::string*    reason;
        const bool*           nothing;

        ~noting() {
            // A connection that ended between requests is not a request.
            if(*nothing) return;

            const int st = out->status() != 0 ? out->status() : *status;
            const std::size_t n = out->status() != 0 ? out->wrote() : *bytes;

            self->note(*q, *from, *user, *host, st, n, *reason);
        }
    } note_on_exit{ this, &q, &from, &noted_user, &noted_site, &noted_status,
                    &noted_bytes, &out, &noted_reason, &noted_nothing };

    // **co_await cannot appear in a catch handler.**  That is a language rule,
    // not a limitation of anything here, and it shapes every error path below:
    // the failure is recorded, the catch ends, and the answer is written
    // afterwards.  The blocking serve() writes from inside its catch, which
    // reads more directly and is not available here.
    std::string bad;

    // Separate from `bad`, because three different cases set that string and
    // only the unreadable-message one has a status of its own (#361). The
    // other two -- a bad target, a bad authority -- are bad requests and stay
    // 400 by this default.
    int bad_status = 400;

    try {
        // Phase one: nothing has arrived yet, so this is silence rather than a
        // slow request, and which silence it is depends on whether this
        // connection has ever been used.
        //
        // fill() rather than sys::readable() on the descriptor, because for a
        // TLS connection those are **different questions** -- the socket can be
        // ready with a record that yields no plaintext, and plaintext can be
        // waiting with the socket quiet.  async_tls answers the one that
        // matters and readable() would answer the other.
        if(c.reader().buffered() == 0) {
            armed_deadline idle(c.reactor());

            idle.arm(served == 0 ? m_options.initial_idle_timeout
                                 : m_options.idle_timeout,
                     c.token());

            // The answer is deliberately dropped.  read_head_if_any below is
            // the single place that decides what an ended connection means,
            // and two places deciding that is how they come to disagree.
            (void) co_await c.reader().fill();
        }

        // Phase two: something is here, so from now on this is a request being
        // read and the request bound applies -- the same one the first request
        // on the connection got, reset per request the way a fresh connection
        // would have got it.
        limit.arm(m_request_timeout, c.token());

        // **The polite goodbye**, which a closing server never had to know
        // about: a peer that shuts the connection between requests has not
        // sent a broken message, it has finished.  read_head would call that
        // a head that ended after zero octets and this would answer 400 down
        // a socket that is already gone.
        std::string head;

        if(!co_await util::http::read_head_if_any(c.reader(),
                                                  m_options.max_head, head)) {
            // **Only when nothing was ever served on this connection.**
            //
            // `served == 0` is somebody knocking: connected, said nothing,
            // went away. Apache records that as a 408 and so does this, which
            // is what #313 was for.
            //
            // `served > 0` is the case the comment above describes -- the peer
            // *has finished* -- and a connection that has finished is not a
            // timeout. Apache writes nothing at all, and writing something put
            // one spurious 408 on every keepalive connection: 6.7% of all
            // traffic here against 0.27% of Apache's, on the same sites.
            if(served == 0) noted_status = 408;
            else            noted_nothing = true;

            co_return false;
        }

        // Read on the reactor's thread, because that is where the descriptor
        // is.  **Parsed on a worker**, because it is not: parsing a head of
        // eight fields measures at 59us, and every microsecond of it is a
        // microsecond no other connection is being dispatched.  The hop costs
        // 5.85us round trip, so it pays for itself at about one field.
        //
        // read_head and parse_request_head were already separate -- the
        // RFC-grammar work split framing from parsing for its own reasons --
        // so this is a hop between two calls that already existed.
        co_await sys::on_pool(c.pool());

        q = util::http::parse_request_head(head);

        co_await sys::on_reactor(c.reactor());

        // RFC 9110 10.1.1.  curl sends this for any POST over about a
        // kilobyte and then waits for it; a server that ignores it makes
        // every such client wait out its own timeout before sending the body.
        if(util::http::fold(q.fields().get("Expect")) == "100-continue")
            co_await c.writer().write("HTTP/1.1 100 Continue\r\n\r\n");

        // **Read whole, which is also what leaves the connection at a message
        // boundary.**  A body this did not consume would still be in the
        // reader, and the next read_head would parse the client's leftover
        // octets as a request line -- which is the smuggle, arriving by way
        // of a server that simply forgot to finish reading.
        q.set_body(co_await util::http::read_body(c.reader(), q.body_framing(),
                                                  q.content_length(),
                                                  m_options.max_body));
    }
    catch(util::http::error& e) {
        // A message this cannot read at all.  Answer, so a client learns
        // something rather than seeing a bare close, and stop.
        //
        // 431 for a head over the cap and 413 for a body over it, carried on
        // the exception (#361). Both are well-formed messages larger than
        // this server will read, which is a different thing to tell a client
        // than "that was nonsense" -- 413 means "the same request, smaller".
        bad = UNFRAMABLE;
        bad_status = e.status();

        m_transport->report(e, from);
    }
    catch(sys::cancelled&) {
        // The deadline, or a shutdown.  Nothing is sent: the client has not
        // finished asking, and a 408 down a connection whose peer is still
        // mid-request is as likely to be missed as read.  The connection
        // closes when this returns.
        //
        // **Recorded the same way the clean close is** (#330). This path used
        // to fall out with the status unset, which wrote `"-" 0 0` -- 41 lines
        // in under two hours, each claiming a request whose status is a number
        // HTTP does not have. The comment on the 408 above said that bug was
        // fixed; only the other path was.
        //
        // A timed-out silence and a closed silence are the same event to an
        // operator, so they get the same line. The limitation worth naming:
        // a *second* request that begins and then stalls also lands here, and
        // is now silent rather than mislabelled -- `served` cannot tell it
        // from an idle connection. Silence is the better of the two, and a
        // third discriminator is not worth inventing on this evidence.
        if(served == 0) noted_status = 408;
        else            noted_nothing = true;

        co_return false;
    }

    // In hand.  A handler that takes a long time to answer is a different
    // question, and leaving this armed would turn a slow reply into a dropped
    // connection.
    limit.cancel();

    // **Every 400 closes, and the framing ones have to.**  Where this message
    // ended is exactly what failed, so where the next one starts is not
    // something this can claim to know either -- reading on would mean taking
    // whatever the client put there as a request, which is the smuggle.
    //
    // A bad request-target is a well-framed message and could be answered on a
    // connection that continues.  It is not, because one rule is easier to be
    // sure of than two, and a client sending one is not in a conversation
    // worth the saved handshake.
    if(!bad.empty()) {
        response r;

        r.status(bad_status).type("text/plain").body(bad);

        co_await out.send(r);

        co_return false;
    }

    std::string path;

    if(!path_of(q.target(), path, bad)) {
        response r;

        r.status(400).type("text/plain").body(bad);

        // See the blocking half: #312, and the same reason.
        noted_reason = bad;

        co_await out.send(r);

        co_return false;
    }

    // See the blocking half.
    if(!authority_of(q, noted_site, bad)) {
        response r;

        r.status(400).type("text/plain").body(bad);

        noted_reason = bad;

        co_await out.send(r);

        co_return false;
    }

    // **Before protect()**, so a 429 is reachable without credentials.  A
    // rate limit that only applied to requests which got past authentication
    // would be no protection for the thing most worth protecting.
    {
        response slow;

        if(!within_rate(from, slow)) {
            co_await out.send(slow);

            co_return true;
        }
    }

    // **Before the guards, after the limiter.**
    //
    // Before, because `Basic` is base64 and a 401 on a plaintext port asks for
    // a password anyone on the path can read -- redirecting first means the
    // challenge only ever goes out over TLS.  After the limiter, so a flood
    // still meets the cheap defence before this one.
    //
    // Before routing too, so this does not depend on the target existing: a
    // 404 over cleartext would be a worse answer than a redirect to the same
    // path over TLS, and an attacker could otherwise map the site on port 80.
    {
        const redirect r = redirected(from, noted_site, q.target());

        if(r.what == redirect::answer::upgrade) {
            response upgrade;

        // RFC 9110 15.5.22 requires an Upgrade field on a 426, and 7.8
        // requires an "Upgrade" connection option beside it so an
        // intermediary does not forward a hop-by-hop field.  `close` rides in
        // the same list because this connection has nothing further to do:
        // whatever the client upgrades to, it will not be answered here.
        //
        // No client acts on the invitation -- RFC 2817's in-band TLS upgrade
        // was never implemented by a browser, and this library's own client
        // ignores Upgrade too.  The refusal is the point; the field is what
        // makes the refusal say something true.
            upgrade.status(426)
                   .field("Upgrade", "TLS/1.0, HTTP/1.1")
                   .field("Connection", "Upgrade, close");

            noted_status = upgrade.status();
            noted_bytes = upgrade.body().size();

            co_await out.send(upgrade);

            co_return false;
        }

        if(r.what == redirect::answer::moved) {
            response moved;

            moved.status(301).field("Location", r.where);

            noted_status = moved.status();
            noted_bytes = moved.body().size();

            co_await out.send(moved);

            // false, not true: the connection does not continue.  A client
            // told to go elsewhere has no reason to send a second request
            // here, and keeping the connection open for one would hold a slot
            // for a conversation that is over.
            co_return false;
        }
    }

    // **Before routing**, so a protected path that does not exist answers 401
    // rather than 404.  Routing first would make the status a directory
    // listing for anyone willing to ask twice.
    {
        response denied;

        // **On the pool, because verifying a password is Argon2id** (#331).
        //
        // Everything from the hop back at the top of this function to the
        // handler dispatch below runs on the reactor, and this is the one
        // thing in that span with an unbounded cost attached: the verifier is
        // a deliberately slow hash, and on the reactor it stalls every other
        // connection for its duration.
        //
        // Measured before this hop existed, with four workers idle:
        //
        //     plain GET, baseline                 ~3ms
        //     one authenticated request           137ms
        //     plain GET, 4 auth requests running  524ms
        //
        // And the cost is not the authenticated user's to pay: a wrong
        // password costs the same as a right one by design -- `credentials`
        // hashes a decoy for an unknown user so that an unknown user cannot
        // be told apart from a known one -- so an unauthenticated attacker
        // sets the reactor's workload at about seven requests a second.
        //
        // **Only when there is a guard**, so an ordinary request keeps its two
        // hops rather than four. guard_for() is the same lookup
        // allowed_through does first, and it is a lookup rather than work.
        const bool guarded = guard_for(path, noted_site) != 0;

        if(guarded) co_await sys::on_pool(c.pool());

        const bool through =
            allowed_through(q, path, noted_site, denied, noted_user);

        // Back before anything is written: the writer belongs to the reactor,
        // and send() from a pool thread would be the bug this is fixing with
        // the sides swapped.
        if(guarded) co_await sys::on_reactor(c.reactor());

        if(!through) {
            co_await out.send(denied);

            co_return false;
        }
    }

    params captured;
    std::vector<std::string> allowed;

    const entry* chosen = route_for(q.method(), path, noted_site, captured, allowed);

    if(chosen == 0 && !allowed.empty()) {
        response r;

        method_not_allowed(r, q.method(), allowed);

        co_await out.send(r);

        co_return false;
    }

    // A route registered for the blocking streaming handler cannot run here:
    // responder writes to a socketstream and there is not one.  Refused where
    // it is reached rather than where it was registered, so one route table
    // can be built for both modes.
    // As above, the other way round: refused only when there is no suspending
    // handler on the same route.
    if(chosen && (chosen->stream || chosen->param_stream) &&
       !(chosen->async_stream || chosen->async_param_stream)) {
        response oops;

        oops.status(500).type("text/plain")
            .body("that route has a blocking streaming handler and this "
                  "server is asynchronous\n");

        co_await out.send(oops);

        co_return false;
    }

    if(chosen && (chosen->async_stream || chosen->async_param_stream)) {
        // Chunked needs an HTTP/1.1 client; anything older gets the close, and
        // gets it as the framing rather than as an afterthought.
        const bool can_chunk = q.version() == "HTTP/1.1";

        // Note what this does *not* ask: whether the body can be framed so
        // that something may follow it.  framing() is the one place that
        // reconciles the two, and out.persist() below is its answer -- so
        // there is a single place to be wrong rather than two that must agree.
        const bool persist = m_options.keep_alive &&
                             util::http::persistent(q) &&
                             served + 1 < m_options.max_requests;

        out.framing(can_chunk, persist);

        if(q.method() == "HEAD") out.suppress_body();

        // Held rather than rethrown with a bare `throw;` outside the catch:
        // by then there is no exception in flight and a bare throw calls
        // std::terminate.  That is the sharp edge the co_await-in-a-catch rule
        // creates, and it is a crash rather than a diagnostic.
        std::exception_ptr threw;

        try {
            if(chosen->async_param_stream)
                co_await chosen->async_param_stream(q, captured, out);
            else
                co_await chosen->async_stream(q, out);
        }
        catch(...) {
            threw = std::current_exception();
        }

        // **Snapshot before anything below sends a 500**, because send() marks
        // the responder started too -- and a 500 is a whole Content-Length
        // response that says close, not a streamed body that can be continued
        // from.  Conflating the two would keep a connection open after telling
        // the client it was closing.
        const bool streamed = out.started();

        if(threw && !out.started()) {
            response oops;

            oops.status(500).type("text/plain").body("internal error\n");

            co_await out.send(oops);
        }

        // A handler that produced nothing at all is a bug in the handler, and
        // a bare close would look like a crash.
        if(!threw && !out.started()) {
            response oops;

            oops.status(500).type("text/plain")
                .body("the handler produced no response\n");

            co_await out.send(oops);
        }

        // Terminated only when the handler returned.  A handler that failed
        // leaves the body unfinished on purpose: the status left long ago and
        // cannot be taken back, so the one thing still available to say "this
        // is not the whole response" is to not write the terminator.
        if(!threw && streamed) co_await out.end();

        // Rethrown so sys::server::on_error still learns of it.  Once begin()
        // has gone out there is nothing to *say* -- which is what responder
        // gave up in #200 and is no different here.
        if(threw) std::rethrow_exception(threw);

        // And now a streaming response can be followed by another request,
        // which is what the terminating chunk bought.  Asked of the responder
        // rather than recomputed: it is what actually went out on the wire.
        co_return streamed && out.persist();
    }

    // The buffered case, and the common one.  **The handler is not a
    // coroutine**: it fills a response and cannot suspend, so the same handler
    // runs on both servers -- which is what lets the two be compared on one
    // route table.
    // **The handler and the serialisation, on a worker.**
    //
    // The parsing and serialising are the *floor*, and they are measurable:
    // a head of eight fields parses in 59us and a response of ten fields
    // serialises in 52us, because str() checks every field against the
    // grammar on the way out.  That is 111us on the reactor's thread for a
    // handler that does nothing at all, against 5.85us for a hop round trip.
    //
    // **But the handler is the reason.**  A buffered handler is arbitrary
    // code: a file server reads a file, an application server queries
    // something, a template gets rendered.  That is milliseconds, not
    // microseconds -- and without this hop every one of them runs on the one
    // thread that dispatches every other connection, so a single handler
    // reading a slow disk stops the whole server for as long as it takes.
    //
    // The microseconds justify the hop for a trivial handler.  The
    // milliseconds are why it matters.
    //
    // A *streaming* handler is not hopped, above: it does its own writing, so
    // it has to be where the writer is, and a handler that wants the pool for
    // part of its work can co_await on_pool itself.
    //
    // With policy::threads == 0 the queue runs a job on the thread that posted
    // it, so all of this is inline and a serial server pays nothing.
    co_await sys::on_pool(c.pool());

    response r;

    std::exception_ptr threw;

    try {
        if(chosen && chosen->param_run) chosen->param_run(q, captured, r);
        else (chosen ? chosen->run : m_otherwise)(q, r);

        // **After the handler, because only then is there anything to
        // compare.**  A handler sets ETag or Last-Modified describing what it
        // produced; whether the client already has that is a question about
        // the pair, and nothing the handler should have to ask.
        //
        // Only for a safe method and only for a 200: a 404 with an ETag is not
        // a thing a client is holding, and turning a POST's answer into a 304
        // would be inventing a meaning RFC 9110 13.1 does not give it.
        if((q.method() == "GET" || q.method() == "HEAD") &&
           r.status() == 200 && not_modified(q, r)) {
            make_not_modified(r);
        }

        // After the conditional, because 13.1 orders them that way: a client
        // whose copy is current wants a 304 rather than a piece of what it
        // already has.
        if(q.method() == "GET" || q.method() == "HEAD") apply_range(q, r);
    }
    catch(...) {
        threw = std::current_exception();
    }

    // **Decided from the request, then offered to the handler.**  The request
    // says whether the client is willing; max_requests says whether this
    // connection has had its share; and a handler that set its own
    // `Connection: close` overrides both, because it may know something about
    // what it just sent that this does not.
    //
    // The decision has to be made here rather than after the write, because it
    // is a field in the very response being serialised: a server that closed a
    // connection it had just told the client to keep is worse than one that
    // never offered.
    bool persist = m_options.keep_alive &&
                   util::http::persistent(q) &&
                   served + 1 < m_options.max_requests;

    if(persist && util::http::connection_close(r.fields())) persist = false;

    // Serialised here, on the worker, rather than as the argument to write()
    // on the reactor -- which is what it was, and is the half of this that is
    // easy to miss.
    std::string wire;

    if(!threw) {
        wire = q.method() == "HEAD"
               ? r.without_body(m_options.server_name, persist)
               : r.str(m_options.server_name, persist);
    }

    co_await sys::on_reactor(c.reactor());

    if(threw) {
        response oops;

        oops.status(500).type("text/plain").body("internal error\n");

        co_await out.send(oops);

        std::rethrow_exception(threw);
    }

    noted_status = r.status();
    noted_bytes = q.method() == "HEAD" ? 0 : r.body().size();

    co_await out.send_serialised(wire);

    co_return persist;
}

}
}
}
