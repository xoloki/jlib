/* -*- mode: C++ c-basic-offset: 4 -*-
 *
 * Copyright (c) 2021 Joey Yandle <xoloki@gmail.com>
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

#include <algorithm>
#include <cerrno>
#include <csignal>
#include <cstring>
#include <iostream>
#include <map>
#include <optional>
#include <set>
#include <stdexcept>
#include <string>
#include <vector>

#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>

#include <jlib/apps/version.hh>
#include <jlib/crypt/curve.hh>
#include <jlib/crypt/groth.hh>
#include <jlib/crypt/schnorr.hh>

using namespace jlib::crypt;

namespace {

/*
 * One object to a line, as type:hex.  The type is there because a scalar and a
 * point are both 32 bytes and are checked against different constants, so the
 * reader has to be told which it has.  A proof is several of them: a line
 * naming the kind and its version, then name:type:hex for each field, in a
 * fixed order.  docs/crypt.md has the list.
 */

void usage(std::ostream& out) {
    out << "usage: jcurve --gen-key --secret-out FILE\n"
        << "       jcurve --public-key --secret-in FILE\n"
        << "       jcurve --commit --value-in FILE --blind-out FILE\n"
        << "       jcurve --open --commitment C --value-in FILE --blind-in FILE\n"
        << "       jcurve --prove --secret-in FILE [--message M | --message-in FILE]\n"
        << "       jcurve --verify --public K --proof FILE\n"
        << "                       [--message M | --message-in FILE]\n"
        << "       jcurve --prove-bit --value-in FILE --blind-in FILE\n"
        << "       jcurve --verify-bit --commitment C --proof FILE\n"
        << "       jcurve --prove-one-of --commitments FILE --blind-in FILE\n"
        << "       jcurve --verify-one-of --commitments FILE --proof FILE\n"
        << "       jcurve --check TYPE:HEX | -\n"
        << "       jcurve --hash-to-curve HEX\n"
        << "       jcurve --hash-to-scalar HEX\n"
        << "       jcurve --vectors\n"
        << "\n"
        << "  --gen-key          make a key: the secret to --secret-out, the\n"
        << "                     public key to stdout\n"
        << "  --public-key       print the public key of the secret in --secret-in\n"
        << "  --commit           print a commitment to the value in --value-in;\n"
        << "                     the blinding factor goes to --blind-out\n"
        << "  --open             check that C commits to that value and blind\n"
        << "  --prove            print a Schnorr proof that you know the secret.\n"
        << "                     With a message it is a signature on it.  Without,\n"
        << "                     it is NOT a signature: it shows that somebody\n"
        << "                     knows the secret, agrees to nothing, and can be\n"
        << "                     replayed by anyone who has seen it\n"
        << "  --verify           check such a proof; the message, or its absence,\n"
        << "                     has to be the one it was made with\n"
        << "  --prove-bit        print a proof that the commitment to that value\n"
        << "                     and blind holds 0 or 1, without saying which\n"
        << "  --verify-bit       check that the proof shows it of C\n"
        << "  --prove-one-of     print a proof that one of the commitments holds\n"
        << "                     zero, without saying which; --blind-in is its\n"
        << "                     blinding factor\n"
        << "  --verify-one-of    check such a proof against the list; one with its\n"
        << "                     last commitment repeated can pass too.  Neither\n"
        << "                     of these two proofs takes a message, so neither is\n"
        << "                     a signature, and both can be replayed\n"
        << "  --check TYPE:HEX   accept or reject an encoding; TYPE is scalar,\n"
        << "                     public, point or commitment.  With -, read it\n"
        << "                     from stdin, which is how to check a secret:\n"
        << "                     anyone on this machine can read a command line\n"
        << "  --hash-to-curve HEX, --hash-to-scalar HEX\n"
        << "                     hash those bytes, with BLAKE2b to 64, and print\n"
        << "                     the point or the scalar made of the hash.  Not\n"
        << "                     for secrets\n"
        << "  --vectors          print known answers, to compare two builds\n"
        << "  --secret-in FILE   a secret, as scalar:HEX\n"
        << "  --value-in FILE    a value, as scalar:HEX, least significant byte first\n"
        << "  --blind-in FILE    a blinding factor, as scalar:HEX\n"
        << "  --secret-out FILE, --blind-out FILE\n"
        << "                     created mode 0600; must not exist\n"
        << "  --public K         public:HEX\n"
        << "  --commitment C     commitment:HEX\n"
        << "  --commitments FILE at least two commitment:HEX, one to a line\n"
        << "  --proof FILE       what one of the --prove commands printed\n"
        << "  --message M        M as it stands; - is not stdin, and is refused\n"
        << "  --message-in FILE  the message is every byte of FILE, a last newline\n"
        << "                     too; at most 16 MiB\n"
        << "  --help\n"
        << "  --version\n"
        << "\n"
        << "A FILE that is read may be -, for stdin.  For a secret, a value or a\n"
        << "blind, 64 hex digits are not taken for a file name: say ./NAME.\n";
}

struct usage_error : std::runtime_error {
    using std::runtime_error::runtime_error;
};

std::runtime_error system_error(const std::string& what) {
    return std::runtime_error(what + ": " + std::strerror(errno));
}

/** A buffer that may hold a secret, scrubbed when it goes. */
struct Line {
    // Longer than any line there is, so that filling it means too long.
    char data[128] = {};
    std::size_t size = 0;

    ~Line() { sodium_memzero(data, sizeof(data)); }
};

/** As much of the file, or of stdin for "-", as there is room for. */
std::size_t read_file(const std::string& path, char* data, std::size_t room) {
    const bool in = (path == "-");
    const int fd = in ? STDIN_FILENO : open(path.c_str(), O_RDONLY);

    if(fd < 0)
        throw system_error(path);

    std::size_t size = 0;
    ssize_t n = 0;

    while(size < room && (n = read(fd, data + size, room - size)) > 0)
        size += n;

    if(!in)
        close(fd);

    if(n < 0)
        throw system_error(path);

    return size;
}

/** The one line in the file, without its newline. */
void read_line(const std::string& path, Line& line) {
    line.size = read_file(path, line.data, sizeof(line.data));

    if(line.size && line.data[line.size-1] == '\n')
        line.size--;
}

/** The 32 bytes of "type:hex", and its type. */
struct Object {
    std::string type;
    unsigned char bytes[32] = {};

    Object(const char* text, std::size_t size) {
        const char* colon = static_cast<const char*>(std::memchr(text, ':', size));

        if(!colon)
            throw std::runtime_error("not of the form type:hex");

        type.assign(text, colon);

        if(size && text[size-1] == '\r')
            throw std::runtime_error("the line ends in CR LF, not LF");

        const char* hex = colon + 1;
        const std::size_t length = size - (hex - text);
        std::size_t n = 0;

        // Lower case only, so that there is one spelling of each value and two
        // programs may compare lines.
        for(std::size_t i = 0; i < length; i++) {
            if(hex[i] >= 'A' && hex[i] <= 'F')
                throw std::runtime_error("hex digits have to be lower case");
        }

        if(length != 2 * sizeof(bytes) ||
           sodium_hex2bin(bytes, sizeof(bytes), hex, length, nullptr, &n, nullptr) != 0 ||
           n != sizeof(bytes)) {
            // The destructor does not run, and part of a secret may be here.
            sodium_memzero(bytes, sizeof(bytes));
            throw std::runtime_error("expected 64 hex digits after the type");
        }
    }

    ~Object() { sodium_memzero(bytes, sizeof(bytes)); }
};

curve::Scalar read_scalar(const std::string& path) {
    Line line;
    read_line(path, line);

    const Object o(line.data, line.size);

    if(o.type != "scalar")
        throw std::runtime_error(path + ": expected a scalar");

    return curve::Scalar::from_bytes(o.bytes);
}

/** A scalar that is a secret key, which zero is not. */
curve::Scalar read_secret(const std::string& path) {
    const curve::Scalar x = read_scalar(path);

    if(x == curve::Scalar::zero())
        throw std::runtime_error(path + ": the secret is zero");

    return x;
}

/**
 * The file has to be new.  That is what makes the mode certain, and it is
 * also what refuses a terminal: /dev/tty and /dev/stdout already exist.
 */
void write_secret(const std::string& path, const curve::Scalar& x) {
    Line line;
    std::memcpy(line.data, "scalar:", 7);
    sodium_bin2hex(line.data + 7, sizeof(line.data) - 7, x.data(), curve::Scalar::SIZE);
    line.size = std::strlen(line.data);
    line.data[line.size++] = '\n';

    const int fd = open(path.c_str(), O_WRONLY | O_CREAT | O_EXCL, 0600);

    if(fd < 0)
        throw system_error(path);

    // fchmod, as the umask may have taken the owner's bits too.
    const bool written = fchmod(fd, 0600) == 0 &&
        write(fd, line.data, line.size) == static_cast<ssize_t>(line.size);

    if(close(fd) != 0 || !written) {
        const std::runtime_error e = system_error(path);
        unlink(path.c_str());
        throw e;
    }
}

/** A line to stdout, which has to get there for the command to have worked. */
void print(const std::string& line) {
    if(!(std::cout << line << std::endl))
        throw std::runtime_error("could not write to stdout");
}

std::string encode(const char* type, const unsigned char* bytes) {
    char hex[65];

    sodium_bin2hex(hex, sizeof(hex), bytes, 32);

    return std::string(type) + ":" + hex;
}

void print_public(const curve::Scalar& x) {
    print(encode("public", curve::Point(x).data()));
}

/** A point given as type:hex, of that type and no other. */
curve::Point parse_point(const std::string& text, const std::string& type) {
    const Object o(text.data(), text.size());

    if(o.type != type)
        throw std::runtime_error("expected " + type + ":HEX");

    const curve::Point P = curve::Point::from_bytes(o.bytes);

    if(type == "public" && P == curve::Point())
        throw std::runtime_error("the identity is not a public key");

    return P;
}

const std::string SCHNORR = "schnorr:1";

/** The next line of text, which has to be name:type:hex. */
Object field(const std::string& text, std::size_t& at, const std::string& name,
             const std::string& type) {
    const std::size_t end = std::min(text.find('\n', at), text.size());
    const std::string prefix = name + ":";

    // at is past the end if the line before was the last and had no newline.
    if(at > text.size() || text.compare(at, prefix.size(), prefix) != 0)
        throw std::runtime_error("the proof has no " + name + " where one belongs");

    const std::size_t from = at + prefix.size();
    const Object o(text.data() + from, end - from);

    if(o.type != type)
        throw std::runtime_error(name + " in the proof is not a " + type);

    at = end + 1;

    return o;
}

/**
 * A file that is public, so it needs none of the care a secret does.  room is
 * more than there may be, so that filling it means too long.
 */
std::string read_public(const std::string& path, std::size_t room, const char* what) {
    std::string text(room, '\0');

    text.resize(read_file(path, text.data(), room));

    if(text.size() == room)
        throw std::runtime_error(path + ": too long to be " + what);

    return text;
}

/** The text of a proof of this kind, with at set to its first field. */
std::string read_kind(const std::string& path, std::size_t room, const std::string& kind,
                      std::size_t& at) {
    const std::string text = read_public(path, room, "a proof");

    if(text.compare(0, kind.size() + 1, kind + "\n") != 0)
        throw std::runtime_error(path + ": not a " + kind + " proof");

    at = kind.size() + 1;

    return text;
}

curve::Point point_field(const std::string& text, std::size_t& at, const std::string& name) {
    return curve::Point::from_bytes(field(text, at, name, "point").bytes);
}

curve::Scalar scalar_field(const std::string& text, std::size_t& at, const std::string& name) {
    return curve::Scalar::from_bytes(field(text, at, name, "scalar").bytes);
}

void end_of_proof(const std::string& path, const std::string& text, std::size_t at) {
    if(at < text.size())
        throw std::runtime_error(path + ": more after the proof");
}

schnorr::Proof read_proof(const std::string& path) {
    std::size_t at = 0;
    const std::string text = read_kind(path, 512, SCHNORR, at);
    schnorr::Proof proof;

    proof.R = point_field(text, at, "R");
    proof.s = scalar_field(text, at, "s");
    end_of_proof(path, text, at);

    return proof;
}

const std::string BIT = "groth-bit:1";
const std::string ONE_OF = "groth-one-of:1";

groth::BinaryProof read_bit_proof(const std::string& path) {
    std::size_t at = 0;
    const std::string text = read_kind(path, 1024, BIT, at);
    groth::BinaryProof proof;

    proof.C_a = curve::Commitment(point_field(text, at, "C_a"));
    proof.C_b = curve::Commitment(point_field(text, at, "C_b"));
    proof.f = scalar_field(text, at, "f");
    proof.z_a = scalar_field(text, at, "z_a");
    proof.z_b = scalar_field(text, at, "z_b");
    end_of_proof(path, text, at);

    return proof;
}

/**
 * Seven fields have one line for each bit of the index, all of one name
 * together.  How many C_l there are says how many of each of the others.
 */
groth::ZeroProof read_one_of_proof(const std::string& path) {
    std::size_t at = 0;
    const std::string text = read_kind(path, 16384, ONE_OF, at);
    groth::ZeroProof proof;

    while(at < text.size() && text.compare(at, 4, "C_l:") == 0)
        proof.C_l.emplace_back(point_field(text, at, "C_l"));

    const std::size_t n = proof.C_l.size();

    for(std::size_t j = 0; j < n; j++)
        proof.C_a.emplace_back(point_field(text, at, "C_a"));
    for(std::size_t j = 0; j < n; j++)
        proof.C_b.emplace_back(point_field(text, at, "C_b"));
    for(std::size_t j = 0; j < n; j++)
        proof.C_d.push_back(point_field(text, at, "C_d"));
    for(std::size_t j = 0; j < n; j++)
        proof.f.push_back(scalar_field(text, at, "f"));
    for(std::size_t j = 0; j < n; j++)
        proof.z_a.push_back(scalar_field(text, at, "z_a"));
    for(std::size_t j = 0; j < n; j++)
        proof.z_b.push_back(scalar_field(text, at, "z_b"));

    proof.z_d = scalar_field(text, at, "z_d");
    end_of_proof(path, text, at);

    return proof;
}

/** A commitment:HEX to a line. */
std::vector<curve::Commitment> read_commitments(const std::string& path) {
    const std::size_t MOST = 65536;
    // "commitment:", 64 digits and the newline: no longer list fits in this.
    const std::string text = read_public(path, MOST * 76 + 1, "a list of commitments");
    std::vector<curve::Commitment> list;

    for(std::size_t at = 0; at < text.size(); ) {
        const std::size_t end = std::min(text.find('\n', at), text.size());

        const curve::Point C = parse_point(text.substr(at, end - at), "commitment");

        // It commits to zero with a blind of zero, so anybody could prove a
        // list that has it.
        if(C == curve::Point())
            throw std::runtime_error(path + ": the identity is in the list");

        list.emplace_back(C);
        at = end + 1;
    }

    if(list.size() < 2)
        throw std::runtime_error(path + ": fewer than two commitments");

    return list;
}

std::string point_line(const char* name, const curve::Point& P) {
    return std::string("\n") + name + ":" + encode("point", P.data());
}

std::string scalar_line(const char* name, const curve::Scalar& x) {
    return std::string("\n") + name + ":" + encode("scalar", x.data());
}

void prove_bit(const curve::Scalar& value, const curve::Scalar& blind) {
    const groth::BinaryProof proof = groth::prove(value, blind);

    print(BIT + point_line("C_a", proof.C_a) + point_line("C_b", proof.C_b) +
          scalar_line("f", proof.f) + scalar_line("z_a", proof.z_a) +
          scalar_line("z_b", proof.z_b));
}

void prove_one_of(const std::vector<curve::Commitment>& list, const curve::Scalar& blind) {
    // Which one is found here, not asked for: it is the secret the proof
    // keeps, and a command line is anyone's to read.
    const curve::Commitment zero(curve::Scalar::zero(), blind);
    std::size_t l = list.size();

    for(std::size_t i = 0; i < list.size(); i++) {
        if(list[i] == zero)
            l = i;
    }

    if(l == list.size())
        throw std::runtime_error("none of the commitments holds zero with that blind");

    const groth::ZeroProof proof = groth::prove(list, l, blind);
    std::string out = ONE_OF;

    for(const curve::Commitment& C : proof.C_l)
        out += point_line("C_l", C);
    for(const curve::Commitment& C : proof.C_a)
        out += point_line("C_a", C);
    for(const curve::Commitment& C : proof.C_b)
        out += point_line("C_b", C);
    for(const curve::Point& D : proof.C_d)
        out += point_line("C_d", D);
    for(const curve::Scalar& f : proof.f)
        out += scalar_line("f", f);
    for(const curve::Scalar& z : proof.z_a)
        out += scalar_line("z_a", z);
    for(const curve::Scalar& z : proof.z_b)
        out += scalar_line("z_b", z);

    print(out + scalar_line("z_d", proof.z_d));
}

void prove(const curve::Scalar& x, const std::optional<std::string>& message) {
    const curve::Point G = curve::BasePoint();
    const schnorr::Proof proof = schnorr::prove(G, curve::Point(x), x, message);

    print(SCHNORR + "\nR:" + encode("point", proof.R.data()) +
          "\ns:" + encode("scalar", proof.s.data()));
}

void commit(const curve::Scalar& value, const std::string& blind_out) {
    const curve::Scalar blind = curve::Scalar::random();
    const curve::Commitment C(value, blind);

    write_secret(blind_out, blind);

    try {
        print(encode("commitment", C.data()));
    }
    catch(std::runtime_error&) {
        // Without the commitment the blinding factor opens nothing.
        unlink(blind_out.c_str());
        throw;
    }
}

void check(const std::string& value) {
    Line line;

    if(value == "-") {
        read_line(value, line);
    }
    else if(value.size() < sizeof(line.data)) {
        std::memcpy(line.data, value.data(), value.size());
        line.size = value.size();
    }
    else {
        throw std::runtime_error("too long");
    }

    const Object o(line.data, line.size);

    if(o.type == "scalar")
        curve::Scalar::from_bytes(o.bytes);
    else if(o.type == "public" || o.type == "point" || o.type == "commitment") {
        // The identity is a point like any other, but everybody knows its
        // secret, so it is nobody's public key.
        if(curve::Point::from_bytes(o.bytes) == curve::Point() && o.type == "public")
            throw std::runtime_error("the identity is not a public key");
    }
    else
        throw std::runtime_error("unknown type");

    print("ok");
}

/** The hash of the bytes that hex spells, which both maps start from. */
curve::Hash<curve::Point::HASHSIZE> digest(const std::string& hex) {
    if(hex.size() % 2 || hex.find_first_not_of("0123456789abcdef") != std::string::npos)
        throw std::runtime_error("expected lower case hex, two digits to a byte");

    std::vector<unsigned char> bytes(hex.size() / 2);

    // An empty vector's data() may be null, which sodium_hex2bin does not allow.
    if(!hex.empty())
        sodium_hex2bin(bytes.data(), bytes.size(), hex.data(), hex.size(), nullptr, nullptr,
                       nullptr);

    curve::Hash<curve::Point::HASHSIZE> hash;

    hash.update(bytes.data(), bytes.size());
    hash.finalize();

    return hash;
}

std::string hash_to_curve(const std::string& hex) {
    return encode("point", curve::Point(digest(hex)).data());
}

std::string hash_to_scalar(const std::string& hex) {
    return encode("scalar", curve::Scalar(digest(hex)).data());
}

/** Whether from_bytes takes it. */
bool accepted(const std::string& value) {
    const Object o(value.data(), value.size());

    try {
        if(o.type == "scalar")
            curve::Scalar::from_bytes(o.bytes);
        else
            curve::Point::from_bytes(o.bytes);
    }
    catch(std::exception&) {
        return false;
    }

    return true;
}

/**
 * Nothing here is random or says which build this is, so two builds that agree
 * print the same.
 */
void vectors() {
    const std::string G = encode("point", curve::Point(curve::Scalar::one()).data());

    print("one-times-G " + G);
    print("H " + encode("point", curve::Commitment::H().data()));
    print("commitment-of-1-blind-1 " +
          encode("commitment",
                 curve::Commitment(curve::Scalar::one(), curve::Scalar::one()).data()));

    // The last is the encoding of G, which is what H is the hash of.
    for(const std::string& input : { std::string(), std::string("00"),
                                     std::string("6a6c6962"), G.substr(G.find(':') + 1) }) {
        print("hash-to-curve:" + input + " " + hash_to_curve(input));
        print("hash-to-scalar:" + input + " " + hash_to_scalar(input));
    }

    const std::string zeros(62, '0'), ones(62, 'f');
    const std::string order = "d3f55c1a631258d69cf7a2def9de1400000000000000000000000000000010";

    const std::string boundaries[] = {
        "00" + zeros,                               // zero, the identity
        "01" + zeros,
        "ec" + order,                               // L - 1
        "ed" + order,                               // L
        "ed" + ones.substr(2) + "7f",               // p
        "ed" + ones,                                // p with bit 255
        "ff" + ones,
        G.substr(G.find(':') + 1, 62) + "f6"        // G with bit 255
    };

    for(const std::string& bytes : boundaries) {
        for(const char* type : { "scalar:", "point:" }) {
            const std::string value = type + bytes;

            print(value + (accepted(value) ? " accept" : " reject"));
        }
    }
}

/** What a command takes: every one of needs, and any of may. */
struct Command {
    std::set<std::string> needs, may;
};

const std::map<std::string, Command> COMMANDS = {
    { "--gen-key",    { { "--secret-out" }, {} } },
    { "--public-key", { { "--secret-in" }, {} } },
    { "--commit",     { { "--value-in", "--blind-out" }, {} } },
    { "--open",       { { "--commitment", "--value-in", "--blind-in" }, {} } },
    { "--prove",      { { "--secret-in" }, { "--message", "--message-in" } } },
    { "--verify",     { { "--public", "--proof" }, { "--message", "--message-in" } } },
    { "--prove-bit",     { { "--value-in", "--blind-in" }, {} } },
    { "--verify-bit",    { { "--commitment", "--proof" }, {} } },
    { "--prove-one-of",  { { "--commitments", "--blind-in" }, {} } },
    { "--verify-one-of", { { "--commitments", "--proof" }, {} } },
    { "--check",      { {}, {} } },
    { "--hash-to-curve",  { {}, {} } },
    { "--hash-to-scalar", { {}, {} } },
    { "--vectors",        { {}, {} } }
};

void run(int argc, char** argv) {
    std::string command, value;
    std::map<std::string, std::string> flags;

    for(int i = 1; i < argc; i++) {
        const std::string a = argv[i];
        const auto next = [&]() -> std::string {
            if(i + 1 >= argc)
                throw usage_error(a + " wants a value");

            return argv[++i];
        };

        if(a == "--help") { usage(std::cout); return; }
        else if(a == "--version") { jlib::apps::print_version(std::cout, "jcurve"); return; }
        else if(COMMANDS.count(a)) {
            if(!command.empty())
                throw usage_error("one command, and each flag once");

            command = a;

            if(a == "--check" || a == "--hash-to-curve" || a == "--hash-to-scalar") {
                value = next();

                if(value.empty())
                    throw usage_error("an argument is empty");
            }
        }
        else if(a == "--secret-in" || a == "--secret-out" || a == "--value-in" ||
                a == "--blind-in" || a == "--blind-out" || a == "--commitment" ||
                a == "--public" || a == "--proof" || a == "--message" ||
                a == "--commitments" || a == "--message-in") {
            const std::string v = next();

            // An empty message is a message; an empty anything else is a slip.
            if(v.empty() && a != "--message")
                throw usage_error("an argument is empty");
            if(!flags.emplace(a, v).second)
                throw usage_error("one command, and each flag once");
        }
        // Not echoed: what is out of place here may well be a secret.
        else throw usage_error("unknown argument");
    }

    if(command.empty())
        throw usage_error("no command");

    // Somebody who means stdin or stdout, or who has put the secret itself
    // where its file goes.  Neither is to be echoed or made into a file.
    for(const char* out : { "--secret-out", "--blind-out" }) {
        if(flags.count(out) && flags[out] == "-")
            throw usage_error(std::string(out) + " wants a file: a secret is not written to stdout");
    }

    int from_stdin = 0;

    for(const auto& [flag, given] : flags) {
        const bool secret = flag == "--secret-in" || flag == "--secret-out" ||
            flag == "--value-in" || flag == "--blind-in" || flag == "--blind-out";

        // With its type or without: 64 hex digits are a secret far more often
        // than a file's name.
        const bool hex = given.size() == 64 &&
            given.find_first_not_of("0123456789abcdefABCDEF") == std::string::npos;

        if(secret && (hex || given.rfind("scalar:", 0) == 0))
            throw usage_error(flag + " takes a file, not a secret");

        if(given == "-" && (flag == "--secret-in" || flag == "--value-in" ||
                            flag == "--blind-in" || flag == "--proof" ||
                            flag == "--commitments" || flag == "--message-in"))
            from_stdin++;
    }

    if(from_stdin > 1)
        throw usage_error("only one file can be read from stdin");

    // Each command takes its own flags and no others.
    const Command& takes = COMMANDS.at(command);

    for(const std::string& flag : takes.needs) {
        if(!flags.count(flag))
            throw usage_error(command + " wants " + flag);
    }

    for(const auto& [flag, given] : flags) {
        if(!takes.needs.count(flag) && !takes.may.count(flag))
            throw usage_error(command + " does not take " + flag);
    }

    std::optional<std::string> message;

    if(flags.count("--message")) {
        if(flags.count("--message-in"))
            throw usage_error("--message or --message-in, not both");
        if(flags["--message"] == "-")
            throw usage_error("for a message from stdin, --message-in -");

        message = flags["--message"];
    }
    else if(flags.count("--message-in")) {
        const std::size_t MOST = 16 * 1024 * 1024;

        message = read_public(flags["--message-in"], MOST + 1, "a message");
    }

    if(command == "--gen-key") {
        const curve::Scalar x = curve::Scalar::random();

        write_secret(flags["--secret-out"], x);

        try {
            print_public(x);
        }
        catch(std::runtime_error& e) {
            throw std::runtime_error(std::string(e.what()) + "; the secret was written, "
                                     "and --public-key will print the public key");
        }
    }
    else if(command == "--public-key") {
        print_public(read_secret(flags["--secret-in"]));
    }
    else if(command == "--commit") {
        commit(read_scalar(flags["--value-in"]), flags["--blind-out"]);
    }
    else if(command == "--open") {
        const curve::Point C = parse_point(flags["--commitment"], "commitment");
        const curve::Scalar v = read_scalar(flags["--value-in"]);
        const curve::Scalar blind = read_scalar(flags["--blind-in"]);

        if(!(curve::Commitment(v, blind) == C))
            throw std::runtime_error("the commitment does not open to that value and blind");

        print("ok");
    }
    else if(command == "--prove") {
        prove(read_secret(flags["--secret-in"]), message);
    }
    else if(command == "--verify") {
        const curve::Point Y = parse_point(flags["--public"], "public");
        const curve::Point G = curve::BasePoint();

        if(!schnorr::verify(read_proof(flags["--proof"]), G, Y, message))
            throw std::runtime_error("the proof does not verify");

        print("ok");
    }
    else if(command == "--prove-bit") {
        prove_bit(read_scalar(flags["--value-in"]), read_scalar(flags["--blind-in"]));
    }
    else if(command == "--verify-bit") {
        const curve::Commitment C(parse_point(flags["--commitment"], "commitment"));

        if(!groth::verify(read_bit_proof(flags["--proof"]), C))
            throw std::runtime_error("the proof does not verify");

        print("ok");
    }
    else if(command == "--prove-one-of") {
        prove_one_of(read_commitments(flags["--commitments"]), read_scalar(flags["--blind-in"]));
    }
    else if(command == "--verify-one-of") {
        const std::vector<curve::Commitment> list = read_commitments(flags["--commitments"]);

        if(!groth::verify(read_one_of_proof(flags["--proof"]), list))
            throw std::runtime_error("the proof does not verify");

        print("ok");
    }
    else if(command == "--hash-to-curve") {
        print(hash_to_curve(value));
    }
    else if(command == "--hash-to-scalar") {
        print(hash_to_scalar(value));
    }
    else if(command == "--vectors") {
        vectors();
    }
    else {
        check(value);
    }
}

}

int main(int argc, char** argv) {
    // So that a reader who has gone is a failed write, and commit() tidies up.
    std::signal(SIGPIPE, SIG_IGN);

    // libsodium requires this before any other call into it.
    if(sodium_init() < 0) {
        std::cerr << "sodium_init() failed" << std::endl;
        return 1;
    }

    try {
        run(argc, argv);
    }
    catch(usage_error& e) {
        std::cerr << "jcurve: " << e.what() << "\n";
        usage(std::cerr);
        return 2;
    }
    catch(std::exception& e) {
        std::cerr << "jcurve: " << e.what() << std::endl;
        return 1;
    } catch(...) {
        std::cerr << "jcurve: unknown exception" << std::endl;
        return 1;
    }

    return 0;
}
