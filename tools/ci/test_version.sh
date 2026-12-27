#!/bin/bash
# test_version.sh fetch|install: the first steps of full-image.yml's jobs that start from a new installation ("image" and "vm", which run at the same time).
#   fetch    the test version's files into $PRE, served on port 8123 as the releases page would, without its caches. When they are of the tested commit,
#            "candidate" says which files get the verdict; else this commit's sources are tested with that one's binaries, and there is no verdict.
#   install  update.py fresh into $RAW, a file of the size of the 64 GB model's userdata: only what is written takes room.
set -euo pipefail
OUT=${GITHUB_OUTPUT:-/dev/stdout} SUM=${GITHUB_STEP_SUMMARY:-/dev/stdout}
case ${1:-} in
fetch)
	python3 tools/ci/releases.py fetch test "$Q1/test"
	PB=$(jq -r .commit "$Q1/test/manifest.json") HEAD=$(git rev-parse HEAD)
	echo "### Whole system of $(git rev-parse --short HEAD) (${GITHUB_EVENT_NAME:-by hand})" >> "$SUM"
	if [ "$PB" = "$HEAD" ]; then
		mv "$Q1/test" "$PRE"
		echo "candidate=$(sha256sum "$PRE/manifest.json" | cut -d' ' -f1)" >> "$OUT"
	else
		msg="the test version is $PB, not $HEAD: this commit's sources are tested with that one's binaries, and no verdict is given"
		echo "::warning::$msg"; echo "$msg" >> "$SUM"
		python3 tools/ci/releases.py pack "$Q1/test" "$PRE"
	fi
	setsid nohup python3 -m http.server 8123 --bind 127.0.0.1 -d "$PRE" > "$Q1/http.log" 2>&1 & ;;
install)
	truncate -s 56092471296 "$RAW"
	LOOP=$(sudo losetup -f --show "$RAW")
	sudo python3 installer/update.py fresh --device "$LOOP" --accept-wipe --base http://127.0.0.1:8123/ | { grep -v '^@progress' || true; }
	sudo losetup -d "$LOOP"
	sync; echo "Storage used by the install: $(du -h "$RAW" | cut -f1)" | tee -a "$SUM"; df -h / ;;
*) echo "usage: $0 fetch|install" >&2; exit 2 ;;
esac
