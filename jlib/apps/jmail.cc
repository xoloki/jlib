/* -*- mode: C++ c-basic-offset: 4 -*-
 *
 * Copyright (c) 1999-2026 Joey Yandle <xoloki@gmail.com>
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

/**
 * jmail: mail for a script, one command at a time and as plain text (#603).
 *
 * It was jlib-mail, which was a prompt. jicama is to be the one to read mail
 * with.
 *
 * It reads and changes nothing, not even what has been read. A mail is taken
 * apart in a box, and where there is none it is not taken apart: `raw` has it
 * as it came.
 */

#include <jlib/apps/mail/account.hh>
#include <jlib/apps/mail/message.hh>

#include <jlib/sys/box.hh>

#include <termios.h>
#include <unistd.h>

#include <cstdlib>
#include <fstream>
#include <iostream>
#include <iterator>
#include <stdexcept>
#include <string>
#include <vector>

namespace mail = jlib::apps::mail;

namespace {

const int FINE = 0, FAILED = 1, USAGE = 2;

struct usage_error : std::runtime_error {
    using std::runtime_error::runtime_error;
};

void usage(std::ostream& to) {
    to << "usage: jmail [OPTIONS] ACCOUNT folders\n"
          "       jmail [OPTIONS] ACCOUNT list\n"
          "       jmail [OPTIONS] ACCOUNT search WORDS\n"
          "       jmail [OPTIONS] ACCOUNT read UID\n"
          "       jmail [OPTIONS] ACCOUNT raw UID\n"
          "       jmail [OPTIONS] show FILE | -\n"
          "\n"
          "ACCOUNT is an address at Gmail or iCloud, or imaps://NAME@SERVER/, or\n"
          "imap://NAME@SERVER/?tls=starttls. Nothing goes over anything but TLS.\n"
          "\n"
          "The password is asked for, or is the first line of what comes in if that\n"
          "is no terminal. Gmail and iCloud want one made for jmail, an app password,\n"
          "and not the one that you log in with.\n"
          "\n"
          "  folders          the names of them\n"
          "  list             the last in a folder, the newest at the end: UID, N if\n"
          "                   it has not been read or -, when it came, from whom, what\n"
          "                   they call themselves, and the subject, with tabs between\n"
          "  search WORDS     the same, of those that have these words in them\n"
          "  read UID         one of them, as text\n"
          "  raw UID          one of them, just as it came\n"
          "  show FILE        one that is in a file, as read has it\n"
          "\n"
          "  --folder NAME    and not INBOX\n"
          "  --last N         how many list and search give, 20 if this is not said\n"
          "  --width N        how wide to make a mail that is HTML, 80\n"
          "  --html           the HTML of a mail that is both\n"
          "  --help\n"
          "\n"
          "Nothing is changed, nor marked as read, and nothing that a mail has\n"
          "somewhere else is fetched.\n";
}

struct options {
    std::string folder = "INBOX";
    std::size_t last = 20;
    mail::options how;
    std::vector<std::string> words;
};

unsigned long number(const std::string& what, const std::string& s, unsigned long most) {
    if(s.empty() || s.size() > 10 || s.find_first_not_of("0123456789") != std::string::npos ||
       std::stoull(s) < 1 || std::stoull(s) > most)
        throw usage_error(what + " wants a number, from 1 to " + std::to_string(most));

    return std::stoul(s);
}

options read_options(int argc, char** argv) {
    options o;

    for(int i = 1; i < argc; i++) {
        const std::string a = argv[i];
        const auto value = [&]() -> std::string {
            if(i + 1 == argc) throw usage_error(a + " wants a value");
            return argv[++i];
        };

        if(a == "--folder") o.folder = value();
        else if(a == "--last") o.last = number(a, value(), 10000);
        else if(a == "--width") o.how.width = number(a, value(), 1000);
        else if(a == "--html") o.how.html = true;
        else if(a.size() > 1 && a[0] == '-') throw usage_error("no such option: " + mail::clean(a));
        else o.words.push_back(a);
    }

    return o;
}

/** From a terminal, without showing it, or a line of what comes in. */
std::string password(const std::string& whose) {
    std::string s;
    struct termios was;

    if(::isatty(STDIN_FILENO) && ::tcgetattr(STDIN_FILENO, &was) == 0) {
        std::cerr << "password for " << mail::clean(whose) << ": " << std::flush;

        struct termios quiet = was;
        quiet.c_lflag &= ~tcflag_t(ECHO);
        ::tcsetattr(STDIN_FILENO, TCSAFLUSH, &quiet);
        std::getline(std::cin, s);
        ::tcsetattr(STDIN_FILENO, TCSAFLUSH, &was);

        std::cerr << "\n";
    }
    else std::getline(std::cin, s);

    if(!s.empty() && s.back() == '\r') s.pop_back();
    if(s.empty()) throw std::runtime_error("there is no password");

    return s;
}

std::string in_a_box(const std::string& name, const std::string& input) {
    jlib::sys::box::limits most;
    most.memory = mail::memory_for(input.size());

    return jlib::sys::box::run(name, input, most);
}

void print(const mail::message& m) {
    const auto say = [](const char* name, const std::string& s) { if(!s.empty()) std::cout << name << ": " << s << "\n"; };

    say("From", m.from.address + (m.from.name.empty() ? "" : " (" + m.from.name + ")"));
    say("To", m.to);
    say("Cc", m.cc);
    say("Date", m.date);
    say("Subject", m.subject);

    std::cout << "\n" << m.text;
    if(!m.text.empty() && m.text.back() != '\n') std::cout << "\n";

    if(!m.links.empty()) std::cout << "\n";
    for(std::size_t i = 0; i < m.links.size(); i++) std::cout << "[" << i + 1 << "] " << m.links[i] << "\n";

    if(!m.attachments.empty()) std::cout << "\n";
    for(const mail::attachment& a : m.attachments)
        std::cout << "attached: " << (a.name.empty() ? "(no name)" : a.name) << ", " << a.type << ", " << a.size << " bytes\n";
}

void print(const std::vector<mail::entry>& all) {
    std::vector<std::string> heads;
    for(const mail::entry& e : all) heads.push_back(e.head);

    const std::vector<mail::summary> said = mail::summaries(heads, in_a_box);

    for(std::size_t i = 0; i < all.size(); i++)
        std::cout << all[i].uid << "\t" << (all[i].seen ? "-" : "N") << "\t" << all[i].date << "\t"
                  << said[i].from.address << "\t" << said[i].from.name << "\t" << said[i].subject << "\n";
}

std::string from_file(const std::string& name) {
    if(name == "-") return std::string(std::istreambuf_iterator<char>(std::cin), {});

    std::ifstream in(name, std::ios::binary);
    if(!in) throw std::runtime_error("cannot read " + mail::clean(name));

    return std::string(std::istreambuf_iterator<char>(in), {});
}

void run(const options& o) {
    const std::vector<std::string>& w = o.words;

    if(w.empty()) throw usage_error("no account, and nothing to do");

    if(w[0] == "show") {
        if(w.size() != 2) throw usage_error("show wants a file");
        print(mail::read(from_file(w[1]), o.how, in_a_box));
        return;
    }

    if(w.size() < 2) throw usage_error("nothing to do");

    const std::string& what = w[1];
    const bool one = what == "read" || what == "raw", none = what == "folders" || what == "list";

    if(!one && !none && what != "search") throw usage_error("no such command: " + mail::clean(what));
    if(w.size() != (none ? 2 : 3)) throw usage_error(what + (none ? " wants nothing more" : one ? " wants a UID" : " wants some words, as one argument"));

    const unsigned long uid = one ? number(what, w[2], 4294967295UL) : 0;

    mail::account a(mail::server_of(w[0]));
    a.open(password(w[0]));

    if(what == "folders") {
        for(const std::string& f : a.folders()) std::cout << mail::clean(f) << "\n";
        return;
    }

    a.enter(o.folder);

    if(what == "list") print(a.last(o.last));
    else if(what == "search") print(a.with(w[2], o.last));
    else if(what == "raw") std::cout << a.raw(uid);
    else print(mail::read(a.raw(uid), o.how, in_a_box));
}

}

int main(int argc, char** argv) {
    // First of all: in a box this is where it goes another way.
    jlib::sys::box::serve(argc, argv, { { mail::MESSAGE, mail::message_in_a_box }, { mail::SUMMARIES, mail::summaries_in_a_box } });

    for(int i = 1; i < argc; i++) if(std::string(argv[i]) == "--help") { usage(std::cout); return FINE; }

    try {
        run(read_options(argc, argv));
        std::cout << std::flush;

        if(!std::cout) throw std::runtime_error("could not write what was asked for");

        return FINE;
    }
    catch(usage_error& e) {
        std::cerr << "jmail: " << e.what() << "\n";
        usage(std::cerr);
        return USAGE;
    }
    catch(std::exception& e) {
        // Some of it is what a server said.
        std::cerr << "jmail: " << mail::clean(e.what()) << "\n";
        return FAILED;
    }
}
