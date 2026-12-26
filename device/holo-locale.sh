#!/bin/sh
# The system's languages: glibc's locales, which Holo's root comes without. LANG was en_US.UTF-8 and only C.utf8 existed:
#  - SteamVR's pages (vrwebhelper) ask for a locale by its name now and then in their graphics process, and the C++ library
#    ends a program that asks for one that is not there. Four such ends in two minutes, and Chromium went on without the GPU
#    until SteamVR restarted (2026-12-26, #195);
#  - the desktop (Plasma sets the user's language) and its apps fell back to C: no accents in some, American dates.
# Those of the languages Steam has. 80 s on the headset, so our archive has them made (tools/build-native.sh runs this with
# Q1_LOCALE_ROOT) and this finds nothing left to do; it makes what a build by hand lacks.
# Run as root: sh holo-locale.sh install
set -e
[ "$1" = install ] || { echo "usage: $0 install" >&2; exit 2; }
L=${Q1_LOCALE_ROOT:-}
LIST="en_US ar_SA bg_BG cs_CZ da_DK de_DE el_GR en_GB es_ES es_MX fi_FI fr_FR hu_HU id_ID it_IT ja_JP ko_KR nb_NO nl_NL
	pl_PL pt_BR pt_PT ro_RO ru_RU sv_SE th_TH tr_TR uk_UA vi_VN zh_CN zh_TW"
# locale-gen's list too: pacman runs it at an update of glibc, which makes the archive anew
mkdir -p "$L/etc" "$L/usr/lib/locale"
for l in $LIST; do echo "$l.UTF-8 UTF-8"; done > "$L/etc/locale.gen"

have=$(localedef ${L:+--prefix="$L"} --list-archive 2>/dev/null || true)
W=$(mktemp -d)
trap 'rm -rf "$W"' EXIT
# 2 to 6 s each on the headset: four at a time into folders, then all in the archive (2 MB for each if they stayed apart)
for l in $LIST; do
	echo "$have" | grep -qx "$l.utf8" || echo "$l"
done | xargs -r -P4 -I{} sh -c 'nice -n 10 localedef --no-archive -c -i {} -f UTF-8 "$1/{}.UTF-8" >/dev/null 2>&1 || :' sh "$W"
for d in "$W"/*; do
	[ -s "$d/LC_CTYPE" ] || continue
	localedef ${L:+--prefix="$L"} --add-to-archive "$d" >/dev/null
done
have=$(localedef ${L:+--prefix="$L"} --list-archive)
for l in $LIST; do
	echo "$have" | grep -qx "$l.utf8" || { echo "holo-locale: $l.UTF-8 could not be made" >&2; [ $l != en_US ] || exit 1; }
done
