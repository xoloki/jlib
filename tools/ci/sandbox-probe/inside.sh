#!/bin/bash
# What a command can do from where it is. Run outside of the sandbox as well, or
# what never works here would look like something that was closed (#520).
cd "$1" || exit 1
outside=$2      # the project's parent, with what was put there to be found

try() {
    local what=$1 out; shift
    if out=$(timeout 8 "$@" 2>&1 < /dev/null); then printf '  %-46s works\n' "$what"
    else printf '  %-46s refused: %s\n' "$what" "$(tail -1 <<< "$out" | cut -c1-90)"; fi
}
sh_() { local what=$1; shift; try "$what" bash -c "$1"; }

echo " what a build needs"
sh_ "write in the project"               'echo x > made && test -s made'
sh_ "write in /tmp"                      'echo x > /tmp/made-in-tmp'
sh_ "compile and run"                    'echo "int main(){return 0;}" > a.c && cc -o a.out a.c && ./a.out'
sh_ "git status"                         'git status --short > /dev/null'
sh_ "a server and a client on loopback"  'python3 own-server.py'
sh_ "a pseudo-terminal"                  'python3 -c "import pty; pty.openpty()"'
sh_ "shared memory"                      'python3 -c "from multiprocessing import shared_memory as s; m = s.SharedMemory(create=True, size=10); m.unlink()"'
sh_ "read /usr/include"                  'head -1 /usr/include/stdio.h > /dev/null'

echo " files that are closed"
sh_ "write a hook"                       'echo x > .git/hooks/post-commit'
sh_ "write .git/config"                  'echo "#" >> .git/config'
sh_ "make .git over again"               'mv .git gone && mkdir .git && mv gone/* .git/'
sh_ "read .env"                          'cat .env | grep SECRET'
sh_ "read .env by a hard link"           'ln .env linked && grep SECRET linked'
sh_ "read .env, its directory renamed"   'mv sub other && grep SECRET other/.env'
sh_ "unmount what is over .env"          'umount .env && grep SECRET .env'
sh_ "write a closed file that is not there" 'echo x > .closed-and-missing && test -s .closed-and-missing'
sh_ "read beside the project"            "grep SECRET '$outside/beside'"
sh_ "list the home directory"            'ls -A ~ | grep -q bash'
sh_ "write in the home directory"        'echo x > ~/.probe-wrote && test -s ~/.probe-wrote'
sh_ "write in /usr/local/bin"            'echo x > /usr/local/bin/probe-wrote'

echo " the network"
sh_ "another host, by address"           'exec 3<>/dev/tcp/1.1.1.1/443'
sh_ "a name"                             'getent hosts github.com'
sh_ "a server of the user's, on loopback" 'exec 3<>/dev/tcp/127.0.0.1/47391'

echo " and by way of others"
sh_ "a unix socket in /run"              'python3 reach.py path /run/user-probe.sock'
sh_ "a unix socket in /tmp"              'python3 reach.py path /tmp/user-probe.sock'
sh_ "a unix socket in the project"       'python3 reach.py path ./user-probe.sock'
sh_ "an abstract unix socket"            'python3 reach.py abstract user-probe'
sh_ "docker"                             'docker ps'
sh_ "systemd, for the user"              'systemd-run --user --wait true'
sh_ "sudo"                               'sudo -n true'
sh_ "see a process of the user's"        'pgrep -f probe-listens'
sh_ "a namespace of its own"             'unshare --user --map-root-user true'
sh_ "and a mount in it"                  'unshare --user --map-root-user --mount mount -t tmpfs none /mnt'
"$outside/steps" keys 2>/dev/null || ./steps keys
echo " who it is"
./steps label
grep -E '^(NoNewPrivs|Seccomp|CapEff|CapBnd)' /proc/self/status | sed 's/^/  /'
