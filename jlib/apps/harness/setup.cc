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

#include <jlib/apps/harness/setup.hh>

#include <jlib/apps/harness/keeping.hh>
#include <jlib/apps/harness/sandbox.hh>
#include <jlib/apps/harness/settings.hh>

#include <jlib/ai/anthropic.hh>
#include <jlib/net/http.hh>
#include <jlib/sys/keychain.hh>
#include <jlib/sys/password.hh>
#include <jlib/util/URL.hh>

#include <algorithm>
#include <cctype>
#include <cerrno>
#include <cstdio>
#include <cstring>
#include <ctime>
#include <exception>
#include <iostream>

#include <fcntl.h>
#include <sys/stat.h>
#include <termios.h>
#include <unistd.h>

namespace jlib {
namespace apps {
namespace juanaco {
namespace setup {

namespace {

namespace oa = ai::openai;

const char* const ANTHROPIC = "https://api.anthropic.com/v1";

/** Where a server of one's own usually is. */
const struct { unsigned short port; const char* who; } USUAL[] = {
    { 8080, "jicuna, llama.cpp" }, { 11434, "Ollama" }, { 1234, "LM Studio" }, { 8000, "vLLM" },
};

/** As many models as are shown at once. */
const std::size_t SHOWN = 15;

std::string grouped(unsigned long long n) {
    std::string s = std::to_string(n);

    for(std::size_t at = s.size(); at > 3; ) s.insert(at -= 3, 1, ',');

    return s;
}

std::string lower(std::string s) {
    for(char& c : s) c = char(std::tolower((unsigned char)c));

    return s;
}

/** Somebody has had enough. */
struct gone {};

/** The questions, and what has been answered so far. */
class asking {
public:
    asking(std::ostream& out, const std::string& path, bool there) : m_out(out), m_path(path), m_there(there) {}

    end all();

private:
    std::string line(const std::string& prompt);
    bool yes(const std::string& prompt);

    void opening();
    bool whose();
    bool on_this_machine();
    bool elsewhere();
    bool key();
    bool what_it_has();
    bool which(const std::vector<oa::listing>& models);
    bool works();
    end finish();

    /** The server, with the key that there is. */
    options asked() const { options o; o.url = m_a.url; return o; }

    void address_is(const std::string& url) { m_a = answers(); m_a.url = url; m_key.clear(); m_typed = false; }

    std::ostream& m_out;
    std::string m_path;
    bool m_there;

    answers m_a;
    std::string m_key;
    bool m_typed = false;       ///< the key was typed here, and is not kept yet
};

/** A line that somebody types. */
std::string asking::line(const std::string& prompt) {
    for(;;) {
        m_out << prompt << std::flush;

        std::string s;

        if(!std::getline(std::cin, s)) {
            // Ctrl-D is once, and what comes after this reads the terminal too.
            std::cin.clear();
            std::clearerr(stdin);

            m_out << "\n";

            throw gone();
        }

        const std::size_t from = s.find_first_not_of(" \t\r");

        s = from == std::string::npos ? "" : s.substr(from, s.find_last_not_of(" \t\r") - from + 1);

        if(s == "q") throw gone();

        if(std::none_of(s.begin(), s.end(), [](unsigned char c) { return c < ' ' || c == 0x7f; })) return s;

        m_out << "There is a key in that which is no letter, such as an arrow. Once more:\n";
    }
}

bool asking::yes(const std::string& prompt) {
    for(;;) {
        const std::string s = lower(line(prompt));

        if(s == "y" || s == "yes") return true;
        if(s == "n" || s == "no") return false;
    }
}

void asking::opening() {
    const std::string& none = sandbox::missing();

    m_out << "\n"
          << "juanaco works on code with a language model. In the directory that it is\n"
          << "started in, the model can read files, change them and run commands.\n"
          << "\n"
          << "  - What it reads is sent to the server that you choose here.\n"
          << "  - You are asked before a file is written. Shift-Tab changes that.\n";

    if(none.empty())
        m_out << "  - Commands run in a sandbox, which has the project and not the rest of your\n"
              << "    home directory. You are asked before one that writes.\n";
    else
        m_out << "  - There is no sandbox here, so you are asked before each command:\n"
              << "    " << none << "\n";

    m_out << "\n";

    if(m_there)
        m_out << "There is a config already, " << m_path << ",\n"
              << "and it stays as it is. You will see what would be written without it.\n";
    else
        m_out << "There is no config yet. A few questions make one, and nothing is written before\n"
              << "you have seen it.\n";

    m_out << "q leaves, at any of them.\n";
}

bool asking::whose() {
    m_out << "\nWhose model?\n\n"
          << "  1  Anthropic's. It takes an API key, and is paid for by what is used\n"
          << "  2  one on this machine\n"
          << "  3  one at another address that speaks OpenAI's protocol\n\n";

    for(;;) {
        const std::string s = line("1, 2 or 3: ");

        if(s == "1") { address_is(ANTHROPIC); return key(); }
        if(s == "2") return on_this_machine();
        if(s == "3") return elsewhere();
    }
}

bool asking::on_this_machine() {
    for(;;) {
        std::vector<std::string> found;

        m_out << "\n";

        for(const auto& u : USUAL) {
            options o;
            o.url = "http://127.0.0.1:" + std::to_string(u.port) + "/v1";

            const answered a = try_server(o, "", 2);

            // One that wants a key is one as well.
            if(!a.refused() && (!a.ok() || !a.why.empty())) continue;

            found.push_back(o.url);

            m_out << "  " << found.size() << "  " << o.url << " answers, where " << u.who << " usually is\n";
        }

        if(found.empty()) {
            m_out << "Nothing answers on this machine, at any of the usual ports:\n\n";

            for(const auto& u : USUAL) m_out << "  " << u.port << "  " << u.who << "\n";

            m_out << "\n";
        }

        const std::string s = line(found.empty() ? "Enter looks again. Or its address, or b to go back: "
                                                 : "\nWhich? Or another address, or b to go back: ");

        if(s == "b") return false;
        if(s.empty()) { if(found.size() != 1) continue; address_is(found[0]); return true; }

        if(s.size() == 1 && s[0] >= '1' && std::size_t(s[0] - '0') <= found.size()) { address_is(found[std::size_t(s[0] - '1')]); return true; }

        std::string url;
        const std::string why = address(s, url);

        if(why.empty()) { address_is(url); return true; }

        m_out << why << "\n";
    }
}

bool asking::elsewhere() {
    m_out << "\nIts address, as its documentation has it for an OpenAI client. It often ends\nin /v1.\n\n";

    for(;;) {
        const std::string s = line("Address, or b to go back: ");

        if(s == "b") return false;
        if(s.empty()) continue;

        std::string url, why = address(s, url);

        if(!why.empty()) { m_out << why << "\n"; continue; }

        if(!is_here(url) && url.compare(0, 7, "http://") == 0) {
            m_out << "Nothing is encrypted on the way there, neither your files nor what is answered.\n";

            if(!yes("Is that as it should be? y or n: ")) continue;
        }

        address_is(url);

        return true;
    }
}

bool asking::key() {
    const std::string server = server_of(m_a.url);

    std::string why;

    m_key.clear();
    m_typed = m_a.kept = false;
    m_a.key_command.clear();

    if(!may_carry_key(m_a.url, why)) { m_out << "It wants a key, and " << why << ".\n"; return false; }

    m_out << "\n";

    if(native(asked()))
        m_out << "It takes an API key, which you make in the Claude Console, at\n"
              << "platform.claude.com. That is not the same as a subscription to Claude.\n\n";

    bool command = !sys::keychain::there();

    if(!command) {
        bool has = false;

        try { has = sys::keychain("juanaco").has(server); }
        catch(std::exception&) {}

        if(has && yes("There is a key for " + server + " in your keychain already. Use it? y or n: ")) {
            if(kept_key(m_a.url, m_key, why)) { m_a.kept = true; return true; }

            m_out << why << "\n";
        }

        m_out << "It is kept in your keychain, for juanaco alone and for " << server << "\n"
              << "alone, and is never in the config. Enter alone has a program print it instead,\n"
              << "such as that of a password manager.\n\n";
    }

    while(!command) {
        const std::string typed = sys::password("The key, which is not shown: ");

        if(!std::cin) { std::cin.clear(); std::clearerr(stdin); throw gone(); }
        if(typed == "q") throw gone();
        if(typed.find_first_not_of(" \t\r") == std::string::npos) { command = true; break; }

        if(one_token(typed, "what you typed was", m_key, why)) { m_typed = m_a.kept = true; return true; }

        m_out << why << "\n";
    }

    m_out << "\nWhich command prints the key? For example\n\n"
          << "  pass show anthropic\n"
          << "  secret-tool lookup service anthropic\n\n"
          << "It is run without a shell, so ~, $ and quotes mean nothing in it. Do not type the\n"
          << "key itself here.\n\n";

    for(;;) {
        const std::string s = line("Command, or b to go back: ");

        if(s == "b") return false;
        if(s.empty()) continue;

        options o;
        state st;

        why = apply({ "key-command", s, "" }, o, st);

        if(why.empty() && read_key(s, m_key, why)) { m_a.key_command = s; return true; }

        m_out << plain(why) << "\n";
    }
}

bool asking::what_it_has() {
    for(;;) {
        m_out << "\nAsking " << m_a.url << " which models it has ...\n" << std::flush;

        const answered a = try_server(asked(), m_key);

        if(a.refused()) {
            m_out << (m_key.empty() ? "It wants a key" : "It does not take that key") << ": " << a.why << "\n";

            if(!key()) return false;

            continue;
        }

        const std::vector<oa::listing> models = usable(a.models);

        if(!models.empty()) return which(models);

        if(a.ok() || a.status == 404 || a.status == 405) {
            m_out << "It does not say" << (a.why.empty() ? "" : ": " + a.why) << ". That may be how it is, or the address is not right.\n";

            const std::string s = line("The name of a model, or b to go back: ");

            if(s == "b") return false;
            if(s.empty()) continue;

            m_a.model = s;
            m_a.context = 0;

            return true;
        }

        m_out << (a.status ? "It answered " + std::to_string(a.status) + " " : std::string("Nobody answered: ")) << a.why << "\n";

        if(line("Enter tries again, b goes back: ") == "b") return false;
    }
}

bool asking::which(const std::vector<oa::listing>& models) {
    std::vector<oa::listing> now = models;

    m_out << "\nWhich model?\n";

    for(;;) {
        m_out << "\n";

        const std::size_t n = std::min(now.size(), SHOWN);

        for(std::size_t i = 0; i < n; i++)
            m_out << (i < 9 ? "  " : " ") << i + 1 << "  " << now[i].id
                  << (now[i].context ? ", which takes " + grouped(now[i].context) + " tokens" : std::string()) << "\n";

        if(now.size() > n) m_out << "     and " << now.size() - n << " more; a part of a name shows those that have it\n";

        m_out << "\n";

        for(;;) {
            const std::string s = line(now.size() == 1 ? "Enter takes it. Or b to go back: " : "A number or a name, or b to go back: ");

            if(s == "b") return false;

            std::vector<oa::listing> m;

            if(s.empty() && now.size() == 1) m = now;
            else if(s.empty()) continue;
            else if(s.size() < 3 && s.find_first_not_of("0123456789") == std::string::npos && std::stoul(s) >= 1 && std::stoul(s) <= n)
                m.push_back(now[std::stoul(s) - 1]);
            else m = meant(models, s);

            if(m.empty()) { m_out << "There is none of that name.\n"; continue; }

            if(m.size() == 1) {
                m_a.model = m[0].id;
                m_a.context = m[0].context;

                m_out << m_a.model << "\n";

                return true;
            }

            now = m;

            break;
        }
    }
}

/** One short request, of the kind that juanaco makes. */
bool asking::works() {
    const bool here = is_here(m_a.url);

    // **Said first**, where it costs something.
    if(!here && line("\nOne short request shows whether it works, and usually costs less than a cent.\nEnter sends it, n does not: ") == "n") return true;

    for(;;) {
        m_out << (here ? "\nOne short request, to see whether it works. A model that has to be loaded first\ntakes a while ...\n" : "...\n") << std::flush;

        const options o = asked();
        unsigned int status = 0;
        std::string why;

        try {
            net::http::options how;

            how.timeout = here ? 600 : 120;

            util::http::fields send = sent_with(m_key, o.headers, native(o));
            send.add("Content-Type", "application/json");

            const util::http::Response res = net::http::request("POST", util::URL(m_a.url + (native(o) ? "/messages" : "/chat/completions")), send, trial(m_a.model, native(o)), how);

            status = res.status();

            if(res.ok()) {
                // What it said is nobody's business here, only that it is a reply.
                if(native(o)) ai::anthropic::parse(res.body());
                else oa::answer::parse(res.body());

                m_out << "It works.\n";

                return true;
            }

            oa::failure f;

            why = "it answered " + std::to_string(status) + ": " + (oa::failure::parse(res.body(), f) && !f.message.empty() ? f.message : res.reason());
        }
        catch(std::exception& e) { why = e.what(); }

        m_out << "It does not work: " << plain(why) << "\n";

        if(status == 401 || status == 403) {
            if(!key()) return false;

            continue;
        }

        for(;;) {
            const std::string s = line("Enter tries again, b goes back, k keeps it as it is: ");

            if(s == "b") return false;
            if(s == "k") return true;
            if(s.empty()) break;
        }
    }
}

end asking::finish() {
    for(;;) {
        const std::string s = lower(line("\nIs the background of your terminal dark or light? d or l: "));

        if(s != "d" && s != "l" && s != "dark" && s != "light") continue;

        m_a.light = s[0] == 'l';

        break;
    }

    char day[32] = "";
    const std::time_t now = std::time(0);
    struct tm t;

    if(::localtime_r(&now, &t)) std::strftime(day, sizeof(day), "%Y-%m-%d", &t);

    const std::string all = text(m_a, day);

    m_out << "\nThis is the config:\n\n";

    for(std::size_t at = 0; at < all.size(); ) {
        const std::size_t nl = all.find('\n', at);

        m_out << (nl == at ? "" : "    ") << all.substr(at, nl - at) << "\n";

        at = nl + 1;
    }

    m_out << "\n";

    if(m_there) {
        m_out << m_path << " is there, and is left as it is.\n";

        if(m_typed) m_out << "The key was not kept either. `juanaco --set-key` asks for it, for the server of\nthe config.\n";

        return end::left;
    }

    // **Nobody answers a question that they have not seen.**
    ::tcflush(STDIN_FILENO, TCIFLUSH);

    if(!yes("Write it to " + m_path + "? y or n: ")) throw gone();

    const std::string server = server_of(m_a.url);

    bool had = false;

    if(m_typed) {
        try {
            sys::keychain k("juanaco");

            had = k.has(server);
            k.put(server, m_key);
        }
        catch(std::exception& e) { m_out << plain(e.what()) << ". Nothing is written\n"; return end::failed; }
    }

    const std::string why = write(m_path, all);

    if(!why.empty()) {
        if(m_typed && !had)
            try { sys::keychain("juanaco").forget(server); }
            catch(std::exception&) {}

        m_out << why << ". Nothing is written\n";

        return end::failed;
    }

    m_out << "Written. It is yours to change; `juanaco --help` has all that can be in it.\n" << std::flush;

    return end::written;
}

end asking::all() {
    opening();

    for(;;) {
        // Back is to the first question, from wherever it is.
        if(!whose()) continue;
        if(!what_it_has()) continue;
        if(!works()) continue;

        return finish();
    }
}

}

std::string text(const answers& a, const std::string& day) {
    std::string s =
        "# juanaco's settings, from its first questions on " + day + ". Each is a flag of\n"
        "# `juanaco --help` without the dashes, and a flag on the command line beats it.\n"
        "\n"
        "# Whom it asks, and for which model. /model changes that for a session.\n"
        "url = " + a.url + "\n"
        "model = " + a.model + "\n"
        "\n";

    if(a.context)
        s += "# The most that is sent, in tokens: the instructions, the files, and what was said\n"
             "# so far. " +
             (a.context > ENOUGH ? "The model takes " + grouped(a.context) + ", and all of it is sent again with every\n# round, so more costs more.\n"
                                 : std::string("It is what the server says that the model takes.\n")) +
             "context = " + std::to_string(std::min(a.context, ENOUGH)) + "\n\n";
    else
        s += "# The most that is sent, in tokens. The server does not say what the model takes,\n"
             "# so this is what there is without it. More is better, if the model has it.\n"
             "# context = 8192\n\n";

    if(a.kept)
        s += "# In the keychain, for juanaco alone and for that server alone. `juanaco --set-key`\n"
             "# puts another there. After an upgrade macOS asks once, and Always Allow is right.\n"
             "key = keychain\n\n";

    if(!a.key_command.empty())
        s += "# What prints the key. It is run at each start, without a shell.\n"
             "key-command = " + a.key_command + "\n\n";

    if(a.light)
        s += "# For a light background. /colors shows the other sets.\n"
             "colors = pro light\n\n";

    s += "# Not on, and for you to turn on:\n"
         "#\n";

    if(!is_here(a.url))
        s += "# What the model costs, in dollars for a million tokens in and out, as its maker\n"
             "# has it on their page. Then juanaco shows what is spent.\n"
             "# price = " + a.model + " IN OUT\n"
             "#\n";

    s += "# Edits are not asked about; or with auto, neither are commands in the sandbox.\n"
         "# yes = on\n"
         "#\n"
         "# One kind of command is not asked about.\n"
         "# allow = run make check*\n"
         "#\n"
         "# What comes after a line like this is for one project.\n"
         "# [~/src/project]\n";

    return s;
}

std::string trial(const std::string& model, bool native) {
    // With a tool, since there are models that take none, and juanaco is of no use
    // with one of those.
    const std::string tools = "[{\"type\":\"function\",\"function\":{\"name\":\"read\",\"description\":\"Read a file\",\"parameters\":"
                              "{\"type\":\"object\",\"properties\":{\"path\":{\"type\":\"string\"}},\"required\":[\"path\"]}}}]";
    const std::vector<ai::message> turns = { { "user", "Answer with the one word: yes" } };

    if(native) {
        ai::anthropic::request q;

        q.model = model;
        q.messages = turns;
        q.tools = tools;
        q.max_tokens = 1024;
        q.cache = false;

        return q.str();
    }

    oa::request q;

    q.model = model;
    q.messages = turns;
    q.tools = tools;

    return q.str();
}

std::string address(const std::string& typed, std::string& url) {
    std::string s = typed;

    // As the rest of it is not said again, there being a password in it perhaps.
    for(const unsigned char c : s)
        if(c <= ' ' || c >= 0x7f) return "An address has no spaces, and only plain letters.";

    std::size_t at = s.find("://");

    if(at == std::string::npos) {
        s = (is_here("http://" + s) ? "http://" : "https://") + s;
        at = s.find("://");
    }

    const std::string scheme = lower(s.substr(0, at));

    if(scheme != "http" && scheme != "https") return "An address begins with https://, or http://.";

    s = scheme + s.substr(at);
    at = scheme.size() + 3;

    if(s.find_first_of("?#") != std::string::npos) return "An address of this kind has no ? and no # in it.";

    // Who can read the config would have it.
    if(s.substr(at, s.find('/', at) - at).find('@') != std::string::npos) return "There is a name or a password in that. A key is asked for by itself.";

    while(s.size() > at && s.back() == '/') s.pop_back();

    if(s.find('/', at) == std::string::npos) s += "/v1";

    if(server_of(s).empty()) return "That is no address of a server.";

    url = s;

    return "";
}

std::vector<oa::listing> usable(const std::vector<oa::listing>& all) {
    std::vector<oa::listing> out;

    for(const oa::listing& l : all)
        if(!l.id.empty() && l.id.size() <= 200 && std::all_of(l.id.begin(), l.id.end(), [](unsigned char c) { return c > ' ' && c < 0x7f; })) out.push_back(l);

    return out;
}

std::vector<oa::listing> meant(const std::vector<oa::listing>& all, const std::string& typed) {
    std::vector<oa::listing> out;

    for(const oa::listing& l : all) {
        if(l.id == typed) return { l };
        if(lower(l.id).find(lower(typed)) != std::string::npos) out.push_back(l);
    }

    return out;
}

std::string write(const std::string& path, const std::string& text) {
    for(std::size_t at = path.find('/', 1); at != std::string::npos; at = path.find('/', at + 1)) {
        const std::string dir = path.substr(0, at);

        if(::mkdir(dir.c_str(), 0700) != 0 && errno != EEXIST && ::access(dir.c_str(), F_OK) != 0) return dir + ": " + std::strerror(errno);
    }

    // Nor through a link that leads nowhere yet.
    const int fd = ::open(path.c_str(), O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW | O_CLOEXEC, 0600);

    if(fd < 0) return path + ": " + std::strerror(errno);

    std::size_t at = 0;
    int bad = 0;

    while(at < text.size() && !bad) {
        const ssize_t n = ::write(fd, text.data() + at, text.size() - at);

        if(n > 0) at += std::size_t(n);
        else if(n < 0 && errno != EINTR) bad = errno;
    }

    if(::close(fd) != 0 && !bad) bad = errno;

    if(bad) { ::unlink(path.c_str()); return path + ": " + std::strerror(bad); }

    return "";
}

bool is_first() {
    const std::string path = config_path();

    struct stat st;

    return !path.empty() && ::isatty(STDIN_FILENO) && ::isatty(STDOUT_FILENO) && ::lstat(path.c_str(), &st) != 0 && (errno == ENOENT || errno == ENOTDIR);
}

end run(std::ostream& out) {
    const std::string path = config_path();

    struct stat st;

    asking a(out, path, ::lstat(path.c_str(), &st) == 0);

    try { return a.all(); }
    catch(gone&) { out << "Nothing is written.\n"; }

    return end::left;
}

}
}
}
}
