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
#include <csignal>
#include <cstdio>
#include <fstream>
#include <iostream>
#include <iterator>
#include <string>
#include <vector>

#include <sys/stat.h>
#include <sys/wait.h>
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

/** The status of jcurve writing to a pipe nobody reads, -1 if a signal ended it. */
static int unread(const std::vector<std::string>& args) {
    int fd[2];

    if(pipe(fd) != 0)
        return -1;

    close(fd[0]);

    std::vector<char*> argv = { const_cast<char*>(jcurve.c_str()) };

    for(const std::string& a : args)
        argv.push_back(const_cast<char*>(a.c_str()));

    argv.push_back(nullptr);

    const pid_t pid = fork();

    if(pid == 0) {
        std::signal(SIGPIPE, SIG_DFL);
        dup2(fd[1], STDOUT_FILENO);
        execv(argv[0], argv.data());
        _exit(127);
    }

    close(fd[1]);

    int status = 0;

    if(pid < 0 || waitpid(pid, &status, 0) != pid || !WIFEXITED(status))
        return -1;

    return WEXITSTATUS(status);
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
    // Set in a shell, so that only jcurve gets it.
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

// Without its newline, to be given as an argument.
static std::string line(const std::string& out) {
    return out.empty() ? out : out.substr(0, out.size() - 1);
}

static const std::string VALUE = "jcurve-test.value";
static const std::string BLIND = "jcurve-test.blind";
static const std::string PROOF = "jcurve-test.proof";

static void commitments() {
    std::cout << "\ncommitments\n";

    std::remove(BLIND.c_str());
    spill(VALUE, "scalar:" + ONE + "\n");

    const result made = run({ "--commit", "--value-in", VALUE, "--blind-out", BLIND });
    ok("a commitment is made",
       made.status == 0 && made.out.compare(0, 11, "commitment:") == 0, made.err);

    const std::string blind = slurp(BLIND);
    ok("the blind is in the file, and not in the output",
       blind.size() == 72 && made.out.find(blind.substr(7, 64)) == std::string::npos);

    struct stat st = {};
    ok("the blind file is mode 0600",
       stat(BLIND.c_str(), &st) == 0 && (st.st_mode & 0777) == 0600);

    ok("an existing blind file is not overwritten",
       run({ "--commit", "--value-in", VALUE, "--blind-out", BLIND }).status == 1 &&
       slurp(BLIND) == blind);

    const std::string C = line(made.out);
    ok("it opens",
       run({ "--open", "--commitment", C, "--value-in", VALUE, "--blind-in", BLIND }).out == "ok\n");

    spill(PROOF, "scalar:" + std::string(64, '0') + "\n");
    const result other = run({ "--open", "--commitment", C, "--value-in", PROOF, "--blind-in", BLIND });
    ok("not to another value", other.status == 1 && other.out.empty(), other.out);
    ok("nor with another blind",
       run({ "--open", "--commitment", C, "--value-in", VALUE, "--blind-in", VALUE }).status == 1);
    ok("a public key is not a commitment",
       run({ "--open", "--commitment", "public:" + G, "--value-in", VALUE, "--blind-in", BLIND })
       .err.find("expected commitment") != std::string::npos);

    std::remove(BLIND.c_str());
    ok("zero can be committed to",
       run({ "--commit", "--value-in", PROOF, "--blind-out", BLIND }).status == 0);

    std::remove(BLIND.c_str());
    result closed;
    closed.status = jlib::sys::run({ "/bin/sh", "-c",
        "\"$0\" --commit --value-in \"$1\" --blind-out \"$2\" >&-", jcurve, VALUE, BLIND },
        closed.out, closed.err);
    ok("a commitment that cannot be printed leaves no blind",
       closed.status == 1 && access(BLIND.c_str(), F_OK) != 0, closed.err);

    std::remove(BLIND.c_str());
    ok("nor does one that nobody is reading",
       unread({ "--commit", "--value-in", VALUE, "--blind-out", BLIND }) == 1 &&
       access(BLIND.c_str(), F_OK) != 0);
}

static void proofs() {
    std::cout << "\nschnorr\n";

    std::remove(KEY.c_str());
    std::remove(OTHER.c_str());

    const std::string Y = line(run({ "--gen-key", "--secret-out", KEY }).out);
    const std::string Z = line(run({ "--gen-key", "--secret-out", OTHER }).out);

    const std::vector<std::string> prove = { "--prove", "--secret-in", KEY };
    const auto verify = [](const std::string& key, std::vector<std::string> more = {}) {
        std::vector<std::string> args = { "--verify", "--public", key, "--proof", PROOF };
        args.insert(args.end(), more.begin(), more.end());

        return run(args);
    };

    const result bare = run(prove);
    ok("a proof is made", bare.status == 0 && bare.out.compare(0, 10, "schnorr:1\n") == 0,
       bare.err);
    spill(PROOF, bare.out);
    ok("it verifies", verify(Y).out == "ok\n");
    ok("not for another key", verify(Z).status == 1 && verify(Z).out.empty());
    ok("nor as a signature on the empty message", verify(Y, { "--message", "" }).status == 1);

    spill(PROOF, run({ "--prove", "--secret-in", KEY, "--message", "pay Bob" }).out);
    ok("a signature verifies", verify(Y, { "--message", "pay Bob" }).out == "ok\n");
    ok("not on another message", verify(Y, { "--message", "pay Eve" }).status == 1);
    ok("nor with no message", verify(Y).status == 1);

    const std::string MESSAGE = "jcurve-test.message";

    spill(MESSAGE, "pay Bob");
    ok("--message-in of the same bytes is the same message",
       verify(Y, { "--message-in", MESSAGE }).out == "ok\n");
    spill(MESSAGE, "pay Bob\n");
    ok("a last newline is part of it", verify(Y, { "--message-in", MESSAGE }).status == 1);

    spill(MESSAGE, std::string("pay\0Bob\n", 8));
    spill(PROOF, run({ "--prove", "--secret-in", KEY, "--message-in", MESSAGE }).out);
    ok("a file with a NUL is signed", verify(Y, { "--message-in", MESSAGE }).out == "ok\n");

    result from_stdin;
    from_stdin.status = jlib::sys::run({ "/bin/sh", "-c",
        "\"$0\" --verify --public \"$1\" --proof \"$2\" --message-in - < \"$3\"",
        jcurve, Y, PROOF, MESSAGE }, from_stdin.out, from_stdin.err);
    ok("a message comes from stdin", from_stdin.out == "ok\n", from_stdin.err);

    spill(MESSAGE, std::string("pay\0Eve\n", 8));
    ok("all of it is signed, past the NUL",
       verify(Y, { "--message-in", MESSAGE }).status == 1);

    spill(MESSAGE, std::string(16 * 1024 * 1024 + 1, 'x'));
    const result huge = run({ "--prove", "--secret-in", KEY, "--message-in", MESSAGE });
    ok("a message over 16 MiB is refused, not cut",
       huge.status == 1 && huge.out.empty() &&
       huge.err.find("too long") != std::string::npos, huge.err);
    std::remove(MESSAGE.c_str());

    const std::string good = bare.out;
    const std::size_t R = good.find("R:"), S = good.find("s:");
    const std::pair<const char*, std::string> bad[] = {
        { "another version", "schnorr:2\n" + good.substr(R) },
        { "a missing field", good.substr(0, S) },
        { "a missing field and newline", good.substr(0, S - 1) },
        { "fields out of order", good.substr(0, R) + good.substr(S) + good.substr(R, S - R) },
        { "a field of the wrong type", good.substr(0, S) + "s:point:" + G + "\n" },
        { "a non-canonical scalar", good.substr(0, S) + "s:scalar:" + L + "\n" },
        { "a changed response", good.substr(0, S) + "s:scalar:" + ONE + "\n" },
        { "something after it", good + "x\n" },
        { "a very long file", good + std::string(4096, 'x') }
    };

    for(const auto& b : bad) {
        spill(PROOF, b.second);
        const result r = verify(Y);
        ok(std::string(b.first) + " is refused",
           r.status == 1 && r.out.empty() && r.err.find("basic_string") == std::string::npos,
           r.err);
    }

    result piped;
    piped.status = jlib::sys::run({ "/bin/sh", "-c",
        "\"$0\" --prove --secret-in \"$1\" | \"$0\" --verify --public \"$2\" --proof -",
        jcurve, KEY, Y }, piped.out, piped.err);
    ok("a proof can be piped", piped.out == "ok\n", piped.err);

    for(const std::string& file : { KEY, OTHER, VALUE, BLIND, PROOF })
        std::remove(file.c_str());
}

static const std::string LIST = "jcurve-test.list";

/** A commitment to the value, its blind left in BLIND. */
static std::string commit(const std::string& value) {
    spill(VALUE, "scalar:" + value + "\n");
    std::remove(BLIND.c_str());

    return run({ "--commit", "--value-in", VALUE, "--blind-out", BLIND }).out;
}

/** Each way of spoiling a good proof that is in PROOF's format. */
static void spoiled(const std::string& good, const std::vector<std::string>& verify) {
    const std::size_t last = good.rfind('\n', good.size() - 2) + 1;
    const std::size_t first = good.find('\n') + 1;
    const std::size_t second = good.find('\n', first) + 1;
    const std::pair<const char*, std::string> bad[] = {
        { "another version", "schnorr:1\n" + good.substr(first) },
        { "a missing last field", good.substr(0, last) },
        { "a missing field and newline", good.substr(0, last - 1) },
        { "a missing first field", good.substr(0, first) + good.substr(second) },
        { "a changed response",
          good.substr(0, last) + good.substr(last, good.find(':', last) - last) +
          ":scalar:" + ONE + "\n" },
        { "something after it", good + "x\n" },
        { "a very long file", good + std::string(20000, 'x') }
    };

    for(const auto& b : bad) {
        spill(PROOF, b.second);
        const result r = run(verify);
        ok(std::string(b.first) + " is refused",
           r.status == 1 && r.out.empty() && r.err.find("basic_string") == std::string::npos,
           r.err);
    }
}

static void bits() {
    std::cout << "\nbit proofs\n";

    const std::string zero(64, '0');
    const std::string two = "02" + std::string(62, '0');
    const std::vector<std::string> prove = { "--prove-bit", "--value-in", VALUE, "--blind-in", BLIND };

    for(const std::string& value : { zero, ONE }) {
        const std::string C = line(commit(value));
        const result made = run(prove);
        ok("a bit proof is made",
           made.status == 0 && made.out.compare(0, 12, "groth-bit:1\n") == 0, made.err);
        spill(PROOF, made.out);

        const std::vector<std::string> verify = { "--verify-bit", "--commitment", C,
                                                  "--proof", PROOF };
        ok("it verifies", run(verify).out == "ok\n");

        const std::string other = line(commit(value));
        const result r = run({ "--verify-bit", "--commitment", other, "--proof", PROOF });
        ok("not for another commitment", r.status == 1 && r.out.empty(), r.out);

        spoiled(made.out, verify);
    }

    commit(two);
    const result r = run(prove);
    ok("there is no proof that two is a bit", r.status == 1 && r.out.empty(), r.out);
}

static void one_of() {
    std::cout << "\none-of-many proofs\n";

    const std::string zero(64, '0');
    const std::vector<std::string> prove = { "--prove-one-of", "--commitments", LIST,
                                             "--blind-in", BLIND };
    const std::vector<std::string> verify = { "--verify-one-of", "--commitments", LIST,
                                              "--proof", PROOF };

    // Sizes on and off a power of two, with the zero first, inside and last.
    for(const std::pair<int, int> size : { std::make_pair(2, 0), std::make_pair(3, 2),
                                           std::make_pair(5, 1) }) {
        std::vector<std::string> others;

        for(int i = 0; i < size.first - 1; i++)
            others.push_back(commit(ONE));

        others.insert(others.begin() + size.second, commit(zero));

        std::string list;
        for(const std::string& C : others)
            list += C;

        spill(LIST, list);

        const result made = run(prove);
        ok("a proof among " + std::to_string(size.first) + " is made",
           made.status == 0 && made.out.compare(0, 15, "groth-one-of:1\n") == 0, made.err);
        spill(PROOF, made.out);
        ok("it verifies", run(verify).out == "ok\n");

        others[size.second] = commit(zero);
        std::string changed;
        for(const std::string& C : others)
            changed += C;

        spill(LIST, changed);
        const result r = run(verify);
        ok("not against another list", r.status == 1 && r.out.empty(), r.out);

        spill(LIST, list);
        spoiled(made.out, verify);
    }

    {
        spill(LIST, commit(ONE) + "commitment:" + std::string(64, '0') + "\n");

        for(const std::vector<std::string>& command : { prove, verify }) {
            const result r = run(command);
            ok(command[0] + " refuses the identity in a list",
               r.status == 1 && r.out.empty() && r.err.find("identity") != std::string::npos,
               r.err);
        }
    }

    const std::string a = commit(ONE), b = commit(ONE);

    spill(LIST, a + b);
    const result none = run(prove);
    ok("with no zero there is no proof",
       none.status == 1 && none.out.empty() &&
       none.err.find("holds zero") != std::string::npos, none.err);

    std::string most;
    for(int i = 0; i < 65537; i++)
        most += a;

    spill(LIST, most);
    const result longer = run(prove);
    ok("more than 65536 commitments are refused",
       longer.status == 1 && longer.err.find("too long") != std::string::npos, longer.err);

    spill(LIST, a);
    const result alone = run(prove);
    ok("one commitment is too few to hide among",
       alone.status == 1 && alone.err.find("fewer than two") != std::string::npos, alone.err);

    const std::pair<const char*, std::string> bad[] = {
        { "an empty list", "" },
        { "one commitment", a },
        { "an empty line", a + "\n" + b },
        { "a public key in the list", a + "public:" + G + "\n" }
    };

    for(const auto& l : bad) {
        spill(LIST, l.second);
        const result r = run(prove);
        ok(std::string(l.first) + " is refused", r.status == 1 && r.out.empty(), r.out);
    }

    for(const std::string& file : { LIST, VALUE, BLIND, PROOF })
        std::remove(file.c_str());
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
       help.out.find("--secret-in") != std::string::npos &&
       help.out.find("--commit") != std::string::npos &&
       help.out.find("--open") != std::string::npos &&
       help.out.find("--prove") != std::string::npos &&
       help.out.find("--verify") != std::string::npos &&
       help.out.find("--prove-bit") != std::string::npos &&
       help.out.find("--verify-bit") != std::string::npos &&
       help.out.find("--prove-one-of") != std::string::npos &&
       help.out.find("--verify-one-of") != std::string::npos &&
       help.out.find("--commitments") != std::string::npos &&
       help.out.find("--value-in") != std::string::npos &&
       help.out.find("--blind-in") != std::string::npos &&
       help.out.find("--blind-out") != std::string::npos &&
       help.out.find("--message-in") != std::string::npos &&
       help.out.find("NOT a signature") != std::string::npos);

    const std::vector<std::vector<std::string>> bad = {
        {},
        { "--gen-key" },
        { "--public-key" },
        { "--check" },
        { "--check", "" },
        { "--gen-key", "--public-key", "--secret-out", KEY },
        { "--gen-key", "--secret-out", KEY, "--secret-in", KEY },
        { "--nonesuch" },
        { "--commit", "--value-in", KEY },
        { "--commit", "--value-in", KEY, "--blind-out", "-" },
        { "--open", "--commitment", "x", "--value-in", "-", "--blind-in", "-" },
        { "--prove", "--secret-in", KEY, "--public", "x" },
        { "--prove-bit", "--value-in", KEY },
        { "--prove-one-of", "--commitments", "-", "--blind-in", "-" },
        { "--verify-one-of", "--commitments", KEY, "--proof", KEY, "--message", "x" },
        { "--commit", "--value-in", "scalar:" + ONE, "--blind-out", KEY },
        { "--check", "scalar:" + ONE, "--check", "scalar:" + ONE },
        { "--gen-key", "--secret-out", KEY, "--secret-out", OTHER },
        { "--prove", "--secret-in", KEY, "--message", "-" },
        { "--prove", "--secret-in", KEY, "--message", "x", "--message-in", KEY },
        { "--prove", "--secret-in", "-", "--message-in", "-" },
        { "--gen-key", "--secret-out", KEY, "--message-in", KEY },
        { "--gen-key", "--secret-out", ONE },
        { "--public-key", "--secret-in", ONE },
        { "--commit", "--value-in", KEY, "--blind-out", std::string(64, 'A') }
    };

    // A run that failed may have left it, and it would fail every run after.
    std::remove(ONE.c_str());

    for(const auto& args : bad) {
        std::string line = "jcurve";
        for(const auto& a : args) line += " " + a;

        ok(line + " is a usage error", run(args).status == 2);
    }

    ok("and makes no file",
       access(KEY.c_str(), F_OK) != 0 && access(ONE.c_str(), F_OK) != 0);

    const result bare = run({ "--public-key", "--secret-in", ONE });
    ok("a secret given for its file is not echoed",
       bare.status == 2 && bare.err.find(ONE) == std::string::npos, bare.err);

    const result stray = run({ "scalar:" + ONE });
    ok("an unknown argument is not echoed",
       stray.status == 2 && stray.err.find(ONE) == std::string::npos);
}

// What --vectors prints, on any build.  The hashes were also worked out apart
// from libsodium, from the maps in RFC 9496.
static const std::string VECTORS = R"(one-times-G point:e2f2ae0a6abc4e71a884a961c500515f58e30b6aa582dd8db6a65945e08d2d76
H point:c6d77f893b5a01a5e995be5a568e55bb22f3931ee686f24e5d211bee967ec66d
commitment-of-1-blind-1 commitment:344ed0d5e91246c2dd4ed05ef71196a183835a4f00cfe92c6622b39020e7ae5b
hash-to-curve: point:1205abbc4f7c7bd9b682453698c8b021d490230d30dfa7b8a02891aa0f7fc96f
hash-to-scalar: scalar:4d31ff252ec727ffb194a0557482c659e4376e76e8148134678460cb24223e06
hash-to-curve:00 point:ae4c418cd72f083896dae98789e3076a4f9153aa0a84d13c2e90953e2513bf40
hash-to-scalar:00 scalar:3188cfa1ac467fb4b3e7b52fc8559474148ac1c4363a812b96697bdf22010d0d
hash-to-curve:6a6c6962 point:b06e598128128d247fcc131207532775bee712140c15fc21a77a23d7b73b4b7f
hash-to-scalar:6a6c6962 scalar:fcbc95342c592e557580dad465da469b88d35452db8824034e9be909c7f84804
hash-to-curve:e2f2ae0a6abc4e71a884a961c500515f58e30b6aa582dd8db6a65945e08d2d76 point:c6d77f893b5a01a5e995be5a568e55bb22f3931ee686f24e5d211bee967ec66d
hash-to-scalar:e2f2ae0a6abc4e71a884a961c500515f58e30b6aa582dd8db6a65945e08d2d76 scalar:522cb8fa54db5bb5464ab3a04894679b50a40ec77257249e3cc1e63fb7759202
scalar:0000000000000000000000000000000000000000000000000000000000000000 accept
point:0000000000000000000000000000000000000000000000000000000000000000 accept
scalar:0100000000000000000000000000000000000000000000000000000000000000 accept
point:0100000000000000000000000000000000000000000000000000000000000000 reject
scalar:ecd3f55c1a631258d69cf7a2def9de1400000000000000000000000000000010 accept
point:ecd3f55c1a631258d69cf7a2def9de1400000000000000000000000000000010 reject
scalar:edd3f55c1a631258d69cf7a2def9de1400000000000000000000000000000010 reject
point:edd3f55c1a631258d69cf7a2def9de1400000000000000000000000000000010 reject
scalar:edffffffffffffffffffffffffffffffffffffffffffffffffffffffffffff7f reject
point:edffffffffffffffffffffffffffffffffffffffffffffffffffffffffffff7f reject
scalar:edffffffffffffffffffffffffffffffffffffffffffffffffffffffffffffff reject
point:edffffffffffffffffffffffffffffffffffffffffffffffffffffffffffffff reject
scalar:ffffffffffffffffffffffffffffffffffffffffffffffffffffffffffffffff reject
point:ffffffffffffffffffffffffffffffffffffffffffffffffffffffffffffffff reject
scalar:e2f2ae0a6abc4e71a884a961c500515f58e30b6aa582dd8db6a65945e08d2df6 reject
point:e2f2ae0a6abc4e71a884a961c500515f58e30b6aa582dd8db6a65945e08d2df6 reject
)";

static void hashes() {
    std::cout << "\nhashes and vectors\n";

    const result all = run({ "--vectors" });
    ok("--vectors gives the known answers", all.status == 0 && all.out == VECTORS,
       all.out + all.err);

    const result point = run({ "--hash-to-curve", G });
    ok("--hash-to-curve of G is H",
       point.status == 0 &&
       point.out == "point:c6d77f893b5a01a5e995be5a568e55bb22f3931ee686f24e5d211bee967ec66d\n",
       point.out + point.err);

    const result scalar = run({ "--hash-to-scalar", "6a6c6962" });
    ok("--hash-to-scalar hashes the bytes and not the digits",
       scalar.status == 0 &&
       scalar.out == "scalar:fcbc95342c592e557580dad465da469b88d35452db8824034e9be909c7f84804\n",
       scalar.out + scalar.err);

    for(const char* bad : { "0", "000", "0g", "AB", "0x00", "00 " }) {
        const result r = run({ "--hash-to-curve", bad });
        ok(std::string("not hex: '") + bad + "'",
           r.status == 1 && r.out.empty() &&
           r.err.find("lower case hex") != std::string::npos, r.out + r.err);
    }

    ok("nothing to hash is a usage error", run({ "--hash-to-scalar", "" }).status == 2);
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
    commitments();
    proofs();
    bits();
    one_of();
    arguments();
    hashes();

    std::cout << "\n" << (failures ? "FAILED" : "PASSED") << "\n";

    return failures ? 1 : 0;
}
