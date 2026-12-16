#!/bin/sh
# Fetch only the parts of Wine this project builds: a blobless, sparse checkout of
# programs/cmd (+ tests), the programs built in as applets, include/ and the license, at one commit.
#
# Usage: scripts/fetch-upstream.sh [COMMIT]   default: the commit in ./WINE_COMMIT; "latest" = master tip
# Environment: UPSTREAM (checkout dir, default ./upstream), WINE_REPO (default wine-mirror/wine)
set -eu

root=$(cd "$(dirname "$0")/.." && pwd)
dir=${UPSTREAM:-$root/upstream}
repo=${WINE_REPO:-https://github.com/wine-mirror/wine.git}
want=${1:-$(cat "$root/WINE_COMMIT")}

if [ ! -d "$dir/.git" ]; then
  git -c core.autocrlf=false clone --filter=blob:none --no-checkout --sparse "$repo" "$dir"
fi
# The patches and the tests' expected output are LF: never let a Windows git convert them.
git -C "$dir" config core.autocrlf false
git -C "$dir" config core.eol lf
git -C "$dir" sparse-checkout set --no-cone \
  /COPYING.LIB /include/ /programs/cmd/ /programs/start/ /programs/attrib/ \
  /programs/find/ /programs/findstr/ /programs/xcopy/ /programs/where/ /programs/timeout/ /programs/fc/ /programs/reg/
if [ "$want" = latest ]; then
  git -C "$dir" fetch --filter=blob:none origin master
  want=$(git -C "$dir" rev-parse FETCH_HEAD)
else
  git -C "$dir" cat-file -e "$want^{commit}" 2>/dev/null ||
    git -C "$dir" fetch --filter=blob:none origin "$want"
fi
git -C "$dir" -c advice.detachedHead=false checkout --quiet "$want"
echo "fetch-upstream: $dir at $(git -C "$dir" rev-parse HEAD)"
