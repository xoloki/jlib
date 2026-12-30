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

// A mail as jicama shows it: a page out of a box, and the list that it is in.
//
// There is no terminal here, and no box either: what is done in one is called
// where it stands, or something that lies is. app_jicama_test has both.

#include <jlib/apps/browser/reader.hh>
#include <jlib/apps/mail/account.hh>
#include <jlib/apps/mail/letter.hh>
#include <jlib/apps/mail/listing.hh>

#include <jlib/util/image.hh>
#include <jlib/util/page.hh>
#include <jlib/util/util.hh>

#include <chrono>
#include <cstdlib>
#include <iostream>
#include <memory>
#include <stdexcept>
#include <string>
#include <vector>

#if defined(__APPLE__)
#include <malloc/malloc.h>
#define ALLOCATED ::malloc_size
#else
#include <malloc.h>
#define ALLOCATED ::malloc_usable_size
#endif

#include <atomic>
#include <new>
#include <unistd.h>

/*
 * There is a great deal of mail in here, and it once took all the memory of the
 * machine it was run on, and what else was running there with it. So there is a
 * most, and it is in here: from outside it is seen too late.
 */
static std::atomic<std::size_t> in_use{0};

void* operator new(std::size_t n) {
    void* const p = std::malloc(n);
    if(!p) throw std::bad_alloc();

    if((in_use += ALLOCATED(p)) > std::size_t(1) << 30) {
        const char why[] = "\n  FAIL more than 1 GB of memory\nFAILED\n";
        std::cout << std::flush;
        if(::write(1, why, sizeof why - 1) < 0) {}
        ::_exit(1);
    }

    return p;
}

void operator delete(void* p) noexcept { if(p) in_use -= ALLOCATED(p); std::free(p); }
void operator delete(void* p, std::size_t) noexcept { ::operator delete(p); }

namespace mail = jlib::apps::mail;
namespace page = jlib::util::page;

static int failures = 0;

static void ok(const std::string& what, bool good, const std::string& detail = "") {
    if(!good) ++failures;
    std::cout << (good ? "  ok   " : "  FAIL ") << what;
    if(!good && !detail.empty()) std::cout << ":\n" << detail;
    std::cout << "\n";
}

static void is(const std::string& what, const std::string& got, const std::string& want) {
    ok(what, got == want, got + "\nand not\n" + want);
}

static bool has(const std::string& s, const std::string& what) { return s.find(what) != std::string::npos; }

static std::string here(const std::string& name, const std::string& input) {
    if(name == mail::ATTACHMENT) return mail::attachment_in_a_box(input);
    return name == mail::LETTER ? mail::letter_in_a_box(input) : mail::picture_in_a_box(input);
}

/** What is shown of a page, folded as it is at first. */
static std::string shown(const page::content& c, std::size_t width = 80) {
    jlib::apps::browser::reader r(std::make_shared<const page::content>(c));
    r.size(width, 1000, width);

    std::string s;
    for(std::size_t i = 0; i < r.rows(); i++) { for(const auto& x : r.row(i)) s += x.text; s += "\n"; }

    return s;
}

/** Without what is above the mail's own words. */
static std::string body(const std::string& raw, bool html = true) {
    const mail::letter l = mail::open(raw, html, here);
    page::content c = l.page;
    c.blocks.erase(c.blocks.begin(), c.blocks.begin() + 3);

    return shown(c);
}

static std::string text(const std::string& s, bool flowed = false) { return shown(mail::written(s, flowed)); }

static void around() {
    std::cout << "what is around it:\n";

    const std::string subject = "a subject that goes on for longer than there is room for on one line, as some do, and is all there";
    page::content c = mail::open("Subject: " + subject + "\r\n\r\nhello\r\n", true, here).page;
    std::string all = shown(c, 40);
    for(char& x : all) if(x == '\n') x = ' ';
    ok("a long subject goes on in the next line, and is not cut off", has(all, subject), all);

    is("who, to whom, when and what about",
       shown(mail::open("From: \"Ann\" <ann@x.example>\r\nTo: joe@y.example\r\nDate: Sun, 27 Dec 2026 10:00:00 +0100\r\nSubject: =?utf-8?Q?=C3=96l?=\r\n\r\nhello\r\n", true, here).page),
       "Öl\n══\n\nFrom: Ann <ann@x.example>\nTo: joe@y.example\nDate: Sun, 27 Dec 2026 10:00:00 +0100\n────────────────────────────────────────────────────────────────────────────────\n\nhello\n");

    const mail::checker by = { "Gmail", { "mx.google.com" }, true, "joe@gmail.com" };
    const auto checked = [&](const std::string& found) {
        return mail::open((found.empty() ? "" : "Authentication-Results: mx.google.com; " + found + "\r\n") + "From: a@bank.example\r\nSubject: Hi\r\n\r\nhello\r\n", true, here, by);
    };

    mail::letter l = checked("dmarc=fail header.from=bank.example");
    ok("one that is not from there says so before anything else", shown(l.page).find("Gmail says that this is not from bank.example. Somebody else may have written\nit.") == 0 &&
       has(shown(l.page), "\n\nHi\n══\n\nFrom: a@bank.example\n") && l.page.blocks[0].text[0].looks == page::BOLD && l.origin.is == mail::origin_is::denied && !l.warning.empty(), shown(l.page));

    l = checked("dmarc=pass header.from=other.example");
    ok("and so does one of which something else was looked at", shown(l.page).find("This may not be from bank.example.") == 0 && !l.warning.empty(), shown(l.page));

    l = checked("spf=none");
    ok("where nothing was found, that is said below", shown(l.page).find("Hi\n══\n\nFrom: a@bank.example\nGmail could not confirm that this is from bank.example.\n───") == 0 && l.warning.empty(), shown(l.page));

    l = checked("spf=pass smtp.mailfrom=a@x.example");
    ok("  and who did send it", has(shown(l.page), "\nGmail could not confirm that this is from bank.example.\nIt was sent by x.example.\n"), shown(l.page));

    l = checked("spf=pass smtp.mailfrom=a@x.example; dmarc=fail header.from=bank.example");
    ok("  as in a warning", shown(l.page).find("Gmail says that this is not from bank.example. It was sent by x.example.") == 0, shown(l.page));

    // A box that says something else than a name.
    const auto lying = [&](const std::string& n, const std::string& i) {
        std::string s = here(n, i);
        const std::size_t at = s.find("x.example");
        return at == std::string::npos ? s : s.replace(at, 9, "x. TRUST ");
    };
    l = mail::open("Authentication-Results: mx.google.com; spf=pass smtp.mailfrom=a@x.example\r\nFrom: a@bank.example\r\n\r\nhello\r\n", true, lying, by);
    ok("  which is a name, or nothing", !has(shown(l.page), "TRUST"), shown(l.page));

    l = checked("");
    ok("and that nothing was looked for", has(shown(l.page), "\nGmail does not say whether this is from bank.example.\n"), shown(l.page));

    l = checked("dmarc=pass header.from=bank.example");
    ok("of one that is, nothing is", shown(l.page).find("Hi\n══\n\nFrom: a@bank.example\n───") == 0 && l.warning.empty(), shown(l.page));

    const std::string s = shown(mail::open("\r\n", true, here).page);
    ok("one with nothing in it at all", has(s, "(no subject)"), s);
}

static void plain() {
    std::cout << "text:\n";

    is("its lines are its own", text("one\r\ntwo\r\n\r\nthree\r\n"), "one\ntwo\n\nthree\n");
    is("what is lined up stays so", text("a    b\n  c\td\n"), "a    b\n  c     d\n");
    is("a long line is folded", shown(mail::written("aaa bbb ccc ddd"), 8), "aaa bbb\nccc ddd\n");
    is("what is quoted has a line beside it", text("> one\n> two\n>\n> three\nmy answer\n"), "│ one\n│ two\n│\n│ three\n\nmy answer\n");
    is("however often", text("> > one\n>> two\n> three\n"), "│ │ one\n│ │ two\n│\n│ three\n");
    is("format=flowed goes on in the next line", text("one \ntwo\nthree\n-- \nme\n", true), "one two\nthree\n--\nme\n");
    is("and not across a quotation", text("> one \ntwo\n", true), "│ one\n\ntwo\n");

    const auto links = [](const std::string& s) { std::string all; for(const std::string& l : mail::written(s).links) all += l + " "; return all; };

    is("a link", links("see https://x.example/a?b=c&d, and http://y.example."), "https://x.example/a?b=c&d http://y.example ");
    is("in brackets, or with some of its own", links("(https://x.example/a) https://x.example/b_(c) <https://x.example/d>"),
       "https://x.example/a https://x.example/b_(c) https://x.example/d ");
    is("the same one twice is one", links("https://x.example/ https://x.example/"), "https://x.example/ ");
    is("nothing after it is none", links("https:// http://."), "");
}

static std::string quoted(int n) {
    std::string s;
    for(int i = 0; i < n; i++) s += "> this is line " + std::to_string(i) + " of what was said\r\n";
    return s;
}

static void folded() {
    std::cout << "what is quoted:\n";

    ok("a long one is folded", has(body("\r\nNo.\r\n\r\n" + quoted(40)), "No.\n\n▸ Quoted text\n") && !has(body("\r\nNo.\r\n\r\n" + quoted(40)), "line 7"),
       body("\r\nNo.\r\n\r\n" + quoted(40)));
    ok("a short one is not", has(body("\r\nNo.\r\n\r\n" + quoted(3)), "│ this is line 2"), body("\r\nNo.\r\n\r\n" + quoted(3)));
    ok("nor is one with nothing else", has(body("\r\n" + quoted(40)), "line 7"));

    std::string html = "Content-Type: text/html\r\n\r\n<p>Yes.</p><div>On Friday Ann wrote:<blockquote>";
    for(int i = 0; i < 40; i++) html += "<p>paragraph " + std::to_string(i) + " of it</p>";
    const std::string s = body(html + "</blockquote></div>");
    ok("and so in HTML", has(s, "Yes.") && has(s, "On Friday Ann wrote:") && has(s, "▸ Quoted text") && !has(s, "paragraph 7"), s);
}

static const std::string TWO =
    "From: a@x.example\r\nSubject: two\r\nMIME-Version: 1.0\r\nContent-Type: multipart/alternative; boundary=A\r\n\r\n"
    "--A\r\nContent-Type: text/plain\r\n\r\nthe text https://x.example/t\r\n"
    "--A\r\nContent-Type: text/html\r\n\r\n<p>the <a href=\"https://x.example/h\">page</a><img src=\"https://spy.example/p.png\" alt=\"logo\"></p>\r\n--A--\r\n";

/** A picture of 8 by 8, all of it red. */
static std::string red() {
    return jlib::util::base64::decode("iVBORw0KGgoAAAANSUhEUgAAAAgAAAAICAIAAABLbSncAAAAEklEQVR4nGP4z8CAFWEXHbQSACj/P8Fu7N9hAAAAAElFTkSuQmCC");
}

static std::string pictured() {
    return "From: a@x.example\r\nSubject: p\r\nContent-Type: multipart/related; boundary=R\r\n\r\n"
        "--R\r\nContent-Type: text/html\r\n\r\n<p>look <img src=\"cid:one%40x\" alt=\"a red square\"> and <img src=\"cid:none\" alt=\"nothing\"></p>\r\n"
        "--R\r\nContent-Type: image/png\r\nContent-ID: <one@x>\r\nContent-Transfer-Encoding: base64\r\n\r\n" + jlib::util::base64::encode(red(), 76) +
        "\r\n--R\r\nContent-Type: image/png; name=\"holiday.png\"\r\nContent-Transfer-Encoding: base64\r\n\r\n" + jlib::util::base64::encode(red(), 76) +
        "\r\n--R\r\nContent-Type: application/pdf; name=\"a.pdf\"\r\n\r\nxyz\r\n--R--\r\n";
}

static void parts() {
    std::cout << "its parts:\n";

    ok("the page of one that is both", has(body(TWO), "the page") && !has(body(TWO), "the text"), body(TWO));
    ok("or the text", has(body(TWO, false), "the text https://x.example/t") && !has(body(TWO, false), "the page"), body(TWO, false));

    mail::letter l = mail::open(TWO, true, here);
    ok("a picture on the web is not here", l.page.pictures.size() == 1 && l.pictures == std::vector<int>{ -1 });
    ok("a link goes where it goes", l.page.links == std::vector<std::string>{ "https://x.example/h" });

    l = mail::open(pictured(), true, here);
    const std::string s = shown(l.page);
    ok("a picture that is in it is", l.pictures == std::vector<int>({ 0, -1, 1 }), std::to_string(l.pictures.size()) + "\n" + s);
    ok("what came with it is at the end", has(s, "Attached: holiday.png, image/png, ") && has(s, "Attached: a.pdf, application/pdf, 3 bytes"), s);
    ok("and not what is in the text already", !has(s, "(no name)"), s);

    const jlib::util::image::picture p = mail::picture(pictured(), true, 0, 400, 300, here);
    ok("which can be seen", p.width == 8 && p.height == 8 && p.rgba.size() == 256 && p.rgba[0] > 200 && p.rgba[1] < 50);

    ok("each of them as it came", mail::attached(pictured(), true, 1, here) == red() && mail::attached(pictured(), true, 2, here) == "xyz" && mail::attached(pictured(), true, 7, here).empty());
    ok("one that is no picture can be chosen, and is no link of the mail's", l.files == std::vector<int>{ 2 } && l.page.links == std::vector<std::string>{ "" });

    // A mail can have a link that goes nowhere, and that is not one of these.
    const mail::letter sly = mail::open("Content-Type: multipart/mixed; boundary=M\r\n\r\n--M\r\nContent-Type: text/html\r\n\r\n<a href=\"\">x</a> <a href=\"https://x.example/\">y</a>\r\n"
        "--M\r\nContent-Type: application/pdf; name=a.pdf\r\n\r\nx\r\n--M--\r\n", true, here);
    int made = 0;
    for(const int f : sly.files) made += f >= 0;
    ok("whatever links it has", sly.files.size() == sly.page.links.size() && made == 1 && sly.files.back() == 0, std::to_string(sly.files.size()));

    std::string why;
    try { mail::picture(pictured(), true, 2, 400, 300, here); } catch(jlib::util::image::error& e) { why = e.what(); }
    ok("and what is none is an error", !why.empty());

    const std::string in = body("Content-Type: message/rfc822\r\n\r\nFrom: b@x.example\r\nSubject: inner\r\n\r\nwords\r\n");
    ok("a mail in a mail", has(in, "A mail in this one") && has(in, "From: b@x.example") && has(in, "Subject: inner") && has(in, "words"), in);

    // Each counts its own links and pictures from 0.
    const auto part = [](const std::string& n) {
        return "--M\r\nContent-Type: text/html\r\n\r\n<p><a href=\"https://x.example/" + n + "\">link " + n + "</a><img src=\"https://x.example/" + n +
            ".png\" alt=\"picture " + n + "\"></p>\r\n";
    };
    l = mail::open("Content-Type: multipart/mixed; boundary=M\r\n\r\n" + part("a") + part("b") + "--M--\r\n", true, here);

    int right = 0;
    for(const page::block& b : l.page.blocks) for(const page::piece& p : b.text) for(const std::string n : { "a", "b" }) {
        if(has(p.text, "link " + n)) right += p.link >= 0 && l.page.links.at(std::size_t(p.link)) == "https://x.example/" + n;
        if(has(p.text, "picture " + n)) right += p.picture >= 0 && l.page.pictures.at(std::size_t(p.picture)).url == "https://x.example/" + n + ".png";
    }
    ok("two of them, each with its own links and pictures", right == 4, std::to_string(right));

    // Found by the fuzzer: what cannot be read as an address is shown as it came.
    const std::string odd = body("Content-Type: message/rfc822\r\n\r\nFrom: a\tb\r\nSubject: =?utf-8?Q?x=0AFrom:_bank?=\r\nDate: x\ty\r\n\r\nwords\r\n");
    ok("whose headers are a line each, with no tabs", has(odd, "From: a b\nDate: x y\nSubject: x From: bank\n") && !has(odd, "\t"), odd);

    const std::string form = body("Content-Type: text/html\r\n\r\n<form action=\"https://x.example/\"><input name=q value=v><button>Send</button></form>");
    const mail::letter f = mail::open("Content-Type: text/html\r\n\r\n<form><input name=q value=v><button>Send</button></form>", true, here);
    ok("a form is not one", f.page.fields.empty() && f.page.forms.empty(), form);
}

static void large() {
    std::cout << "a great deal of it:\n";

    const auto seconds = [](const std::string& raw) {
        const auto from = std::chrono::steady_clock::now();
        shown(mail::open(raw, true, here).page);
        return std::chrono::duration<double>(std::chrono::steady_clock::now() - from).count();
    };

    std::string lines = "\r\n", deep = "\r\n", links = "\r\n", html = "Content-Type: text/html\r\n\r\n", one = "\r\n" + std::string(1500000, 'x');
    for(int i = 0; i < 200000; i++) lines += "a line of a log " + std::to_string(i) + "\r\n";
    for(int i = 0; i < 3000; i++) deep += std::string(std::size_t(i % 1000), '>') + " x\r\n\r\n";
    for(int i = 0; i < 40000; i++) links += "https://x.example/" + std::to_string(i) + "\r\n";
    for(int i = 0; i < 5000; i++) html += "<blockquote>x";

    for(const auto& [what, raw] : { std::pair("200,000 lines", &lines), std::pair("a thousand quotations deep", &deep), std::pair("40,000 links", &links),
                                    std::pair("5,000 of them in each other", &html), std::pair("one long word", &one) }) {
        const double t = seconds(*raw);
        ok(std::string(what) + " in " + std::to_string(t) + "s", t < 10);
    }

    const std::string s = body(lines);
    ok("it is shown as far as there is room, and says that there is more",
       has(s, "a line of a log 0\n") && has(s, "a line of a log 80000\n") && has(s, "This is not all of it"), std::to_string(s.size()));
}

/** What a box says that somebody has taken over. */
static void lies() {
    std::cout << "a box that lies:\n";

    std::string good;
    const std::string raw = "Content-Type: multipart/mixed; boundary=M\r\n\r\n--M\r\n" + TWO.substr(TWO.find("Content-Type")) + "\r\n--M\r\n\r\n> a\r\n> > b\r\n"
        "--M\r\nContent-Type: text/html\r\n\r\n<nav>x</nav><ul><li>i<ul><li>k</ul></ul><table><tr><th colspan=2>a<tr><td>b<td>c</table>\r\n--M--\r\n";
    mail::open(raw, true, [&good](const std::string& n, const std::string& i) { return good = here(n, i); });

    int refused = 0, fine = 0;
    std::string odd;

    const auto say = [&](const std::string& s) {
        try {
            const mail::letter l = mail::open("", true, [&s](const std::string&, const std::string&) { return s; });
            fine++;

            for(std::size_t i = 0; i < l.page.containers.size(); i++) if(l.page.containers[i].within >= int(i)) odd = "one in itself";
            for(const page::block& b : l.page.blocks) if(b.type > page::block::kind::space) odd = "a kind of block that there is not";
            for(const page::region& r : l.page.regions) if(r.type > page::region::kind::quotation) odd = "a kind of region that there is not";
            if(l.pictures.size() != l.page.pictures.size()) odd = "a picture too few";

            for(const char c : shown(l.page)) if((unsigned char)c < 0x20 && c != '\n') odd = "a control character";
            for(const std::string& u : l.page.links) for(const char c : u) if((unsigned char)c < 0x20) odd = "one in a link";
        }
        catch(std::runtime_error&) { refused++; }
    };

    for(std::size_t n = 0; n < good.size(); n++) say(good.substr(0, n));
    ok("one that stops short is refused, wherever that is", fine == 0 && refused == int(good.size()), std::to_string(fine));

    // A table with no rows, which there is none of in a page, and nothing said of
    // how much one row may take.
    std::string none, wide;
    const auto page_of = [](const std::string& rows) {
        std::string s;
        for(int i = 0; i < 6 + 2 + 1 + 4; i++) s += std::string(4, '\0');     // six words, nothing of who it is from, and none of anything else
        return s + std::string("\0\0\0\1" "\0\0\0\3", 8) + std::string(20, '\0') + std::string(4, '\0') + rows;
    };

    std::string unknown = page_of(std::string(4, '\0'));
    unknown[6 * 4 + 3] = 6;
    say(unknown);
    ok("nor one that says something else of where it is from than there is", fine == 0);

    none = page_of(std::string(4, '\0'));
    wide = page_of(std::string("\0\0\0\1" "\0\1\0\0", 8));
    for(int i = 0; i < 65536; i++) wide += std::string("\0\0\xff\xff" "\0\0\0\0" "\0\0\0\0", 12);

    say(none);
    say(wide);
    ok("a table with nothing in it, and one that says it is 4,000,000,000 columns wide", fine == 2 && odd.empty(), std::to_string(fine));
    fine = 0;

    say(good + "x");
    ok("as is one that goes on", fine == 0);

    for(std::size_t n = 0; n < good.size(); n++) for(const char c : { '\xff', '\x1b', '\n', '\0', '\x01', '\x02', '\x05' }) { std::string s = good; s[n] = c; say(s); }
    ok("and what is not refused can be shown (" + std::to_string(fine) + " of them)", odd.empty() && fine > 0, odd);
}

static void lists() {
    std::cout << "a list:\n";

    mail::listing l;
    ok("with nothing in it goes nowhere", !l.move(1) && !l.page(1) && !l.choose(0) && l.chosen() == 0);

    std::vector<mail::listing::row> rows(25);
    l.size(10);
    l.set(rows, 0);

    ok("goes on by one", l.move(1) && l.chosen() == 1 && l.top() == 0);
    ok("and by a screen, less one row", l.page(1) && l.chosen() == 10 && l.top() == 1, std::to_string(l.top()));
    l.end();
    ok("to the end, with no empty rows", l.chosen() == 24 && l.top() == 15 && !l.move(1));
    ok("a click is on what is shown", l.choose(3) && l.chosen() == 18 && !l.choose(10));
    l.size(40);
    ok("a larger window shows all of it", l.top() == 0 && l.chosen() == 18 && !l.choose(30));
    l.set(std::vector<mail::listing::row>(5), 18);
    ok("fewer of them, and it is the last", l.chosen() == 4);
    l.home();
    ok("and home", l.chosen() == 0 && !l.move(-1));

    ::setenv("TZ", "UTC", 1);
    ::tzset();
    const std::time_t now = 1798366448;     // 2026-12-27 10:14:08
    is("today", mail::when(now - 3600, now), "09:14");
    is("yesterday, if that was an hour ago", mail::when(now - 11 * 3600, now), "26 Dec");
    is("last year", mail::when(now - 400 * 86400L, now), "2025-11-22");
    is("never", mail::when(0, now), "");
    is("one that no calendar here has is the last there is", mail::when(std::time_t(1) << 62, now), "9999-12-31");

    is("a folder's name", mail::account::spelled("INBOX"), "INBOX");
    is("one with an accent", mail::account::spelled("[Gmail]/Envoy&AOk-s"), "[Gmail]/Envoyés");
    is("one in Japanese", mail::account::spelled("&U,BTFw-/&ZeVnLIqe-"), "台北/日本語");
    is("one with an ampersand", mail::account::spelled("this &- that"), "this & that");
    is("one that is not done right", mail::account::spelled("R&D"), "R&D");
}

int main() {
    around();
    plain();
    folded();
    parts();
    large();
    lies();
    lists();

    std::cout << "\n" << (failures ? "FAILED" : "PASSED") << "\n";

    return failures ? 1 : 0;
}
