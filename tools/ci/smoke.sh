#!/bin/sh
# Install the packages on a machine that has nothing of ours, and see whether
# they do what they are for: every program starts, and jhttpd serves two sites
# over TLS as a user that cannot read their key, and goes on after a reload.
#
#     docker run --rm -v "$PWD/../debs-amd64:/debs:ro" \
#         -v "$PWD/tools/ci:/ci:ro" ubuntu:24.04 sh /ci/smoke.sh
#
# In a container and nowhere else: it installs things, and writes to /etc.

set -eu

fail() { echo "FAIL $*"; exit 1; }
ok() { echo "  ok   $*"; }

[ -f /.dockerenv ] || fail "this is for a container that is thrown away"

export DEBIAN_FRONTEND=noninteractive

apt-get update -qq > /dev/null
apt-get install -y -qq curl openssl procps > /tmp/apt 2>&1 || { tail -20 /tmp/apt; fail "curl and openssl"; }

# Each one alone with jlib, so that none leans on what another brought. jhttpd
# is the last, and stays for what comes after.
for p in jynx jicama juanaco jicuna jhttpd; do
    apt-get install -y --no-install-recommends /debs/jlib_*.deb /debs/"$p"_*.deb > /tmp/apt 2>&1 || { tail -20 /tmp/apt; fail "$p does not install"; }

    if dpkg -L jlib | grep -E '^/usr/s?bin/.'; then fail "there is a program in jlib"; fi

    # A server has no use for them, and once it could not be installed without.
    for q in libgl1 libx11-6 libglfw3 libportaudio2 gpg libgpgme11t64 libgpgme11; do
        if dpkg -s "$q" > /dev/null 2>&1; then fail "$p brought $q with it"; fi
    done

    n=0
    for f in $(dpkg -L "$p" | grep '^/usr/bin/.'); do
        if ldd "$f" | grep 'not found'; then fail "$f wants a library that is not installed"; fi
        "$f" --help > /tmp/help 2>&1 || { cat /tmp/help; fail "$f --help"; }
        grep -q '^usage:' /tmp/help || { cat /tmp/help; fail "$f does not say how it is used"; }
        "$f" --version > /tmp/version 2>&1 || { cat /tmp/version; fail "$f --version"; }
        grep -q "^$(basename "$f") (jlib) [0-9]" /tmp/version || { cat /tmp/version; fail "$f does not say which version it is"; }
        # What the package has: an image like this one leaves manual pages out.
        dpkg -L "$p" | grep -q -E "^/usr/share/man/man[18]/$(basename "$f")\.[18](\.gz)?$" || fail "$p has no manual page for $f"
        n=$((n + 1))
    done
    [ "$n" -gt 0 ] || fail "there is no program in $p"
    ok "$p installs with jlib alone, brings nothing graphical and no GnuPG, and starts"

    # With what came with it, or the next one might lean on that.
    [ "$p" = jhttpd ] || apt-get purge -y --autoremove jlib "$p" > /tmp/apt 2>&1 || { tail -20 /tmp/apt; fail "$p does not go away"; }
done

# -- A server as one is really set up, by names that are nobody's

name=one.example.test
other=two.example.test
key=/etc/ssl/private/site.key
cert=/etc/ssl/certs/site.pem

mkdir -p /var/www/one /var/www/two /etc/ssl/private /var/log/jhttpd
chown root:www-data /var/log/jhttpd
chmod 750 /var/log/jhttpd
echo "this is one" > /var/www/one/index.html
echo "this is two" > /var/www/two/index.html
i=0; while [ $i -lt 200 ]; do echo "line $i of something longer"; i=$((i + 1)); done > /var/www/one/long.txt

openssl req -x509 -newkey rsa:2048 -nodes -keyout "$key" -out "$cert" -days 89 \
    -subj "/CN=$name" -addext "subjectAltName=DNS:$name,DNS:$other" 2> /dev/null

# Which only root can read, as certbot leaves them.
chmod 600 "$key"

cat > /etc/jhttpd.conf <<CONF
user        www-data www-data;
threads     2;
async;
daemon;
pid         /run/jhttpd.pid;
error_log   /var/log/jhttpd/error.log notice;

http {
    listen      :80 redirect;
    listen      :443 ssl;
    ssl_certificate      $cert;
    ssl_certificate_key  $key;
    index       index.html;
    access_log  /var/log/jhttpd/access.log;
    log_format  vhost_combined;

    request_rate      50;
    request_burst    100;
    max_per_address   32;

    root        /var/www/one;

    server {
        server_name  $name;
        root         /var/www/one;
    }
    server {
        server_name  $other;
        root         /var/www/two;
    }
}
CONF

# As its service does, and there is no systemd here to do it.
jhttpd --config /etc/jhttpd.conf --test --forking > /tmp/test 2>&1 || { cat /tmp/test; fail "the config is refused"; }
jhttpd --config /etc/jhttpd.conf || fail "jhttpd does not start"

i=0
until [ -s /run/jhttpd.pid ] && curl -s -o /dev/null http://127.0.0.1/; do
    i=$((i + 1))
    [ $i -lt 50 ] || { cat /var/log/jhttpd/error.log; fail "nobody answers"; }
    sleep 0.1
done
pid=$(cat /run/jhttpd.pid)

get() {
    curl -s --cacert "$cert" --resolve "$name:443:127.0.0.1" --resolve "$other:443:127.0.0.1" \
        --resolve "$name:80:127.0.0.1" "$@"
}

[ "$(get "https://$name/")" = "this is one" ] || fail "the first site: $(get -v "https://$name/" 2>&1 | tail -5)"
[ "$(get "https://$other/")" = "this is two" ] || fail "the second site"
ok "two sites over TLS, each its own"

case "$(get -o /dev/null -w '%{http_code} %{redirect_url}' "http://$name/")" in
    30[18]" https://$name/") ok "http leads to https" ;;
    *) fail "http does not lead to https" ;;
esac

[ "$(get --compressed "https://$name/long.txt" | cksum)" = "$(cksum < /var/www/one/long.txt)" ] || fail "a compressed file is not the file"
ok "a file that is compressed on the way is the same file"

[ "$(ps -o user= -p "$pid" | tr -d ' ')" = www-data ] || fail "it runs as $(ps -o user= -p "$pid")"
ok "it is www-data, and not root"

kill -HUP "$pid"
sleep 2

n=0
i=0
while [ $i -lt 40 ]; do
    [ "$(get "https://$name/")" = "this is one" ] && n=$((n + 1))
    i=$((i + 1))
done
[ $n = 40 ] || fail "after a reload $n of 40 were answered"
ok "it goes on after a reload"

# That there is a notice says that this is how the log is written, and that to
# look for the others in it means something.
log=/var/log/jhttpd/error.log
grep -qE '\[[a-z_]+:notice\]' "$log" || { cat "$log"; fail "there is no notice of the reload in the log"; }
if grep -E '\[[a-z_]+:(error|crit|alert|emerg)\]' "$log"; then fail "there are errors in the log"; fi
ok "with no error in the log"

kill "$pid"
i=0
while kill -0 "$pid" 2> /dev/null; do
    i=$((i + 1))
    [ $i -lt 50 ] || fail "it does not end when it is told to"
    sleep 0.1
done
ok "and ends when it is told to"

# -- What has a package of its own

apt-get install -y --no-install-recommends /debs/jlib-gpg_*.deb > /tmp/apt 2>&1 || { tail -20 /tmp/apt; fail "jlib-gpg does not install"; }
GNUPGHOME=$(mktemp -d)
export GNUPGHOME
gpg --batch --quiet --passphrase '' --quick-generate-key "One <one@example.test>" 2> /tmp/gpg || { cat /tmp/gpg; fail "gpg makes no key"; }
echo "a secret" | jgpg encrypt -r one@example.test -u one@example.test > /tmp/cipher || fail "jgpg does not encrypt"
if grep -q secret /tmp/cipher; then fail "jgpg does not hide it"; fi
[ "$(jgpg decrypt /tmp/cipher)" = "a secret" ] || fail "jgpg does not decrypt"
ok "jlib-gpg installs, and jgpg encrypts and decrypts"

# -- All of them at once

# Asked of the packages, since the image leaves out /usr/share/doc when it
# installs, and dpkg might not see that two of them have the same file there.
for d in /debs/*.deb; do dpkg-deb -c "$d" | grep -v '^d' | awk '{ print $6 }'; done | sort | uniq -d > /tmp/twice
[ ! -s /tmp/twice ] || { cat /tmp/twice; fail "these are in two packages"; }
ok "no file is in two packages"

apt-get install -y --no-install-recommends /debs/*.deb > /tmp/apt 2>&1 || { tail -20 /tmp/apt; fail "they do not install together"; }
dpkg -L jlib-doc | grep -q '^/usr/share/doc/jlib/net\.md' || fail "the documents are not in jlib-doc"
ok "all of them install together"

n=0
for f in $(dpkg -L jlib-demos | grep '^/usr/bin/.'); do
    if ldd "$f" | grep 'not found'; then fail "$f wants a library that is not installed"; fi
    n=$((n + 1))
done
[ "$n" -gt 5 ] || fail "there are $n programs in jlib-demos"
ok "$n demos have all of their libraries"
