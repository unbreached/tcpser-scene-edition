#!/bin/sh
# Exercise upgrade and removal in an isolated tree, without privileges.
set -eu
cd "$(dirname "$0")/.."
stage=$(mktemp -d /tmp/tcpser-install.XXXXXXXX)
trap 'rm -rf "$stage"' EXIT
templates=$stage/share/tcpser

staged_make() {
    make "$1" DESTDIR="${stage:?}" PREFIX= BINDIR=/bin MANDIR=/man DATADIR=/share/tcpser
}

staged_make install
cmp data/prelogin.seq "$templates/prelogin.seq"
printf 'screen\n' > "$templates/prelogin.seq"
printf 'custom\n' > "$templates/local.seq"
printf '# local\n' > "$templates/tcpser.conf"
printf '192.0.2.7\n' > "$templates/tcpser.blocklist"
staged_make install
cmp data/prelogin.seq "$templates/prelogin.seq.new"
cmp data/tcpser.conf "$templates/tcpser.conf.new"

staged_make uninstall
test ! -e "$stage/bin/tcpser"
test ! -e "$templates/busy.seq"
test ! -e "$templates/prelogin.seq.new"
grep -qx 'screen' "$templates/prelogin.seq"
grep -qx 'custom' "$templates/local.seq"
grep -qx '# local' "$templates/tcpser.conf"
grep -Fqx '192.0.2.7' "$templates/tcpser.blocklist"
echo 'Install, upgrade and removal preserved operator files.'
