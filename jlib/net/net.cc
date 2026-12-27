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
#include <jlib/net/address.hh>

#include <jlib/sys/sys.hh>
#include <jlib/sys/socketstream.hh>
#include <jlib/sys/sslstream.hh>

#include <jlib/util/util.hh>

#include <sstream>
#include <algorithm>

#include <cctype>

#include <arpa/inet.h>


#ifdef HAVE_CONFIG_H
#include <config.h>
#endif


namespace jlib {
    namespace net {

        std::string dot_stuff(std::string data) {
            // RFC 5321 4.5.2.  Every line that begins with "." gets another,
            // including the first, because "the first line of the body" is
            // still a line.
            //
            // This used to do something else entirely: it searched the body
            // for the terminator "\r\n.\r\n" and rewrote it as "\r\n. \r\n",
            // inserting a *space* into the message.  That is transparency
            // backwards -- it silently altered the sender's content, and it
            // did nothing at all for a line like ".signature" that does not
            // happen to be a lone dot, which is the case the mechanism exists
            // for.  Such a line ended the DATA command early and the rest of
            // the message was fed to the server as SMTP commands.
            std::string::size_type p = 0;

            while(p < data.size()) {
                if(data[p] == '.') {
                    data.insert(p, 1, '.');
                    p++;
                }

                const std::string::size_type nl = data.find("\r\n", p);
                if(nl == data.npos) break;

                p = nl + 2;
            }

            return data;
        }

        std::string dot_unstuff(std::string data) {
            std::string::size_type p = 0;

            while(p < data.size()) {
                if(data[p] == '.') {
                    data.erase(p, 1);
                }

                const std::string::size_type nl = data.find("\r\n", p);
                if(nl == data.npos) break;

                p = nl + 2;
            }

            return data;
        }

        bool same_address(const std::string& p_addr1, const std::string& p_addr2) {
            // An address that could not be read is not the same as anything,
            // and that includes another address that could not be read.
            //
            // This used to extract both sides, uppercase them, and compare.
            // extract_address returned "" for anything with no @ in it, so
            // both sides came back empty and equal: same_address("Joe Yandle",
            // "Bob Smith") was true, and so was same_address("", "garbage").
            // A function whose whole job is "is this the same person" answered
            // yes for two different people whenever it failed to read either
            // of them, silently, which in a mail client is a misfiled message
            // or a reply sent to the wrong recipient.
            try {
                const std::string a = mailbox::parse(p_addr1, lenient()).addr().str();
                const std::string b = mailbox::parse(p_addr2, lenient()).addr().str();

                // Case folding across the whole address, local part included.
                // RFC 5321 2.4 reserves the local part's case for the
                // receiving host, but that binds relays; jlib is a user agent,
                // every major provider folds, and a client that thought
                // Joe@x.com and joe@x.com were two people would be wrong about
                // every one of them.
                return util::iequals(a, b);
            }
            catch(address::exception&) {
                return false;
            }
        }

        std::string extract_address(const std::string& p_addr) {
            // The convenient spelling of
            // mailbox::parse(s, lenient()).addr().str(), which is what most
            // callers want and all this ever tried to be.
            //
            // It throws now.  Returning "" to mean "I could not read that" is
            // what let same_address decide two strangers were the same person,
            // and a silent empty string in a To: header is a message that goes
            // nowhere with no indication of why.
            return mailbox::parse(p_addr, lenient()).addr().str();
        }

        void build_mime(std::string& data, net::Email& email, bool is_recurse) {
            //cout << "build_mime()"<<endl;
            std::string content_type = email["CONTENT-TYPE"];
            std::string encoding = email["CONTENT-TRANSFER-ENCODING"];

            if(!is_recurse)
                data.clear();

            data += email.headers().str();

            if(!is_recurse && !email.headers().has("MIME-Version"))
                data += "MIME-Version: 1.0\n";

            if(!util::icontains(content_type,"multipart/mixed")) {
                //cout << "!mulitpart"<<endl;
                //data += ("Content-Type: "+content_type+"\n");
                //if(encoding != "") data += ("Content-Transfer-Encoding: "+encoding+"\n");
                data += "\n";
                
                if(encoding == "" || util::icontains(encoding,"7bit") || util::icontains(encoding,"8bit")) {
                    //cout << "7bit encoding"<<endl;
                    data += email.data();
                    //cout << "data = "<< email.data() << endl;
                }
                else if(util::icontains(encoding, "quoted-printable")) {
                    // This used to append the body unencoded while the header
                    // said quoted-printable, so a message with a high byte in
                    // it was declared to be one thing and sent as another.
                    // qp::encode was an empty stub at the time, which is why.
                    data += util::qp::encode(email.data());
                }
                else if(util::icontains(encoding, "base64")) {
                    // RFC 2045 6.8: base64 in a MIME body is broken into
                    // lines of at most 76 characters.  base64::encode no
                    // longer wraps by default, because the other two callers
                    // -- an SMTP AUTH token and an RFC 2047 encoded word --
                    // are both broken by a line break in the middle.  This one
                    // wants it, so it asks.
                    data += util::base64::encode(email.data(), 76);
                }
                else {
                    throw exception("error in net::build_mime(): unknown content-transfer-encoding '"+encoding+"'");
                }
            }
            else {
                //cout << "mulitpart"<<endl;
                //std::string bound = util::string_value(rand())+"jlib"+util::string_value(rand());
                std::string bound = util::slice(content_type,"\"","\"");
                data += "\n";
                data += "This is a multi-part message in MIME format.\n\n";
                
                for(std::string::size_type i = 0; i < email.attach().size(); i++) {
                    data += ("--"+bound+"\n");
                    build_mime(data,email.attach()[i],true);
                    if(data[data.length()-1] != '\n') {
                        data += "\n";
                    }
                    if(data[data.length()-2] != '\n') {
                        data += "\n";
                    }
                }
                /* put closing boundary */
                data += ("--" + bound + "--\n\n");
            }    
        }

        long get_ip_val(const std::string& addr) {
            return inet_addr(addr.c_str());
        }

        bool is_reserved(const std::string& ip) {
            long twf_ip   = htonl(0x0a000000);
            long twf_mask = htonl(0xff000000);
            long twy_ip   = htonl(0xac100000);
            long twy_mask = htonl(0xfff00000);
            long sxt_ip   = htonl(0xc0a80000);
            long sxt_mask = htonl(0xffff0000);
            
            long loop_ip   = htonl(0x7f000000);
            long loop_mask = htonl(0xff000000);

            long pass_ip = get_ip_val(ip);
            
            return ((pass_ip & twf_mask) == (twf_ip & twf_mask) ||
                    (pass_ip & twy_mask) == (twy_ip & twy_mask) ||
                    (pass_ip & loop_mask) == (loop_ip & loop_mask) ||
                    (pass_ip & sxt_mask) == (sxt_ip & sxt_mask) );
        }


        namespace smtp {

            std::vector<std::string> parse(const std::string& field) {
                // RFC 5322's address-list, rather than the excise-then-split
                // this used to be.  That version cut everything between the
                // first quote and the last, so two quoted display names in one
                // header took the text between them with them, and it split on
                // every comma including the ones inside a display name -- so
                // "Yandle, Joseph" <joey@x.com> became two recipients, one of
                // them undeliverable.
                std::vector<std::string> ret;

                for(const mailbox& m : mailbox::parse_list(field, lenient())) {
                    ret.push_back(m.addr().str());
                }

                return ret;
            }


            void handshake(sys::socketstream& stream, const std::string& data, const std::string& ok) {
                if(getenv("JLIB_NET_DEBUG"))
                    std::cerr << "SMTP << "<<data<<std::endl;
                stream << data << "\r\n" << std::flush;
                std::string buf;
                sys::getline(stream, buf);
                
                if(getenv("JLIB_NET_DEBUG"))
                    std::cerr << "SMTP >> "<<buf<<std::endl;

                if(buf.find(ok) != 0) {
                    stream.close();
                    throw exception(buf);
                }
            }
            
            //void send(const std::string& mail, const std::string& rcpt, const std::string& data, 
            //std::string host, const unsigned int port) {

            /** By value deliberately: data is modified in place and returned. */
            std::string convert_to_crlf(std::string data) {
                std::string::size_type p = 0, i;
                while( (i=data.find("\n",p)) != std::string::npos ) {
                    if(i == 0 || data[i-1] != '\r') {
                        data.insert(i,1,'\r');
                        i++;
                    }
                    p = i+1;
                }
                return data;
            }

            void send(const std::string& mail, const std::string& rcpt, const std::string& data, sys::socketstream& stream);
            void finish(const std::string& mail, const std::string& rcpt, const std::string& data, sys::socketstream& stream);

            void send(const std::string& mail, const std::string& rcpt, const std::string& data, const std::string& host, unsigned int port) {
                sys::socketstream stream(host, port);
                send(mail, rcpt, data, stream);
            }

            void send_ssl(const std::string& mail, const std::string& rcpt, const std::string& data, const std::string& host, unsigned int port) {
                sys::sslstream stream(host, port);
                send(mail, rcpt, data, stream);
            }

            std::list<std::string> eshake(sys::socketstream& sock, const std::string& data, const std::string& ok) {
                std::list<std::string> ret;
                std::string buf;
                
                sock << data << "\r\n" << std::flush;
                if(getenv("JLIB_NET_DEBUG"))
                    std::cout << data << std::endl;

                while(buf.find(ok + " ") == std::string::npos) {
                    sys::getline(sock, buf);
                    if(getenv("JLIB_NET_DEBUG"))
                        std::cout << buf << std::endl;
                    ret.push_back(buf.substr(ok.size() + 1));
                }

                return ret;
            }

            /**
             * Whether an EHLO reply advertises a SASL mechanism.
             *
             * RFC 4954 4: the keyword is AUTH and the mechanisms follow it,
             * space-separated -- and a server may list them over more than one
             * line, which is where this went wrong.  What was here walked the
             * reply, stopped at the *first* line beginning "AUTH", and threw
             * unless that one line mentioned PLAIN.  So a server answering
             *
             *     250-AUTH GSSAPI
             *     250-AUTH PLAIN LOGIN
             *
             * was rejected outright for not supporting an authentication
             * mechanism it was in the middle of offering.
             *
             * It also matched with find(), so "AUTH XPLAINTEXT" counted as
             * PLAIN.  The comparison is whole tokens now.
             *
             * The "AUTH=PLAIN" spelling is here too: it is not in the RFC, it
             * is what a generation of servers emitted alongside the real line
             * for a broken client of the day, and refusing to read it costs
             * nothing.
             */
            bool has_auth_mechanism(const std::list<std::string>& lines, const std::string& want) {
                const std::string upper_want = util::upper(want);

                for(const std::string& line : lines) {
                    std::vector<std::string> tok = util::tokenize(line);

                    if(tok.empty()) continue;

                    const std::string verb = util::upper(tok[0]);

                    if(verb != "AUTH" && verb.compare(0, 5, "AUTH=") != 0) continue;

                    if(verb.length() > 5 && verb.substr(5) == upper_want) return true;

                    for(std::size_t i = 1; i < tok.size(); i++) {
                        if(util::upper(tok[i]) == upper_want) return true;
                    }
                }

                return false;
            }

            void send_tls(const std::string& mail, const std::string& rcpt, const std::string& data, const std::string& host, unsigned int port) {
                sys::tlsstream stream(host, port, true);
                std::list<std::string> r;

                r = eshake(stream, "EHLO localhost", "250");
                if(std::find(r.begin(), r.end(), "STARTTLS") == r.end()) 
                    throw exception("No STARTTLS option");

                handshake(stream, "STARTTLS", "220");
                stream.start();

                r = eshake(stream, "EHLO localhost", "250");

                finish(mail, rcpt, data, stream);
            }
                
            void send_tls_auth(const std::string& mail, const std::string& rcpt, const std::string& data, const std::string& host, unsigned int port, const std::string& user, const std::string& pass) {
                sys::tlsstream stream(host, port, true);
                std::list<std::string> r;

                r = eshake(stream, "EHLO localhost", "250");
                if(std::find(r.begin(), r.end(), "STARTTLS") == r.end()) 
                    throw exception("No STARTTLS option");

                handshake(stream, "STARTTLS", "220");
                stream.start();

                r = eshake(stream, "EHLO localhost", "250");
                if(!has_auth_mechanism(r, "PLAIN"))
                    throw exception("the server does not offer AUTH PLAIN");
                
                std::string token = util::base64::encode(std::string(1, '\0') + user + std::string(1, '\0') + pass);
                handshake(stream, "AUTH PLAIN " + token, "235");

                finish(mail, rcpt, data, stream);
            }
                
            void send_ssl_auth(const std::string& mail, const std::string& rcpt, const std::string& data, const std::string& host, unsigned int port, const std::string& user, const std::string& pass) {
                sys::sslstream stream(host, port);
                std::list<std::string> r;

                r = eshake(stream, "EHLO localhost", "250");
                if(!has_auth_mechanism(r, "PLAIN"))
                    throw exception("the server does not offer AUTH PLAIN");
                
                std::string token = util::base64::encode(std::string(1, '\0') + user + std::string(1, '\0') + pass);
                handshake(stream, "AUTH PLAIN " + token, "235");

                finish(mail, rcpt, data, stream);
            }
                
            void send(const std::string& mail, const std::string& rcpt, const std::string& data, sys::socketstream& stream) {
                std::string helo = "localhost";
                std::string greet;

                sys::getline(stream, greet);
                if(greet.find("220") != 0) {
                    throw exception(greet);
                }
                
                handshake(stream, "HELO "+helo, "250");

                finish(mail, rcpt, data, stream);
            }

            void finish(const std::string& mail, const std::string& rcpt, const std::string& data, sys::socketstream& stream) {
                handshake(stream, "MAIL FROM: <"+extract_address(mail)+">", "250");
                
                std::vector<std::string> rcptVec = parse(rcpt);
                for(std::vector<std::string>::iterator i=rcptVec.begin(); i != rcptVec.end(); i++) {
                    handshake(stream, "RCPT TO: <"+(*i)+">", "250");
                }
               
                // On a local: this rewrote its own parameter, first to
                // canonical line endings and then to make the body safe to
                // send inside a dot-terminated stream.
                std::string body = dot_stuff(convert_to_crlf(data));

                // The terminator is CRLF "." CRLF, and the leading CRLF is the
                // one that ends the last line of the body -- so a body that
                // already ends in CRLF must not get another, or the message
                // gains a blank line every time it is sent.
                if(body.size() < 2 || body.compare(body.size() - 2, 2, "\r\n") != 0) {
                    body += "\r\n";
                }

                handshake(stream, "DATA", "354");
                handshake(stream, body + ".\r\n", "250");
                
                stream.close();
            }

            /*
            void send(const std::string& mail, const std::string& rcpt, const std::string& data, const std::string& host) {
                send(mail,rcpt,data,host,25);
            }
            void send(const std::string& mail, const std::string& rcpt, const std::string& data) {
                send(mail,rcpt,data,"localhost",25);
            }
            */
            
        }


        bool proxy_of(const util::URL& url, std::string& host, unsigned int& port) {
            const std::string p = url["proxy"];

            if(p.empty()) return false;

            // Rightmost colon, not the first: an IPv6 literal proxy is written
            // [::1]:3128 and tokenize on ":" would hand back "[" as the host.
            const std::string::size_type colon = p.rfind(':');

            if(colon == std::string::npos || colon == 0 || colon + 1 == p.length()) {
                throw exception("the proxy parameter \"" + p + "\" is not "
                                "host:port");
            }

            const std::string h = p.substr(0, colon);
            const std::string s = p.substr(colon + 1);

            for(char c : s) {
                if(c < '0' || c > '9')
                    throw exception("the proxy parameter \"" + p + "\" has a "
                                    "port that is not a number");
            }

            const unsigned long n = std::stoul(s);

            if(n == 0 || n > 65535)
                throw exception("the proxy parameter \"" + p + "\" has a port "
                                "outside 1-65535");

            // The brackets delimit an IPv6 literal; they are not part of the
            // address and getaddrinfo does not want them.
            host = (h.length() > 2 && h.front() == '[' && h.back() == ']')
                   ? h.substr(1, h.length() - 2) : h;
            port = static_cast<unsigned int>(n);

            return true;
        }


    }
}

