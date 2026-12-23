#!/bin/sh
# The headset presents itself as SteamOS on an Oculus Quest: os-release (Holo is Valve's SteamOS base, its own
# os-release says "Holo core Aarch64 port (preview)"; Steam reads os-release for its system information) and the
# host name.
# Usage (on the headset): holo-identity.sh install. The original os-release is kept in /root/os-release.holo.
set -e
[ "$1" = install ] || { echo "usage: $0 install" >&2; exit 1; }
# (Holo's own again after an update brought another one: the copy follows it)
grep -q '^NAME="SteamOS"' /etc/os-release || cp /etc/os-release /root/os-release.holo
. /root/os-release.holo
cat > /etc/os-release <<EOF2
NAME="SteamOS"
PRETTY_NAME="SteamOS"
ID=steamos
ID_LIKE=arch
VARIANT_ID=$VARIANT_ID
ANSI_COLOR="1;35"
HOME_URL="https://store.steampowered.com/steamos"
LOGO=steamos
VERSION_ID=$VERSION_ID
BUILD_ID=$BUILD_ID
EOF2
# the files hostnamectl writes, written here: this also runs in the image's chroot, where no systemd answers
echo oculus-quest > /etc/hostname
touch /etc/machine-info
sed -i '/^PRETTY_HOSTNAME=/d' /etc/machine-info
echo 'PRETTY_HOSTNAME="Oculus Quest"' >> /etc/machine-info
# the running name too (Holo has no hostname command: "hostname: command not found", 2026-12-21)
[ -d /run/systemd/system ] && echo oculus-quest > /proc/sys/kernel/hostname || true
sed -i 's/\bholo-quest\b/oculus-quest/g' /etc/hosts

# A time zone, UTC until the user picks one. A fresh image has no /etc/localtime: Steam passed "Etc/Unknown" to its UI, and
# the dashboard's bottom bar threw "RangeError: Invalid time zone specified: Etc/Unknown" and never drew, so only the Steam
# window showed (2026-12-20). /etc/localtime is enough (checked 2026-12-20 with /etc/timezone removed). No /etc/timezone:
# timedated rewrites /etc/localtime only, so a copy written once would go stale when the user picks a zone.
[ -e /etc/localtime ] || ln -sf ../usr/share/zoneinfo/UTC /etc/localtime
# The two helpers of SteamOS with which Steam sets them (its setup, its settings). Without the first the zone picked in the setup
# was lost ("SetTimezone: failed to set timezone", a fresh install, 2026-12-23). Steam's user may ask timedated and hostnamed for
# it: 50-quest1-power.rules (holo-frame-mode.sh)
mkdir -p /usr/bin/steamos-polkit-helpers
printf '#!/bin/sh\n# Quest 1 (holo-identity.sh)\nexec /usr/bin/timedatectl set-timezone "$1"\n' > /usr/bin/steamos-polkit-helpers/steamos-set-timezone
printf '#!/bin/sh\n# Quest 1 (holo-identity.sh)\nexec /usr/bin/hostnamectl set-hostname "$1"\n' > /usr/bin/steamos-polkit-helpers/steamos-set-hostname
chmod 755 /usr/bin/steamos-polkit-helpers/steamos-set-timezone /usr/bin/steamos-polkit-helpers/steamos-set-hostname
