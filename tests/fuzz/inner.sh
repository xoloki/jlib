#!/bin/sh
#
# The container half of tests/fuzz/run.sh. **A file in the tree rather than a
# heredoc mounted at run time**: the Dockerfile copies tests/, so this arrives
# in the image with everything else and nothing whatever is mounted.
#
# Bind mounts on Docker Desktop are slow, and code that crosses one is code
# the image does not describe -- an image that builds today and behaves
# differently tomorrow because a file outside it changed.
set -eu
seconds=$1
only=$2
unit=${3:-}   # set: replay this one input instead of fuzzing (see repro.sh)

cd /src/jlib

lib=build-fuzz/jlib
archives="$lib/net/.libs/libjnet.a $lib/util/.libs/libjutil.a $lib/sys/.libs/libjsys.a"

# **Can the fuzzer see what it is fuzzing?** Every object has to call both the
# coverage runtime and AddressSanitizer's. One that does not still links, still
# runs, and still comes back clean: a target that sees only itself looks exactly
# like a parser with nothing wrong with it, and for three months that is what
# these were. So it is asked of every object, every time, before anything runs.
for archive in $archives; do
    [ -s "$archive" ] || { echo "no $archive: is this the image's fuzz stage?" >&2; exit 2; }

    nm -A "$archive" | awk -F: -v archive="$archive" '
        { seen[$2] = 1 }
        /__sanitizer_cov_/ { covered[$2] = 1 }
        /__asan_/ { checked[$2] = 1 }
        END {
            for(o in seen) {
                n++
                if(!(o in covered) || !(o in checked)) { print archive ": " o " is not instrumented"; bad = 1 }
            }
            if(!n) { print archive ": nothing in it"; bad = 1 }
            exit bad
        }' >&2 || exit 2
done

# And would it know that something was read past the end of a view, or the front
# of nothing? AddressSanitizer does not. configure gives the library's own checks
# to this build as well, and what they end is what a stranger could end a server
# with. Asked of the archive, since a flag that got lost looks like a clean run.
nm "$lib/util/.libs/libjutil.a" | grep -q -E "glibcxx_assert_fail|libcpp_verbose_abort" ||
    { echo "libjutil.a is without the bounds checks of the C++ library" >&2; exit 2; }

status=0
ran=0

# Every .cc here is a target, so one that is added is one that is run.
for source in tests/fuzz/*.cc; do
    target=$(basename "$source" .cc)

    [ -n "$only" ] && [ "$only" != "$target" ] && continue

    ran=$((ran + 1))

    echo "=== $target ==="

    mkdir -p "/corpus/$target" "/artifacts/$target"

    # Seeds are copied rather than used in place: libFuzzer writes new units
    # into the first corpus directory it is given, and the seeds are source.
    # -n so a seed never overwrites a unit the corpus already minimised.
    cp -n "tests/fuzz/seeds/$target/"* "/corpus/$target/" 2>/dev/null || true

    # The sanitizers as well as the fuzzer: the invariant a fuzz target can
    # assert is narrow, and they supply everything it cannot see.
    #
    # shellcheck disable=SC2086
    if ! clang++ -std=c++20 -g -O1 -fno-omit-frame-pointer -Wno-comment \
        -fsanitize=fuzzer,address,undefined -fno-sanitize-recover=undefined \
        -D_GLIBCXX_ASSERTIONS -I. -Ibuild-fuzz \
        "$source" -o "/tmp/fuzz_$target" $archives \
        -lssl -lcrypto -ljson-c -lpthread
    then
        echo "  $target: BUILD FAILED"
        status=1
        continue
    fi

    if [ -n "$unit" ]; then
        # Replay. No corpus, no mutation, no time limit -- just this input,
        # with the sanitizer and the invariants live.
        if "/tmp/fuzz_$target" "$unit"; then
            echo "  $target: input does NOT reproduce a failure"
        else
            echo "  $target: reproduced (rc=$?)"
            status=1
        fi
        continue
    fi

    # **The output is not filtered.** An earlier version piped this through a
    # grep for the lines that looked interesting, which is how a crash report
    # went missing: the run died, the filter matched nothing, and what reached
    # the log was a single INITED line that read like a healthy start.
    #
    # -artifact_prefix is what decides where a crashing input is written, and
    # it must not be the corpus: a saved crash in the corpus is replayed at
    # the start of every subsequent run, so the next run dies on it forever.
    if "/tmp/fuzz_$target" "/corpus/$target" \
        -max_total_time="$seconds" \
        -print_final_stats=1 \
        -timeout=5 \
        -artifact_prefix="/artifacts/$target/"
    then
        echo "  $target: clean"
    else
        echo "  $target: CRASHED (rc=$?) -- see the saved unit"
        status=1
    fi

    # Of those that get to the same places only the smallest, for a corpus that
    # is kept from one run to the next: it is read at the start of each, and
    # would come to be all that there is time for. If that comes to nothing, it
    # stays as it is.
    if [ -n "${FUZZ_MINIMIZE:-}" ]; then
        rm -rf "/tmp/small_$target"
        mkdir "/tmp/small_$target"

        if "/tmp/fuzz_$target" -merge=1 -timeout=5 -artifact_prefix=/tmp/ \
            "/tmp/small_$target" "/corpus/$target" > "/tmp/small_$target.log" 2>&1 &&
           [ -n "$(ls -A "/tmp/small_$target")" ]
        then
            echo "  $target: $(find "/corpus/$target" -type f | wc -l) kept as $(find "/tmp/small_$target" -type f | wc -l)"
            find "/corpus/$target" -type f -delete
            cp -R "/tmp/small_$target/." "/corpus/$target/"
        else
            echo "  $target: not made smaller"
            tail -5 "/tmp/small_$target.log"
        fi
    fi
done

# A name with a typing mistake in it would otherwise run nothing, and pass.
[ "$ran" -gt 0 ] || { echo "no such target: $only" >&2; exit 2; }

exit "$status"
