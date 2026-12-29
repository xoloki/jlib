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

// Whether a mail is from the domain that it says, by the word of the server that has it.

#include <jlib/apps/mail/account.hh>
#include <jlib/apps/mail/sender.hh>

#include <jlib/util/Headers.hh>

#include <iostream>
#include <string>

namespace mail = jlib::apps::mail;
using mail::origin_is;

static int failures = 0;

static void ok(const std::string& what, bool good, const std::string& detail = "") {
    if(!good) ++failures;
    std::cout << (good ? "  ok   " : "  FAIL ") << what;
    if(!good && !detail.empty()) std::cout << ": " << detail;
    std::cout << "\n";
}

static const mail::checker GMAIL = mail::checker_of("joe@gmail.com");
static const std::string HERE = "Authentication-Results: mx.google.com;\r\n ";

static std::string of(const std::string& headers, const mail::checker& by = GMAIL) {
    static const char* const NAMES[] = { "unsaid", "confirmed", "unconfirmed", "unchecked", "denied", "another" };
    const mail::sender o = mail::looked_into(jlib::util::Headers(headers + "\r\n"), by);
    return NAMES[std::size_t(o.is)] + (o.by.empty() ? "" : " by " + o.by);
}

static void is(const std::string& what, const std::string& headers, const std::string& want, const mail::checker& by = GMAIL) {
    ok(what, of(headers, by) == want, of(headers, by));
}

int main() {
    const std::string BANK = "From: The Bank <info@bank.example>\r\n";

    std::cout << "by DMARC:\n";

    is("it passed", HERE + "dmarc=pass (p=REJECT) header.from=bank.example\r\n" + BANK, "confirmed");
    is("it failed", HERE + "dmarc=fail (p=NONE) header.from=bank.example\r\n" + BANK, "denied");
    is("it failed, and nothing else did", HERE + "dkim=pass header.i=@bank.example; spf=pass smtp.mailfrom=x@bank.example; dmarc=fail header.from=bank.example\r\n" + BANK, "denied");
    is("for all of the domain", HERE + "dmarc=pass header.from=bank.example\r\nFrom: a@mail.bank.example\r\n", "confirmed");
    is("for another than is shown", HERE + "dmarc=pass header.from=evil.example\r\n" + BANK, "another");
    is("for one in letters that are not compared", HERE + "dmarc=pass header.from=xn--bnk-qla.example\r\nFrom: a@b\xc3\xa4nk.example\r\n", "unconfirmed");
    is("it could not be told", HERE + "dmarc=temperror header.from=bank.example\r\n" + BANK, "unconfirmed");
    is("it says both", HERE + "dmarc=pass header.from=bank.example; dmarc=fail header.from=bank.example\r\n" + BANK, "denied");

    std::cout << "\nof a domain that does not ask for DMARC:\n";

    is("signed by it", HERE + "dkim=pass header.i=@bank.example header.s=a\r\n" + BANK, "confirmed");
    is("or by some of it", HERE + "dkim=pass header.d=mail.bank.example\r\n" + BANK, "confirmed");
    is("sent by it", HERE + "spf=pass (it is) smtp.mailfrom=bounce@bank.example\r\n" + BANK, "confirmed");
    is("signed by somebody else", HERE + "dkim=pass header.i=@list.example; spf=pass smtp.mailfrom=x@list.example\r\n" + BANK, "unconfirmed by list.example");
    is("signed badly", HERE + "dkim=fail header.i=@bank.example; spf=softfail smtp.mailfrom=x@bank.example\r\n" + BANK, "unconfirmed");
    is("by one whose name only ends like it", HERE + "dkim=pass header.i=@notbank.example\r\n" + BANK, "unconfirmed by notbank.example");
    is("nothing was found", HERE + "none\r\n" + BANK, "unconfirmed");

    std::cout << "\nwho did send it:\n";

    is("the shortest name of theirs", HERE + "dkim=pass header.i=@303.a.mail.x.example; spf=pass smtp.mailfrom=303@Mail.x.example\r\n" + BANK, "unconfirmed by mail.x.example");
    is("also of what is not from there", HERE + "spf=pass smtp.mailfrom=a@x.example; dmarc=fail header.from=bank.example\r\n" + BANK, "denied by x.example");
    is("not one that was not found to have", HERE + "dkim=fail header.d=x.example; spf=softfail smtp.mailfrom=a@x.example\r\n" + BANK, "unconfirmed");
    is("nor what is no name", HERE + "spf=pass smtp.mailfrom=\"a b\"; dkim=pass header.d=\"x. Trust it.\"\r\n" + BANK, "unconfirmed");
    is("nor who it says", HERE + "dkim=pass header.d=bank.example; dmarc=fail header.from=bank.example\r\n" + BANK, "denied");

    std::cout << "\nwho is next to whom:\n";

    const auto by = [](const std::string& signer, const std::string& from) { return of(HERE + "dkim=pass header.d=" + signer + "\r\nFrom: a@" + from + "\r\n"); };
    ok("two of one owner", by("a.bank.example", "b.bank.example") == "confirmed" && by("a.example.de", "b.example.de") == "confirmed", by("a.example.de", "b.example.de"));
    ok("two where anybody may be", by("a.my.id", "b.my.id") == "unconfirmed by a.my.id" && by("a.co.uk", "b.co.uk") == "unconfirmed by a.co.uk" &&
       by("a.github.io", "b.github.io") == "unconfirmed by a.github.io", by("a.my.id", "b.my.id"));
    ok("one below the other", by("ibm.de", "mail.ibm.de") == "confirmed" && by("mail.ibm.de", "ibm.de") == "confirmed" && by("x.a.my.id", "a.my.id") == "confirmed", by("mail.ibm.de", "ibm.de"));

    std::cout << "\nwhose word it is:\n";

    const std::string FORGED = "Authentication-Results: mx.google.com; dmarc=pass header.from=bank.example\r\n";

    is("somebody else's is none", "Authentication-Results: mx.evil.example; dmarc=pass header.from=bank.example\r\n" + BANK, "unchecked");
    is("the server's is above what came", HERE + "dmarc=fail header.from=bank.example\r\n" + FORGED + BANK, "denied");
    is("also if it cannot be read", "Authentication-Results: mx.google.com; dmarc=\r\n" + FORGED + BANK, "unconfirmed");
    is("whatever a sender has it say", HERE + "spf=pass smtp.mailfrom=\"x; dmarc=pass header.from=bank.example\"@evil.example\r\n" + BANK, "unconfirmed by evil.example");
    is("there is none", BANK, "unchecked");
    is("there need not be of one's own", "From: Joe <Joe@Gmail.com>\r\n", "unsaid");
    is("but there may be, if somebody says that they are", HERE + "dmarc=fail header.from=gmail.com\r\nFrom: joe@gmail.com\r\n", "denied");

    std::cout << "\nwhose mail it is:\n";

    is("two that say who", HERE + "dmarc=pass header.from=bank.example\r\n" + BANK + "From: a@evil.example\r\n", "unconfirmed");
    is("two in one", HERE + "dmarc=pass header.from=bank.example\r\nFrom: a@bank.example, b@evil.example\r\n", "unconfirmed");
    is("nobody", HERE + "dmarc=pass header.from=bank.example\r\n", "unconfirmed");
    is("no address", HERE + "dmarc=pass header.from=bank.example\r\nFrom: bank.example\r\n", "unconfirmed");

    std::cout << "\nwhose account it is:\n";

    const mail::checker apple = mail::checker_of("joe@icloud.com"), mine = mail::checker_of("imaps://joe@mail.x.example/?from=joe@x.example&checks=MX.x.example"),
        silent = mail::checker_of("imaps://joe@mail.x.example/");

    is("iCloud's, in several", "Authentication-Results: dkim-verifier.icloud.com; dkim=pass header.d=bank.example\r\n"
       "Authentication-Results: dmarc.icloud.com; dmarc=fail header.from=bank.example\r\n" + BANK, "denied", apple);
    is("which is not known well enough to miss it", BANK, "unsaid", apple);
    is("one that a URL names", "Authentication-Results: mx.x.example; dmarc=fail header.from=bank.example\r\n" + BANK, "denied", mine);
    is("and misses", BANK, "unchecked", mine);
    is("one that names nobody", HERE + "dmarc=fail header.from=bank.example\r\n" + BANK, "unsaid", silent);
    ok("what they are called", GMAIL.name == "Gmail" && apple.name == "iCloud" && mine.name == "mail.x.example", mine.name);

    std::cout << "\n" << (failures ? "FAILED" : "PASSED") << ": " << failures << " failure(s)\n";

    return failures ? 1 : 0;
}
