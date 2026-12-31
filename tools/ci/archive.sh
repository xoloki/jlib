#!/bin/sh
# The archive that a release is, and whether it is all there: made by `make
# distcheck`, which unpacks it somewhere else, where nothing may be written,
# builds and tests it there, installs it, takes it away again, and wants
# nothing left behind.
#
# For a clean Ubuntu, with a clone at /src. The archive is in /out after it.
#
#     docker run --rm --init -v "$PWD:/src:ro" -v /tmp/out:/out ubuntu:24.04 sh /src/tools/ci/archive.sh

set -eu

cp -R /src /home/jlib
cd /home/jlib

apt-get update -qq
DEBIAN_FRONTEND=noninteractive
export DEBIAN_FRONTEND
{ ./install-ubuntu-deps.sh full && apt-get install -y -qq --no-install-recommends git tzdata; } > /tmp/install.log 2>&1 || { tail -20 /tmp/install.log; exit 1; }

# Not as root, who may write where nobody may, and so would not see it.
useradd --no-create-home --home-dir /home/jlib jlib
chown -R jlib /home/jlib

su jlib -c '
    set -eu
    cd /home/jlib
    ./autogen.sh > autogen.log 2>&1 || { tail -20 autogen.log; exit 1; }
    mkdir -p build
    cd build
    ../configure > configure.log 2>&1 || { tail -20 configure.log; exit 1; }
    make -j"$(nproc)" distcheck > distcheck.log 2>&1 || {
        grep -nE "error:|No rule|\*\*\*|^FAIL|ERROR:" distcheck.log | head -40
        echo "... and the end of it:"
        tail -60 distcheck.log
        exit 1
    }
    grep -E "^# (TOTAL|PASS|SKIP|FAIL)" distcheck.log
'

cp /home/jlib/build/jlib-*.tar.gz /out/
ls -l /out
