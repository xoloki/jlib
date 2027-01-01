#!/bin/bash
# What a command that juanaco runs can get at (#520), on the machine itself and
# not in a container, with the profile that the package has. app_sandbox_test
# tries it, and needs nothing else of jlib.
#
# For a runner that is thrown away: it installs things and changes AppArmor.
set -eu

[ "${GITHUB_ACTIONS:-}" = true ] || { echo "this is for a runner that is thrown away"; exit 1; }

cd "$(dirname "$0")/../.."

fail() { echo "FAIL $*"; exit 1; }

# One that says what is wrong and lets the rest be tried: each run of this is a
# push, and one thing at a time takes many.
bad=0
wrong() { echo "FAIL $*"; bad=1; }
say() { printf '\n== %s\n' "$*"; }

at=/usr/local/lib/juanaco-test
harness=jlib/apps/harness

. /etc/os-release
echo "$PRETTY_NAME, $(uname -rm)"

sudo mkdir -p "$at"
g++ -std=c++20 -O1 -g -Wall -I. -o /tmp/app_bwrap_test tests/app_bwrap_test.cc $harness/bwrap.cc $harness/rules.cc
g++ -std=c++20 -O1 -g -Wall -I. -o /tmp/app_sandbox_test tests/app_sandbox_test.cc $harness/sandbox.cc $harness/bwrap.cc $harness/rules.cc
sudo install -m 755 /tmp/app_sandbox_test "$at/app_sandbox_test"

say "what bwrap is told"
/tmp/app_bwrap_test || wrong "app_bwrap_test"

# In the home directory, as a project is.
mkdir -p "$HOME/juanaco-test"
cd "$HOME/juanaco-test"

say "with no bwrap"
sudo mv /usr/bin/bwrap /usr/bin/bwrap.away 2> /dev/null || true
"$at/app_sandbox_test" > none.log || wrong "app_sandbox_test"
cat none.log
grep -q "no sandbox here: there is no /usr/bin/bwrap" none.log || wrong "it does not say what is missing"
sudo mv /usr/bin/bwrap.away /usr/bin/bwrap 2> /dev/null || true

export DEBIAN_FRONTEND=noninteractive
sudo apt-get update -qq > /dev/null
sudo apt-get install -y -qq bubblewrap apparmor > /tmp/apt.log 2>&1 || { tail -20 /tmp/apt.log; fail "bubblewrap"; }
bwrap --version

[ "$(sysctl -n kernel.apparmor_restrict_unprivileged_userns)" = 1 ] || fail "this is not Ubuntu as it comes"

say "with no profile of ours"
if [ "$VERSION_ID" = 24.04 ]; then
    "$at/app_sandbox_test" > none.log || wrong "app_sandbox_test"
    cat none.log
    grep -q "no sandbox here: AppArmor lets a program make one only if it has a profile" none.log || wrong "it does not say why there is none"
else
    # Later ones have a profile for bwrap itself.
    JLIB_SANDBOX=needed "$at/app_sandbox_test" || wrong "app_sandbox_test"
fi

say "with the one that the package has"
sed "s|/usr/bin/{juanaco,jcode}|$at/app_sandbox_test|" "$OLDPWD/jlib/apps/juanaco.apparmor" > /tmp/juanaco
grep -q "$at" /tmp/juanaco || fail "the profile does not say where juanaco is"
sudo cp /tmp/juanaco /etc/apparmor.d/juanaco
sudo apparmor_parser -r /etc/apparmor.d/juanaco
JLIB_SANDBOX=needed "$at/app_sandbox_test" || {
    sudo dmesg | grep 'apparmor="DENIED"' | tail -20
    wrong "app_sandbox_test"
}

# Which it would be with the usual kind.
say "and it is not passed on"
sudo apt-get install -y -qq util-linux > /dev/null 2>&1
cat > passes.cc << 'EOF'
#include <unistd.h>
int main(int, char** v) { return execvp(v[1], v + 1); }
EOF
g++ -o passes passes.cc
sudo install -m 755 passes "$at/passes"
sed "s|$at/app_sandbox_test|$at/passes|; s/profile juanaco/profile passes/; s/juanaco-setup/passes-setup/g; s/juanaco-command/passes-command/g" /tmp/juanaco > /tmp/passes.profile
sudo cp /tmp/passes.profile /etc/apparmor.d/passes
sudo apparmor_parser -r /etc/apparmor.d/passes
"$at/passes" /usr/bin/bwrap --unshare-all --ro-bind / / /bin/true || fail "its own bwrap makes none"
if "$at/passes" /bin/sh -c 'unshare --user --map-root-user true' 2> /dev/null; then fail "what it starts can make a namespace"; fi
echo "  ok   what it starts has none of it"

[ "$bad" = 0 ] || fail "see above"
