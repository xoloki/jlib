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

#include <jlib/apps/browser/outside.hh>

#include <cerrno>
#include <cstdlib>
#include <cstring>
#include <stdexcept>
#include <thread>

#include <fcntl.h>
#include <spawn.h>
#include <unistd.h>
#include <sys/wait.h>

extern char** environ;

namespace jlib {
namespace apps {
namespace browser {

namespace {

#ifdef __APPLE__
const char* const OPEN = "open";
#else
const char* const OPEN = "xdg-open";
#endif

/** Where there is no screen xdg-open looks for a browser in the terminal, and this is one. */
bool screen() {
#ifdef __APPLE__
    return true;
#else
    for(const char* const name : { "DISPLAY", "WAYLAND_DISPLAY" }) if(const char* const s = std::getenv(name); s && *s) return true;

    return false;
#endif
}

pid_t start(const std::string& url) {
    posix_spawn_file_actions_t files;
    posix_spawnattr_t how;

    ::posix_spawn_file_actions_init(&files);
    ::posix_spawnattr_init(&how);

    for(const int fd : { 0, 1, 2 }) ::posix_spawn_file_actions_addopen(&files, fd, "/dev/null", fd ? O_WRONLY : O_RDONLY, 0);

    // In a session of its own, or a Ctrl-C here would be one there.
    ::posix_spawnattr_setflags(&how, POSIX_SPAWN_SETSID);

    std::string program = OPEN, what = url;
    char* argv[] = { program.data(), what.data(), nullptr };
    pid_t pid = -1;

    const int e = ::posix_spawnp(&pid, OPEN, &files, &how, argv, environ);

    ::posix_spawn_file_actions_destroy(&files);
    ::posix_spawnattr_destroy(&how);

    if(e) throw std::runtime_error(e == ENOENT ? std::string("There is no ") + OPEN + " here, which knows your browser" : std::string(OPEN) + " could not be started: " + std::strerror(e));

    return pid;
}

}

std::shared_ptr<handed> open_outside(const std::string& url) {
    if(url.compare(0, 7, "http://") != 0 && url.compare(0, 8, "https://") != 0) throw std::runtime_error("Only a page of the web is for your browser");
    if(!screen()) throw std::runtime_error("There is no screen here for your browser to be on");

    const auto h = std::make_shared<handed>();
    const pid_t pid = start(url);

    std::thread([h, pid] {
        int status = 0;
        pid_t got;

        do got = ::waitpid(pid, &status, 0); while(got < 0 && errno == EINTR);

        std::lock_guard<std::mutex> hold(h->lock);

        if(got == pid && !(WIFEXITED(status) && WEXITSTATUS(status) == 0)) h->wrong = std::string("Your browser did not open it: ") + OPEN +
            (WIFEXITED(status) ? " ended with " + std::to_string(WEXITSTATUS(status)) : " was killed");
        h->done = true;
    }).detach();

    return h;
}

}
}
}
