#!/bin/bash
# scenarios.sh USERDATA.raw PACKED NEXT IMAGE.vm WORK: an update of an installed system in the virtual machine (vm.py), as root:
#   1. quest1-update makes the next version while the power is cut CUTS times (3), then to its end;
#   2. that version starts, cannot run well (SteamVR and Meta's services need the headset): the one before comes back by itself;
#   3. the same version, found good: it is kept over a restart, and `quest1-update rollback` goes back.
# Beside it, the kernel alone: the USB cable pulled while its network sends (unplug.sh), control groups notified while their inodes are freed (notify.sh),
# 32-bit code inside a 64-bit process (a32run.sh), folders read while files come and go in them (readdir.sh), what FEX needs, all of it or
# nothing (fexcheck.sh).
# USERDATA.raw: a file installed by installer/update.py fresh; PACKED, NEXT: folders of releases.py pack, the installed version
# and the next one. Logs in WORK. Needs qemu-system-aarch64, qemu-img, sgdisk, losetup.
set -euo pipefail
RAW=$1 PACKED=$2 NEXT=$3 KERNEL=$4 W=$5
HERE=$(cd "$(dirname "$0")" && pwd); TREE=$HERE/../..
PORT=${PORT:-8124}; CUTS=${CUTS:-3}
mkdir -p "$W/share"
id=$(python3 -c 'import json,sys; print(json.load(open(sys.argv[1]))["commit"][:7])' "$NEXT/manifest.json")
python3 "$HERE/vm.py" disk "$W/base.raw" "$RAW" "$PACKED/boot-native-holo.img"
python3 "$HERE/vm.py" initrd "$W/rd.gz" "$PACKED/boot-native-holo.img" --tree "$TREE"
python3 -m http.server "$PORT" --bind 127.0.0.1 -d "$NEXT" >"$W/http.log" 2>&1 &
HTTP=$!; trap 'kill $HTTP 2>/dev/null || true' EXIT

# These, the kernel alone, beside the update: what they say comes at the end.
(rc=0; "$HERE/unplug.sh" "$KERNEL" "$W" || rc=1; "$HERE/notify.sh" "$KERNEL" "$W" || rc=1; "$HERE/a32run.sh" "$KERNEL" "$W" || rc=1
	"$HERE/readdir.sh" "$KERNEL" "$W" || rc=1; "$HERE/fexcheck.sh" "$KERNEL" "$W" || rc=1; exit $rc) >"$W/kernel.txt" 2>&1 &
ALONE=$!

over() { qemu-img create -q -f qcow2 -b "$1" -F "$2" "$3"; }
# vm NAME DISK TIMEOUT [JOB] : one start; its console in WORK/NAME.log (a folder of its own to share: two run at once)
vm() {
	local job=(--append q1hurry); [ -z "${4:-}" ] || { mkdir -p "$W/share-$1"; job=(--job "$4" --share "$W/share-$1"); }
	python3 "$HERE/vm.py" run "$2" --kernel "$KERNEL" --initrd "$W/rd.gz" --log "$W/$1.log" --timeout "$3" "${job[@]}" ||
		fail "$1: still running after $3 s"
}
fail() { echo "FAILED $1"; for l in "$W"/*.log; do echo "--- $l"; tail -n 40 "$l"; done; exit 1; }
want() { grep -a -q -- "$2" "$W/$1.log" || fail "$1: no \"$2\" on the console"; echo "ok  $3"; }

cat > "$W/update.sh" <<JOB
# (a cut right after the end: the next start is the new version's, there is nothing left to do)
case \$(cat /run/quest1-root) in *-$id) echo "UPDATE DONE"; exit 0 ;; esac
quest1-update install --base http://10.0.2.2:$PORT/ && quest1-update status && echo "UPDATE DONE"
JOB
cat > "$W/tell.sh" <<'JOB'
echo "NOW IN $(cat /run/quest1-root)"; quest1-update status
JOB
cat > "$W/keep.sh" <<'JOB'
cd /usr/lib/quest1/repo/installer && python3 - <<'PY'
import types, update
with update.mounted(types.SimpleNamespace(top=None, device=None)) as sr:
    update.keep(sr, sr.running())
PY
echo "KEPT $(cat /run/quest1-root)"
JOB
cat > "$W/back.sh" <<'JOB'
echo "NOW IN $(cat /run/quest1-root)"; quest1-update rollback && echo "GOING BACK"
JOB

over "$W/base.raw" raw "$W/updated.qcow2"
python3 "$HERE/vm.py" cuts "$W/updated.qcow2" --kernel "$KERNEL" --initrd "$W/rd.gz" --log "$W/update.log" --job "$W/update.sh" \
	--share "$W/share" --times "$CUTS" --first "${FIRST:-20}" --last "${LAST:-150}" --timeout 3000 || fail "update: did not end"
want update "UPDATE DONE" "an update with the power cut up to $CUTS times"

# the two ways it can go from there, at the same time, each on a disk of its own over the updated one
bad() {
	over "$W/updated.qcow2" qcow2 "$W/bad.qcow2"
	vm trial "$W/bad.qcow2" 2400
	want trial "version 2-$id" "the new version starts"
	vm after "$W/bad.qcow2" 900 "$W/tell.sh"
	want after "NOW IN 1-" "it did not run well: the version before is back"
	want after "2-$id was not kept" "and the reason is written down"
}
good() {
	over "$W/updated.qcow2" qcow2 "$W/good.qcow2"
	vm keep "$W/good.qcow2" 900 "$W/keep.sh"
	want keep "KEPT 2-$id" "a version that runs well is kept"
	vm back "$W/good.qcow2" 900 "$W/back.sh"
	want back "NOW IN 2-$id" "it is still the one after a restart"
	want back "GOING BACK" "going back is accepted"
	vm back2 "$W/good.qcow2" 900 "$W/tell.sh"
	want back2 "NOW IN 1-" "and gives the version before"
}
(bad) >"$W/bad.txt" 2>&1 & BAD=$!
(good) >"$W/good.txt" 2>&1 & GOOD=$!
rc=0
wait $ALONE || rc=1
wait $BAD || rc=1
wait $GOOD || rc=1
cat "$W/kernel.txt" "$W/bad.txt" "$W/good.txt"
[ $rc = 0 ] || exit 1
echo "ALL SCENARIOS PASSED"
