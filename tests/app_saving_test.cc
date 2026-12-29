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

// Saving what came with a mail: what it is called, which whoever sent it chose,
// and that nothing that is there already is touched.

#include <jlib/apps/mail/saving.hh>

#include <jlib/util/utf8.hh>

#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <iterator>
#include <random>
#include <stdexcept>
#include <string>
#include <vector>

#include <sys/stat.h>
#include <unistd.h>

#if defined(__APPLE__)
#include <sys/xattr.h>
#endif

namespace fs = std::filesystem;
namespace mail = jlib::apps::mail;

static int failures = 0;

static void ok(const std::string& what, bool good, const std::string& detail = "") {
    if(!good) ++failures;
    std::cout << (good ? "  ok   " : "  FAIL ") << what;
    if(!good && !detail.empty()) std::cout << ": " << detail;
    std::cout << std::endl;
}

static void named(const std::string& called, const std::string& want, const std::string& type = "") {
    const std::string got = mail::file_name(called, type);
    ok("\"" + want + "\"", got == want, "[" + got + "]");
}

static std::string slurp(const fs::path& p) {
    std::ifstream in(p, std::ios::binary);
    return std::string((std::istreambuf_iterator<char>(in)), {});
}

static void names() {
    std::cout << "names:\n";

    named("a.pdf", "a.pdf");
    named("Sch\xc3\xb6ne Gr\xc3\xbc\xc3\x9f" "e (3).tar.gz", "Sch\xc3\xb6ne Gr\xc3\xbc\xc3\x9f" "e (3).tar.gz");

    std::cout << "out of its directory:\n";
    named("../../.ssh/authorized_keys", "authorized_keys");
    named("/etc/passwd", "passwd");
    named("..\\..\\x.dll", "x.dll");
    named("C:\\a\\b.txt", "b.txt");
    named("a/", "attachment");
    named("..", "attachment");
    named(".", "attachment");
    named("a:b.txt", "a_b.txt");

    std::cout << "hidden, or something else than it seems:\n";
    named(".bashrc", "bashrc");
    named("  . .x", "x");
    named("-rf", "_rf");
    named("a.pdf            .exe", "a.pdf .exe");
    named("a.pdf\xc2\xa0\xe2\x80\x83\xe3\x80\x80\xe3\x85\xa4\xe2\x80\x8b.exe", "a.pdf .exe");
    named("a.exe.", "a.exe");
    named("a.exe . . ", "a.exe");

    std::cout << "none, or too long:\n";
    named("", "attachment");
    named("", "attachment.png", "IMAGE/png");
    named("", "attachment", "application/x-unheard-of");

    const std::string wide = mail::file_name(std::string(3000, 'x') + ".pdf");
    ok("a long one keeps what it is", wide.size() == 200 && wide.substr(196) == ".pdf", std::to_string(wide.size()));

    // An "x" first, or 65 of them end just where it is cut.
    std::string snow = "x";
    for(int i = 0; i < 300; i++) snow += "\xe2\x98\x83";
    const std::string cut = mail::file_name(snow + ".jpeg");
    ok("and is not cut within a character", cut.size() <= 200 && jlib::util::utf8_valid(cut) && cut.substr(cut.size() - 5) == ".jpeg", cut);

    // Whatever it is, it is the name of one file, here.
    std::mt19937 r(3);
    const std::string some[] = { "/", "\\", ".", "..", " ", "-", ":", "\n", "\xe2\x80\xae", "a", ".exe", "\xc2\xa0", "\xff", std::string(1, '\0'), "\xc3\xa9", std::string(90, 'y') };
    std::string odd;

    for(int i = 0; i < 200000; i++) {
        std::string s;
        for(int n = int(r() % 9); n >= 0; n--) s += some[r() % 16];
        const std::string f = mail::file_name(s);
        if(f.empty() || f.size() > 200 || f[0] == '.' || f[0] == '-' || f[0] == ' ' || f.back() == ' ' || f.back() == '.' || f.find_first_of(std::string("/\\:\n\0\x1b", 6)) != std::string::npos ||
           f.find("\xe2\x80\xae") != std::string::npos || !jlib::util::utf8_valid(f)) odd = s + " -> " + f;
    }
    ok("200,000 made of the worst of these", odd.empty(), odd);
}

static void files() {
    std::cout << "files:\n";

    char name[] = "/tmp/jlib-saving-XXXXXX";
    if(!::mkdtemp(name)) { ok("a directory", false); return; }

    const fs::path top = fs::canonical(name), dir = top / "Downloads";
    const std::string bytes = std::string("a\0b\r\n", 5) + std::string(300000, 'x');

    ok("is where it was to be, in a directory that was not there", mail::save(dir.string(), "a.pdf", bytes) == (dir / "a.pdf").string() && slurp(dir / "a.pdf") == bytes);

    struct stat st = {};
    ::stat((dir / "a.pdf").c_str(), &st);
    ok("for its owner alone, and no program", (st.st_mode & 0777) == 0600, std::to_string(st.st_mode & 0777));

    const std::string two = mail::save(dir.string(), "a.pdf", "two"), three = mail::save(dir.string(), "a.pdf", "three");
    ok("a second is another", two == (dir / "a (2).pdf").string() && three == (dir / "a (3).pdf").string(), two + " " + three);
    ok("and the first is as it was", slurp(dir / "a.pdf") == bytes && slurp(two) == "two");

    const std::string bare = mail::save(dir.string(), "a", ""), again = mail::save(dir.string(), "a", "");
    ok("also without a kind", bare == (dir / "a").string() && again == (dir / "a (2)").string(), again);

    std::ofstream(top / "precious") << "mine";
    fs::create_symlink(top / "precious", dir / "link.txt");
    fs::create_symlink(top / "nowhere", dir / "dangling.txt");
    ok("not through a link that is there", mail::save(dir.string(), "link.txt", "x") == (dir / "link (2).txt").string() && slurp(top / "precious") == "mine");
    ok("nor one that goes nowhere", mail::save(dir.string(), "dangling.txt", "x") == (dir / "dangling (2).txt").string() && !fs::exists(top / "nowhere"));

#if defined(__APPLE__)
    char mark[100] = {};
    const ssize_t n = ::getxattr((dir / "a.pdf").c_str(), "com.apple.quarantine", mark, sizeof mark - 1, 0, 0);
    ok("macOS knows that it is from somebody else", n > 0 && std::string(mark).find(";jicama;") != std::string::npos, mark);
#endif

    const auto wrong = [](const std::string& where, const std::string& what) {
        try { mail::save(where, what, "x"); }
        catch(std::runtime_error& e) { return std::string(e.what()); }
        return std::string();
    };

    ok("where a file is in the way of the directory it says so", !wrong((top / "precious").string(), "a").empty() && slurp(top / "precious") == "mine");

    if(::geteuid() != 0) {
        fs::permissions(dir, fs::perms::owner_read | fs::perms::owner_exec);
        const std::string said = wrong(dir.string(), "new");
        fs::permissions(dir, fs::perms::owner_all);
        ok("and where nobody may write", said.find("cannot be saved") != std::string::npos, said);
    }

    // One at a time and nothing below them: only what was made here goes.
    std::error_code e;
    std::vector<fs::path> made;
    for(const auto& f : fs::directory_iterator(dir)) made.push_back(f.path());
    for(const fs::path& f : made) fs::remove(f, e);
    fs::remove(dir, e);
    fs::remove(top / "precious", e);
    fs::remove(top, e);
}

int main() {
    names();
    files();

    std::cout << "\n" << (failures ? "FAILED" : "PASSED") << "\n";

    return failures ? 1 : 0;
}
