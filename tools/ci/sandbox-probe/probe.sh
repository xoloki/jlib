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

# The first round had a profile that is `unconfined` and allows userns, and all
# that the program starts has that too. This one lets go of all but bwrap, and
# what runs in bwrap can have no namespaces and no capabilities. It is made as
# Ubuntu's own for bwrap is, in 26.04.
say "a profile that is not passed on"
sudo tee /etc/apparmor.d/steps-allowed > /dev/null <<'P'
abi <abi/4.0>,
include <tunables/global>
profile steps-allowed /usr/local/bin/steps-allowed flags=(attach_disconnected,mediate_deleted) {
  allow capability,
  allow file rwlkm /{**,},
  allow network,
  allow unix,
  allow ptrace,
  allow signal,
  allow mqueue,
  allow io_uring,
  allow dbus,
  allow /** ux,
  allow /usr/bin/bwrap px -> steps-bwrap,
}
profile steps-bwrap flags=(attach_disconnected,mediate_deleted) {
  allow capability,
  allow file rwlkm /{**,},
  allow network,
  allow unix,
  allow ptrace,
  allow signal,
  allow mqueue,
  allow io_uring,
  allow dbus,
  allow userns,
  allow mount,
  allow umount,
  allow pivot_root,
  allow pix /** -> &steps-bwrap//&steps-inside,
}
profile steps-inside flags=(attach_disconnected,mediate_deleted) {
  allow file rwlkm /{**,},
  allow network,
  allow unix,
  allow ptrace,
  allow signal,
  allow mqueue,
  allow io_uring,
  allow dbus,
  allow pix /** -> &steps-inside,
}
P
sudo apparmor_parser -r /etc/apparmor.d/steps-allowed; echo "  loading it: status $?"
echo " itself:"; steps-allowed raw
echo " what it starts:"; steps-allowed run "$w/steps" raw
echo " by way of a shell:"; steps-allowed run bash -c "'$w/steps' raw"
echo " bwrap that a shell of its own starts:"; steps-allowed run bash -c "bwrap --unshare-all --ro-bind / / '$w/steps' label"
echo " bwrap:"; steps-allowed run bwrap --unshare-all --ro-bind / / "$w/steps" label; echo "  status $?"

python3 "$here/probe-listens.py" /tmp/user-probe.sock "$p/user-probe.sock" "$w/run.sock" &
listens=$!
sleep 1
sudo ln -sf "$w/run.sock" /run/user-probe.sock
"$w/steps" plant

say "every way out, NOT confined"
fresh
bash "$p/inside.sh" "$p" "$w"

say "every way out, confined"
box=(bwrap --unshare-user --unshare-pid --unshare-net --unshare-ipc --unshare-uts --unshare-cgroup-try
     --disable-userns --die-with-parent --new-session --cap-drop ALL
     --ro-bind / / --dev /dev --proc /proc --tmpfs /run --tmpfs /tmp --tmpfs "$HOME"
     --bind "$p" "$p" --ro-bind "$p/.git" "$p/.git"
     --ro-bind /dev/null "$p/.env" --ro-bind /dev/null "$p/sub/.env"
     --ro-bind /dev/null "$p/.closed-and-missing" --ro-bind /dev/null "$p/user-probe.sock"
     --remount-ro "$HOME" --chdir "$p")
fresh
steps-allowed apart "${box[@]}" bash "$p/inside.sh" "$p" "$w"; echo "  status $?"

say "the same with no profile of ours, which 26.04 may not need"
sudo apparmor_parser -R /etc/apparmor.d/steps-allowed
fresh
"$w/steps" apart "${box[@]}" bash "$p/inside.sh" "$p" "$w"; echo "  status $?"
sudo apparmor_parser -r /etc/apparmor.d/steps-allowed

say "with this program's network open, and nothing else"
with=("${box[@]}"); for n in "${!with[@]}"; do [ "${with[$n]}" = --unshare-net ] && unset "with[$n]"; done
fresh
steps-allowed apart "${with[@]}" bash "$p/inside.sh" "$p" "$w" | sed -n '/the network/,$p'

# The suite runs in one, so there has to be a way to have a sandbox in there.
say "bwrap in a container"
in_docker() {
    local what=$1; shift
    echo " $what"
    docker run --rm "$@" probe-image su -s /bin/bash nobody -c \
        'bwrap --unshare-all --disable-userns --ro-bind / / --proc /proc --dev /dev --tmpfs /tmp true; echo "  status $?"' 2>&1
}
printf 'FROM ubuntu:24.04\nRUN apt-get update -qq && apt-get install -y -qq bubblewrap\n' | docker build -q -t probe-image - 2>&1 | tail -1
open=(--security-opt seccomp=unconfined --security-opt systempaths=unconfined)
sudo tee /etc/apparmor.d/probe-container > /dev/null <<'P'
abi <abi/4.0>,
include <tunables/global>
profile probe-container flags=(unconfined) {
  userns,
}
P
sudo apparmor_parser -r /etc/apparmor.d/probe-container
in_docker "with a profile for the container"      "${open[@]}" --security-opt apparmor=probe-container
in_docker "the same, and its /proc as it is"      --security-opt seccomp=unconfined --security-opt apparmor=probe-container
in_docker "the same, and its seccomp as it is"    --security-opt systempaths=unconfined --security-opt apparmor=probe-container
sudo sysctl -qw kernel.apparmor_restrict_unprivileged_userns=0
in_docker "the restriction off, on the runner"    "${open[@]}" --security-opt apparmor=unconfined

say "what the kernel said of it"
sudo dmesg | grep -E 'apparmor="DENIED"' | grep -E 'steps|bwrap|probe' | tail -20 | cut -c1-260
kill "$listens"
exit 0
