#!/bin/sh
# The suite, on a machine with only what configure cannot do without: what is
# optional is so if this passes. For a clean Ubuntu, with the tree at /src.
#
#     docker run --rm --init -v "$PWD:/src:ro" ubuntu:24.04 sh /src/tools/ci/least.sh

set -eu

cp -R /src /tmp/jlib
cd /tmp/jlib

apt-get update -qq
DEBIAN_FRONTEND=noninteractive
export DEBIAN_FRONTEND
./install-ubuntu-deps.sh minimal > /tmp/install.log 2>&1 || { tail -20 /tmp/install.log; exit 1; }

./autogen.sh > /dev/null
mkdir -p build
cd build
../configure --disable-static > /tmp/configure.log 2>&1 || { tail -20 /tmp/configure.log; exit 1; }
sed -n '/^  required/,$p' /tmp/configure.log

make -j"$(nproc)"
make -j"$(nproc)" check VERBOSE=1
