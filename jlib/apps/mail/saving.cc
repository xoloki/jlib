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
#include <jlib/apps/mail/saving.hh>

#include <jlib/util/utf8.hh>
#include <jlib/util/util.hh>

#include <cerrno>
#include <cstdio>
#include <cstring>
#include <ctime>
#include <filesystem>
#include <stdexcept>
#include <system_error>

#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>

#if defined(__APPLE__)
#include <sys/xattr.h>
#endif

namespace jlib {
namespace apps {
namespace mail {

namespace {

/** Of a name, in bytes: 255 is what there may be, and there is to be room for " (2)". */
const std::size_t LONGEST_NAME = 200;

/** And of what is after its last dot, to be that. */
const std::size_t LONGEST_KIND = 12;

/** Where the kind of file it is begins, with its dot, or its end if it does not say. */
std::size_t kind_at(const std::string& name) {
    const std::size_t dot = name.rfind('.');
    return dot == std::string::npos || dot == 0 || name.size() - dot > LONGEST_KIND + 1 ? name.size() : dot;
}

std::string problem(const std::string& what) { return what + ": " + std::strerror(errno); }

}

std::string file_name(const std::string& called, const std::string& type) {
    std::string s = clean(called);

    // Whichever way whoever sent it writes them.
    s.erase(0, s.find_last_of("/\\") == std::string::npos ? 0 : s.find_last_of("/\\") + 1);

    // A ":" is a "/" to some of macOS.
    for(char& c : s) if(c == ':') c = '_';

    // Spaces of any kind are one, since "a.pdf          .exe" is to be seen as that.
    std::string one;

    for(std::size_t at = 0; at < s.size(); ) {
        const std::size_t from = at;
        const char32_t c = util::utf8_decode(s, at);
        const bool space = c == ' ' || c == 0xA0 || c == 0x1680 || (c >= 0x2000 && c <= 0x200D) || c == 0x202F || c == 0x205F || c == 0x2060 || c == 0x3000 || c == 0x3164 || c == 0xAD;

        if(!space) one.append(s, from, at - from);
        else if(!one.empty() && one.back() != ' ') one += ' ';
    }

    s = one;
    while(!s.empty() && (s.back() == ' ' || s.back() == '.')) s.pop_back();
    s.erase(0, std::min(s.find_first_not_of(". "), s.size()));
    if(!s.empty() && s[0] == '-') s[0] = '_';

    if(s.empty()) {
        static const char* const KINDS[][2] = { { "image/png", ".png" }, { "image/jpeg", ".jpg" }, { "image/gif", ".gif" }, { "image/webp", ".webp" }, { "application/pdf", ".pdf" },
                                                { "text/plain", ".txt" }, { "text/html", ".html" }, { "text/calendar", ".ics" }, { "message/rfc822", ".eml" } };

        s = "attachment";
        for(const auto& k : KINDS) if(util::iequals(type, k[0])) s += k[1];
    }

    // From its middle, so that what it is stays at the end.
    if(s.size() > LONGEST_NAME) {
        const std::string kind = s.substr(kind_at(s));
        std::size_t end = LONGEST_NAME - kind.size();
        while(end && (s[end] & 0xC0) == 0x80) end--;
        s = s.substr(0, end) + kind;
    }

    return s;
}

std::string save(const std::string& directory, const std::string& name, const std::string& bytes) {
    std::error_code e;
    std::filesystem::create_directories(directory, e);
    if(e) throw std::runtime_error("there is no " + directory + ", and it cannot be made: " + e.message());

    const std::size_t kind = kind_at(name);

    for(int n = 1; n < 1000; n++) {
        const std::string path = directory + "/" + (n == 1 ? name : name.substr(0, kind) + " (" + std::to_string(n) + ")" + name.substr(kind));

        // Made here or not at all, so not through a link that somebody has put there.
        const int fd = ::open(path.c_str(), O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, 0600);

        if(fd < 0) {
            if(errno == EEXIST) continue;
            throw std::runtime_error(problem("it cannot be saved"));
        }

        std::string wrong;

        for(std::size_t at = 0; at < bytes.size() && wrong.empty(); ) {
            const ssize_t w = ::write(fd, bytes.data() + at, bytes.size() - at);
            if(w > 0) at += std::size_t(w);
            else if(errno != EINTR) wrong = problem("it cannot be saved");
        }

#if defined(__APPLE__)
        char mark[64];
        std::snprintf(mark, sizeof mark, "0081;%08lx;jicama;", static_cast<unsigned long>(std::time(nullptr)));

        // Without that it would be opened with no question, so there is no file without it.
        if(wrong.empty() && ::fsetxattr(fd, "com.apple.quarantine", mark, std::strlen(mark), 0, 0) != 0 && errno != ENOTSUP) wrong = problem("it cannot be marked as from somebody else");
#endif

        // Where a disk that is full may be said for the first time.
        if(::close(fd) != 0 && wrong.empty()) wrong = problem("it cannot be saved");

        if(!wrong.empty()) {
            ::unlink(path.c_str());
            throw std::runtime_error(wrong);
        }

        return path;
    }

    throw std::runtime_error("there are a thousand of that name already");
}

}
}
}
