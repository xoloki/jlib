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

#include <jlib/apps/harness/session.hh>

#include <jlib/apps/harness/jcode.hh>
#include <jlib/apps/harness/monitor.hh>
#include <jlib/apps/harness/skill.hh>

#include <jlib/ai/openai.hh>
#include <jlib/util/json.hh>

#include <algorithm>
#include <cerrno>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <fstream>
#include <memory>
#include <sstream>

#include <dirent.h>
#include <fcntl.h>
#include <sys/file.h>
#include <sys/stat.h>
#include <sys/time.h>
#include <unistd.h>

namespace jlib {
namespace apps {
namespace session {

namespace {

/** The format below. Raised when a file written now could mislead an older
 *  reader, not whenever a field is added. */
const int VERSION = 1;

std::string resolved(const std::string& path) {
    char* r = ::realpath(path.c_str(), 0);

    if(!r) return "";

    const std::string out = r;

    std::free(r);

    return out;
}

/**
 * The project's directory name: the root's own, to be recognised by, and a
 * hash of its whole path, because two projects can share a name and a path
 * can be longer than a name may be.
 *
 * FNV-1a written out, because std::hash may differ between builds and this
 * has to find the same directory next year. It only has to spread: the file
 * records its root and load() checks it.
 */
std::string directory_of(const std::string& root) {
    std::uint64_t h = 14695981039346656037ull;

    for(const char c : root) {
        h ^= (unsigned char)c;
        h *= 1099511628211ull;
    }

    char hex[17];

    std::snprintf(hex, sizeof(hex), "%016llx", (unsigned long long)h);

    std::string name = root.substr(root.rfind('/') + 1).substr(0, 100);

    return (name.empty() ? std::string("root") : name) + "-" + hex;
}

/** mkdir -p, private: 0700 is what the basedir spec asks for. */
void make_directories(const std::string& dir) {
    for(std::size_t at = 1; at != std::string::npos; ) {
        at = dir.find('/', at);

        const std::string one = dir.substr(0, at);

        if(::mkdir(one.c_str(), 0700) != 0 && errno != EEXIST)
            throw exception(one + ": " + std::strerror(errno));

        if(at != std::string::npos) at++;
    }
}

std::int64_t now() {
    struct timeval tv;

    ::gettimeofday(&tv, 0);

    return std::int64_t(tv.tv_sec) * 1000000 + tv.tv_usec;
}

/** Held for the length of a save(). Close-on-exec, so that a build started
 *  meanwhile does not inherit it. */
class lock {
public:
    explicit lock(const std::string& path)
        : m_fd(::open(path.c_str(), O_CREAT | O_RDWR | O_CLOEXEC, 0600))
    {
        if(m_fd < 0) throw exception(path + ": " + std::strerror(errno));

        while(::flock(m_fd, LOCK_EX) != 0)
            if(errno != EINTR) {
                const std::string why = std::strerror(errno);

                ::close(m_fd);

                throw exception(path + ": " + why);
            }
    }

    ~lock() { ::close(m_fd); }

    lock(const lock&) = delete;
    lock& operator=(const lock&) = delete;

private:
    int m_fd;
};

bool exists(const std::string& path) {
    struct stat st;

    return ::lstat(path.c_str(), &st) == 0;
}

/** Whole, private and on the disk before it takes the name `path`. */
void replace(const std::string& path, const std::string& text) {
    const std::string tmp = path + ".tmp";

    // One left by a crash, which O_EXCL below would trip over. The lock is
    // held, so it is nobody's.
    ::unlink(tmp.c_str());

    const int fd = ::open(tmp.c_str(), O_CREAT | O_EXCL | O_WRONLY | O_CLOEXEC, 0600);

    if(fd < 0) throw exception(tmp + ": " + std::strerror(errno));

    std::size_t at = 0;
    bool good = true;

    while(good && at < text.size()) {
        const ssize_t n = ::write(fd, text.data() + at, text.size() - at);

        if(n > 0) at += std::size_t(n);
        else if(errno != EINTR) good = false;
    }

    good = good && ::fsync(fd) == 0;

    int why = errno;

    if(::close(fd) != 0 && good) { good = false; why = errno; }

    if(good && ::rename(tmp.c_str(), path.c_str()) != 0) { good = false; why = errno; }

    if(!good) {
        ::unlink(tmp.c_str());

        throw exception(path + ": " + std::strerror(why));
    }
}

util::json::object::ptr read(const std::string& path) {
    std::ifstream in(path.c_str(), std::ios::binary);

    if(!in) throw exception(path + ": cannot be read");

    std::ostringstream all;

    all << in.rdbuf();

    try {
        util::json::object::ptr o = util::json::object::create(all.str());

        if(o && o->is(util::json::object::type_object)) return o;
    }
    catch(util::json::exception&) {}

    throw exception(path + ": damaged, it is not a JSON object");
}

}

bool is_id(const std::string& text) {
    static const std::string SHAPE = "dddddddd-dddddd";

    const auto digit = [](char c) { return c >= '0' && c <= '9'; };

    if(text.size() < SHAPE.size()) return false;

    for(std::size_t i = 0; i < SHAPE.size(); i++)
        if(SHAPE[i] == 'd' ? !digit(text[i]) : text[i] != SHAPE[i]) return false;

    if(text.size() == SHAPE.size()) return true;

    const std::string rest = text.substr(SHAPE.size());

    return rest.size() > 1 && rest.size() < 8 && rest[0] == '-' &&
           rest.find_first_not_of("0123456789", 1) == std::string::npos;
}

std::string data_home() {
    const char* x = std::getenv("XDG_DATA_HOME");

    if(x && x[0] == '/') return std::string(x) + "/juanaco";

    const char* h = std::getenv("HOME");

    if(h && *h) return std::string(h) + "/.local/share/juanaco";

    return "";
}

store::store(const std::string& home, const std::string& root)
    : m_root(resolved(root.empty() ? "." : root))
{
    if(home.empty()) throw exception("no XDG_DATA_HOME and no HOME");
    if(m_root.empty()) throw exception(root + ": no such directory");

    m_dir = home + "/" + directory_of(m_root);
}

std::string store::path(const std::string& id) const {
    if(!is_id(id)) throw exception("'" + id + "' is not a session id");

    return m_dir + "/" + id + ".json";
}

saved store::load(const std::string& id) const {
    const std::string at = path(id);

    if(!exists(at)) throw exception("no session " + id + " for " + m_root);

    util::json::object::ptr o = read(at);

    // The version before anything else, because it says whether the rest means
    // what this expects.
    const std::int64_t version = o->get("version").int_or(0);

    if(version != VERSION)
        throw exception(at + ": version " + std::to_string(version) +
                        ", and this juanaco reads " + std::to_string(VERSION));

    if(o->get("root").str_or("") != m_root)
        throw exception(at + ": it is for " + o->get("root").str_or("no root") +
                        ", not " + m_root);

    saved s;

    s.id = id;

    try {
        s.at = o->get("saved").int_or(0);
        s.url = o->get("url").str_or("");
        s.model = o->get("model").str_or("");
        s.format = o->get("format").str_or("");
        s.loop = o->get("loop").bool_or(false);

        // Not `rounds`, which was 8 in every session until #552 with nobody
        // having chosen it.
        s.rounds = unsigned(o->get("limit").int_or(0));
        s.attempts = unsigned(o->get("attempts").int_or(0));

        util::json::array::ptr names = o->arr("files");

        for(int i = 0; i < names->size(); i++)
            s.names.push_back(names->get(unsigned(i)));

        // Not in one from before #519.
        if(o->get("secrets").present()) {
            util::json::array::ptr secrets = o->arr("secrets");

            for(int i = 0; i < secrets->size(); i++)
                s.secrets.push_back(secrets->get(unsigned(i)));
        }

        util::json::array::ptr prompts = o->arr("prompts");

        for(int i = 0; i < prompts->size(); i++)
            s.conversation.push_back(
                ai::openai::request::parse(prompts->obj(unsigned(i))->str()).messages);

        s.unfinished = o->get("unfinished").bool_or(false);

        if(o->get("waiting").present()) {
            util::json::array::ptr waiting = o->arr("waiting");

            for(int i = 0; i < waiting->size(); i++)
                s.waiting.push_back(waiting->get(unsigned(i)));
        }
    }
    catch(util::json::exception& e) {
        throw exception(at + ": damaged, " + e.what());
    }

    return s;
}

std::vector<listed> store::list() const {
    std::vector<listed> out;

    DIR* d = ::opendir(m_dir.c_str());

    // Nothing saved yet, which is not an error.
    if(!d) return out;

    static const std::string SUFFIX = ".json";

    while(const struct dirent* e = ::readdir(d)) {
        const std::string name = e->d_name;

        if(name.size() <= SUFFIX.size() ||
           name.compare(name.size() - SUFFIX.size(), SUFFIX.size(), SUFFIX) != 0)
            continue;

        listed l;

        l.id = name.substr(0, name.size() - SUFFIX.size());

        if(!is_id(l.id)) continue;

        try {
            const saved s = load(l.id);

            l.at = s.at;
            l.prompts = s.conversation.size();
            l.unfinished = s.unfinished;

            if(!s.conversation.empty() && !s.conversation[0].empty()) {
                // One that goes on from a note is called by what came next.
                const bool from_note = jcode::is_noted(s.conversation[0][0].content);
                const std::string text = !from_note ? skill::title(monitor::title(s.conversation[0][0].content)) :
                    "from a note" + (s.conversation.size() > 1 && !s.conversation[1].empty() ? ", " + skill::title(monitor::title(s.conversation[1][0].content)) : "");

                l.first = text.substr(0, text.find('\n'));
            }
        }
        catch(std::exception& x) { l.error = x.what(); }

        out.push_back(l);
    }

    ::closedir(d);

    // The id breaks a tie, and orders the ones that could not be read, whose
    // `at` is 0 and which are last for it.
    std::sort(out.begin(), out.end(), [](const listed& a, const listed& b) {
        return a.at != b.at ? a.at > b.at : a.id > b.id;
    });

    return out;
}

std::string store::save(saved& s) const {
    make_directories(m_dir);

    const lock held(m_dir + "/.lock");

    std::string id = s.id, left;

    // **Somebody else's since we last looked**, by its stamp -- or not
    // readable, which is not ours to write over either.
    if(!id.empty() && exists(path(id))) {
        std::int64_t theirs = -1;

        try { theirs = load(id).at; } catch(std::exception&) {}

        if(theirs != s.at) { left = id; id.clear(); }
    }

    const std::int64_t at = std::max(now(), s.at + 1);

    if(id.empty()) {
        const std::time_t t = std::time_t(at / 1000000);

        struct tm when;

        ::localtime_r(&t, &when);

        char text[32];

        std::strftime(text, sizeof(text), "%Y%m%d-%H%M%S", &when);

        id = text;

        for(int n = 2; exists(path(id)); n++)
            id = std::string(text) + "-" + std::to_string(n);
    }

    util::json::object::ptr o = util::json::object::create();

    o->add("version", VERSION);
    o->add("root", m_root);

    // As text: the facade writes no 64-bit integer, and reads one from this.
    o->add("saved", std::to_string(at));
    o->add("url", s.url);
    o->add("model", s.model);
    o->add("format", s.format);
    o->add("loop", s.loop);
    o->add("limit", s.rounds);
    o->add("attempts", s.attempts);

    util::json::array::ptr names = util::json::array::create();

    for(const std::string& n : s.names) names->add(n);

    o->add("files", names);

    util::json::array::ptr secrets = util::json::array::create();

    for(const std::string& n : s.secrets) secrets->add(n);

    o->add("secrets", secrets);

    util::json::array::ptr prompts = util::json::array::create();

    for(const std::vector<ai::message>& turns : s.conversation) {
        ai::openai::request r;

        r.messages = turns;

        prompts->add(util::json::object::create(r.str()));
    }

    o->add("prompts", prompts);

    if(s.unfinished) o->add("unfinished", true);

    if(!s.waiting.empty()) {
        util::json::array::ptr waiting = util::json::array::create();

        for(const std::string& l : s.waiting) waiting->add(l);

        o->add("waiting", waiting);
    }

    replace(path(id), o->str(true));

    s.id = id;
    s.at = at;

    return left;
}

}
}
}
