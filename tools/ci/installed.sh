#!/bin/bash
# Whether juanaco has its sandbox (#520) once its package is installed, on
# Ubuntu as it comes: the profile is loaded, and is for where the programs are.
# sandbox.sh tries the same profile somewhere else, and without the package.
#
#     bash tools/ci/installed.sh ../debs-amd64
#
# For a runner that is thrown away: it installs things, and puts a test where
# jcode is.
set -eu

[ "${GITHUB_ACTIONS:-}" = true ] || { echo "this is for a runner that is thrown away"; exit 1; }

fail() { echo "FAIL $*"; exit 1; }
ok() { echo "  ok   $*"; }

debs=$(cd "$1" && pwd)
cd "$(dirname "$0")/../.."
harness=jlib/apps/harness

[ "$(sysctl -n kernel.apparmor_restrict_unprivileged_userns)" = 1 ] || fail "this is not Ubuntu as it comes"
if sudo grep '^juanaco' /sys/kernel/security/apparmor/profiles; then fail "there is a profile before the package is installed"; fi

export DEBIAN_FRONTEND=noninteractive
sudo apt-get update -qq > /dev/null
sudo apt-get install -y --install-recommends "$debs"/jlib_*.deb "$debs"/juanaco_*.deb > /tmp/apt.log 2>&1 || { tail -20 /tmp/apt.log; fail "juanaco does not install"; }

[ -x /usr/bin/bwrap ] || fail "bubblewrap did not come with it"
ok "bubblewrap comes with it"

# The package goes on if the profile cannot be loaded, and says nothing.
for p in juanaco juanaco-setup juanaco-command; do
    sudo grep -q "^$p " /sys/kernel/security/apparmor/profiles || { cat /tmp/apt.log; fail "the profile $p is not loaded"; }
done
ok "its profile is loaded"

# In the place of jcode, since the profile goes by that.
g++ -std=c++20 -O1 -g -Wall -I. -o /tmp/app_sandbox_test tests/app_sandbox_test.cc $harness/sandbox.cc $harness/bwrap.cc $harness/rules.cc
sudo install -m 755 /tmp/app_sandbox_test /usr/bin/jcode
mkdir -p "$HOME/juanaco-installed"
cd "$HOME/juanaco-installed"
JLIB_SANDBOX=needed /usr/bin/jcode || {
    sudo dmesg | grep 'apparmor="DENIED"' | tail -20
    fail "there is no sandbox where the package puts them"
}
ok "what is at /usr/bin/jcode has a sandbox"
