#!/bin/bash
# setup.sh install|remove: what the Lepton experiment needs beside a kernel (issue #94, docs/lepton-prep.md); as root on the
# headset, SteamVR and Steam may run. Until the experiment works this is no part of device/ and of no release.
set -e
P="podman crun conmon passt catatonit fuse-overlayfs weston jq acl attr"
RULES=/etc/udev/rules.d/72-quest1-lepton.rules
case "$1" in
install)
	pacman -Q > /userdata/lepton-prep.before
	pacman -Sy --needed --noconfirm $P
	grep -q '^steamos:' /etc/subuid || { echo steamos:100000:65536 >> /etc/subuid; echo steamos:100000:65536 >> /etc/subgid; }
	mkdir -p /usr/share/guestos/android/vendor # Lepton stops without it; the Frame has its Mesa for Android there
	# a container's own binder and shared memory: nothing of the system's binder is opened by this
	cat > $RULES <<'R'
KERNEL=="anbox-*binder", MODE="0666"
KERNEL=="ashmem", MODE="0666"
KERNEL=="tun", MODE="0666"
R
	udevadm control --reload; udevadm trigger --subsystem-match=misc
	C=/home/steamos/.config/containers; install -d -o steamos -g steamos /home/steamos/.config "$C"
	# no user manager needed for the cgroups, and the C overlay program: the kernel's own refuses a user namespace
	printf '[engine]\ncgroup_manager = "cgroupfs"\nevents_logger = "file"\n[containers]\nlog_driver = "k8s-file"\n' > "$C/containers.conf"
	printf '[storage]\ndriver = "overlay"\n[storage.options.overlay]\nmount_program = "/usr/bin/fuse-overlayfs"\n' > "$C/storage.conf"
	chown steamos:steamos "$C"/*.conf
	;;
remove)
	rm -f $RULES; rm -rf /usr/share/guestos/android
	rm -f /home/steamos/.config/containers/{containers,storage}.conf
	# only what the installation added
	pacman -Q | cut -d' ' -f1 | grep -vxFf <(cut -d' ' -f1 /userdata/lepton-prep.before) | xargs -r pacman -Rns --noconfirm
	;;
*) echo "usage: $0 install|remove" >&2; exit 2 ;;
esac
