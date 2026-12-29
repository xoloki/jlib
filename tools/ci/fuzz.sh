#!/bin/sh
# Run every fuzz target for a while, several at once, and say what came of
# each: for one that found something all of what it said, which has the input
# in it, and for the others one line.
#
#     docker build --target fuzz -t jlib-fuzz .
#     docker run --rm --init jlib-fuzz sh tools/ci/fuzz.sh [SECONDS]
#
# A minute is no search. It starts from the seeds each time, and is for what a
# change has just broken. The rest is for nightly.yml, which runs this for longer
# and keeps what it learns, and for `make fuzz`, which does so at home.

set -u

here=$(cd "$(dirname "$0")/../.." && pwd)
seconds=${1:-60}
logs=$(mktemp -d)
status=0
ran=0

cd "$here" || exit 1

for f in tests/fuzz/*.cc; do basename "$f" .cc; done |
    xargs -P "$(nproc)" -I TARGET sh -c "sh tests/fuzz/inner.sh $seconds TARGET > '$logs/TARGET.log' 2>&1; echo \$? > '$logs/TARGET.rc'"

for f in tests/fuzz/*.cc; do
    t=$(basename "$f" .cc)
    rc=$(cat "$logs/$t.rc" 2> /dev/null || echo "none")
    runs=$(sed -n 's/^stat::number_of_executed_units: *//p' "$logs/$t.log")
    ran=$((ran + 1))

    # Clean, and it says how much it tried: one that tried nothing found nothing.
    if [ "$rc" = 0 ] && [ "${runs:-0}" -gt 100 ]; then
        # And how far it got, which is to go up from one night to the next, or stay.
        covered=$(sed -n 's/.* cov: \([0-9]*\) .*/\1/p' "$logs/$t.log" | tail -1)
        echo "  ok   $t, $runs inputs, ${covered:-?} places, $(find "/corpus/$t" -type f | wc -l) worth keeping"
    else
        status=1
        echo "::group::FAIL $t ($rc, ${runs:-no} inputs)"
        tail -200 "$logs/$t.log"
        echo "::endgroup::"
    fi
done

[ "$ran" -gt 10 ] || { echo "FAIL there are only $ran targets"; status=1; }

exit "$status"
