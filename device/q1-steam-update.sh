#!/bin/sh
# q1-steam-update [PACKAGE_DIR]: whether the Steam client downloaded an update that is ready to install: prints its version
# and exits 0, or exits 1.
#
# Steam installs a downloaded update at its next start, but not with -skipinitialbootstrap, which a fresh install needs to
# start offline (holo-steam-session.sh): from 2026-11-21 to 2026-12-17 updates were downloaded and never installed, and
# the client kept asking for a restart (issue #108). steam-q1 leaves the flag out for the starts where this says yes.
# Ready means every package of the new manifest is there with its size: with one missing and no network, Steam would stop
# at "Steam needs to be online to update".
cd "${1:-$HOME/.local/share/Steam/package}" 2>/dev/null || exit 1
read -r branch < beta 2>/dev/null
new=steam_client_${branch:+${branch}_}linuxarm64 # <branch>.manifest: the installed one
[ -s "$new" ] || exit 1
version() { [ -f "$1" ] && awk -F'"' '$2 == "version" {print $4; exit}' "$1"; }
v=$(version "$new")
case "$v" in '' | *[!0-9]*) exit 1 ;; esac
have=$(version "$new.manifest")
[ "$v" -gt "${have:-0}" ] 2>/dev/null || exit 1
# one package a block: its compressed file when it has one (the name ends with the size), else the plain zip
awk -F'"' '
	$2 == "file" {f = $4; z = ""; s = ""}
	$2 == "size" {s = $4}
	$2 == "zipvz" {z = $4}
	/^[ \t]*}/ && f {if (z) {n = split(z, p, "_"); print p[n], z} else print s, f; f = ""}
' "$new" | {
	n=0
	while read -r size file; do
		[ "$(stat -c %s "$file" 2>/dev/null)" = "$size" ] || exit 1
		n=$((n + 1))
	done
	[ $n -gt 0 ]
} || exit 1
echo "$v"
