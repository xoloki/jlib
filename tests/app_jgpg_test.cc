/* -*- mode: C++ c-basic-offset: 4 -*-
 *
 * Copyright (c) 1999 Joey Yandle <xoloki@gmail.com>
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

// jgpg as it is used: from a file or stdin to stdout, with keys made here.

#include "gpghome.hh"

#include <jlib/sys/sys.hh>

#include <fstream>
#include <vector>

namespace gpg = jlib::crypt::gpg;
using namespace jlib::tests;

static int failures = 0;

static void ok(const std::string& what, bool good, const std::string& detail = "") {
    if(!good) ++failures;
    std::cout << (good ? "  ok   " : "  FAIL ") << what;
    if(!good && !detail.empty()) std::cout << ": " << detail;
    std::cout << std::endl;
}

struct result {
    int status;
    std::string out, err;

    std::string all() const { return "status " + std::to_string(status) + "\n" + out + err; }
};

static result run(std::vector<std::string> args) {
    const char* const p = std::getenv("JGPG");
    args.insert(args.begin(), p ? p : "../jlib/apps/jgpg");

    result r;
    r.status = jlib::sys::run(args, r.out, r.err);
    return r;
}

static bool has(const std::string& s, const std::string& what) { return s.find(what) != std::string::npos; }

int main() {
    const gpg_home home, elsewhere;
    home.use();

    try {
        std::unique_ptr<gpg::ctx> c;
        try { c = std::make_unique<gpg::ctx>(); }
        catch(const std::exception& e) { skip(std::string("there is no gpg: ") + e.what()); }

        if(!make_key(*c, "Ann <ann@example.invalid>") || !make_key(*c, "Anna <anna@example.invalid>")) skip("gpg makes no key here");

        gpg::ctx other;
        gpgme_ctx_set_engine_info(other.gpgme(), GPGME_PROTOCOL_OpenPGP, nullptr, elsewhere.name().c_str());
        if(!make_key(other, "Eve <eve@example.invalid>") || !hand_over(other, *c, "eve@example.invalid")) skip("gpg hands no key over here");

        const auto file = [&home](const std::string& name, const std::string& s) {
            const std::string f = home.name() + "/" + name;
            std::ofstream(f, std::ios::binary) << s;
            return f;
        };

        const std::string text = std::string("a\0b\n", 4) + std::string(100000, 'x') + "\n";
        const std::string plain = file("plain", text), words = file("words", "I owe you\n"), others = file("others", "I owe you nothing\n");

        std::cout << "encrypt and decrypt:\n";
        result r = run({ "encrypt", "-r", "<ann@example.invalid>", plain });
        ok("is text", r.status == 0 && has(r.out, "-----BEGIN PGP MESSAGE-----"), r.all());
        const std::string cipher = file("cipher", r.out);
        r = run({ "decrypt", cipher });
        ok("and back, every byte", r.status == 0 && r.out == text && has(r.err, "it is not signed"), r.err);

        r = run({ "encrypt", "-r", "<ann@example.invalid>", "-u", "<ann@example.invalid>", plain });
        r = run({ "decrypt", file("signed", r.out) });
        ok("signed as well, and by whom", r.status == 0 && r.out == text && has(r.err, "good signature by ") && has(r.err, "Ann <ann@example.invalid>"), r.err);

        std::cout << "to whom:\n";
        r = run({ "encrypt", "-r", "example.invalid", words });
        ok("one of several is not guessed at, nor is it all of them", r.status == 1 && r.out.empty() && has(r.err, "more than one key") && has(r.err, "Anna <anna@"), r.all());
        r = run({ "encrypt", "-r", "bob@example.invalid", words });
        ok("nobody is nobody", r.status == 1 && r.out.empty() && has(r.err, "no key to encrypt to"), r.all());
        if(gpgme_op_createkey(c->gpgme(), "Sig <sig@example.invalid>", "ed25519", 0, 0, nullptr, GPGME_CREATE_NOPASSWD | GPGME_CREATE_SIGN)) skip("gpg makes no key to sign with");
        r = run({ "encrypt", "-r", "sig@example.invalid", words });
        ok("nor is a key to encrypt to, that is only to sign with", r.status == 1 && r.out.empty() && has(r.err, "no key to encrypt to"), r.all());
        r = run({ "encrypt", "-r", "eve@example.invalid", words });
        ok("a stranger's key is refused", r.status == 1 && r.out.empty(), r.all());
        ok("or not, if one says so", run({ "encrypt", "--always-trust", "-r", "eve@example.invalid", words }).status == 0);
        ok("nobody can sign as somebody else", run({ "sign", "-u", "eve@example.invalid", words }).status == 1);

        std::cout << "sign and verify:\n";
        r = run({ "sign", "-u", "<ann@example.invalid>", words });
        ok("it can still be read", r.status == 0 && has(r.out, "\nI owe you\n") && has(r.out, "BEGIN PGP SIGNATURE"), r.all());
        std::string s = r.out;
        r = run({ "verify", file("clear", s) });
        ok("and is what was signed", r.status == 0 && r.out == "I owe you\n" && has(r.err, "good signature by "), r.all());

        s.replace(s.find("owe"), 3, "owN");
        r = run({ "verify", file("clear", s) });
        ok("one that was changed is not good, and none of it is written", r.status == 1 && r.out.empty() && has(r.err, "NOT a good signature"), r.all());

        r = run({ "sign", "--detached", "-u", "<ann@example.invalid>", words });
        const std::string sig = file("sig", r.out);
        ok("by itself", r.status == 0 && !has(r.out, "owe") && run({ "verify", "--detached", sig, words }).status == 0, r.all());
        r = run({ "verify", "--detached", sig, others });
        ok("of another text it is not good", r.status == 1 && r.out.empty() && has(r.err, "NOT a good signature"), r.all());

        other.signer(other.keys("eve@example.invalid", true).front());
        const std::string bank = file("bank", other.sign(gpg::data::create("I am the bank"))->read());
        r = run({ "verify", bank });
        ok("nor is a stranger's", r.status == 1 && r.out.empty() && has(r.err, "NOT a good signature") && has(r.err, "Eve <eve@"), r.all());
        ok("or it is, if one says so", run({ "verify", "--always-trust", bank }).out == "I am the bank");

        std::cout << "what it does not know:\n";
        for(const std::vector<std::string>& a : std::vector<std::vector<std::string>>{ {}, { "guess" }, { "encrypt", words }, { "encrypt", "-r" }, { "decrypt", "-r", "ann" }, { "sign", "--no", words }, { "decrypt", words, plain } }) {
            r = run(a);
            ok(a.empty() ? "nothing" : a.back(), r.status == 2 && r.out.empty() && has(r.err, "usage: jgpg"), r.all());
        }
        ok("a file that is not there", run({ "decrypt", home.name() + "/none" }).status == 1);
        ok("what is not encrypted", run({ "decrypt", words }).status == 1);
        ok("--help", run({ "--help" }).status == 0);
    }
    catch(const std::exception& e) { ok("without an exception", false, e.what()); }

    std::cout << "\n" << (failures ? "FAILED" : "PASSED") << std::endl;

    return failures ? 1 : 0;
}
