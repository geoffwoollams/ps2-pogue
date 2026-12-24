#!/bin/bash
# Print the licences of everything linked into ps2-pogue or built into it: a release's THIRD-PARTY.
# usage: scripts/licences.sh TAG [x86_64|aarch64] [fast]    after scripts/build.sh
# Fails if one is missing. Adding a library: a line that shows its licence below, and its folder in "known".
set -euo pipefail
cd "$(dirname "$0")/.."
arch=${2:-x86_64} build=build/${3:-release}
if [ "$arch" = aarch64 ]; then core=armsx2 build+=-aarch64 image=ps2-pogue-build-arm64; else core=pcsx2 image=ps2-pogue-build; fi
third=upstream/$core/3rdparty
# From the container, all at once: its libraries' licences, and which files went into the build
work=$(mktemp -d)
trap 'rm -rf "${work:?}"' EXIT
docker run --rm --init --network none -v "$PWD:$PWD:ro" -w "$PWD/$build" "$image" bash -c '
    ninja -t deps > /tmp/deps && tar -chf - /tmp/deps /usr/share/licences /usr/share/doc/libstdc++-14-dev/copyright 2> /dev/null' | tar -C "$work" -xf -
show() {
    local text; text=$(cat)
    [ -n "$text" ] || { echo "nothing to show for $1" >&2; exit 1; }
    printf '\n======== %s\n\n%s\n' "$1" "$text"
}
comment() { awk '/\/\*/ {on = 1} on {print} /\*\// {if (on) exit}' "$1"; } # a file's first comment
image() { cat "$work$1"; }

echo "What is in ps2-pogue besides its own code, and the licences it comes under. ps2-pogue is under the GNU General Public
License, version 3 or later (LICENSE), with the additional term in NOTICE. What it is built around is under the same licence without that
term. The source of all of it, as it is built here, is ps2-pogue-source.tar.xz in the same release, and https://github.com/geoffwoollams/ps2-pogue at $1.

It has no BIOS in it, and no game patches."
printf '\n======== PCSX2\n\nCopyright 2002-2026 PCSX2 Dev Team. The list of games (resources/GameIndex.yaml) and the shaders (resources/shaders)
are parts of it, under the same licence.\nhttps://github.com/PCSX2/pcsx2, under the GNU General Public License, version 3 or later (LICENSE).\n'
if [ $core = armsx2 ]; then
    printf '\n======== ARMSX2\n\nThis is the program for ARM64. It is built around ARMSX2, a fork of PCSX2 with recompilers for ARM64.
Copyright 2026 ARMSX2 Contributors, ARMSX2 Dev Team, yaps2 Dev Team, PCSX2x6 contributors, EmuCoreX contributors, Eden Emulator Project, lsfg-vk, isztld and others, as its files say.
https://github.com/ARMSX2/ARMSX2, under the GNU General Public License, version 3 or later (LICENSE).\n'
    show "VIXL: LICENCE" < $third/vixl/LICENCE
    show "RapidJSON: license.txt" < $third/rapidjson/license.txt
    { sed -n 4p upstream/armsx2/bin/resources/shaders/vulkan/sgsr.glsl | grep -q BSD-3-Clause; sed -n 3p upstream/armsx2/bin/resources/shaders/vulkan/sgsr.glsl
      echo; cat licences/bsd-3-clause.txt; } | show "Snapdragon Game Super Resolution (resources/shaders/vulkan/sgsr.glsl)"
    { sed -n 's/^ \* SPDX-FileCopyrightText: //p' upstream/armsx2/pcsx2/GS/DriverReport/mali_kbase_probe.c | sed 's/^/Copyright /'; echo; sed -n '/^Permission is hereby/,/SOFTWARE\.$/p' $third/fmt/LICENSE | head -20; } |
        show "mali_kbase_probe.c: MIT"
fi
{ sed -n 1,3p $third/ccc/src/ccc/ast.h; sed -n '/^Permission is hereby/,/SOFTWARE\.$/p' $third/fmt/LICENSE | head -20; } | show "Chaos Compiler Collection: MIT"
show "cpuinfo: LICENSE" < $third/cpuinfo/LICENSE
{ echo "The GNU C++ demangler, by the Free Software Foundation, under the GNU General Public and Lesser General Public Licenses."
  comment $third/demangler/src/cp-demangle.c; } | show "demangler: cp-demangle.c"
show "demangler: DemanglerLicenseLGPL.txt" < $third/demangler/DemanglerLicenseLGPL.txt
show "discord-rpc (only its header): LICENSE" < $third/discord-rpc/LICENSE
show "fast_float: LICENSE-MIT" < $third/fast_float/LICENSE-MIT
show "fmt: LICENSE" < $third/fmt/LICENSE
sed -n 1,2p $third/freesurround/src/FreeSurroundDecoder.cpp | show "FreeSurround, under the GNU General Public License, version 2 or later"
comment $third/freesurround/src/kiss_fft.cpp | show "KISS FFT (in FreeSurround): kiss_fft.cpp"
{ comment $third/glad/src/gl.c; comment $third/glad/include/KHR/khrplatform.h; } | show "glad: gl.c, khrplatform.h"
show "Dear ImGui, with its built-in font, ProggyClean (MIT, Tristan Grimmer): LICENSE.txt" < $third/imgui/LICENSE.txt
show "libchdr: LICENSE.txt" < $third/libchdr/LICENSE.txt
show "libzip: LICENSE" < $third/libzip/LICENSE
show "lzma: LICENSE.txt" < $third/lzma/LICENSE.txt
show "simpleini: LICENCE.txt" < $third/simpleini/LICENCE.txt
show "SoundTouch: COPYING.TXT" < $third/soundtouch/COPYING.TXT
show "Vulkan headers and Vulkan Memory Allocator: LICENSE.md" < $third/vulkan/LICENSE.md
[ $core = armsx2 ] || show "xbyak: xbyak.h" < <(comment $third/xbyak/xbyak/xbyak.h; echo "New BSD License (https://opensource.org/licenses/BSD-3-Clause)")
comment $third/include/xxhash.h | show "xxHash: xxhash.h"
comment $third/include/pcap/pcap.h | show "libpcap (only its headers): pcap.h"
[ $core = armsx2 ] || show "Zydis: LICENSE" < $third/zydis/LICENSE
grep -q "SDL3-3\.4\.14\.tar" docker/Dockerfile || { echo "licences/sdl3.txt is of another SDL" >&2; exit 1; }
cat licences/sdl3.txt
for l in libpng-1.6.51/LICENSE lz4-1.10.0/lib/LICENSE zstd-1.5.7/LICENSE rapidyaml-0.12.1-src/LICENSE.txt \
    shaderc-2025.4/LICENSE shaderc-2025.4/third_party/glslang/LICENSE.txt shaderc-2025.4/third_party/spirv-headers/LICENSE \
    shaderc-2025.4/third_party/spirv-tools/LICENSE; do
    image /usr/share/licences/$l | show "$(basename "$(dirname "${l/\/lib\//\/}")"): $(basename $l)"
done
show "pogue-overlay: THIRD-PARTY.md" < upstream/pogue-overlay/THIRD-PARTY.md
show "pogue-overlay: COPYING.LIB" < upstream/pogue-overlay/COPYING.LIB
show "pogue-overlay: NOTICE" < upstream/pogue-overlay/NOTICE
image /usr/share/doc/libstdc++-14-dev/copyright | show "libstdc++: copyright"

# everything that went into the build is shown above
known=' ccc cpuinfo demangler discord-rpc fast_float fmt freesurround glad imgui include libchdr libzip lzma simpleini soundtouch vulkan xbyak zydis '
[ $core = pcsx2 ] || known+='rapidjson rapidyaml vixl '
used=$(grep -oP "$core/3rdparty/\K[^/ ]+(?=/)" "$work/tmp/deps" | sort -u)
[ -n "$used" ]
for d in $used; do [[ $known == *" $d "* ]] || { echo "no licence listed for $d" >&2; exit 1; }; done
for c in upstream/crates/*/; do
    c=$(basename "$c")
    grep -qF "| ${c%-*} | ${c##*-} |" upstream/pogue-overlay/THIRD-PARTY.md || { echo "no licence listed for the crate $c" >&2; exit 1; }
done
if grep -rIlE 'CC[- ]BY-NC|NonCommercial' upstream >&2; then echo "code under a licence the GPL doesn't allow" >&2; exit 1; fi
