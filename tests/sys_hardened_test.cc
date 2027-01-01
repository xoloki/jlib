/* -*- mode: C++ c-basic-offset: 4 -*-
 *
 * Copyright (c) 2027 Joey Yandle <xoloki@gmail.com>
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

// Whether a mistake ends the program, as configure's hardening is to see to: a
// flag that a compiler takes and ignores, or that is lost on its way to the
// linker, looks the same as one that works.

#ifdef HAVE_CONFIG_H
#include <config.h>
#endif

#include <jlib/net/address.hh>
#include <jlib/util/URL.hh>

#include <csignal>
#include <cstddef>
#include <cstring>
#include <functional>
#include <iostream>
#include <string>
#include <string_view>
#include <vector>

#include <sys/wait.h>
#include <unistd.h>

#ifdef __linux__
#include <dlfcn.h>
#include <elf.h>
#include <link.h>
#endif

#ifdef __APPLE__
#include <mach-o/dyld.h>
#include <mach-o/loader.h>
#endif

static int failures = 0;

static void ok(const std::string& what, bool good, const std::string& detail = "") {
    if(!good) ++failures;
    std::cout << (good ? "  ok   " : "  FAIL ") << what << (good || detail.empty() ? "" : ": " + detail) << std::endl;
}

/** That it does not come to its end. In another process, and with no report of it to anybody. */
static bool is_stopped(const std::function<int()>& f) {
    std::cout << std::flush;

    const pid_t pid = ::fork();

    if(pid == 0) {
        for(const int s : { SIGABRT, SIGTRAP, SIGILL, SIGSEGV, SIGBUS }) std::signal(s, [](int) { ::_exit(99); });
        ::close(2);
        ::_exit(f() & 1);
    }

    int status = 0;
    if(pid < 0 || ::waitpid(pid, &status, 0) != pid) return false;

    return WIFEXITED(status) && WEXITSTATUS(status) == 99;
}

/** What the compiler does not know, so that it cannot say beforehand what comes of it. */
static std::size_t unknown(std::size_t n) {
    volatile std::size_t v = n;
    return v;
}

static void what_is_out_of_bounds() {
    std::cout << "what is out of bounds ends the program:\n";

    ok("v[3] of three", is_stopped([] { const std::vector<int> v(unknown(3)); return v[unknown(3)]; }));
    ok("s[9] of a view of three", is_stopped([] { const std::string_view s("abc", unknown(3)); return int(s[unknown(9)]); }));
    ok("front() of nothing", is_stopped([] { const std::vector<int> v(unknown(0)); return v.front(); }));
    ok("but v[2] of three does not", !is_stopped([] { const std::vector<int> v(unknown(3)); return v[unknown(2)]; }));
}

#if defined(__linux__) && defined(__OPTIMIZE__)

/** Written past its end, by a function of the C library that is told how much there is. */
static int too_much() {
    char small[8];
    const std::string much(unknown(64), 'x');
    std::memcpy(small, much.data(), much.size());
    return small[unknown(3)];
}

#endif

#ifdef __linux__

struct object {
    std::string name;
    ElfW(Addr) base = 0;        ///< by which dladdr() knows it
    bool relro = false, now = false, anywhere = false;
};

static int look(dl_phdr_info* i, std::size_t, void* to) {
    object o;
    o.name = i->dlpi_name;
    o.anywhere = i->dlpi_addr != 0;

    for(int n = 0; n < i->dlpi_phnum; n++) {
        const ElfW(Phdr)& p = i->dlpi_phdr[n];

        if(p.p_type == PT_GNU_RELRO) o.relro = true;
        if(p.p_type == PT_LOAD && p.p_offset == 0) o.base = i->dlpi_addr + p.p_vaddr;
        if(p.p_type != PT_DYNAMIC) continue;

        for(const ElfW(Dyn)* d = reinterpret_cast<const ElfW(Dyn)*>(i->dlpi_addr + p.p_vaddr); d->d_tag != DT_NULL; d++) {
            if(d->d_tag == DT_BIND_NOW || (d->d_tag == DT_FLAGS && (d->d_un.d_val & DF_BIND_NOW)) ||
               (d->d_tag == DT_FLAGS_1 && (d->d_un.d_val & DF_1_NOW))) o.now = true;
        }
    }

    static_cast<std::vector<object>*>(to)->push_back(o);
    return 0;
}

static void how_it_is_linked() {
    std::cout << "how it is linked:\n";

    std::vector<object> all;
    ::dl_iterate_phdr(look, &all);

    int ours = 0;

    for(const object& o : all) {
        // The first has no name, and is the program.
        const bool program = &o == &all.front();
        if(!program && o.name.find("/libj") == std::string::npos) continue;
        if(!program && o.name.find("jlib") == std::string::npos && o.name.find(".libs/") == std::string::npos) continue;

        ours++;
        const std::string name = program ? "this program" : o.name.substr(o.name.rfind('/') + 1);
        ok(name + ": its tables are read-only", o.relro && o.now, std::string(o.relro ? "relro" : "no relro") + (o.now ? ", now" : ", not now"));
        ok(name + ": it is anywhere", o.anywhere);
    }

    // Or this has looked at nothing. With --disable-shared they are in the program.
    Dl_info where;
    const bool apart = ::dladdr(reinterpret_cast<void*>(static_cast<bool (*)(std::string_view)>(&jlib::net::address::valid)), &where) != 0 &&
        reinterpret_cast<ElfW(Addr)>(where.dli_fbase) != all.front().base;
    ok(apart ? "and there are three libraries of ours" : "and the libraries are in the program", ours == (apart ? 4 : 1), std::to_string(ours));
}

#endif

#ifdef __APPLE__

static void how_it_is_linked() {
    std::cout << "how it is linked:\n";
    ok("this program can be anywhere", (::_dyld_get_image_header(0)->flags & MH_PIE) != 0);
}

#endif

int main() {
#ifndef JLIB_HARDENED
    std::cout << "built without hardening\n";
    return 77;
#else
    // For the libraries to be there at all.
    ok("there is a library", jlib::util::URL("http://a.b/").get_host() == "a.b" && jlib::net::address::valid("a@b.c"));

    what_is_out_of_bounds();

#if defined(__linux__) && defined(__OPTIMIZE__)
    std::cout << "what is written past the end of an array:\n";
    ok("memcpy() of 64 into 8", is_stopped(too_much));
#endif

#if defined(__linux__) || defined(__APPLE__)
    how_it_is_linked();
#endif

    std::cout << (failures ? "FAILED" : "PASSED") << std::endl;

    return failures ? 1 : 0;
#endif
}
