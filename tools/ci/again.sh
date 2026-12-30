#!/bin/sh
# The suite again and again, with more of it at once than there are processors,
# to find the tests that fail now and then. One that does is worth as much
# trouble as one that always does: so far half of them were right, and the
# program was not.
#
#     docker build -t jlib-ci .
#     docker run --rm --init jlib-ci sh tools/ci/again.sh [MINUTES]
#
# It ends with each that failed, how often, and what the first time said.

set -u

here=$(cd "$(dirname "$0")/../.." && pwd)
minutes=${1:-60}
kept=$(mktemp -d)
jobs=$(($(nproc) * 3))
rounds=0

cd "$here/build/tests" || exit 1

# Built before, or the first round would be of nothing but compilers.
make -j"$(nproc)" check TESTS= > "$kept/build.log" 2>&1 || { tail -50 "$kept/build.log"; exit 1; }

end=$(($(date +%s) + minutes * 60))

while [ "$(date +%s)" -lt "$end" ]; do
    rounds=$((rounds + 1))
    rm -f ./*.trs
    make -k -j"$jobs" check > "$kept/round.log" 2>&1

    # One that ended without a word is one that failed as well.
    all=$(find . -maxdepth 1 -name '*.trs' | wc -l)
    [ "$all" -gt 100 ] || { echo "FAIL there are results of only $all tests"; tail -50 "$kept/round.log"; exit 1; }

    for t in $(grep -lE '^:test-result: (FAIL|ERROR)' ./*.trs); do
        t=$(basename "$t" .trs)
        echo "round $rounds: $t"
        echo "$t" >> "$kept/failed"
        [ -f "$kept/$t.log" ] || cp "$t.log" "$kept/$t.log"
    done
done

echo "$rounds rounds, $jobs at once"

[ "$rounds" -gt 0 ] || { echo "FAIL there was no time for one"; exit 1; }
[ -s "$kept/failed" ] || { echo "  ok   none ever failed"; exit 0; }

sort "$kept/failed" | uniq -c | sort -rn | while read -r n t; do
    echo "::group::FAIL $t, $n of $rounds"
    # A screen is 24 rows or more, and all of it is wanted.
    grep -aE -B 3 -A 45 '^ *FAIL' "$kept/$t.log" | head -400
    echo "... and the end of it:"
    tail -15 "$kept/$t.log"
    echo "::endgroup::"
done

exit 1
