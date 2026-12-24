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
 *
 */

#include <jlib/apps/harness/listing.hh>

#include <algorithm>
#include <filesystem>
#include <map>
#include <memory>
#include <set>

namespace jlib {
namespace apps {
namespace listing {

namespace {

/** A directory: what is in it by name, a file being one with nothing. */
struct node {
    std::map<std::string, std::unique_ptr<node> > in;
    std::size_t files = 0;
    bool open = false;
};

/** What a closed one is on its line, after its path. */
std::string count_of(const node& n) {
    return "/ (" + std::to_string(n.files) + (n.files == 1 ? " file)" : " files)");
}

/** How long its lines are once it is opened, with what is in it closed. */
std::size_t opened(const std::string& path, const node& n) {
    std::size_t out = 0;

    for(const auto& c : n.in)
        out += path.size() + c.first.size() + 1 +
               (c.second->in.empty() ? 0 : count_of(*c.second).size());

    return out;
}

void write(const std::string& path, const node& n, std::string& out) {
    for(const auto& c : n.in) {
        const node& one = *c.second;

        if(one.open) write(path + c.first + "/", one, out);
        else out += path + c.first + (one.in.empty() ? std::string() : count_of(one)) + "\n";
    }
}

}

std::string outline(std::vector<std::string> files, const std::string& base, std::size_t most) {
    std::sort(files.begin(), files.end());

    node top;

    for(const std::string& f : files) {
        node* at = &top;

        at->files++;

        for(std::size_t from = base.size(); from != std::string::npos; ) {
            const std::size_t slash = f.find('/', from);

            std::unique_ptr<node>& next = at->in[f.substr(from, slash == std::string::npos ? slash : slash - from)];

            if(!next) next.reset(new node());

            at = next.get();
            at->files++;

            from = slash == std::string::npos ? slash : slash + 1;
        }
    }

    std::size_t used = opened(base, top);

    // Not even the first level: some of it, and how much there is.
    if(used > most) {
        std::string all, out;

        write(base, top, all);

        std::size_t shown = 0;

        for(std::size_t at = 0; at < all.size(); shown++) {
            const std::size_t next = all.find('\n', at) + 1;

            if(next > most && shown) break;

            out += all.substr(at, next - at);
            at = next;
        }

        return out + "[truncated: " + std::to_string(shown) + " of " + std::to_string(top.in.size()) +
               " names; ask with match, a pattern such as *.hh, for fewer]";
    }

    // The closed ones that could be opened, by what that would add.
    std::set<std::pair<std::size_t, std::pair<std::string, node*> > > closed;

    const auto offer = [&closed](const std::string& path, node& n) {
        for(auto& c : n.in) {
            node& one = *c.second;

            if(one.in.empty()) continue;

            const std::string at = path + c.first + "/";

            closed.insert({ opened(at, one), { at, &one } });
        }
    };

    offer(base, top);

    std::size_t left_closed = 0;

    while(!closed.empty()) {
        const std::size_t adds = closed.begin()->first;
        const std::string path = closed.begin()->second.first;

        node& one = *closed.begin()->second.second;

        closed.erase(closed.begin());

        // Its own line goes when it is opened.
        const std::size_t takes = path.size() - 1 + count_of(one).size() + 1;

        if(used - takes + adds > most) { left_closed++; continue; }

        used = used - takes + adds;
        one.open = true;

        offer(path, one);
    }

    std::string out;

    write(base, top, out);

    if(left_closed)
        out += "[" + std::to_string(files.size()) + " files; a directory with a number after it has that "
               "many in it, and asking with it as path lists them]";

    return out;
}

std::vector<std::string> walk(const std::string& root, std::size_t most) {
    namespace fs = std::filesystem;

    std::vector<std::string> out;
    std::error_code e;

    const fs::path top(root);

    fs::recursive_directory_iterator at(top, fs::directory_options::skip_permission_denied, e), end;

    for(; !e && at != end && out.size() < most; at.increment(e)) {
        std::error_code ignored;

        const fs::file_status is = at->symlink_status(ignored);

        if(fs::is_directory(is)) {
            if(at->path().filename() == ".git") at.disable_recursion_pending();

            continue;
        }

        if(at->path().filename() == ".git") continue;

        const std::string path = at->path().string();

        out.push_back(path.substr(root.size() + 1));
    }

    return out;
}

}
}
}
