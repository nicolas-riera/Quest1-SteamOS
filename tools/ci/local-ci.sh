#!/bin/bash
# local-ci.sh: run a GitHub workflow of this repository on the PC, in a throwaway Ubuntu 24.04 (the release of
# GitHub's ubuntu-24.04 runner) made as a WSL distribution for the run and deleted at the end, whatever happens.
# Windows + WSL 2, from Git Bash. See tools/ci/README.md.
#
#   tools/ci/local-ci.sh [-e pull_request|push] [-b BASE] WORKFLOW [JOB ...]
#     WORKFLOW  pr-checks or prebuilt (or a path to a .yml)
#     JOB       only these jobs (default: all; the arm64 jobs can't run on the PC: name the others)
#     -e        the event to play (default pull_request: HEAD merged into BASE, as GitHub checks a pull request)
#     -b        BASE (default: the branch's upstream, else origin/main)
#   CI_ROOTFS=FILE  use this Ubuntu WSL root file system instead of downloading it (it is not deleted)
#
# Only committed work is run (a git bundle of HEAD and BASE). Nothing stays: the distribution is unregistered and its
# folder deleted on exit (also on Ctrl-C or an error), then checked gone.
set -euo pipefail
export MSYS_NO_PATHCONV=1

EVENT=pull_request BASE=
while getopts "e:b:" o; do
	case $o in
	e) EVENT=$OPTARG ;;
	b) BASE=$OPTARG ;;
	*) sed -n 2,14p "$0"; exit 2 ;;
	esac
done
shift $((OPTIND - 1))
[ $# -ge 1 ] || { sed -n 2,14p "$0"; exit 2; }
WF=$1; shift
REPO=$(git rev-parse --show-toplevel)
case $WF in *.yml) ;; *) WF=$REPO/.github/workflows/$WF.yml ;; esac
[ -f "$WF" ] || { echo "no workflow $WF"; exit 2; }
[ -n "$BASE" ] || BASE=$(git rev-parse --abbrev-ref --symbolic-full-name '@{upstream}' 2>/dev/null || echo origin/main)
BASE_SHA=$(git rev-parse "$BASE^{commit}") HEAD_SHA=$(git rev-parse HEAD)
command -v wsl.exe >/dev/null || { echo "needs WSL (wsl.exe)"; exit 2; }

ROOTFS_URL=https://cloud-images.ubuntu.com/wsl/releases/24.04/current
ROOTFS_NAME=ubuntu-noble-wsl-amd64-24.04lts.rootfs.tar.gz
NAME=q1ci-$$-$RANDOM
T=$(cygpath -m "$(mktemp -d "$(cygpath -u "${TMP:-/tmp}")/q1ci.XXXXXX")")
win() { cygpath -w "$1"; }
distros() { wsl.exe -l -q 2>/dev/null | tr -d '\0\r'; }

cleanup() {
	rc=$?
	trap - EXIT INT TERM
	echo "local-ci: deleting the throwaway distribution $NAME and $T"
	if distros | grep -qx "$NAME"; then
		wsl.exe --terminate "$NAME" >/dev/null 2>&1 || true
		wsl.exe --unregister "$NAME" >/dev/null 2>&1 || true
	fi
	rm -rf "$T"
	if distros | grep -qx "$NAME" || [ -e "$T" ]; then
		echo "local-ci: WARNING: $NAME or $T is still there: wsl --unregister $NAME; rm -rf $T"
		rc=1
	else
		echo "local-ci: nothing left"
	fi
	exit $rc
}
trap cleanup EXIT
trap 'exit 130' INT TERM

echo "local-ci: $(basename "$WF") as $EVENT, $BASE (${BASE_SHA:0:7}) <- HEAD (${HEAD_SHA:0:7}), jobs: ${*:-all}"
if [ -n "${CI_ROOTFS:-}" ]; then
	ROOTFS=$CI_ROOTFS
else
	ROOTFS=$T/$ROOTFS_NAME
	curl -fsSL --retry 3 -o "$ROOTFS" "$ROOTFS_URL/$ROOTFS_NAME"
	(cd "$T" && curl -fsSL "$ROOTFS_URL/SHA256SUMS" | grep " \*\?$ROOTFS_NAME\$" | sha256sum -c --quiet -)
fi
wsl.exe --import "$NAME" "$(win "$T/distro")" "$(win "$ROOTFS")" --version 2 >/dev/null

# as GitHub's image: a user "runner" with sudo without a password, and the tools the workflows here take for granted
wsl.exe -d "$NAME" -u root -- bash -s <<'EOF'
set -e
export DEBIAN_FRONTEND=noninteractive
apt-get update -qq
apt-get install -y -qq --no-install-recommends python3 python3-pip python3-yaml git g++ make shellcheck jq curl \
	zstd sudo xz-utils unzip ca-certificates >/dev/null
useradd -m -s /bin/bash runner
echo 'runner ALL=(ALL) NOPASSWD:ALL' > /etc/sudoers.d/runner
EOF

git -C "$REPO" bundle create -q "$T/repo.bundle" HEAD "$BASE" 2>/dev/null || git -C "$REPO" bundle create "$T/repo.bundle" HEAD "$BASE"
cp "$REPO/tools/ci/miniact.py" "$WF" "$T/"
IN=$(wsl.exe -d "$NAME" -u runner --exec wslpath -a "$(cygpath -m "$T")" | tr -d "\r")
wsl.exe -d "$NAME" -u runner --cd /home/runner --exec bash -c 'cp "$1"/repo.bundle "$1"/miniact.py "$1"/*.yml ~/ && shift &&
	python3 ~/miniact.py --bundle ~/repo.bundle "$@"' _ "$IN" --workflow "/home/runner/$(basename "$WF")" \
	--event "$EVENT" --base "$BASE_SHA" --head "$HEAD_SHA" "$@"
