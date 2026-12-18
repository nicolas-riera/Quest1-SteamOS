#!/bin/sh
# Our logs: the switch quest1-log (device/q1-log.py) and its setting /etc/quest1/log.conf, on by default (issue #116,
# docs/rootfs-build.md "Logs"). A setting already there is kept, and its drop-ins written again.
# Usage (on the headset or in the image's chroot, root): holo-logs.sh install
set -e
[ "$1" = install ] || { echo "usage: holo-logs.sh install" >&2; exit 2; }
install -Dm755 "$(dirname "$0")/q1-log.py" /usr/local/sbin/quest1-log
/usr/local/sbin/quest1-log apply
echo "holo-logs: quest1-log installed ($(/usr/local/sbin/quest1-log status | head -1))"
