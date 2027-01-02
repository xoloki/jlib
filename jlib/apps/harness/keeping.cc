/* -*- mode: C++ c-basic-offset: 4 -*-
 *
 * Copyright (c) 2027 Joey Yandle <xoloki@gmail.com>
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

#include <jlib/apps/harness/keeping.hh>

#include <jlib/apps/harness/settings.hh>

#include <jlib/ai/openai.hh>
#include <jlib/net/http.hh>
#include <jlib/sys/keychain.hh>
#include <jlib/sys/password.hh>
#include <jlib/util/URL.hh>

#include <cctype>
#include <exception>
#include <optional>
#include <ostream>

namespace jlib {
namespace apps {
namespace juanaco {

namespace {

const char* const NOWHERE = "there is nowhere here that gives a secret to one program alone, so juanaco keeps none. "
                            "`key-command = PROGRAM` in the config has one that prints the key";

/** Its key's server, or no more to be done. */
bool may_keep(const options& o, std::string& server, std::ostream& err) {
    std::string why;

    server = server_of(o.url);

    if(server.empty() || !may_carry_key(o.url, why)) {
        err << "juanaco: " << (why.empty() ? o.url + " is no address of a server" : why) << "\n";

        return false;
    }

    if(!sys::keychain::there()) { err << "juanaco: " << NOWHERE << "\n"; return false; }

    return true;
}

}

std::string plain(const std::string& said) {
    std::string out;

    for(std::size_t i = 0; i < said.size() && i < 300; i++) {
        const unsigned char c = said[i];

        // The second half of the control characters, as UTF-8 has them.
        const bool high = c == 0xc2 && i + 1 < said.size() && (unsigned char)said[i + 1] >= 0x80 && (unsigned char)said[i + 1] < 0xa0;

        if(high) i++;

        out += high || c < ' ' || c == 0x7f ? ' ' : char(c);
    }

    return out;
}

answered try_server(const options& o, const std::string& key, double timeout) {
    answered a;

    try {
        const listing_request ask = ask_for_models(o.url, key, o.headers, native(o));

        net::http::options how;

        how.timeout = timeout;

        const util::http::Response res = net::http::get(util::URL(ask.url), ask.send, how);

        a.status = res.status();

        if(!res.ok()) {
            ai::openai::failure f;

            a.why = plain(ai::openai::failure::parse(res.body(), f) && !f.message.empty() ? f.message : res.reason());
        }
        else {
            try { a.models = ai::openai::listing::parse(res.body()); }
            catch(std::exception&) { a.why = "what came back is no list of models"; }
        }
    }
    catch(std::exception& e) { a.why = plain(e.what()); }

    return a;
}

std::string server_of(const std::string& url) {
    try {
        const util::URL u(url);

        std::string host;

        for(const unsigned char c : u.get_host()) host += char(std::tolower(c));

        if(host.empty()) return "";
        if(host.find(':') != std::string::npos && host[0] != '[') host = "[" + host + "]";

        const bool tls = u.get_protocol() == "https";
        const unsigned int port = u.get_port_val();

        return (tls ? "" : "http://") + host + (!port || port == (tls ? 443u : 80u) ? "" : ":" + std::to_string(port));
    }
    catch(std::exception&) { return ""; }
}

bool same_server(const std::string& a, const std::string& b) {
    const std::string s = server_of(a);

    return !s.empty() && s == server_of(b);
}

bool kept_key(const std::string& url, std::string& key, std::string& why) {
    if(!sys::keychain::there()) { why = NOWHERE; return false; }

    const std::string server = server_of(url);

    try {
        const std::optional<std::string> got = sys::keychain("juanaco").get(server);

        if(got) return one_token(*got, "the keychain had", key, why);

        why = "there is none in the keychain for " + server + "; `juanaco --set-key` puts it there";
    }
    catch(std::exception& e) { why = e.what(); }

    return false;
}

int set_key(const options& o, std::ostream& out, std::ostream& err) {
    std::string server, key, why;

    if(!may_keep(o, server, err)) return 1;

    if(!one_token(sys::password("key for " + server + " (it is not shown): "), "what you typed was", key, why)) {
        err << "juanaco: " << why << ". Nothing is kept\n";

        return 1;
    }

    // **Tried before it is kept**, by what costs nothing: one that is wrong would
    // be found out at the first prompt, by somebody who thinks of something else.
    const answered a = try_server(o, key);

    if(a.refused()) {
        err << "juanaco: " << server << " does not take it: " << a.why << ". Nothing is kept\n";

        return 1;
    }

    if(a.ok()) out << server << " takes it\n";
    else if(a.status) out << "it could not be tried, since " << server << " answered " << a.status << " " << a.why << "\n";
    else out << "it could not be tried: " << a.why << "\n";

    try { sys::keychain("juanaco").put(server, key); }
    catch(std::exception& e) { err << "juanaco: " << e.what() << ". Nothing is kept\n"; return 1; }

    out << "It is in your keychain, for juanaco alone and for " << server << " alone\n";

    if(!o.key_kept)
        out << "To have it used, in " << config_path() << (o.key_command.empty() ? "" : ", in the place of key-command") << ":\n\n    key = keychain\n";

    return 0;
}

int forget_key(const options& o, std::ostream& out, std::ostream& err) {
    std::string server;

    if(!may_keep(o, server, err)) return 1;

    try {
        sys::keychain all("juanaco");

        if(!all.has(server)) { err << "juanaco: there is none for " << server << "\n"; return 1; }

        all.forget(server);
    }
    catch(std::exception& e) { err << "juanaco: " << e.what() << "\n"; return 1; }

    out << "the key for " << server << " is gone from the keychain\n";

    return 0;
}

}
}
}
