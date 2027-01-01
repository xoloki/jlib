#!/bin/sh
# A profile of AppArmor's for the container that the suite runs in, by which
# what is in there can make a sandbox (#520). Ubuntu lets no program do that
# without one, and Docker's own does not say so. For a runner that is thrown
# away: it changes the machine, and is no profile for anything else.
set -eu

[ "${GITHUB_ACTIONS:-}" = true ] || { echo "this is for a runner that is thrown away"; exit 1; }

sudo install -m 644 "$(dirname "$0")/jlib-ci.apparmor" /etc/apparmor.d/jlib-ci

sudo apparmor_parser -r /etc/apparmor.d/jlib-ci
