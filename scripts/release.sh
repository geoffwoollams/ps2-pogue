#!/bin/bash
# Build what a ps2-pogue release publishes into dist/<tag>/, and write downloads_ps2.txt for it.
# usage: scripts/release.sh [--no-arm64] <tag>    on a clean checkout, tagged <tag>
# Then publish dist/<tag>/* as the GitHub release <tag> and commit downloads_ps2.txt.
set -euo pipefail
cd "$(dirname "$0")/.."
arm64=1; [ "${1:-}" != --no-arm64 ] || { arm64=; shift; }
arches="x86_64${arm64:+ aarch64}"
tag=$1 out=dist/$1
[ "$(git describe --tags --always --dirty)" = "$tag" ] || { echo "not a clean checkout of $tag" >&2; exit 1; }
[ -x upstream/pogue-overlay/update/release_deltas.py ] || { echo "upstream/pogue-overlay is too old: it has no update/release_deltas.py" >&2; exit 1; }
upstream/pogue-overlay/update/release_deltas.py --check || exit 1
scripts/prepare.sh
scripts/build.sh $arches
# for resolving crash reports later
program() { find "$1" -name ps2-pogue -type f -perm -u+x; }
scripts/keep-unstripped.sh "$tag" "$(program build/release)=ps2-pogue=dist/ps2-pogue/ps2-pogue" \
    ${arm64:+"$(program build/release-aarch64)=aarch64/ps2-pogue=dist/aarch64/ps2-pogue/ps2-pogue"}
work=$(mktemp -d)
trap 'rm -rf "${work:?}"' EXIT
mkdir -p "$out" "$work/source"
pack() { # <folder> <archive>
    tar -C "$1" --owner=0 --group=0 --mtime=@0 --sort=name -cJf "$2" .
}
for arch in $arches; do
    from=dist/ps2-pogue; [ $arch = x86_64 ] || from=dist/$arch/ps2-pogue
    mkdir "$work/$arch"
    cp -r $from/. LICENSE NOTICE "$work/$arch/"
    scripts/licences.sh "$tag" $arch > "$work/$arch/THIRD-PARTY"
    pack "$work/$arch" "$out/ps2-pogue-$arch.tar.xz"
done
# The source as it was built, all of it: the repository has everything but the container's packages
git archive --prefix="ps2-pogue-$tag/" "$tag" | tar -C "$work/source" -xf -
echo "$tag" > "$work/source/ps2-pogue-$tag/VERSION"
pack "$work/source" "$out/ps2-pogue-source.tar.xz"
entry() { echo "$1 $tag $(sha256sum "$out/$2" | cut -d' ' -f1) 0 https://github.com/geoffwoollams/ps2-pogue/releases/download/$tag/$2"; }
{
    sed -n '1,/^# ---- entries/p' downloads_ps2.txt
    echo
    entry runtime ps2-pogue-x86_64.tar.xz
    [ -z "$arm64" ] || entry runtime/arm64 ps2-pogue-aarch64.tar.xz
    grep '^patches ' downloads_ps2.txt
} > "$work/list"
# the deltas from the release before, SHA256SUMS, and the list's lines about what is in each .xz
upstream/pogue-overlay/update/release_deltas.py ps2-pogue "$tag" "$out" ps2-pogue-x86_64.tar.xz ${arm64:+ps2-pogue-aarch64.tar.xz} --list "$work/list"
cp "$work/list" downloads_ps2.txt
ls -l "$out"
