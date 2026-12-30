#!/bin/bash
# What a Linux sandbox for juanaco could be made of, on a real Ubuntu and not in
# a container (#520). It changes the machine: for a runner that is thrown away.
set -u
[ "${GITHUB_ACTIONS:-}" = true ] || { echo "this is for a runner that is thrown away"; exit 1; }
here=$(cd "$(dirname "$0")" && pwd)
say() { printf '\n== %s\n' "$*"; }

say "the machine"
. /etc/os-release; echo "  $PRETTY_NAME, $(uname -rm), uid $(id -u)"
for k in kernel.apparmor_restrict_unprivileged_userns kernel.apparmor_restrict_unprivileged_unconfined \
         kernel.unprivileged_userns_clone user.max_user_namespaces kernel.yama.ptrace_scope; do
    echo "  $k = $(sysctl -n $k 2>/dev/null || echo 'not there')"
done
echo "  lsm: $(cat /sys/kernel/security/lsm)"
echo "  profiles that allow userns:"
grep -lE '^\s*userns' /etc/apparmor.d/* 2>/dev/null | xargs -r -n1 basename | paste -sd' ' | fold -sw 100 | sed 's/^/    /'

say "what is installed"
export DEBIAN_FRONTEND=noninteractive
sudo apt-get update -qq > /dev/null 2>&1
sudo apt-get install -y -qq bubblewrap apparmor-utils > /tmp/apt.log 2>&1 || tail -5 /tmp/apt.log
echo "  $(bwrap --version), $(apparmor_parser --version 2>&1 | head -1)"
ls /etc/apparmor.d | grep -iE 'bwrap|userns' | sed 's/^/  apparmor.d: /'

w=$HOME/probe-work; p=$w/project
rm -rf "$w"; mkdir -p "$p/sub"
cc -O1 -Wall -static -o "$w/steps" "$here/steps.c" || exit 1
cp "$w/steps" "$here"/*.py "$here/inside.sh" "$p/"
sudo cp "$w/steps" /usr/local/bin/steps-allowed
sudo chmod 755 /usr/local/bin/steps-allowed
"$w/steps" landlock

fresh() {
    ( cd "$p" && rm -rf .git .env sub other gone linked .closed-and-missing made a.c a.out ~/.probe-wrote
      git init -q . && mkdir -p sub && echo SECRET=1 > .env && echo SECRET=2 > sub/.env
      cp "$w/steps" . )
    echo SECRET=3 > "$w/beside"
}

say "as the runner has it, no profile"
"$w/steps" raw
echo "  bwrap:"; bwrap --unshare-all --ro-bind / / true 2>&1 | sed 's/^/    /'; echo "    status ${PIPESTATUS[0]}"

say "as Ubuntu ships it: the restriction on"
sudo sysctl -w kernel.apparmor_restrict_unprivileged_userns=1 | sed 's/^/  /'
"$w/steps" raw
echo "  bwrap:"; bwrap --unshare-all --ro-bind / / true 2>&1 | sed 's/^/    /'; echo "    status ${PIPESTATUS[0]}"

say "with a profile for one program, as our package would install"
sudo tee /etc/apparmor.d/steps-allowed > /dev/null <<'P'
abi <abi/4.0>,
include <tunables/global>
profile steps-allowed /usr/local/bin/steps-allowed flags=(unconfined) {
  userns,
}
P
sudo apparmor_parser -r /etc/apparmor.d/steps-allowed; echo "  loading it: status $?"
steps-allowed raw
steps-allowed quick
echo "  what it starts:"
steps-allowed run "$w/steps" label
steps-allowed run "$w/steps" raw
echo "  and by way of a shell:"
steps-allowed run bash -c "'$w/steps' raw"

say "bwrap, started by the one with the profile"
steps-allowed run bwrap --unshare-all --ro-bind / / "$w/steps" label; echo "  status $?"

python3 "$here/probe-listens.py" /tmp/user-probe.sock "$p/user-probe.sock" "$w/run.sock" &
listens=$!
sleep 1
sudo ln -sf "$w/run.sock" /run/user-probe.sock
"$w/steps" plant

say "every way out, NOT confined"
fresh
bash "$p/inside.sh" "$p" "$w"

say "every way out, confined"
fresh
box=(bwrap --unshare-user --unshare-pid --unshare-net --unshare-ipc --unshare-uts --unshare-cgroup-try
     --disable-userns --die-with-parent --new-session --cap-drop ALL
     --ro-bind / / --dev /dev --proc /proc --tmpfs /run --tmpfs /tmp --tmpfs "$HOME"
     --bind "$p" "$p" --ro-bind "$p/.git" "$p/.git"
     --ro-bind /dev/null "$p/.env" --ro-bind /dev/null "$p/sub/.env"
     --ro-bind /dev/null "$p/.closed-and-missing" --chdir "$p")
steps-allowed run "${box[@]}" bash "$p/inside.sh" "$p" "$w"; echo "  status $?"
echo "  what it left in the project:"; ls -la "$p" | sed 's/^/    /'

say "how long it takes"
a=$(date +%s%N); for _ in $(seq 50); do steps-allowed run "${box[@]}" true; done; b=$(date +%s%N)
echo "  $(( (b - a) / 50000 )) us for each, with bwrap"
a=$(date +%s%N); for _ in $(seq 50); do steps-allowed run true; done; b=$(date +%s%N)
echo "  $(( (b - a) / 50000 )) us without"

say "in a container, where the suite runs"
in_docker() {
    local what=$1; shift
    echo " $what"
    docker run --rm -v "$w/steps:/steps:ro" "$@" ubuntu:24.04 /steps raw 2>&1
}
in_docker "as it is, root"
in_docker "as it is, a user"           --user 1000
in_docker "no seccomp, no apparmor, a user" --user 1000 --security-opt seccomp=unconfined --security-opt apparmor=unconfined
in_docker "and /proc open, a user"     --user 1000 --security-opt seccomp=unconfined --security-opt apparmor=unconfined --security-opt systempaths=unconfined

say "what the kernel said of it"
sudo dmesg | grep -iE 'apparmor="(DENIED|AUDIT)"' | grep -E 'userns|capable|mount' | tail -15 | cut -c1-260
kill "$listens"
exit 0
