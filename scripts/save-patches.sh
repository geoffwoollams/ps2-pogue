#!/bin/bash
# Write the changes made in build/pcsx2 and build/armsx2 back to patches/ (scripts/prepare.sh throws them away otherwise).
set -euo pipefail
cd "$(dirname "$0")/.."
# upstream/ in repositories that are gone again after this, to compare with
work=$(mktemp -d)
trap 'rm -rf "${work:?}"' EXIT
export GIT_CONFIG_GLOBAL=/dev/null GIT_CONFIG_SYSTEM=/dev/null
start() { # CORE
    core=$1
    export GIT_DIR=$work/$core
    git init -q --bare "$GIT_DIR"
    echo '* -text' > "$GIT_DIR/info/attributes"
    git --work-tree=upstream/$core add -Af
    git --work-tree=build/$core add -AfN
}
changes() { git --work-tree="$PWD/build/$core" -C build/$core -c core.abbrev=10 diff --no-color "$@"; }
save() { # <patch> <path>...
    changes -- "${@:2}" > "patches/$core/$1"
}
finish() { # nothing left out
    local left
    left=$(comm -23 <(changes --name-only | sort) <(cat patches/$core/*.patch 2> /dev/null | sed -n 's|^diff --git a/.* b/||p' | sort))
    [ -z "$left" ] || { echo "in no patch: $left" >&2; exit 1; }
}
for each in pcsx2 armsx2; do
    start $each
    save 01-picture-under-title-bar.patch pcsx2/GS/Renderers/Common/GSRenderer.cpp
    # (armsx2 gives each its own name already)
    [ $each = armsx2 ] || save 02-several-at-once.patch pcsx2/GS/GS.cpp
    save 03-numbers-in-patches.patch pcsx2/Patch.cpp
    [ $each = armsx2 ] || save 04-less-waiting.patch pcsx2/VMManager.cpp pcsx2/GS/Renderers/Vulkan/VKShaderCache.cpp
    save 05-damaged-disc-images.patch pcsx2/CDVD/CsoFileReader.{cpp,h} pcsx2/CDVD/ChdFileReader.cpp pcsx2/CDVD/ThreadedFileReader.cpp 3rdparty/libchdr/src/libchdr_chd.c
    save 06-index-of-its-own.patch pcsx2/CDVD/GzippedFileReader.cpp
    save 07-closing-the-network.patch pcsx2/DEV9/pcap_io.h
    # PCSX2's own fixes from after this version
    [ $each = armsx2 ] || save 08-damaged-data.patch pcsx2/Vif_Unpack.cpp pcsx2/SIO/Memcard/MemoryCard{Protocol,Folder}.cpp pcsx2/GS/GSLocalMemoryMultiISA.cpp \
        pcsx2/GS/Renderers/HW/GSTextureReplacementLoaders.cpp pcsx2/Elfheader.cpp pcsx2/CDVD/Ps1CD.{cpp,h}
    [ $each = armsx2 ] || save 09-vector-thread.patch pcsx2/MTVU.cpp
    finish
done
touch build/prepared
