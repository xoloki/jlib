/* -*- mode: C++ c-basic-offset: 4 -*-
 *
 * Copyright (c) 2008 Joey Yandle <xoloki@gmail.com>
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

// A filter for OpenPGP, by the gpg that is installed: encrypt, decrypt, sign and
// verify. What it writes is all of it or nothing, and nothing of what is signed
// by nobody knows whom.

#include <jlib/apps/version.hh>
#include <jlib/crypt/gpg.hh>

#include <fstream>
#include <iostream>
#include <iterator>
#include <stdexcept>
#include <string>
#include <vector>

#include <clocale>

namespace gpg = jlib::crypt::gpg;

namespace {

const char* const USAGE =
    "usage: jgpg encrypt -r WHO [-r WHO]... [-u WHO] [FILE]\n"
    "       jgpg decrypt [FILE]\n"
    "       jgpg sign [-u WHO] [--detached] [FILE]\n"
    "       jgpg verify [--detached SIGNATURE] [FILE]\n"
    "\n"
    "Reads FILE, or stdin, and writes to stdout. WHO is an address, a name or a\n"
    "fingerprint that is one key's and no other's.\n"
    "\n"
    "  -r WHO         encrypt it to this key; there may be several\n"
    "  -u WHO         sign it with this key; sign without it takes gpg's own choice\n"
    "  --detached     the signature by itself, as a mail has it\n"
    "  --always-trust also a key, or a signature by one, that gpg does not know\n"
    "                 to be whose it says\n"
    "  --help\n"
    "  --version\n"
    "\n"
    "verify and decrypt say on stderr who has signed it. The status is 1 if a\n"
    "signature is not good, and then nothing is written; and for verify also if\n"
    "there is none.\n";

struct usage : std::runtime_error { using std::runtime_error::runtime_error; };

std::string all_of(const std::string& file) {
    if(file.empty() || file == "-") return std::string((std::istreambuf_iterator<char>(std::cin)), {});

    std::ifstream in(file, std::ios::binary);
    std::string s((std::istreambuf_iterator<char>(in)), {});
    if(!in.is_open() || in.bad()) throw std::runtime_error("cannot read " + file);

    return s;
}

/** The one that it is, or it is said which it could be: to encrypt to all of them would be to encrypt to a stranger. */
gpg::key::ptr one(gpg::ctx& c, const std::string& who, bool secret) {
    gpg::key::list good;
    for(const gpg::key::ptr& k : c.keys(who, secret)) if(secret ? k->signs() : k->encrypts()) good.push_back(k);

    if(good.size() == 1) return good.front();

    std::string s = std::string(good.empty() ? "there is no key to " : "there is more than one key to ") + (secret ? "sign with" : "encrypt to") + " for \"" + who + "\"";
    for(const gpg::key::ptr& k : good) s += "\n  " + k->fingerprint() + "  " + k->name();

    throw std::runtime_error(s);
}

/** Say who has signed it. */
void say(gpg::ctx& c, gpgme_verify_result_t r, bool good) {
    std::string s;

    for(gpgme_signature_t i = r ? r->signatures : nullptr; i; i = i->next) {
        const std::string by = i->fpr ? i->fpr : "";
        s += (good ? "good signature by " : "NOT a good signature, by ") + by + "\n";
    }

    // Afterwards, since what GPGME has said is gone with the next question.
    std::vector<std::string> lines;
    for(std::size_t at = 0, end; (end = s.find('\n', at)) != std::string::npos; at = end + 1) lines.push_back(s.substr(at, end - at));

    for(const std::string& l : lines) {
        const gpg::key::list k = c.keys(l.substr(l.rfind(' ') + 1));
        std::cerr << "jgpg: " << l << (k.size() == 1 ? "  " + k.front()->name() : "") << "\n";
    }

    if(lines.empty()) std::cerr << "jgpg: it is not signed\n";
}

int run(const std::vector<std::string>& args) {
    if(args.empty()) throw usage("encrypt, decrypt, sign or verify?");

    const std::string what = args[0];
    std::vector<std::string> to;
    std::string by, file, signature;
    bool detached = false;
    gpg::trust trust = gpg::trust::required;

    for(std::size_t i = 1; i < args.size(); i++) {
        const std::string& a = args[i];
        const auto next = [&] { if(++i == args.size()) throw usage(a + " wants something after it"); return args[i]; };

        if(a == "-r" && what == "encrypt") to.push_back(next());
        else if(a == "-u" && (what == "encrypt" || what == "sign")) by = next();
        else if(a == "--detached" && what == "sign") detached = true;
        else if(a == "--detached" && what == "verify") { detached = true; signature = next(); }
        else if(a == "--always-trust" && what != "sign") trust = gpg::trust::always;
        else if(a.size() > 1 && a[0] == '-') throw usage(what + " does not know " + a);
        else if(!file.empty()) throw usage("one file at a time");
        else file = a;
    }

    if(what != "encrypt" && what != "decrypt" && what != "sign" && what != "verify") throw usage("there is no " + what);
    if(what == "encrypt" && to.empty()) throw usage("encrypt it to whom? -r says it");

    gpg::ctx c;
    c.armor();

    if(!by.empty()) c.signer(one(c, by, true));

    std::string out;

    if(what == "encrypt") {
        gpg::key::list all;
        for(const std::string& w : to) all.push_back(one(c, w, false));

        const gpg::data::ptr plain = gpg::data::create(all_of(file));
        out = (by.empty() ? c.encrypt(all, plain, trust) : c.encrypt_sign(all, plain, trust))->read();
    }
    else if(what == "sign") {
        out = c.sign(gpg::data::create(all_of(file)), detached ? GPGME_SIG_MODE_DETACH : GPGME_SIG_MODE_CLEAR)->read();
    }
    else {
        const gpg::data::ptr in = gpg::data::create(all_of(file)), plain = gpg::data::create();
        gpgme_verify_result_t r;

        if(what == "decrypt") r = c.decrypt(in, plain);
        else if(detached) r = c.verify_detached(gpg::data::create(all_of(signature)), in);
        else r = c.verify(in, plain);

        const bool any = r && r->signatures, good = gpg::verified(r, trust);

        if(!detached) out = plain->read();
        say(c, r, good);

        if(any ? !good : what == "verify") return 1;
    }

    std::cout << out << std::flush;
    if(!std::cout) throw std::runtime_error("cannot write all of it");

    return 0;
}

}

int main(int argc, char** argv) {
    std::setlocale(LC_ALL, "");

    const std::vector<std::string> args(argv + 1, argv + argc);

    for(const std::string& a : args) if(a == "--help" || a == "-h") { std::cout << USAGE; return 0; }
    for(const std::string& a : args) if(a == "--version") { jlib::apps::print_version(std::cout, "jgpg"); return 0; }

    try { return run(args); }
    catch(const usage& e) {
        std::cerr << "jgpg: " << e.what() << "\n\n" << USAGE;
        return 2;
    }
    catch(const std::exception& e) {
        std::cerr << "jgpg: " << e.what() << "\n";
        return 1;
    }
}
