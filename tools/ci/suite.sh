#!/bin/sh
# Run the suite in a tree that has been built, and say what came of it: the log
# of each test that failed, and whether those that were skipped are the ones
# that are known to be.
#
#     sh tools/ci/suite.sh [JOBS]
#
# A test that skips looks like one that passed. So one that begins to, because
# something it needs is no longer there, is a failure here, and so is one that
# no longer does and is still listed in tools/ci/skips.txt.

set -u

here=$(cd "$(dirname "$0")/../.." && pwd)
jobs=${1:-$(nproc)}
out=$(mktemp)
status=0

trap 'rm -f "$out"' EXIT

cd "$here/build" || exit 1

rm -f tests/*.trs
make -j"$jobs" check > "$out" 2>&1 || status=1

grep -E '^# (TOTAL|PASS|SKIP|XFAIL|FAIL|XPASS|ERROR):' "$out"

if ! ls tests/*.trs > /dev/null 2>&1; then
    echo "No test was run. The end of what make said:"
    tail -100 "$out"
    exit 1
fi

# With what a test came to first: PASS, SKIP, FAIL and so on.
came_to() { grep -lE "^:global-test-result: ($1)" tests/*.trs | sed 's|^tests/||; s|\.trs$||' | sort; }

for t in $(came_to 'FAIL|ERROR|XPASS'); do
    status=1
    echo "::group::FAIL $t"
    tail -300 "tests/$t.log"
    echo "::endgroup::"
done

# One that did not build has no .trs, and make has said why.
if [ "$status" != 0 ] && [ -z "$(came_to 'FAIL|ERROR|XPASS')" ]; then
    echo "No test failed, but make did:"
    grep -nE 'error:|Error [0-9]+|No rule' "$out" | head -40
fi

known=$(grep -vE '^(#|$)' "$here/tools/ci/skips.txt" | cut -d' ' -f1 | sort)
skipped=$(came_to SKIP)

if [ "$known" != "$skipped" ]; then
    status=1
    echo "Other tests were skipped than those in tools/ci/skips.txt."
    for t in $skipped; do echo "$known" | grep -qx "$t" || { echo "  now skipped: $t"; tail -5 "tests/$t.log" | sed 's/^/      /'; }; done
    for t in $known; do echo "$skipped" | grep -qx "$t" || echo "  no longer skipped: $t"; done
fi

[ "$status" = 0 ] && echo "All as it should be."

exit "$status"
