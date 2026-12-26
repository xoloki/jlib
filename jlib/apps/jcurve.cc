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

#include <cerrno>
#include <cstring>
#include <iostream>
#include <stdexcept>
#include <string>

#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>

#include <jlib/crypt/curve.hh>

using namespace jlib::crypt;

namespace {

/*
 * One object to a line, as type:hex.  The type is there because a scalar and a
 * point are both 32 bytes and are checked against different constants, so the
 * reader has to be told which it has.  docs/crypt.md has the list.
 */

void usage(std::ostream& out) {
    out << "usage: jcurve --gen-key --secret-out FILE\n"
        << "       jcurve --public-key --secret-in FILE\n"
        << "       jcurve --check TYPE:HEX | -\n"
        << "\n"
        << "  --gen-key          make a key: the secret to --secret-out, the\n"
        << "                     public key to stdout\n"
        << "  --public-key       print the public key of the secret in --secret-in\n"
        << "  --check TYPE:HEX   accept or reject an encoding; TYPE is scalar,\n"
        << "                     public, point or commitment.  With -, read it\n"
        << "                     from stdin, which is how to check a secret:\n"
        << "                     anyone on this machine can read a command line\n"
        << "  --secret-out FILE  created mode 0600; must not exist\n"
        << "  --secret-in FILE   - for stdin\n"
        << "  --help\n";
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

/** The one line in the file, or on stdin for "-", without its newline. */
void read_line(const std::string& path, Line& line) {
    const bool in = (path == "-");
    const int fd = in ? STDIN_FILENO : open(path.c_str(), O_RDONLY);

    if(fd < 0)
        throw system_error(path);

    ssize_t n = 0;

    while(line.size < sizeof(line.data) &&
          (n = read(fd, line.data + line.size, sizeof(line.data) - line.size)) > 0)
        line.size += n;

    if(!in)
        close(fd);

    if(n < 0)
        throw system_error(path);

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

curve::Scalar read_secret(const std::string& path) {
    Line line;
    read_line(path, line);

    const Object o(line.data, line.size);

    if(o.type != "scalar")
        throw std::runtime_error(path + ": expected a scalar");

    const curve::Scalar x = curve::Scalar::from_bytes(o.bytes);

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

void print_public(const curve::Scalar& x) {
    const curve::Point Y(x);
    char hex[2 * curve::Point::SIZE + 1];

    sodium_bin2hex(hex, sizeof(hex), Y.data(), curve::Point::SIZE);
    print(std::string("public:") + hex);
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

void run(int argc, char** argv) {
    std::string command, value, secret_in, secret_out;

    const auto once = [](std::string& to, const std::string& from) {
        if(!to.empty())
            throw usage_error("one command, and each flag once");
        if(from.empty())
            throw usage_error("an argument is empty");

        to = from;
    };

    for(int i = 1; i < argc; i++) {
        const std::string a = argv[i];
        const auto next = [&]() -> std::string {
            if(i + 1 >= argc)
                throw usage_error(a + " wants a value");

            return argv[++i];
        };

        if(a == "--help") { usage(std::cout); return; }
        else if(a == "--gen-key" || a == "--public-key") once(command, a);
        else if(a == "--check") { once(command, a); once(value, next()); }
        else if(a == "--secret-in") once(secret_in, next());
        else if(a == "--secret-out") once(secret_out, next());
        // Not echoed: what is out of place here may well be a secret.
        else throw usage_error("unknown argument");
    }

    // Somebody who means stdin or stdout, or who has put the secret itself
    // where its file goes.  Neither is to be echoed or made into a file.
    if(secret_out == "-")
        throw usage_error("--secret-out wants a file: a secret is not written to stdout");
    if(secret_in.rfind("scalar:", 0) == 0 || secret_out.rfind("scalar:", 0) == 0)
        throw usage_error("--secret-in and --secret-out take a file, not a secret");

    // Each command takes its own flags and no others.
    if(command == "--gen-key" && !secret_out.empty() && secret_in.empty()) {
        const curve::Scalar x = curve::Scalar::random();

        write_secret(secret_out, x);

        try {
            print_public(x);
        }
        catch(std::runtime_error& e) {
            throw std::runtime_error(std::string(e.what()) + "; the secret was written, "
                                     "and --public-key will print the public key");
        }
    }
    else if(command == "--public-key" && !secret_in.empty() && secret_out.empty()) {
        print_public(read_secret(secret_in));
    }
    else if(command == "--check" && secret_in.empty() && secret_out.empty()) {
        check(value);
    }
    else {
        throw usage_error(command.empty() ? "no command" : "wrong flags for " + command);
    }
}

}

int main(int argc, char** argv) {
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
