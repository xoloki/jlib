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

#include <jlib/crypt/gpg.hh>

#include <algorithm>
#include <cerrno>
#include <clocale>
#include <cstdio>

namespace jlib {
namespace crypt {
namespace gpg {

namespace {

void check(gpgme_error_t e) { if(gpgme_err_code(e) != GPG_ERR_NO_ERROR) throw exception(e); }

/** Has to be called before anything else, once. */
void begin() {
    static const bool done = [] {
        gpgme_check_version(nullptr);

        // For what gpg says, and what it asks a password with.
        gpgme_set_locale(nullptr, LC_CTYPE, std::setlocale(LC_CTYPE, nullptr));
        return true;
    }();

    (void) done;
}

}

exception::exception(gpgme_error_t e)
    : m_what("gpg error: " + std::string(gpgme_strerror(e)) + " (" + gpgme_strsource(e) + ")"), m_code(gpgme_err_code(e)) {}

exception::exception(const std::string& what) : m_what("gpg error: " + what) {}

data::ptr data::create() {
    begin();

    gpgme_data_t d;
    check(gpgme_data_new(&d));
    return ptr(new data(d));
}

data::ptr data::create(const std::string& bytes) {
    begin();

    gpgme_data_t d;
    check(gpgme_data_new_from_mem(&d, bytes.data(), bytes.size(), 1));
    return ptr(new data(d));
}

data::~data() { gpgme_data_release(m_data); }

std::string data::read(std::size_t most) {
    std::string all;
    char some[4096];

    while(all.size() < most) {
        const ssize_t n = gpgme_data_read(m_data, some, std::min(sizeof some, most - all.size()));

        if(n < 0) throw exception(gpgme_error_from_errno(errno));
        if(n == 0) break;

        all.append(some, std::size_t(n));
    }

    return all;
}

void data::write(const std::string& bytes) {
    for(std::size_t at = 0; at < bytes.size(); ) {
        const ssize_t n = gpgme_data_write(m_data, bytes.data() + at, bytes.size() - at);

        if(n < 0) throw exception(gpgme_error_from_errno(errno));
        if(n == 0) throw exception("not all of it was written");

        at += std::size_t(n);
    }
}

void data::rewind() {
    if(gpgme_data_seek(m_data, 0, SEEK_SET) < 0) throw exception(gpgme_error_from_errno(errno));
}

key::key(gpgme_key_t k) : m_key(k) {
    // To GPGME a null is where a list of keys ends, so one in there would leave
    // out all that are after it.
    if(!k) throw exception("no key");
}

key::~key() { gpgme_key_unref(m_key); }

std::string key::fingerprint() const { return m_key->fpr ? m_key->fpr : ""; }
std::string key::name() const { return m_key->uids && m_key->uids->uid ? m_key->uids->uid : ""; }

namespace {

bool usable(gpgme_key_t k) { return !k->revoked && !k->expired && !k->disabled && !k->invalid; }

}

bool key::encrypts() const { return usable(m_key) && m_key->can_encrypt; }
bool key::signs() const { return usable(m_key) && m_key->can_sign; }

std::vector<gpgme_key_t> key::to_array(const list& l) {
    std::vector<gpgme_key_t> all;

    for(const ptr& k : l) {
        if(!k) throw exception("no key");
        all.push_back(k->gpgme());
    }

    all.push_back(nullptr);
    return all;
}

ctx::ctx(gpgme_protocol_t protocol) {
    begin();
    check(gpgme_engine_check_version(protocol));
    check(gpgme_new(&m_ctx));

    if(const gpgme_error_t e = gpgme_set_protocol(m_ctx, protocol)) {
        gpgme_release(m_ctx);
        throw exception(e);
    }
}

ctx::~ctx() { gpgme_release(m_ctx); }

void ctx::armor(bool on) { gpgme_set_armor(m_ctx, on); }

key::list ctx::keys(const std::string& pattern, bool secret) {
    key::list all;

    check(gpgme_op_keylist_start(m_ctx, pattern.empty() ? nullptr : pattern.c_str(), secret));

    for(;;) {
        gpgme_key_t k = nullptr;
        const gpgme_error_t e = gpgme_op_keylist_next(m_ctx, &k);

        if(gpgme_err_code(e) == GPG_ERR_EOF) break;

        if(e) {
            gpgme_op_keylist_end(m_ctx);
            throw exception(e);
        }

        all.push_back(std::make_shared<key>(k));
    }

    check(gpgme_op_keylist_end(m_ctx));

    return all;
}

void ctx::signer(const key::ptr& k) {
    if(!k) throw exception("no key");

    gpgme_signers_clear(m_ctx);
    check(gpgme_signers_add(m_ctx, k->gpgme()));
}

data::ptr ctx::sign(const data::ptr& plain, gpgme_sig_mode_t mode) {
    const data::ptr sig = data::create();

    check(gpgme_op_sign(m_ctx, plain->gpgme(), sig->gpgme(), mode));
    sig->rewind();

    return sig;
}

data::ptr ctx::encrypt(const key::list& to, const data::ptr& plain, trust t) { return encrypt(to, plain, t, false); }
data::ptr ctx::encrypt_sign(const key::list& to, const data::ptr& plain, trust t) { return encrypt(to, plain, t, true); }

data::ptr ctx::encrypt(const key::list& to, const data::ptr& plain, trust t, bool sign) {
    if(to.empty()) throw exception("there is nobody to encrypt it to");

    const data::ptr cipher = data::create();
    std::vector<gpgme_key_t> all = key::to_array(to);
    const auto flags = t == trust::always ? GPGME_ENCRYPT_ALWAYS_TRUST : gpgme_encrypt_flags_t(0);

    check((sign ? gpgme_op_encrypt_sign : gpgme_op_encrypt)(m_ctx, all.data(), flags, plain->gpgme(), cipher->gpgme()));
    cipher->rewind();

    return cipher;
}

gpgme_verify_result_t ctx::verify(const data::ptr& sig, const data::ptr& plain) {
    check(gpgme_op_verify(m_ctx, sig->gpgme(), nullptr, plain->gpgme()));
    plain->rewind();

    return gpgme_op_verify_result(m_ctx);
}

gpgme_verify_result_t ctx::verify_detached(const data::ptr& sig, const data::ptr& text) {
    // What was signed is GPGME's second, and verify() has none there. With this
    // signature it would be told that all went well, of nothing.
    check(gpgme_op_verify(m_ctx, sig->gpgme(), text->gpgme(), nullptr));

    return gpgme_op_verify_result(m_ctx);
}

gpgme_verify_result_t ctx::decrypt(const data::ptr& cipher, const data::ptr& plain) {
    check(gpgme_op_decrypt_verify(m_ctx, cipher->gpgme(), plain->gpgme()));
    plain->rewind();

    return gpgme_op_verify_result(m_ctx);
}

bool verified(gpgme_verify_result_t result, trust t) {
    if(!result || !result->signatures) return false;

    // RED is that it is bad. The rest are that nobody can say, which is not good.
    const unsigned wrong = GPGME_SIGSUM_RED | GPGME_SIGSUM_KEY_REVOKED | GPGME_SIGSUM_KEY_EXPIRED | GPGME_SIGSUM_SIG_EXPIRED | GPGME_SIGSUM_KEY_MISSING |
                           GPGME_SIGSUM_CRL_MISSING | GPGME_SIGSUM_CRL_TOO_OLD | GPGME_SIGSUM_BAD_POLICY | GPGME_SIGSUM_SYS_ERROR;

    for(gpgme_signature_t s = result->signatures; s; s = s->next) {
        if(gpgme_err_code(s->status) != GPG_ERR_NO_ERROR || (s->summary & wrong)) return false;

        // GREEN as well as VALID is only for a key that is trusted, so neither
        // is there to be asked for if that does not matter.
        if(t == trust::required && !(s->summary & GPGME_SIGSUM_VALID)) return false;
    }

    return true;
}

}
}
}
