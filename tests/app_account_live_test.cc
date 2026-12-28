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

// What jicama changes on a server, on one that somebody else wrote.
//
// app_jicama_test has a server of its own, which does what whoever wrote it
// thinks that a server does. This is Dovecot, so it is skipped where there is
// none, which is anywhere but in the image of the Dockerfile.

#include "mailserver.hh"

#include <jlib/apps/mail/account.hh>

#include <functional>
#include <iostream>
#include <stdexcept>
#include <string>
#include <vector>

namespace mail = jlib::apps::mail;

static int failures = 0;

static void ok(const std::string& what, bool good, const std::string& detail = "") {
    if(!good) ++failures;
    std::cout << (good ? "  ok   " : "  FAIL ") << what;
    if(!good && !detail.empty()) std::cout << ": " << detail;
    std::cout << std::endl;
}

/** UIDs, with a "*" after those not read, as another connection has them. */
static std::string in(const mailserver::server& s, const std::string& folder) {
    mail::account a(mail::server_of("imaps://joe@localhost:" + std::to_string(s.tls_port) + "/"));
    a.open(mailserver::PASSWORD);
    a.enter(folder);

    std::string out;
    for(const mail::entry& e : a.last(100)) out += (out.empty() ? "" : " ") + std::to_string(e.uid) + (e.seen ? "" : "*");

    return out;
}

static std::string wrong(const std::function<void()>& f) {
    try { f(); }
    catch(std::exception& e) { return e.what(); }

    return "";
}

int main() {
    std::string out, err;

    try { if(jlib::sys::run({ "dovecot", "--version" }, out, err) != 0) return 77; }
    catch(std::exception&) { std::cout << "no dovecot, no test\n"; return 77; }

    mailserver::server s;
    s.folders = true;
    if(!s.start()) return 1;

    typedef mail::account::use use;

    mail::account a(mail::server_of("imaps://joe@localhost:" + std::to_string(s.tls_port) + "/"));
    a.open(mailserver::PASSWORD);

    ok("which folder is for the trash", a.place_for(use::trash) == "Bin", wrong([&] { a.place_for(use::trash); }));
    ok("and which for what is archived", a.place_for(use::archive) == "Kept", wrong([&] { a.place_for(use::archive); }));

    ok("two that are not read", in(s, "INBOX") == "1* 2*", in(s, "INBOX"));

    a.enter("INBOX");
    ok("a folder that was opened to read cannot be changed", !wrong([&] { a.mark_seen(1, true); }).empty() || in(s, "INBOX") == "1* 2*", in(s, "INBOX"));

    a.enter("INBOX", true);
    a.mark_seen(1, true);
    ok("one is read", in(s, "INBOX") == "1 2*", in(s, "INBOX"));
    a.mark_seen(1, false);
    ok("and not", in(s, "INBOX") == "1* 2*", in(s, "INBOX"));
    a.mark_seen(1, true);

    const std::string raw = a.raw(1);
    const mail::account::moved to = a.move(1, "Bin");
    ok("it goes to the trash", in(s, "INBOX") == "2*" && in(s, "Bin") == "1", in(s, "INBOX") + " | " + in(s, "Bin"));
    ok("and the server says which it is there", to.uid == 1 && to.validity, std::to_string(to.uid) + " of " + std::to_string(to.validity));

    ok("one that is not there any more is an error", !wrong([&] { a.move(1, "Bin"); }).empty() && in(s, "Bin") == "1");
    ok("and so is a folder that is not there", !wrong([&] { a.move(2, "Nowhere"); }).empty() && in(s, "INBOX") == "2*");

    a.enter("Bin", true);
    ok("the validity is that of the folder", a.validity() == to.validity);
    const mail::account::moved back = a.move(to.uid, "INBOX");
    ok("it comes back, read as it was, by another number", in(s, "INBOX") == "2* 3" && back.uid == 3 && in(s, "Bin").empty(), in(s, "INBOX"));

    a.enter("INBOX", true);
    ok("and is the same mail", a.raw(3) == raw);

    // The list goes on from one that is known, also when others are gone.
    ok("those before it", a.before({ 3 }, 10).size() == 1 && a.before({ 3 }, 10)[0].uid == 2);
    ok("and before the first, none", a.before({ 1, 2 }, 10).empty());
    ok("if none is there that was known, it says so", !wrong([&] { a.before({ 77, 78 }, 10); }).empty());

    std::cout << "\n" << (failures ? "FAILED" : "PASSED") << "\n";

    return failures ? 1 : 0;
}
