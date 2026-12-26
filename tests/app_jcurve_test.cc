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
 *
 */

/**
 * jcurve, run as a program: what it prints, what it refuses, and how it keeps
 * a secret.
 */

#include <cctype>
#include <cstdio>
#include <fstream>
#include <iostream>
#include <iterator>
#include <string>
#include <vector>

#include <sys/stat.h>
#include <unistd.h>

#include <jlib/sys/sys.hh>

static int failures = 0;
static std::string jcurve;

static void ok(const std::string& what, bool good, const std::string& detail = "") {
    if(!good) ++failures;
    std::cout << (good ? "  ok   " : "  FAIL ") << what;
    if(!detail.empty()) std::cout << ": " << detail;
    std::cout << "\n";
}

struct result {
    int status;
    std::string out, err;
};

static result run(std::vector<std::string> args) {
    result r;
    args.insert(args.begin(), jcurve);
    r.status = jlib::sys::run(args, r.out, r.err);

    return r;
}

static std::string slurp(const std::string& path) {
    std::ifstream in(path, std::ios::binary);

    return std::string(std::istreambuf_iterator<char>(in), {});
}

static void spill(const std::string& path, const std::string& text) {
    std::ofstream(path, std::ios::binary) << text;
}

static const std::string KEY = "jcurve-test.key";
static const std::string OTHER = "jcurve-test.other";

// The ristretto255 base point, which is the public key of the secret 1.
static const std::string G =
    "e2f2ae0a6abc4e71a884a961c500515f58e30b6aa582dd8db6a65945e08d2d76";
static const std::string ONE = "01" + std::string(62, '0');
// The group order, the smallest value that is not a scalar.
static const std::string L =
    "edd3f55c1a631258d69cf7a2def9de1400000000000000000000000000000010";

static void keys() {
    std::cout << "\nkeys\n";

    std::remove(KEY.c_str());
    std::remove(OTHER.c_str());

    // A umask that would take the owner's write bit, which the mode survives.
    // Set in a shell, not here: here it would also reach the files sys::run
    // makes to capture the output.
    result made;
    made.status = jlib::sys::run({ "/bin/sh", "-c",
        "umask 0277; exec \"$0\" --gen-key --secret-out \"$1\"", jcurve, KEY },
        made.out, made.err);

    ok("a key is made", made.status == 0, made.err);
    ok("the public key is printed, typed",
       made.out.size() == 72 && made.out.compare(0, 7, "public:") == 0, made.out);

    const std::string secret = slurp(KEY);

    ok("the secret is in the file, typed",
       secret.size() == 72 && secret.compare(0, 7, "scalar:") == 0);
    ok("and nowhere in the output",
       secret.size() == 72 &&
       (made.out + made.err).find(secret.substr(7, 64)) == std::string::npos);

    struct stat st = {};
    ok("the file is mode 0600",
       stat(KEY.c_str(), &st) == 0 && (st.st_mode & 0777) == 0600);

    const result again = run({ "--public-key", "--secret-in", KEY });
    ok("--public-key recovers it", again.status == 0 && again.out == made.out, again.err);

    const result other = run({ "--gen-key", "--secret-out", OTHER });
    ok("a second key is a different one", other.status == 0 && other.out != made.out);

    ok("an existing file is not overwritten",
       run({ "--gen-key", "--secret-out", KEY }).status == 1 && slurp(KEY) == secret);

    const result shown = run({ "--gen-key", "--secret-out", "/dev/stdout" });
    ok("a secret is not written to stdout",
       shown.status == 1 && shown.out.empty(), shown.out);

    result piped;
    piped.status = jlib::sys::run({ "/bin/sh", "-c",
        "\"$0\" --public-key --secret-in - < \"$1\"", jcurve, KEY },
        piped.out, piped.err);
    ok("the secret can come from stdin",
       piped.status == 0 && piped.out == made.out, piped.err);

    result checked;
    checked.status = jlib::sys::run({ "/bin/sh", "-c",
        "\"$0\" --check - < \"$1\"", jcurve, KEY }, checked.out, checked.err);
    ok("and pass --check from there", checked.out == "ok\n", checked.err);

    ok("the public key passes --check",
       made.out.size() > 1 &&
       run({ "--check", made.out.substr(0, made.out.size() - 1) }).out == "ok\n");

    spill(OTHER, "scalar:" + ONE);
    const result known = run({ "--public-key", "--secret-in", OTHER });
    ok("the secret 1 has the base point for its public key",
       known.out == "public:" + G + "\n", known.out);

    const std::pair<const char*, std::string> bad[] = {
        // 32 bytes that would do as a scalar, so only the type refuses them.
        { "a secret typed as a point", "public:" + ONE + "\n" },
        { "a secret with no type", ONE + "\n" },
        { "a secret not below the group order", "scalar:" + L + "\n" },
        { "a second line", "scalar:" + ONE + "\nscalar:" + ONE + "\n" },
        { "an empty file", "" },
        { "a file much too long", std::string(4096, 'a') }
    };

    for(const auto& b : bad) {
        spill(OTHER, b.second);
        const result r = run({ "--public-key", "--secret-in", OTHER });
        ok(std::string(b.first) + " is refused", r.status == 1 && r.out.empty(), r.out);
    }

    // With stdout closed the public key goes nowhere, which is a failure.
    std::remove(OTHER.c_str());
    for(const char* command : { "--gen-key --secret-out", "--public-key --secret-in" }) {
        result closed;
        closed.status = jlib::sys::run({ "/bin/sh", "-c",
            "\"$0\" " + std::string(command) + " \"$1\" >&-", jcurve,
            std::string(command).find("gen") != std::string::npos ? OTHER : KEY },
            closed.out, closed.err);
        ok(std::string(command) + " fails if stdout cannot be written",
           closed.status == 1, closed.err);
    }
    ok("and the key it made is kept", slurp(OTHER).size() == 72);

    const std::string zero = "scalar:" + std::string(64, '0') + "\n";
    spill(OTHER, zero);
    ok("a zero secret is named as such",
       run({ "--public-key", "--secret-in", OTHER }).err.find("secret is zero") != std::string::npos);

    spill(OTHER, "scalar:" + ONE + "\r\n");
    ok("a CR LF line is named as such",
       run({ "--public-key", "--secret-in", OTHER }).err.find("CR LF") != std::string::npos);

    for(const char* flag : { "--secret-in", "--secret-out" }) {
        const result r = run({ flag == std::string("--secret-in") ? "--public-key" : "--gen-key",
                               flag, "scalar:" + ONE });
        ok(std::string("a secret given to ") + flag + " is refused and not echoed",
           r.status == 2 && r.err.find(ONE) == std::string::npos &&
           access(("scalar:" + ONE).c_str(), F_OK) != 0, r.err);
    }

    ok("--secret-out - is a usage error",
       run({ "--gen-key", "--secret-out", "-" }).status == 2);
    ok("and makes no file", access("-", F_OK) != 0);

    std::remove(KEY.c_str());
    std::remove(OTHER.c_str());
}

static void checks() {
    std::cout << "\n--check\n";

    for(const char* type : { "public", "point", "commitment" })
        ok(std::string("a point as ") + type,
           run({ "--check", type + (":" + G) }).out == "ok\n");

    ok("a scalar", run({ "--check", "scalar:" + ONE }).out == "ok\n");

    const std::string zero(64, '0');
    for(const char* type : { "scalar", "point", "commitment" })
        ok(std::string("zero as ") + type,
           run({ "--check", type + (":" + zero) }).out == "ok\n");

    std::string capitals = G;
    for(char& c : capitals)
        c = std::toupper(static_cast<unsigned char>(c));

    const result typed = run({ "--check", "esc\033ape:" + ONE });
    ok("an unknown type is not echoed", typed.err.find('\033') == std::string::npos);

    const std::pair<const char*, std::string> bad[] = {
        { "the group order as a scalar", "scalar:" + L },
        { "a non-canonical point", "point:" + std::string(64, 'f') },
        { "an unknown type", "proof:" + ONE },
        { "the identity as a public key", "public:" + zero },
        { "capitals", "public:" + capitals },
        { "no type", ONE },
        { "too few digits", "scalar:" + ONE.substr(2) },
        { "too many digits", "scalar:" + ONE + "00" },
        { "something not hex", "scalar:" + ONE.substr(2) + "zz" }
    };

    for(const auto& b : bad) {
        const result r = run({ "--check", b.second });
        ok(std::string(b.first) + " is rejected",
           r.status == 1 && r.out.empty() && !r.err.empty(), r.out);
    }
}

static void arguments() {
    std::cout << "\narguments\n";

    const result help = run({ "--help" });
    ok("--help lists every flag",
       help.status == 0 &&
       help.out.find("--gen-key") != std::string::npos &&
       help.out.find("--public-key") != std::string::npos &&
       help.out.find("--check") != std::string::npos &&
       help.out.find("--secret-out") != std::string::npos &&
       help.out.find("--secret-in") != std::string::npos);

    const std::vector<std::vector<std::string>> bad = {
        {},
        { "--gen-key" },
        { "--public-key" },
        { "--check" },
        { "--gen-key", "--public-key", "--secret-out", KEY },
        { "--gen-key", "--secret-out", KEY, "--secret-in", KEY },
        { "--nonesuch" },
        { "--check", "scalar:" + ONE, "--check", "scalar:" + ONE },
        { "--gen-key", "--secret-out", KEY, "--secret-out", OTHER }
    };

    for(const auto& args : bad) {
        std::string line = "jcurve";
        for(const auto& a : args) line += " " + a;

        ok(line + " is a usage error", run(args).status == 2);
    }

    ok("and makes no file", access(KEY.c_str(), F_OK) != 0);

    const result stray = run({ "scalar:" + ONE });
    ok("an unknown argument is not echoed",
       stray.status == 2 && stray.err.find(ONE) == std::string::npos);
}

int main() {
    for(const char* path : { "../jlib/apps/jcurve", "./jlib/apps/jcurve" }) {
        if(access(path, X_OK) == 0) {
            jcurve = path;
            break;
        }
    }

    if(jcurve.empty()) {
        std::cout << "app_jcurve_test: no jcurve binary beside this test\n";

        return 77;
    }

    keys();
    checks();
    arguments();

    std::cout << "\n" << (failures ? "FAILED" : "PASSED") << "\n";

    return failures ? 1 : 0;
}
