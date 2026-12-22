# Which version of the system to boot, and its root put together (sourced by initrd/init and by the tests; busybox sh).
# docs/updates.md explains the layout. On the file system T:
#   quest1/roots/<id>/    a whole version: /usr, /etc, /opt... (.complete: it was finished)
#   quest1/boot/default   the version to boot; previous: the one before it
#   quest1/boot/try       "<id> <tries left> <slot or ->": a new version, booted at most that many times until it
#                         confirms itself (quest1-update confirm); then default again, and boot/failed says why
#   quest1/boot/last      the version whose own files in the shared folders (its seed) are in place
#   home root var data srv...   shared by all versions
# A system from the first installer is one version called "legacy": /usr, /etc... at the top of T.
# Every write is a new file renamed over the old one, between two syncs: a power cut leaves the old or the new state.

q1_put() { # file text
	echo "$2" > "$1.new" && sync && mv -f "$1.new" "$1" && sync
}

q1_valid() { # T id
	case "$2" in
	legacy) [ -x "$1/usr/lib/systemd/systemd" ] ;;
	'' | *[!0-9a-z-]*) return 1 ;;
	*) [ -f "$1/quest1/roots/$2/.complete" ] && [ -x "$1/quest1/roots/$2/usr/lib/systemd/systemd" ] ;;
	esac
}

# Q1_ID: the version to boot, Q1_WHY: why this one. $2: the kernel's command line. Fails when there is none
q1_select() {
	Q1_ID= Q1_WHY=
	Q1_B=$1/quest1/boot
	if [ -f "$Q1_B/try" ]; then
		t_id= t_n= t_slot= t_bad=
		read -r t_id t_n t_slot < "$Q1_B/try" || true
		t_cur=
		for w in $2; do case "$w" in androidboot.slot_suffix=_*) t_cur=${w#*=_} ;; esac; done
		case "$t_n" in [1-9]) ;; *) t_bad="did not confirm itself" ;; esac
		q1_valid "$1" "$t_id" || t_bad="is not complete"
		# the bootloader gave up on the slot its boot image was written to and took the other one, the old image
		[ "${t_slot:--}" = - ] || [ -z "$t_cur" ] || [ "$t_slot" = "$t_cur" ] || t_bad="has a boot image that does not start"
		if [ -z "$t_bad" ]; then
			# when the count can't be written, it would be tried for ever: not tried at all
			if q1_put "$Q1_B/try" "$t_id $((t_n - 1)) ${t_slot:--}"; then
				Q1_ID=$t_id Q1_WHY="new version, try"
				return 0
			fi
		else
			q1_put "$Q1_B/failed" "$t_id $t_bad" && rm -f "$Q1_B/try"
		fi
	fi
	for p in default previous; do
		t_id=
		[ -f "$Q1_B/$p" ] && read -r t_id < "$Q1_B/$p"
		q1_valid "$1" "$t_id" && Q1_ID=$t_id Q1_WHY=$p && return 0
	done
	for d in $(ls "$1/quest1/roots" 2>/dev/null | sort -rn); do
		q1_valid "$1" "$d" && Q1_ID=$d Q1_WHY="only one left" && return 0
	done
	q1_valid "$1" legacy && Q1_ID=legacy Q1_WHY="first installer's layout" && return 0
	return 1
}

# The version's own copies of files in the shared folders (our libraries in /data, the boot logo in /var): put there when
# another version ran last. In the user's folders only what is missing, never over a file that is there. Each file is
# copied beside the old one, then renamed over it: a full disk or a power cut leaves the old one. When something could not
# be copied, it is tried again at the next boot
q1_seed() { # T id
	l_id=
	[ -f "$1/quest1/boot/last" ] && read -r l_id < "$1/quest1/boot/last"
	[ "$l_id" = "$2" ] && return 0
	[ -d "$1/quest1/boot" ] || return 0
	case "$2" in legacy) s=$1/quest1/legacy-seed ;; *) s=$1/quest1/roots/$2/usr/lib/quest1/seed ;; esac
	if [ -d "$s" ]; then
		(cd "$s" && find . -type d) | while IFS= read -r f; do
			[ -d "$1/$f" ] && continue
			mkdir "$1/$f" && chown "$(stat -c %u:%g "$s/$f")" "$1/$f" && chmod "$(stat -c %a "$s/$f")" "$1/$f"
		done
		(cd "$s" && find . ! -type d) | {
			bad=0
			while IFS= read -r f; do
				case "$f" in
				./var/* | ./data/*) [ -f "$1/$f" ] && [ ! -L "$1/$f" ] && [ ! -L "$s/$f" ] && cmp -s "$s/$f" "$1/$f" && continue ;;
				*) { [ -e "$1/$f" ] || [ -L "$1/$f" ]; } && continue ;;
				esac
				cp -a "$s/$f" "$1/$f.q1seed" && mv -f "$1/$f.q1seed" "$1/$f" || { rm -f "$1/$f.q1seed"; bad=1; }
			done
			[ $bad = 0 ]
		} || return 1
	fi
	sync && q1_put "$1/quest1/boot/last" "$2"
}

# T, mounted, becomes the root N with version $2; T itself stays reachable as /sysroot
q1_mount() { # T id N
	q1_seed "$1" "$2"
	if [ "$2" = legacy ]; then
		mount --move "$1" "$3"
		return
	fi
	r=$1/quest1/roots/$2
	mount --bind "$r" "$3" || return 1
	for d in $(cat "$r/usr/lib/quest1/shared" 2>/dev/null || echo home root var data srv); do
		mkdir -p "$1/$d" "$3/$d"
		mount --bind "$1/$d" "$3/$d" || return 1
	done
	# what is installed is part of a version, the rest of /var is not
	mkdir -p "$3/var/lib/pacman"
	mount --bind "$r/usr/lib/quest1/pacman" "$3/var/lib/pacman" || return 1
	mkdir -p "$3/sysroot"
	mount --move "$1" "$3/sysroot"
}
