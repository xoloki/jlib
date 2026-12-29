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

#ifndef JLIB_CRYPT_GPG_HH
#define JLIB_CRYPT_GPG_HH

#include <gpgme.h>

#include <cstddef>
#include <exception>
#include <list>
#include <memory>
#include <string>
#include <vector>

namespace jlib {
namespace crypt {

/**
 * OpenPGP through GPGME: keys, signatures and encryption, by the gpg that is
 * installed and with the keys and the trust that it has.
 *
 * A library of its own, libjgpg, so that what does not use it does not load
 * GPGME either.
 */
namespace gpg {

class exception : public std::exception {
public:
    explicit exception(gpgme_error_t e);
    explicit exception(const std::string& what);

    const char* what() const noexcept override { return m_what.c_str(); }

    /** What GPGME said, or GPG_ERR_GENERAL if it did not say. */
    gpgme_err_code_t code() const { return m_code; }

private:
    std::string m_what;
    gpgme_err_code_t m_code = GPG_ERR_GENERAL;
};

/** Is a key good enough that the trust model has not accepted? */
enum class trust {
    required,   ///< no: a key that somebody has put in the place of another is refused
    always,     ///< yes, whatever key it is
};

/** Some bytes, and where one is in them. */
class data {
public:
    typedef std::shared_ptr<data> ptr;

    /** None yet, to be written to. */
    static ptr create();

    /** A copy of these. */
    static ptr create(const std::string& bytes);

    ~data();

    data(const data&) = delete;
    data& operator=(const data&) = delete;

    /** Up to so many from where one is, or all that there are. */
    std::string read(std::size_t most = std::string::npos);
    void write(const std::string& bytes);
    void rewind();

    gpgme_data_t gpgme() const { return m_data; }

private:
    explicit data(gpgme_data_t d) : m_data(d) {}

    gpgme_data_t m_data;
};

/** One key, as gpg knows it. There is none that is nothing. */
class key {
public:
    typedef std::shared_ptr<key> ptr;
    typedef std::list<ptr> list;

    /** Of a key that GPGME has given, which is released with this. */
    explicit key(gpgme_key_t k);
    ~key();

    key(const key&) = delete;
    key& operator=(const key&) = delete;

    std::string fingerprint() const;

    /** "Ann <ann@example.com>", of the first that it has. */
    std::string name() const;

    /** Can it be used for that, now? Not if it is revoked, expired or disabled. */
    bool encrypts() const;
    bool signs() const;

    gpgme_key_t gpgme() const { return m_key; }

    /** As GPGME wants them, with a null at the end. They are still the list's. */
    static std::vector<gpgme_key_t> to_array(const list& l);

private:
    gpgme_key_t m_key;
};

/** What to do something with. For one thread at a time. */
class ctx {
public:
    /** @throws exception if there is no gpg to be had */
    explicit ctx(gpgme_protocol_t protocol = GPGME_PROTOCOL_OpenPGP);
    ~ctx();

    ctx(const ctx&) = delete;
    ctx& operator=(const ctx&) = delete;

    /** Text, which a mail wants, and not bytes. */
    void armor(bool on = true);

    /**
     * Those that this could mean: an address, a part of a name, a fingerprint.
     *
     * @param secret only those that one has the secret of
     */
    key::list keys(const std::string& pattern = "", bool secret = false);

    /** By whom op_sign and op_encrypt_sign sign, in the place of whom that was. */
    void signer(const key::ptr& k);

    data::ptr sign(const data::ptr& plain, gpgme_sig_mode_t mode = GPGME_SIG_MODE_NORMAL);

    /** @throws exception for nobody, and then nothing is encrypted; and for a key that is not trusted */
    data::ptr encrypt(const key::list& to, const data::ptr& plain, trust t = trust::required);
    data::ptr encrypt_sign(const key::list& to, const data::ptr& plain, trust t = trust::required);

    /**
     * Read a signature with the message in it.
     *
     * **That this returns says nothing of the signature.** One that is bad is
     * an operation that went well, with a bad signature for a result: ask
     * verified(). What is returned is GPGME's, and until the next call.
     *
     * @param plain where the message goes
     */
    gpgme_verify_result_t verify(const data::ptr& sig, const data::ptr& plain);

    /** The same, of one that is by itself, as a mail has it. */
    gpgme_verify_result_t verify_detached(const data::ptr& sig, const data::ptr& text);

    /**
     * Decrypt, and see who has signed it, if anybody.
     *
     * @param plain where the message goes, which is there also if a signature
     *        in it is bad
     */
    gpgme_verify_result_t decrypt(const data::ptr& cipher, const data::ptr& plain);

    /** For what this does not do, as making a key. */
    gpgme_ctx_t gpgme() const { return m_ctx; }

private:
    data::ptr encrypt(const key::list& to, const data::ptr& plain, trust t, bool sign);

    gpgme_ctx_t m_ctx = nullptr;
};

/**
 * Is it signed, and is every signature good? No signature is not a good one.
 *
 * Each has to be made with the key that it names, and nothing may be wrong with
 * it or with that key. With trust::required the trust model also has to say
 * that this is the key of whom it says. A key that somebody has said is never to
 * be trusted is not good either way.
 */
bool verified(gpgme_verify_result_t result, trust t = trust::required);

}
}
}

#endif // JLIB_CRYPT_GPG_HH
