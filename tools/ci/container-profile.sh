#!/bin/sh
# A profile of AppArmor's for the container that the suite runs in, by which
# what is in there can make a sandbox (#520). Ubuntu lets no program do that
# without one, and Docker's own does not say so. For a runner that is thrown
# away: it changes the machine, and is no profile for anything else.
set -eu

[ "${GITHUB_ACTIONS:-}" = true ] || { echo "this is for a runner that is thrown away"; exit 1; }

sudo tee /etc/apparmor.d/jlib-ci > /dev/null << 'EOF'
abi <abi/4.0>,
include <tunables/global>

profile jlib-ci flags=(unconfined) {
  userns,
}
EOF

sudo apparmor_parser -r /etc/apparmor.d/jlib-ci
