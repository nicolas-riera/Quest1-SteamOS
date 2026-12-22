#!/bin/sh
# Make the `prebuilt` branch the installer downloads our binaries from (installer/sources.json "prebuilt",
# app/install.go): one commit holding native-arm64.tar.zst (tools/build-native.sh), boot-native-holo.img and
# installer.img (tools/build-boot.sh), tree.zip (the source tree of the commit), and manifest.json with each file's size and
# sha256 and the source commit. Headsets update from it (installer/update.py): what is published here is what they get.
# The branch has no history: each run replaces it with a single new commit, so old binaries don't pile up in the
# repository. Nothing is pushed: `git push --force <remote> prebuilt` publishes it.
# GitHub refuses files over 100 MB in a push: the script stops before committing one.
# usage: tools/publish-prebuilt.sh <dir with the three files> [source commit, default HEAD]
set -e
DIR=$(cd "$1" && pwd)
REPO=$(cd "$(dirname "$0")/.." && pwd)
SRC=$(git -C "$REPO" rev-parse "${2:-HEAD}")
FILES="native-arm64.tar.zst boot-native-holo.img installer.img"
for f in $FILES; do
	[ -f "$DIR/$f" ] || { echo "missing $DIR/$f"; exit 1; }
	s=$(wc -c < "$DIR/$f")
	[ "$s" -lt 100000000 ] || { echo "$f is $s bytes: over GitHub's 100 MB limit"; exit 1; }
done
WT=$(mktemp -d)
trap 'git -C "$REPO" worktree remove --force "$WT" 2>/dev/null; rm -rf "$WT"' EXIT
git -C "$REPO" worktree add -q --detach "$WT"
TREE=$(mktemp -d)
trap 'git -C "$REPO" worktree remove --force "$WT" 2>/dev/null; rm -rf "$WT" "$TREE"' EXIT
git -C "$REPO" archive --format=zip --prefix=repo/ -o "$TREE/tree.zip" "$SRC"
cd "$WT"
git checkout -q --orphan prebuilt-new
git rm -rq --cached . && git clean -qfdx && find . -mindepth 1 -maxdepth 1 ! -name .git -exec rm -rf {} +
{
	printf '{\n  "commit": "%s",\n  "files": {' "$SRC"
	sep=
	for f in $FILES tree.zip; do
		if [ "$f" = tree.zip ]; then cp "$TREE/$f" .; else cp "$DIR/$f" .; fi
		printf '%s\n    "%s": {"size": %s, "sha256": "%s"}' "$sep" "$f" "$(wc -c < "$f" | tr -d ' ')" \
			"$(sha256sum "$f" | cut -d' ' -f1)"
		sep=,
	done
	printf '\n  }\n}\n'
} > manifest.json
cat > README.md <<EOF
# Prebuilt binaries

Built from commit $SRC of the main branch by \`tools/build-native.sh\` (native-arm64.tar.zst) and
\`tools/build-boot.sh\` (boot-native-holo.img, installer.img), with that commit's source tree (tree.zip). The installer
and the headsets' updates download them and check them against \`manifest.json\`. This branch is replaced by each new build (\`tools/publish-prebuilt.sh\`).
EOF
git add -A
git commit -q -m "Prebuilt binaries from $SRC" -m "Co-Authored-By: Claude Opus 5.6 <noreply@anthropic.com>"
git -C "$REPO" branch -f prebuilt prebuilt-new
git checkout -q --detach && git branch -q -D prebuilt-new
echo "prebuilt -> $(git -C "$REPO" rev-parse --short prebuilt) (from ${SRC%"${SRC#???????}"}); publish with: git push --force <remote> prebuilt"
cat manifest.json
