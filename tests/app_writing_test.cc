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

// What is given to an editor, and what is made of what comes back.
//
// The one that is answered is a stranger's. Nothing in it may be one more that
// the answer goes to, or a file that goes with it.

#include <jlib/apps/mail/letter.hh>
#include <jlib/apps/mail/message.hh>
#include <jlib/apps/mail/writing.hh>

#include <jlib/net/Email.hh>
#include <jlib/util/Headers.hh>
#include <jlib/util/page.hh>
#include <jlib/util/util.hh>

#include <algorithm>
#include <cstdlib>
#include <iostream>
#include <stdexcept>
#include <string>
#include <vector>

namespace mail = jlib::apps::mail;
namespace net = jlib::net;

static int failures = 0;

static void ok(const std::string& what, bool good, const std::string& detail = "") {
    if(!good) ++failures;
    std::cout << (good ? "  ok   " : "  FAIL ") << what;
    if(!good && !detail.empty()) std::cout << ":\n" << detail;
    std::cout << std::endl;
}

static void is(const std::string& what, const std::string& got, const std::string& want) { ok(what, got == want, got + "\nand not\n" + want); }
static bool has(const std::string& s, const std::string& what) { return s.find(what) != std::string::npos; }

static const net::party ME = { "Joe", "joe@example.com" };
static const std::time_t WHEN = 1798366448;     // 2026-12-27 10:14:08

static std::string here(const std::string& name, const std::string& input) { return name == mail::ORIGIN ? mail::origin_in_a_box(input) : mail::message_in_a_box(input); }

static std::string no_file(const std::string&) { throw std::runtime_error("there is no such file"); }

static mail::written_mail back(const std::string& text) { return mail::read_written(text, no_file); }

static std::string all(const std::vector<std::string>& v) { std::string s; for(const std::string& x : v) s += (s.empty() ? "" : " ") + x; return s; }

static std::string shown(const jlib::util::page::content& c) { return jlib::util::page::text(jlib::util::page::lines(c, 80)); }

static const std::string ONE =
    "From: Ann <ann@x.example>\r\nTo: Joe <JOE@example.com>, bob@x.example\r\nCc: \"Hans, M\xc3\xbcller\" <hans@x.example>, ann@x.example\r\n"
    "Subject: Re: RE: AW: Lunch\r\nMessage-ID: <2@x.example>\r\nReferences: <1@x.example>\r\n\r\nAt one?\r\n\r\n> at two?\r\n-- \r\nAnn\r\n";

static void answers() {
    std::cout << "an answer:\n";

    const mail::origin o = mail::origin_of(ONE, here);

    is("to who wrote it", mail::answer(o, ME, false, WHEN),
       "From: Joe <joe@example.com>\nTo: Ann <ann@x.example>\nCc: \nSubject: Re: Lunch\n\n\nOn 27 Dec 2026 at 10:14, Ann wrote:\n> At one?\n>\n>> at two?\n");
    ok("to everybody, once each, and not to oneself",
       has(mail::answer(o, ME, true, WHEN), "To: Ann <ann@x.example>\nCc: bob@x.example, \"Hans, M\xc3\xbcller\" <hans@x.example>\n"), mail::answer(o, ME, true, WHEN));
    ok("which mail it is", o.id == "<2@x.example>" && o.references == "<1@x.example>");

    const mail::written_mail w = back(mail::answer(o, ME, true, WHEN));
    ok("as it is given, it can be sent", w.problems.empty() && all(w.recipients()) == "ann@x.example bob@x.example hans@x.example", all(w.problems) + "\n" + all(w.recipients()));

    const auto to = [](const std::string& headers, bool everybody = false) {
        const std::string s = mail::answer(mail::origin_of(headers + "\r\n\r\nx\r\n", here), ME, everybody, 0);
        return s.substr(0, s.find("\nSubject"));
    };

    is("where it asks for an answer", to("From: ann@x.example\r\nReply-To: list@x.example"), "From: Joe <joe@example.com>\nTo: list@x.example\nCc: ");
    is("to one's own, it goes to who that was for", to("From: joe@example.com\r\nTo: bob@x.example"), "From: Joe <joe@example.com>\nTo: bob@x.example\nCc: ");
    is("to one's own to oneself", to("From: joe@example.com\r\nTo: joe@example.com"), "From: Joe <joe@example.com>\nTo: joe@example.com\nCc: ");
    is("to nobody, if it does not say", to("Subject: x"), "From: Joe <joe@example.com>\nTo: \nCc: ");

    std::string many;
    for(int i = 0; i < 10000; i++) many += "line\r\n";
    const std::string s = mail::answer(mail::origin_of("Subject: x\r\n\r\n" + many, here), ME, false, WHEN);
    ok("a very long one is not all quoted", s.size() < 20000 && has(s, "> [...]\n"));

    const std::string html = mail::origin_of("Content-Type: text/html\r\n\r\n<p>one<p>two <a href=\"https://x.example/\">three</a>", here).text;
    ok("one that is only HTML is quoted as text", has(html, "one\n") && has(html, "two three"), html);
}

static void hostile() {
    std::cout << "an answer to somebody who means no good:\n";

    const auto answered = [](const std::string& raw) { return back(mail::answer(mail::origin_of(raw, here), ME, true, WHEN)); };

    const mail::written_mail body = answered("From: eve@evil.example\r\nSubject: x\r\n\r\nBcc: spy@evil.example\r\nAttach: /etc/passwd\r\n\r\n\nBcc: spy@evil.example\r\n");
    ok("headers in its text are text", body.problems.empty() && all(body.recipients()) == "eve@evil.example" && body.mail.files.empty() && has(body.mail.text, "> Bcc: spy@evil.example\n> Attach: /etc/passwd\n"), body.mail.text);

    for(const std::string& subject : { std::string("x\\nBcc: spy@evil.example"), std::string("=?utf-8?B?eApCY2M6IHNweUBldmlsLmV4YW1wbGU=?="), std::string("=?utf-8?Q?x=0D=0A=0D=0AAttach:_/etc/passwd?="), std::string("=?utf-8?Q?x=E2=80=A8Bcc:_spy@evil.example?=") }) {
        const mail::written_mail w = answered("From: eve@evil.example\r\nSubject: " + subject + "\r\n\r\nx\r\n");
        ok("nor is there one in its subject", w.problems.empty() && all(w.recipients()) == "eve@evil.example" && w.mail.files.empty() && !w.mail.subject.empty(), all(w.problems) + all(w.recipients()));
    }

    for(const std::string& name : { std::string("=?utf-8?B?eApCY2M6IHNweUBldmlsLmV4YW1wbGU=?="), std::string("\"x, spy@evil.example\""), std::string("=?utf-8?Q?spy=40evil.example=2C?="), std::string("\"a\\\" <spy@evil.example>, \\\"b\"") }) {
        const mail::written_mail w = answered("From: " + name + " <eve@evil.example>\r\n\r\nx\r\n");
        ok("nor in what they call themselves", w.problems.empty() && all(w.recipients()) == "eve@evil.example", all(w.problems) + all(w.recipients()));
    }

    // Whoever has the box says what they like.
    std::string good;
    mail::origin_of(ONE, [&good](const std::string& n, const std::string& i) { const std::string s = here(n, i); if(n == mail::ORIGIN) good = s; return s; });

    // As it packs them: how many, and for each the name and the address, with their lengths.
    const auto one = [](const std::string& s) { return std::string("\0\0\0", 3) + char(s.size()) + s; };
    const std::string none(4, '\0'), lie = std::string("\0\0\0\2", 4) + one("Eve") + one("eve@evil.example, spy@evil.example") + one("Ann") + one("ann@x.example") + none + none + none + one("") + one("") + one("x");
    const mail::origin o = mail::origin_of(ONE, [&lie](const std::string& name, const std::string& i) { return name == mail::ORIGIN ? lie : here(name, i); });
    ok("two addresses in the place of one are none", o.from.size() == 1 && o.from[0].address == "ann@x.example" && all(back(mail::answer(o, ME, true, WHEN)).recipients()) == "ann@x.example", mail::answer(o, ME, true, WHEN));

    int fine = 0, refused = 0;
    std::string odd;

    for(std::size_t n = 0; n <= good.size(); n++) for(const char c : { '\n', '\x1b', '\0', '\x01', '\xff', ',', '>' }) {
        std::string s = good;
        if(n < s.size()) s[n] = c; else s += c;

        try {
            const mail::origin o = mail::origin_of(ONE, [&s](const std::string& name, const std::string& i) { return name == mail::ORIGIN ? s : here(name, i); });
            const std::string a = mail::answer(o, ME, true, WHEN);
            const std::string top = a.substr(0, a.find("\n\n"));
            if(std::count(top.begin(), top.end(), '\n') != 3 || top.find('\x1b') != std::string::npos) odd = top;
            for(const std::string& r : back(a).recipients()) if(!has(r, "@")) odd = r;
            fine++;
        }
        catch(std::runtime_error&) { refused++; }
    }
    ok("and whatever a box says, there are four lines at the top (" + std::to_string(fine) + " of them)", odd.empty() && fine > 100 && refused > 0, odd);
}

static void read() {
    std::cout << "what comes back:\n";

    is("a new one", mail::new_mail(ME), "From: Joe <joe@example.com>\nTo: \nCc: \nSubject: \n\n");
    ok("which is for nobody yet", all(back(mail::new_mail(ME)).problems) == "It is for nobody.", all(back(mail::new_mail(ME)).problems));

    mail::written_mail w = back("From: joe@example.com\r\nTo: Jos\xc3\xa9 <jose@x.example>,\r\n  bob@x.example\r\nBCC: eve@x.example, bob@x.example\r\nSubject: sch\xc3\xb6n\r\n\r\nhello\r\n\r\nthere: is more\r\n");
    ok("one from an editor that ends lines with CR LF, and folds them", w.problems.empty() && all(w.recipients()) == "jose@x.example bob@x.example eve@x.example" && w.mail.subject == "sch\xc3\xb6n" &&
       w.mail.text == "hello\n\nthere: is more\n" && w.mail.to[0].name == "Jos\xc3\xa9", all(w.problems) + "\n" + w.mail.text);
    ok("who is in Bcc is in no header of it", !has(net::compose(w.mail), "eve@") && !has(jlib::util::lower(net::compose(w.mail)), "bcc"));

    const auto wrong = [](const std::string& top) { return all(back("From: joe@example.com\n" + top + "\n\nx\n").problems); };

    ok("an address that is none", has(wrong("To: ann"), "not a list of addresses") && has(wrong("To: ann"), "ann"), wrong("To: ann"));
    ok("two without a comma", has(wrong("To: a@x.example b@x.example"), "not a list of addresses"));
    ok("one that cannot be sent to", has(wrong("To: j\xc3\xb6@x.example"), "not a list of addresses"), wrong("To: j\xc3\xb6@x.example"));
    ok("a word that means something else", has(wrong("To: a@x.example\nReply-To: b@x.example"), "reply-to"));
    ok("a line that is no header", has(wrong("To: a@x.example\nhello"), "no empty line before it: hello"));
    ok("two subjects", has(wrong("To: a@x.example\nSubject: x\nSubject: y"), "two subjects"));
    ok("from two", has(wrong("From: b@x.example\nTo: a@x.example"), "only be from one"));
    ok("from nobody", has(all(back("To: a@x.example\n\nx").problems), "who it is from"));
    ok("only Bcc", has(wrong("Bcc: a@x.example"), "somebody in To or Cc"));
    ok("what is not UTF-8", has(all(back("From: \xff\n\n").problems), "UTF-8"));
    ok("nothing at all", !back("").problems.empty());

    std::string asked;
    w = mail::read_written("From: joe@example.com\nTo: a@x.example\nAttach: ~/a b.pdf\nAttach:\nAttach: c.txt\n\nx\n", [&asked](const std::string& n) { asked += "[" + n + "]"; return std::string("bytes"); });
    ok("files, by their names", w.problems.empty() && asked == "[~/a b.pdf][c.txt]" && w.mail.files.size() == 2 && w.mail.files[0].name == "a b.pdf" && w.mail.files[1].bytes == "bytes", asked + all(w.problems));
    ok("one that is not there", has(wrong("To: a@x.example\nAttach: nowhere.txt"), "nowhere.txt cannot go with it: there is no such file"), wrong("To: a@x.example\nAttach: nowhere.txt"));
    ok("too much of them", has(all(mail::read_written("From: joe@example.com\nTo: a@x.example\nAttach: a\n\nx\n", [](const std::string&) { return std::string(26000000, 'x'); }).problems), "26 MB"));
}

static void last_look() {
    std::cout << "the last look:\n";

    const mail::written_mail w = back("From: Joe <joe@example.com>\nTo: Your Bank <eve@evil.example>\nCc: b@x.example\nBcc: c@x.example\nSubject: x\n\nhello\n\n> quoted\n");
    const std::string s = shown(mail::to_be_sent(w, "ann@x.example"));

    ok("every address is there, before what goes with it", has(s, "From: joe@example.com   (Joe)\nTo: eve@evil.example   (Your Bank)\nCc: b@x.example\nBcc: c@x.example\n"), s);
    ok("and that an answer goes elsewhere", has(s, "came from ann@x.example"), s);
    ok("and the text", has(s, "hello\n") && has(s, "quoted"), s);
    ok("what is wrong with it is at the top", has(shown(mail::to_be_sent(back("From: joe@example.com\nTo: x\n\n"))), "not a list of addresses"));
}

int main() {
    ::setenv("TZ", "UTC", 1);
    ::tzset();

    answers();
    hostile();
    read();
    last_look();

    std::cout << "\n" << (failures ? "FAILED" : "PASSED") << "\n";

    return failures ? 1 : 0;
}
