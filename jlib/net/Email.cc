/* -*- mode: C++ c-basic-offset: 4 -*-
 *
 * Copyright (c) 1999 Joey Yandle <xoloki@gmail.com>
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
 *
 */

#include <jlib/net/net.hh>
#include <jlib/util/content_type.hh>
#include <jlib/util/encoded_word.hh>
#include <jlib/util/encoding.hh>

#include <jlib/sys/sys.hh>

#include <jlib/util/Date.hh>
#include <jlib/util/abnf.hh>
#include <jlib/util/rfc3986.hh>
#include <jlib/util/util.hh>

#include <iomanip>
#include <sstream>
#include <algorithm>

namespace jlib {
    namespace net {

        Email::Email(const std::string& is) {
            create(is);
        }

        void Email::create(const std::string& is) {
            create(is, 0);
        }

        void Email::create(const std::string& is, unsigned int depth) {
            m_raw = is;
            m_headers.parse(m_raw);

            // Where the text begins, which is the end if there is none.
            const std::string::size_type header_end = m_headers.length();

            parse_received();
            
            // sanitize headers
            if(find("CONTENT-TYPE") == "" ) {
                set("Content-Type","text/plain");
            }

            std::string type = find("CONTENT-TYPE");

            // icontains(type, "multipart") used to be the test, so a
            // Content-Type of text/plain; name="multipart.txt" was a multipart
            // message.  is() compares the type, not the header.
            util::content_type ctype;

            try {
                ctype = util::content_type::parse(type);
            }
            catch(util::content_type::exception&) {
                // An unreadable Content-Type is text/plain, which is what
                // RFC 2045 5.2 says to do with one that is missing, and is
                // what the sanitizing above already assumes.
            }

            const std::string bound = ctype.get("boundary");

            if(depth < MAX_DEPTH && ctype.is("multipart") && !bound.empty()) {
                // The boundary used to be found by splitting the header on
                // ";" -- which splits inside a quoted value, so boundary="a;b"
                // came out as boundary="a -- and then asking util::slice for
                // what lay between the quotes, which returns its whole input
                // when there are none.  Neither failure was visible: the
                // message simply did not split into its parts, so an
                // attachment went missing or the body was shown as one.
                //
                // The split is RFC 2046 5.1.1 now, rather than a search for
                // "--" + bound.  It is the leading CRLF belonging to the
                // delimiter that this gets right and the old loop did not.
                for(std::string& part : util::split_multipart(m_raw.substr(header_end),
                                                             bound)) {
                    Email child;
                    child.create(part, depth + 1);
                    m_attach.push_back(std::move(child));
                }
            }
            else if(depth < MAX_DEPTH && ctype.is("message", "rfc822")) {
                // The two empty branches that used to sit beside this one
                // tested for "message" and then for "message/digest", which is
                // not a media type -- the digest is multipart/digest, and it
                // is handled by the multipart branch above.
                Email child;
                child.create(m_raw.substr(header_end), depth + 1);
                m_attach.push_back(std::move(child));
            }
            else {
                // **A mechanism is a token, so it is compared and not
                // searched for.**  RFC 2045 6.1 writes
                //
                //     mechanism := "7bit" / "8bit" / "binary" /
                //                  "quoted-printable" / "base64" /
                //                  ietf-token / x-token
                //
                // and this used to ask whether "BASE64" appeared *anywhere*
                // in the value, so `x-not-base64` -- a legal x-token, and the
                // obvious spelling for "deliberately not base64" -- decoded
                // as base64.  Trimmed as well as upper-cased: the token is
                // case-insensitive and folding leaves whitespace around it.
                const std::string encoding =
                    jlib::util::upper(jlib::util::trim(
                        find("CONTENT-TRANSFER-ENCODING")));

                if(encoding == "BASE64") {
                    m_data = jlib::util::base64::decode(m_raw.substr(header_end));
                }
                else if(encoding == "QUOTED-PRINTABLE") {
                    m_data = jlib::util::qp::decode(m_raw.substr(header_end));
                }
                else {
                    m_data = m_raw.substr(header_end);
                }
            }
        }

        
        std::vector<Email>& Email::attach() {
            return m_attach;
        }

        void Email::build() {
            build_mime(m_raw, *this);
        }

        std::string Email::operator[](const std::string& key) const {
            return m_headers[key];
        }

        std::string Email::text(const std::string& key) const {
            return m_headers.text(key);
        }

        std::vector<mailbox> Email::mailboxes(const std::string& key) const {
            const std::string field = m_headers[key];

            return field.empty() ? std::vector<mailbox>() : mailbox::parse_header(field, lenient());
        }

        void Email::set(const std::string& key,std::string val) {
            //std::multimap<std::string,std::string>::const_iterator i = m_headers.lower_bound(key);
            m_headers.set(key,val);
        }

        void Email::add(const std::string& key,std::string val) {
            m_headers.add(key,val);
        }

        namespace {

            /** Built on first use, as in util/URL.cc. */
            const util::abnf::grammar& uri_grammar() {
                static util::abnf::grammar g = [] {
                    util::abnf::grammar g =
                        util::abnf::compile(util::rfc3986::URI_GRAMMAR);
                    g.check();

                    return g;
                }();

                return g;
            }

            /**
             * The first dotted quad in a line, or "" -- the grammar deciding.
             *
             * This was a POSIX regex, `([[:digit:]]{1,3}\.){3}[[:digit:]]{1,3}`
             * in effect, which accepts 999.999.999.999 and finds "026.10.01.12"
             * inside a timestamp.  RFC 3986 has the production, and
             * rfc3986.hh keeps IPv4address in the grammar *unreferenced* for
             * exactly this -- "so that a caller holding a host can ask whether
             * it is a dotted quad".  This is that caller.
             *
             * try_parse matches the whole input, so the scan is here: take
             * each maximal run of digits and dots and ask the grammar about
             * it.  A run like "1.2.3.4.5" is rejected entire rather than
             * having "1.2.3.4" picked out of its front, which is what the
             * regex did.
             */
            std::string first_dotted_quad(const std::string& line) {
                const util::abnf::rule& ip = uri_grammar().at("IPv4address");

                std::string::size_type i = 0;

                while(i < line.size()) {
                    if(!std::isdigit(static_cast<unsigned char>(line[i]))) {
                        i++;
                        continue;
                    }

                    std::string::size_type j = i;

                    while(j < line.size() &&
                          (std::isdigit(static_cast<unsigned char>(line[j])) || line[j] == '.')) {
                        j++;
                    }

                    const std::string run = line.substr(i, j - i);

                    if(ip.try_parse(run))
                        return run;

                    i = j;
                }

                return "";
            }

        }

        std::string Email::get_received_ip() const {
            // Traversal unchanged: the newest Received is first, so walking
            // back reaches the originating hop, and a line whose first quad
            // is reserved is skipped whole rather than searched further.
            std::vector<std::string>::const_reverse_iterator r = m_received.rbegin();

            std::string found;

            while(r != m_received.rend()) {
                found = first_dotted_quad(*r);

                if(!found.empty() && !is_reserved(found))
                    return found;

                r++;
            }

            return "";
        }

        bool Email::is(const std::string& type) const {
            // A whole-component comparison.  This used to be find() != npos
            // over the entire lowercased header, so is("text") was true for
            // application/x-latext, and true for any multipart whose boundary
            // happened to contain the letters "text" -- which is to say, true
            // for a message whose boundary the sender chose.
            const std::string::size_type slash = type.find('/');

            try {
                const util::content_type c = util::content_type::parse(find("CONTENT-TYPE"));

                if(slash == type.npos) return c.is(type);

                return c.is(type.substr(0, slash), type.substr(slash + 1));
            }
            catch(util::content_type::exception&) {
                return false;
            }
        }

        void Email::parse_received() {
            m_received.clear();
            // Only the first ones, up to where another header comes.  Each
            // server puts its own at the top, so one that is further down may
            // have been there when the mail was sent, and is whatever the
            // sender likes.  For all of them there is headers().all().
            const auto is = [](const jlib::util::Headers::field& f) { return jlib::util::iequals(f.name, "Received"); };

            for(auto i = std::find_if(m_headers.begin(), m_headers.end(), is); i != m_headers.end() && is(*i); i++)
                m_received.push_back(i->value());
        }

        namespace {

            /**
             * A parameter for somebody to read.  RFC 2231 says which charset it
             * is in.  RFC 2047 5 says that an encoded word may not be in one,
             * and there is a great deal of mail that has it there.
             */
            std::string shown(const util::content_type& c, const char* name) {
                const std::string known = util::encoding::named(c.charset_of(name));

                return known.empty() ? util::rfc2047::text(c.get(name)) : util::encoding::to_utf8(c.get(name), known);
            }

        }

        std::string Email::get_name() const {
            // The old version matched a piece that *began* with "name=", so a
            // parameter written with a space before it was invisible, and it
            // read the value with util::slice, which hands back its whole
            // input when the quotes are not there.  RFC 2231's filename*= form
            // -- which is how any name with a non-ASCII character in it
            // arrives -- it did not know about at all.
            try {
                return shown(util::content_type::parse(find("CONTENT-TYPE")), "name");
            }
            catch(util::content_type::exception&) {
                return std::string();
            }
        }

        std::string Email::get_filename() const {
            // Content-Disposition, RFC 2183, and the same grammar -- the
            // disposition type is a token with the parameter syntax of
            // RFC 2045 after it.
            try {
                const std::string name =
                    shown(util::content_type::parse_disposition(find("CONTENT-DISPOSITION")), "filename");

                if(!name.empty()) return name;
            }
            catch(util::content_type::exception&) {
            }

            // Falling back to Content-Type's "name" is new.  Every mail client
            // does it, because plenty of senders put the attachment's name
            // there and nowhere else, and an attachment that displays with no
            // name is the whole of what this function is for.
            return get_name();
        }

    }
}

