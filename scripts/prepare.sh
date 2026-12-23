#!/bin/bash
# Lay copies of upstream/pcsx2 and upstream/armsx2 into build/, with patches/ over them. Changes made there that aren't
# in a patch are lost. scripts/build.sh does this if there is no copy yet, or upstream.txt or a patch is newer.
set -euo pipefail
cd "$(dirname "$0")/.."
mkdir -p build
new=$(mktemp -d "$PWD/build/new.XXXXXX")
trap 'rm -rf "${new:?}"' EXIT
for core in pcsx2 armsx2; do
    cp -r upstream/$core "$new/$core"
    for p in patches/$core/*.patch; do
        [ -e "$p" ] || continue
        echo "== $p"
        # (as in a folder of its own: git apply passes over files outside the repository it is in without a word)
        GIT_CEILING_DIRECTORIES=$new git -C "$new/$core" apply --whitespace=nowarn "$PWD/$p"
    done
    # only files that changed, so that what is built from the others stays
    rsync -rlEc --delete "$new/$core/" build/$core/
done
touch build/prepared
