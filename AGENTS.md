# jlib

A C++20 utility library. Everything is in `namespace jlib::<module>`, one directory per module under `jlib/`: `sys`, `util`, `crypt`, `net`, `media`, `math`, `ai`, and the GL ones. Programs are in `jlib/apps/`, tests in `tests/`.

This file is for models with a small context. `CLAUDE.md` is the long version.

## Writing code here

- Headers are `.hh`, sources `.cc`, indented 4 spaces.
- The include guard is `JLIB_<DIR>_<FILE>_HH`, for example `JLIB_SYS_SYNC_HH`.
- Include jlib headers by their full path: `#include <jlib/util/util.hh>`, never `"util.hh"`.
- Do not indent inside a `namespace`.
- In a `.cc` file that is already inside `namespace jlib`, write `sys::read`, not `jlib::sys::read`.
- Members start with `m_`: `m_msg`, `m_count`.
- Errors are thrown, not returned. A class that throws nests its own `class exception : public std::exception`, holding a `std::string m_msg` that starts with the class name.
- Pass a string by `const std::string&`. Take it by value only to `std::move` it into a member.
- Do not write an empty destructor. It silently removes the class's move operations.
- Template definitions go at the bottom of the header, after the class.
- Every file starts with the emacs modeline and the Apache-2.0 header, ending `SPDX-License-Identifier: Apache-2.0`. Copy them from a file beside it.
- A function that returns a value must return on every path: `-Werror=return-type` is on.

## Tests

- A test is a plain `int main()` in `tests/`, with no framework. It prints what failed to `std::cerr` and returns non-zero. Returning 77 means skipped.
- A new test is added to `TESTS` in `tests/Makefile.am`, with `<name>_SOURCES` and `<name>_LDADD`.
- A test that cannot fail is not a test. Break the code it guards and check it fails.

## Building

Out of tree, from `build/`:

    make -j8
    make check

## Before you edit

Edit only what was asked. Keep the comments that are there, and match how much the code around you comments.
