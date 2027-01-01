# Build jlib on a current Linux toolchain.
#
# This replaces the old per-compiler Dockerfiles (gcc 4.9 through 10), which
# pinned toolchains too old for C++20 and installed dependencies jlib no
# longer uses (libsigc++, glibmm).
#
#   docker build -t jlib-build .
#   docker run --rm -ti jlib-build
#
# The source is copied into the image and built during "docker build" rather
# than bind-mounted: on macOS a bind mount crosses the VM's filesystem
# virtualization layer, which makes C++ compilation dramatically slower.
# Dependencies are installed in their own layer so edits to the source do not
# re-run apt.
#
# dovecot is here for tests/net_imap_live_test, which starts a real server on
# high ports with a seeded Maildir and drives jlib::net::Imap4 against it.  tinyproxy is for the same reason one layer out:
# jlib can reach a server through an HTTP CONNECT proxy, and until there was a
# proxy to test against, that path had never run.  It is the only way to
# exercise the literal handling end to end: a std::istringstream can be made to
# produce any response, but only a server decides when to send a literal.
#
# nginx is here for tests/net_http_live_test, and for the same reason.  The
# HTTP client is tested against a server written in the test as well, because
# that is the only way to get a chunked body whose data looks like its own
# framing -- but a server somebody else wrote sends a Date and a Server and an
# ETag and a 404 body nobody here thought of, and those are what an in-process
# server can never provide.

FROM ubuntu:24.04 AS toolchain

ENV DEBIAN_FRONTEND=noninteractive

RUN apt-get update && apt-get install -y --no-install-recommends \
        build-essential \
        debhelper \
        dh-apparmor \
        dh-autoreconf \
        fakeroot \
        g++ \
        gdb \
        git \
        make \
        autoconf \
        automake \
        libtool \
        pkg-config \
        autoconf-archive \
        ca-certificates \
        libncurses-dev \
        bubblewrap \
        netcat-openbsd \
        libjson-c-dev \
        libgpgme-dev \
        libssl-dev \
        libsodium-dev \
        portaudio19-dev \
        libglfw3-dev \
        libx11-dev \
        libxext-dev \
        libgl-dev \
        libglu1-mesa-dev \
        freeglut3-dev \
        dovecot-imapd \
        tinyproxy \
        nginx-light \
    && rm -rf /var/lib/apt/lists/*

# The tree, bootstrapped and not yet built.  Two builds start from here: the
# fuzzers' and everybody else's.
FROM toolchain AS source

WORKDIR /src/jlib

# NOTICE is installed with the documentation, and so `make` wants it; see docs/.
COPY autogen.sh configure.ac Makefile.am AUTHORS ChangeLog NEWS NOTICE README.md ./
COPY m4/ ./m4/
COPY jlib/ ./jlib/
COPY tests/ ./tests/
COPY tools/ ./tools/

# The architecture documents. Not optional: Makefile.am installs them as
# doc_DATA, and automake makes $(DATA) a dependency of all-am -- so a tree
# without docs/ does not fail at install time with something about
# documentation, it fails at `make` with a missing target.
COPY docs/ ./docs/

# The packaging, so the image can build a .deb as well as run the suite. Small,
# and it means `debian/` is tested by the same container that tests the code --
# a rules file that only works on the maintainer's machine is the sort of thing
# that is discovered at release time.
COPY debian/ ./debian/

RUN ./autogen.sh

# The coverage-guided fuzzers in tests/fuzz (#268), which `make fuzz` asks for
# with --target fuzz.  They run here because Apple's clang does not ship
# libFuzzer -- there is no libclang_rt.fuzzer_osx.a in the Xcode toolchain --
# and Ubuntu's does.
#
# **A stage of its own, and not the last one**, so a plain `docker build` skips
# it: whoever only runs the suite or packages a .deb installs no clang, and
# whoever only fuzzes does not wait for the build below.
#
# **The library is built again in it, and that is the point.**  libFuzzer steers
# by the branches it can see and AddressSanitizer checks the accesses it was
# compiled around, and both see only what clang compiled with those flags.  For
# as long as the targets were linked with the ordinary build, that was the
# target's own thirty lines: the request parser's fuzzer could see 77 branches
# where there are ten thousand.  Configured by the ordinary configure and built
# by the ordinary makefiles, so there is no second list of files or of flags to
# fall behind; tests/fuzz/inner.sh refuses to run if any object lacks them.
#
# clang goes in before the source, so editing the source does not install it
# again.  **Without --no-install-recommends, unlike the apt line above.** The
# sanitizer runtimes -- libclang_rt.fuzzer, libclang_rt.asan -- are recommended
# by clang rather than depended on, so the lean install yields a compiler that
# accepts -fsanitize=fuzzer,address and then fails at link with four missing
# archives. libclang-rt-18-dev is the package, named for a version that will
# move; letting apt follow the recommendation survives the next toolchain.
FROM toolchain AS fuzz

RUN apt-get update && apt-get install -y clang \
    && rm -rf /var/lib/apt/lists/*

COPY --from=source /src/jlib /src/jlib

WORKDIR /src/jlib

RUN mkdir -p build-fuzz && cd build-fuzz && \
    flags="-g -O1 -fno-omit-frame-pointer -fsanitize=fuzzer-no-link,address,undefined -fno-sanitize-recover=undefined" && \
    ../configure --disable-shared CC=clang CXX=clang++ CFLAGS="$flags" CXXFLAGS="$flags"

RUN cd build-fuzz && for part in sys util net; do \
        make -j"$(nproc)" -C "jlib/$part" || exit 1; \
    done

# Where the fuzz corpus and any crashing inputs live inside the container.
# They are copied in and out with `docker cp` rather than bind-mounted: a
# corpus is thousands of small files that libFuzzer opens one at a time at
# startup and appends to throughout a run, which is precisely the access
# pattern a macOS bind mount punishes hardest. Two bulk transfers at the
# boundary cost nothing; tens of thousands of small ones over FUSE would
# dominate a run whose entire purpose is executions per second.
RUN mkdir -p /corpus /artifacts

# The ordinary build, and the image that a plain `docker build` makes.
FROM source

RUN mkdir -p build && cd build && ../configure

RUN cd build && make -j"$(nproc)"

CMD ["/bin/bash"]
