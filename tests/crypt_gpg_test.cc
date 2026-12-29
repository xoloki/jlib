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

// The GPGME wrapper, with keys made here: that a signature which is not good is
// not taken for one, and that nothing is encrypted to nobody, or to a stranger.

#include "gpghome.hh"

#include <functional>
#include <type_traits>

namespace gpg = jlib::crypt::gpg;
using namespace jlib::tests;

static int failures = 0;

static void ok(const std::string& what, bool good, const std::string& detail = "") {
    if(!good) ++failures;
    std::cout << (good ? "  ok   " : "  FAIL ") << what;
    if(!good && !detail.empty()) std::cout << ": " << detail;
    std::cout << std::endl;
}

/** What it says when it fails, or nothing. */
static std::string wrong(const std::function<void()>& f) {
    try { f(); }
    catch(const gpg::exception& e) { return e.what(); }
    return "";
}

static void bytes() {
    std::cout << "bytes:\n";

    std::string all;
    for(int i = 0; i < 100000; i++) all += char(i * 7);

    const gpg::data::ptr d = gpg::data::create(all);
    ok("as they were", d->read() == all);
    ok("and then none", d->read().empty());
    d->rewind();
    ok("or only some, and the rest after", d->read(5000) == all.substr(0, 5000) && d->read(0).empty() && d->read() == all.substr(5000));

    const gpg::data::ptr w = gpg::data::create();
    w->write(all);
    w->write("x");
    w->rewind();
    ok("what is written can be read", w->read() == all + "x");
    ok("none are none", gpg::data::create("")->read().empty());

    // Each has something of GPGME's that is given back once.
    ok("none of them can be copied", !std::is_copy_constructible_v<gpg::data> && !std::is_copy_constructible_v<gpg::key> && !std::is_copy_constructible_v<gpg::ctx> &&
       !std::is_copy_assignable_v<gpg::data> && !std::is_copy_assignable_v<gpg::key> && !std::is_copy_assignable_v<gpg::ctx>);
}

static void signatures(gpg::ctx& c, const gpg::key::ptr& me) {
    std::cout << "signatures:\n";

    const std::string text = "the quick brown fox";
    const auto of = [](const std::string& s) { return gpg::data::create(s); };

    c.signer(me);
    const std::string sig = c.sign(of(text), GPGME_SIG_MODE_DETACH)->read();
    const std::string whole = c.sign(of(text))->read();

    ok("nothing is not a good one", !gpg::verified(nullptr));
    ok("a good one by itself is", gpg::verified(c.verify_detached(of(sig), of(text))));

    const gpg::data::ptr out = gpg::data::create();
    ok("and one with the message in it, which can be read then", gpg::verified(c.verify(of(whole), out)) && out->read() == text);

    // GPGME says of each of these that the operation went well.
    bool said = true;
    ok("of another text it is not, and nothing is thrown", wrong([&] { said = gpg::verified(c.verify_detached(of(sig), of("the quick brown dog"))); }).empty() && !said);
    ok("also if it does not matter whose the key is", !gpg::verified(c.verify_detached(of(sig), of("the quick brown dog")), gpg::trust::always));
    ok("nor of less of it", !gpg::verified(c.verify_detached(of(sig), of(text.substr(0, text.size() - 1)))));

    said = true;
    wrong([&] { said = gpg::verified(c.verify(of(sig), gpg::data::create())); });
    ok("nor is one by itself that is taken for one with a message", !said);
}

static void which_can(gpg::ctx& c) {
    std::cout << "what a key is for:\n";

    const auto only = [&c](const std::string& who) { const gpg::key::list l = c.keys(who, true); return l.size() == 1 ? l.front() : nullptr; };

    if(gpgme_op_createkey(c.gpgme(), "Sig <sig@example.invalid>", "ed25519", 0, 0, nullptr, GPGME_CREATE_NOPASSWD | GPGME_CREATE_SIGN)) { ok("one to sign with", false); return; }
    const gpg::key::ptr sig = only("sig@example.invalid");
    ok("one that is to sign with is not to encrypt to", sig && sig->signs() && !sig->encrypts());

    if(gpgme_op_createkey(c.gpgme(), "Old <old@example.invalid>", "default", 0, 1, nullptr, GPGME_CREATE_NOPASSWD)) { ok("one for a second", false); return; }
    ::sleep(2);
    const gpg::key::ptr old = only("old@example.invalid");
    ok("one that has expired is for nothing", old && !old->signs() && !old->encrypts());
}

static void encryption(gpg::ctx& c, const gpg::key::ptr& me) {
    std::cout << "encryption:\n";

    const auto plain = [] { return gpg::data::create("secret"); };
    const auto back = [&c](const gpg::data::ptr& cipher, bool* good = nullptr) {
        const gpg::data::ptr p = gpg::data::create();
        const gpgme_verify_result_t r = c.decrypt(cipher, p);
        if(good) *good = gpg::verified(r);
        return p->read();
    };

    const std::string cipher = c.encrypt({ me }, plain())->read();
    bool good = true;
    ok("to oneself, and back", cipher.find("secret") == std::string::npos && back(gpg::data::create(cipher), &good) == "secret");
    ok("which nobody has signed", !good);
    ok("or signed as well", back(c.encrypt_sign({ me }, plain()), &good) == "secret" && good);

    std::string bent = cipher;
    bent[bent.size() / 2] ^= 1;
    ok("one that was changed is an error", !wrong([&] { back(gpg::data::create(bent)); }).empty());

    ok("to nobody is an error", wrong([&] { c.encrypt({}, plain()); }).find("nobody") != std::string::npos);
    ok("and so is a key that is none, before anybody after it is left out", !wrong([&] { c.encrypt({ me, nullptr, me }, plain()); }).empty());
    ok("which cannot be made", !wrong([] { gpg::key k(nullptr); }).empty());

    const std::vector<gpgme_key_t> all = gpg::key::to_array({ me, me });
    ok("they are given with a null at the end", all.size() == 3 && all[0] == me->gpgme() && !all[2]);

    // Somebody whose key has come from somewhere, as a mail's does.
    const gpg_home elsewhere;
    gpg::ctx other;
    gpgme_ctx_set_engine_info(other.gpgme(), GPGME_PROTOCOL_OpenPGP, nullptr, elsewhere.name().c_str());

    if(!make_key(other, "Eve <eve@example.invalid>") || !hand_over(other, c, "eve@example.invalid")) { ok("another key", false); return; }

    const gpg::key::list eve = c.keys("eve@example.invalid");
    ok("a key that was handed over is there, and not its secret", eve.size() == 1 && eve.front()->name() == "Eve <eve@example.invalid>" && c.keys("eve@example.invalid", true).empty());
    if(eve.empty()) return;

    ok("a stranger's is refused", !wrong([&] { c.encrypt(eve, plain()); }).empty());
    ok("also if one's own is there too", !wrong([&] { c.encrypt({ me, eve.front() }, plain()); }).empty());
    ok("if one does not say that it is all right", wrong([&] { c.encrypt(eve, plain(), gpg::trust::always); }).empty());

    other.signer(other.keys("eve@example.invalid", true).front());
    const std::string sig = other.sign(gpg::data::create("I am the bank"), GPGME_SIG_MODE_DETACH)->read();
    const auto by_eve = [&](gpg::trust t) { return gpg::verified(c.verify_detached(gpg::data::create(sig), gpg::data::create("I am the bank")), t); };
    ok("and what a stranger has signed is not good, though the signature is", !by_eve(gpg::trust::required) && by_eve(gpg::trust::always));
}

int main() {
    // Before anything else, so that no key of anybody's is touched.
    const gpg_home home;
    home.use();

    try {
        std::unique_ptr<gpg::ctx> c;
        try { c = std::make_unique<gpg::ctx>(); }
        catch(const std::exception& e) { skip(std::string("there is no gpg: ") + e.what()); }

        bytes();

        ok("there are no keys yet", c->keys().empty());
        if(!make_key(*c, "Ann <ann@example.invalid>")) skip("gpg makes no key here");

        const gpg::key::list mine = c->keys("ann@example.invalid", true);
        ok("and then one", mine.size() == 1 && mine.front()->signs() && mine.front()->encrypts() && mine.front()->fingerprint().size() >= 40);
        ok("and none for somebody else", c->keys("bob@example.invalid").empty());

        if(!mine.empty()) {
            signatures(*c, mine.front());
            encryption(*c, mine.front());
            which_can(*c);
        }
    }
    catch(const std::exception& e) { ok("without an exception", false, e.what()); }

    std::cout << "\n" << (failures ? "FAILED" : "PASSED") << std::endl;

    return failures ? 1 : 0;
}
