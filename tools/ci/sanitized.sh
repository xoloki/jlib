#!/bin/sh
# The suite with AddressSanitizer and UndefinedBehaviorSanitizer in all of it:
# the libraries, the programs and the tests. fuzz.sh has them for the parsers.
# This is for the rest, the servers, the terminal programs, the threads, and for
# what a test passes over, as a read past the end that did no harm this time.
#
#     docker run --rm --init jlib-ci sh tools/ci/sanitized.sh
#
# Each process writes what it has to say into a file of its own. A test starts
# programs and looks at what they print, if at all, and one that died of this
# would be a test that failed for no reason that anybody can see.
#
# Not for leaks yet: a program that ends with something in its hands has done
# nobody any harm, and that is most of what there would be to read.
set -u

cd "$(dirname "$0")/../.." || exit 1

said=$(mktemp -d)
chmod 1777 "$said"

flags="-g -O1 -fno-omit-frame-pointer -fsanitize=address,undefined -fno-sanitize-recover=undefined"

mkdir -p build-sanitized && cd build-sanitized || exit 1
../configure CXXFLAGS="$flags" LDFLAGS="-fsanitize=address,undefined" > configure.log 2>&1 || { tail -20 configure.log; exit 1; }

grep -q "hardening .* sanitizer: bounds" configure.log || { echo "FAIL configure does not see that this is for a sanitizer"; exit 1; }

# -k, for all that is wrong in one go: each run of this takes an hour.
make -k -j"$(nproc)" > make.log 2>&1 || { grep -nE "error:|undefined (reference|symbol)|\*\*\*" make.log | head -60; exit 1; }

# Whether it is in there at all. Without, all of this would be a slow suite.
nm -D jlib/util/.libs/libjutil.so | grep -q __asan_ || { echo "FAIL libjutil.so is not instrumented"; exit 1; }

export ASAN_OPTIONS="detect_leaks=0:log_path=$said/address"
export UBSAN_OPTIONS="print_stacktrace=1:log_path=$said/undefined"

# Half as many at once as there are processors: it is two or three times as slow
# as the other, and there are tests that go by the clock.
make -k -j"$(( ($(nproc) + 1) / 2 ))" check > check.log 2>&1
status=$?

grep -E "^# (TOTAL|PASS|SKIP|FAIL|ERROR)" check.log
grep -q "^# TOTAL" check.log || { echo "FAIL it did not get as far as the tests"; grep -nE "error:|\*\*\*" check.log | head -20; exit 1; }

for t in $(sed -n 's/^\(FAIL\|ERROR\): //p' check.log | sort -u); do
    echo "::group::FAIL $t"
    grep -E "FAIL|rror" "tests/$t.log" | head -20
    echo "... and the end of it:"
    tail -30 "tests/$t.log"
    echo "::endgroup::"
done

# A warning is no finding: one has no symbolizer, say.
found=$(grep -rlE "ERROR: |runtime error:" "$said" | sort)
n=$(echo "$found" | grep -c .)

if [ "$n" -gt 0 ]; then
    status=1
    echo "$n processes had something to say:"

    # The same one from many is said once.
    for f in $found; do
        grep -hE -m1 "ERROR: AddressSanitizer|runtime error:" "$f" | sed 's/^==[0-9]*==//; s/0x[0-9a-f]*/0x.../g; s/(pid [0-9]*)//'
    done | sort | uniq -c | sort -rn

    for f in $(echo "$found" | head -12); do
        echo "::group::$(basename "$f")"
        head -60 "$f"
        echo "::endgroup::"
    done
fi

[ "$status" = 0 ] && echo "  ok   nobody had anything to say"
exit "$status"
