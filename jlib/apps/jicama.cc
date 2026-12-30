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

/*
 * jicama: mail, read in the terminal (#603).
 *
 * What it is made of is in mail/, and the pages that it shows a mail as are
 * jynx's, in browser/. A mail is taken apart in a box, and where there is none
 * jicama does not start: jmail's `raw` has a mail as it came.
 */

#include <jlib/apps/browser/pictures.hh>
#include <jlib/apps/mail/account.hh>
#include <jlib/apps/mail/letter.hh>
#include <jlib/apps/mail/message.hh>
#include <jlib/apps/mail/password.hh>
#include <jlib/apps/mail/tui.hh>
#include <jlib/apps/mail/writing.hh>
#include <jlib/apps/version.hh>

#include <jlib/sys/box.hh>
#include <jlib/sys/keychain.hh>

#include <unistd.h>

#include <algorithm>
#include <cstdlib>
#include <cstring>
#include <iostream>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string>
#include <vector>

namespace mail = jlib::apps::mail;
namespace sys = jlib::sys;

namespace {

const int FINE = 0, FAILED = 1, USAGE = 2;

struct usage_error : std::runtime_error {
    using std::runtime_error::runtime_error;
};

struct options {
    std::string account;
    std::string forget;
    bool list = false;
    bool ask = false;
    bool plain = false;
    bool mouse = true;
};

void usage(std::ostream& to) {
    to << "usage: jicama [options] [ACCOUNT]\n"
          "\n"
          "Mail, read in the terminal. ? says what the keys do.\n"
          "\n"
          "ACCOUNT is an address at Gmail or iCloud, or imaps://NAME@SERVER/, or\n"
          "imap://NAME@SERVER/?tls=starttls. Nothing goes over anything but TLS.\n"
          "\n"
          "The first time it asks for a password. Gmail and iCloud want one made for\n"
          "jicama, an app password, and not the one that you log in with:\n"
          "\n"
          "  Gmail    https://myaccount.google.com/apppasswords\n"
          "  iCloud   https://account.apple.com, under Sign-In and Security\n"
          "\n"
          "On macOS it is kept in the Keychain once it has worked, and after that\n"
          "jicama needs to be told no more than which account, if there are several.\n"
          "Elsewhere there is nowhere safe to keep it, and it asks each time.\n"
          "\n"
          "  --accounts          list those that it has a password for\n"
          "  --forget ACCOUNT    have the password be gone\n"
          "  --ask               ask for the password, and do not keep it\n"
          "  --plain             no colours\n"
          "  --no-mouse          leave the mouse to the terminal: dragging selects\n"
          "  --help\n"
          "  --version\n"
          "\n"
          "A mail is written with $EDITOR. To send from an account that is a URL it has\n"
          "to say how: imaps://NAME@SERVER/?send=SERVER&from=ADDRESS\n"
          "\n"
          "A mail that is opened is marked as read. Nothing is ever erased, only moved\n"
          "to the trash. Nothing is kept on disk but what is being written, for as long\n"
          "as the editor has it, and nothing that a mail has somewhere else is fetched.\n";
}

options read_options(int argc, char** argv) {
    options o;

    for(int i = 1; i < argc; i++) {
        const std::string a = argv[i];

        if(a == "--accounts") o.list = true;
        else if(a == "--ask") o.ask = true;
        else if(a == "--plain") o.plain = true;
        else if(a == "--no-mouse") o.mouse = false;
        else if(a == "--forget") {
            if(i + 1 == argc) throw usage_error(a + " wants an account");
            o.forget = argv[++i];
        }
        else if(a.size() > 1 && a[0] == '-') throw usage_error("no such option: " + mail::clean(a));
        else if(!o.account.empty()) throw usage_error("one account at a time");
        else o.account = a;
    }

    return o;
}

/** The passwords, by the account as it was typed; or none, where there is nowhere to keep them. */
std::unique_ptr<sys::keychain> passwords() {
    return sys::keychain::there() ? std::make_unique<sys::keychain>("jicama") : nullptr;
}

int remembered(const options& o) {
    const std::unique_ptr<sys::keychain> all = passwords();
    if(!all) throw std::runtime_error("there is nowhere here that is safe to keep a password, so there are none");

    if(o.forget.empty()) {
        for(const std::string& s : all->names()) std::cout << mail::clean(s) << "\n";
        return FINE;
    }

    if(!all->has(o.forget)) throw std::runtime_error("there is no password for " + mail::clean(o.forget));
    all->forget(o.forget);

    return FINE;
}

/** Whose mail: who was said, or the only one there is. */
std::string whose(const options& o, const sys::keychain* all) {
    if(!o.account.empty()) return o.account;

    const std::vector<std::string> known = all ? all->names() : std::vector<std::string>();

    if(known.size() == 1) return known[0];
    if(known.empty()) throw usage_error("whose mail is it? jicama you@gmail.com, say");

    std::string s = "which account?";
    for(const std::string& k : known) s += "\n  jicama " + mail::clean(k);

    throw std::runtime_error(s);
}

/** Whether a mail can be taken apart here. Whatever is made of nothing, it was in a box. */
void need_a_box() {
    try { sys::box::run(mail::SUMMARIES, std::string(4, '\0')); }
    catch(const sys::box::unavailable& e) {
        throw std::runtime_error("a mail is a stranger's, and there is no safe way to take one apart here (" + std::string(e.what()) + ")");
    }
}

/** What is beside this program if there is one, and else what the shell would find. */
std::string jynx(const std::string& self) {
    const std::size_t slash = self.rfind('/');

    if(slash != std::string::npos) {
        const std::string beside = self.substr(0, slash + 1) + "jynx";
        if(::access(beside.c_str(), X_OK) == 0) return beside;
    }

    return "jynx";
}

int run(const options& o, const std::string& self) {
    const char* const term = std::getenv("TERM");

    if(!::isatty(STDIN_FILENO) || !::isatty(STDOUT_FILENO) || !term || !*term || std::strcmp(term, "dumb") == 0)
        throw std::runtime_error("this is for a terminal; jmail is for a script");

    need_a_box();

    const std::unique_ptr<sys::keychain> all = passwords();

    mail::start from;
    from.name = whose(o, all.get());
    from.where = mail::server_of(from.name);
    from.browser = jynx(self);

    std::optional<std::string> kept;
    if(all && !o.ask && all->has(from.name)) kept = all->get(from.name);

    if(kept) from.password = *kept;
    else {
        from.password = mail::password(from.name);

        // Tried before it is kept, and before there is a screen that would hide
        // what is wrong with it.
        std::cerr << "asking " << mail::clean(from.where.get_host()) << "...\n";
        mail::account(from.where).open(from.password);

        if(all && !o.ask) {
            try { all->put(from.name, from.password); }
            catch(std::exception& e) { std::cerr << "jicama: the password is not kept: " << mail::clean(e.what()) << "\n"; ::sleep(2); }
        }
    }

    const char* const no_color = std::getenv("NO_COLOR");

    return mail::go(from, !o.plain && !(no_color && *no_color), o.mouse);
}

}

int main(int argc, char** argv) {
    // First of all: in a box this is where it goes another way.
    sys::box::serve(argc, argv, { { mail::LETTER, mail::letter_in_a_box }, { mail::SUMMARIES, mail::summaries_in_a_box },
                                  { mail::PICTURE, mail::picture_in_a_box }, { mail::ATTACHMENT, mail::attachment_in_a_box }, { mail::ORIGIN, mail::origin_in_a_box },
                                  { mail::MESSAGE, mail::message_in_a_box } });

    for(int i = 1; i < argc; i++) if(std::string(argv[i]) == "--help") { usage(std::cout); return FINE; }
    for(int i = 1; i < argc; i++) if(std::string(argv[i]) == "--version") { jlib::apps::print_version(std::cout, "jicama"); return FINE; }

    try {
        const options o = read_options(argc, argv);

        return o.list || !o.forget.empty() ? remembered(o) : run(o, argv[0]);
    }
    catch(usage_error& e) {
        std::cerr << "jicama: " << e.what() << "\n\n";
        usage(std::cerr);
        return USAGE;
    }
    catch(std::exception& e) {
        // Some of it is what a server said.
        std::cerr << "jicama: " << mail::clean(e.what(), true) << "\n";
        return FAILED;
    }
}
