#!/bin/sh
# make check in a tree that has been built, and then whether the tests that
# were skipped are the ones in skips.txt: to make, one that skips has passed.
#
#     sh tools/ci/suite.sh [JOBS]

set -eu

cd "$(dirname "$0")/../../build"

make -j"${1:-$(nproc)}" check VERBOSE=1

known=$(sed 's/ .*//; /^#/d; /^$/d' ../tools/ci/skips.txt | sort)
skipped=$(grep -l '^:global-test-result: SKIP' tests/*.trs | sed 's|^tests/||; s|\.trs$||' | sort)

[ "$known" = "$skipped" ] || {
    printf 'Skipped were:\n%s\n\nand not, as in tools/ci/skips.txt:\n%s\n' "$skipped" "$known"
    exit 1
}
