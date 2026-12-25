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

#include <jlib/apps/browser/open.hh>

#include <jlib/util/URL.hh>
#include <jlib/util/util.hh>

#include <sys/stat.h>

#include <climits>
#include <cstdlib>
#include <fstream>
#include <iterator>

namespace jlib {
namespace apps {
namespace browser {

std::string as_url(const std::string& typed) {
    const std::string what = util::trim(typed);

    if(what.empty() || what.find("://") != std::string::npos) return what;

    struct stat st;

    if(::stat(what.c_str(), &st) == 0 && S_ISREG(st.st_mode)) {
        char full[PATH_MAX];

        // resolve() for the sake of what a file may be called and a URL not.
        std::string path = ::realpath(what.c_str(), full) ? full : what, name;

        for(const char c : path) {
            if(c == '%' || c == '?' || c == '#') name += c == '%' ? "%25" : c == '?' ? "%3F" : "%23";
            else name += c;
        }

        return util::URL::resolve("file:///", name);
    }

    const std::string host = what.substr(0, what.find_first_of(":/?#"));

    // On this machine there is hardly ever a certificate.
    return (host == "localhost" || host.compare(0, 4, "127.") == 0 || what.compare(0, 5, "[::1]") == 0
            ? "http://" : "https://") + what;
}

std::string file_of(const std::string& url) {
    if(url.compare(0, 8, "file:///") != 0) return "";

    return util::uri::decode(url.substr(7, url.find_first_of("?#") == std::string::npos ? std::string::npos
                                           : url.find_first_of("?#") - 7));
}

/** All that is in a file. */
static std::string slurp(const std::string& path) {
    struct stat st;

    // Asked again: a link in one file may be to what is not one.
    if(::stat(path.c_str(), &st) != 0 || !S_ISREG(st.st_mode)) throw net::web::error("no such file: " + path);

    std::ifstream in(path, std::ios::binary);

    if(!in) throw net::web::error("cannot read " + path);

    return { std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>() };
}

net::web::file picture(const std::string& url, const net::web::page& from, const net::web::options& o) {
    const std::string path = file_of(url);

    if(path.empty()) return net::web::picture(url, from, o);
    if(file_of(from.url).empty()) throw net::web::error("that is a file on this machine, and the page is not");

    return { url, "", slurp(path) };
}

net::web::page open(const std::string& url, const net::web::options& o) {
    const std::string path = file_of(url);

    if(path.empty()) return net::web::read(url, o);

    const std::string bytes = slurp(path);

    return net::web::read(bytes, "", url, o);
}

}
}
}
