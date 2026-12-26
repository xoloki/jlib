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

#include <jlib/sys/keychain.hh>

#include <algorithm>

#ifdef HAVE_KEYCHAIN
#include <CoreFoundation/CoreFoundation.h>
#include <Security/Security.h>

#include <cstdlib>
#endif

namespace jlib {
namespace sys {

#ifdef HAVE_KEYCHAIN

namespace {

/** What Core Foundation gives to whoever asks, to be given back. */
template<typename T> class owned {
public:
    explicit owned(T t) : m_t(t) { if(!m_t) throw keychain::error("no memory"); }
    ~owned() { CFRelease(m_t); }

    owned(const owned&) = delete;
    owned& operator=(const owned&) = delete;

    operator T() const { return m_t; }

private:
    T m_t;
};

typedef owned<CFStringRef> text;
typedef owned<CFDataRef> bytes;

CFStringRef made(const std::string& s) {
    return CFStringCreateWithBytes(nullptr, reinterpret_cast<const UInt8*>(s.data()), CFIndex(s.size()), kCFStringEncodingUTF8, false);
}

CFDataRef made_bytes(const std::string& s) {
    return CFDataCreate(nullptr, reinterpret_cast<const UInt8*>(s.data()), CFIndex(s.size()));
}

std::string string_of(CFTypeRef t) {
    if(!t || CFGetTypeID(t) != CFStringGetTypeID()) return "";

    const CFStringRef s = CFStringRef(t);
    const CFIndex most = CFStringGetMaximumSizeForEncoding(CFStringGetLength(s), kCFStringEncodingUTF8) + 1;

    std::string out(std::size_t(most), '\0');

    if(!CFStringGetCString(s, out.data(), most, kCFStringEncodingUTF8)) return "";

    out.resize(out.find('\0'));
    return out;
}

[[noreturn]] void failed(OSStatus e) {
    const CFStringRef m = SecCopyErrorMessageString(e, nullptr);
    const std::string s = m ? string_of(m) : "";

    if(m) CFRelease(m);

    // Whichever it was, nobody has said yes.
    if(e == errSecUserCanceled || e == errSecAuthFailed || e == errSecInteractionNotAllowed || e == errSecInteractionRequired)
        throw keychain::refused("macOS did not let it be had, or could not ask: " + s);

    throw keychain::error(s.empty() ? std::to_string(e) : s);
}

/** A question, to which things can be added. */
class query : public owned<CFMutableDictionaryRef> {
public:
    query() : owned(CFDictionaryCreateMutable(nullptr, 0, &kCFTypeDictionaryKeyCallBacks, &kCFTypeDictionaryValueCallBacks)) {}

    query(const std::string& service, const std::string* name) : query() {
        add(kSecClass, kSecClassGenericPassword);
        add(kSecAttrService, text(made(service)));
        if(name) add(kSecAttrAccount, text(made(*name)));
    }

    query& add(CFStringRef key, CFTypeRef value) {
        CFDictionarySetValue(*this, key, value);
        return *this;
    }
};

}

bool keychain::there() { return true; }

keychain::keychain(const std::string& service) : m_service(service) {}

namespace {

/** One of what there is. Several may be for the same name, of which the last made counts. */
struct entry {
    std::string account;            ///< the name, and then a number that nobody can guess
    std::string name;
    double made = 0;
};

std::vector<entry> entries(const std::string& service) {
    query q(service, nullptr);
    q.add(kSecReturnAttributes, kCFBooleanTrue).add(kSecMatchLimit, kSecMatchLimitAll);

    CFTypeRef got = nullptr;
    const OSStatus e = SecItemCopyMatching(q, &got);

    if(e == errSecItemNotFound) return {};
    if(e != errSecSuccess) failed(e);

    const owned<CFTypeRef> hold(got);
    std::vector<entry> all;

    if(CFGetTypeID(got) != CFArrayGetTypeID()) return all;

    for(CFIndex i = 0; i < CFArrayGetCount(CFArrayRef(got)); i++) {
        const CFTypeRef one = CFArrayGetValueAtIndex(CFArrayRef(got), i);

        if(CFGetTypeID(one) != CFDictionaryGetTypeID()) continue;

        const auto of = [one](CFStringRef key) { return CFDictionaryGetValue(CFDictionaryRef(one), key); };

        entry x;
        x.account = string_of(of(kSecAttrAccount));

        const std::size_t end = x.account.rfind('#');

        if(end == std::string::npos) continue;

        x.name = x.account.substr(0, end);

        const CFTypeRef date = of(kSecAttrCreationDate);
        if(date && CFGetTypeID(date) == CFDateGetTypeID()) x.made = CFDateGetAbsoluteTime(CFDateRef(date));

        all.push_back(std::move(x));
    }

    // Those that are for the same name together, and of them the newest first.
    std::stable_sort(all.begin(), all.end(), [](const entry& a, const entry& b) {
        return a.name != b.name ? a.name < b.name : a.made > b.made;
    });

    return all;
}

/**
 * Have one be gone.
 *
 * By a call that is deprecated, since the one that is not, SecItemDelete(),
 * does not take away what another build has made, nor may that be changed
 * without the user being asked. This does, and asks nobody.
 */
void remove(const std::string& service, const std::string& account) {
    query q(service, &account);
    q.add(kSecReturnRef, kCFBooleanTrue);

    CFTypeRef got = nullptr;
    OSStatus e = SecItemCopyMatching(q, &got);

    if(e == errSecItemNotFound) return;
    if(e != errSecSuccess) failed(e);

    const owned<CFTypeRef> hold(got);

#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wdeprecated-declarations"
    e = SecKeychainItemDelete(SecKeychainItemRef(const_cast<void*>(got)));
#pragma clang diagnostic pop

    if(e != errSecSuccess && e != errSecItemNotFound) failed(e);
}

}

void keychain::put(const std::string& name, const std::string& secret) {
    const std::vector<entry> old = entries(m_service);

    // **Never into one that is there already**, though that would be simpler.
    // Whoever made it may read it, and that may be somebody who knew that this
    // would come. So it is a new one each time, by a name that is not known
    // beforehand. After an upgrade that also makes it the new build's own, for
    // which the user is not asked again.
    static const char DIGITS[] = "0123456789abcdef";
    unsigned char some[16];
    std::string account = name + "#";

    arc4random_buf(some, sizeof some);
    for(const unsigned char c : some) { account += DIGITS[c >> 4]; account += DIGITS[c & 15]; }

    query fresh(m_service, &account);

    // Of this machine alone, and called what the system can call it when it
    // asks the user.
    fresh.add(kSecValueData, bytes(made_bytes(secret)))
        .add(kSecAttrLabel, text(made(m_service + ": " + name))).add(kSecAttrSynchronizable, kCFBooleanFalse);

    const OSStatus e = SecItemAdd(fresh, nullptr);

    if(e != errSecSuccess) failed(e);

    for(const entry& x : old) if(x.name == name) remove(m_service, x.account);
}

std::optional<std::string> keychain::get(const std::string& name) const {
    const std::vector<entry> all = entries(m_service);
    const auto which = std::find_if(all.begin(), all.end(), [&name](const entry& x) { return x.name == name; });

    if(which == all.end()) return std::nullopt;

    query q(m_service, &which->account);
    q.add(kSecReturnData, kCFBooleanTrue);

    CFTypeRef got = nullptr;
    const OSStatus e = SecItemCopyMatching(q, &got);

    if(e == errSecItemNotFound) return std::nullopt;
    if(e != errSecSuccess) failed(e);

    // Nothing at all may come back for one that is empty.
    if(!got) return "";

    const owned<CFTypeRef> hold(got);

    if(CFGetTypeID(got) != CFDataGetTypeID()) throw error("something that is not a secret");

    return std::string(reinterpret_cast<const char*>(CFDataGetBytePtr(CFDataRef(got))), std::size_t(CFDataGetLength(CFDataRef(got))));
}

std::vector<std::string> keychain::names() const {
    std::vector<std::string> out;

    for(const entry& x : entries(m_service)) if(out.empty() || out.back() != x.name) out.push_back(x.name);

    return out;
}

bool keychain::has(const std::string& name) const {
    const std::vector<std::string> all = names();

    return std::binary_search(all.begin(), all.end(), name);
}

void keychain::forget(const std::string& name) {
    for(const entry& x : entries(m_service)) if(x.name == name) remove(m_service, x.account);
}

#else

bool keychain::there() { return false; }

keychain::keychain(const std::string&) { throw unavailable("there is none that is known here"); }

void keychain::put(const std::string&, const std::string&) { throw unavailable(); }
std::optional<std::string> keychain::get(const std::string&) const { throw unavailable(); }
std::vector<std::string> keychain::names() const { throw unavailable(); }
bool keychain::has(const std::string&) const { throw unavailable(); }
void keychain::forget(const std::string&) { throw unavailable(); }

#endif

}
}
