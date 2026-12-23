#!/bin/bash
# Build dist/ps2-pogue/ (x86_64) and dist/aarch64/ps2-pogue/ (ARM64) in containers (docker/), so they run on glibc 2.35 and later.
# The x86_64 one is made around PCSX2, the ARM64 one around ARMSX2 (upstream.txt says why).
# The source is all here: only the containers' own packages are downloaded, once.
# usage: scripts/build.sh [--fast] [x86_64] [aarch64]    both, unless one is named
#   --fast leaves out link-time optimisation, for trying a change
# JOBS is how many files are compiled at once.
set -euo pipefail
cd "$(dirname "$0")/.."
lto=ON kind=release
if [ "${1:-}" = --fast ]; then lto=OFF kind=fast; shift; fi
[ $# -gt 0 ] || set -- x86_64 aarch64
for arch; do [[ $arch =~ ^(x86_64|aarch64)$ ]] || { echo "no such architecture: $arch" >&2; exit 2; }; done
version=$(cat VERSION 2>/dev/null || git describe --tags --always --dirty 2>/dev/null || echo dev)
[ -e build/prepared ] && [ -z "$(find patches upstream.txt -newer build/prepared)" ] || scripts/prepare.sh
docker build -q -t ps2-pogue-build docker >/dev/null
mkdir -p build/cargo
printf '[source.crates-io]\nreplace-with = "upstream"\n[source.upstream]\ndirectory = "%s"\n' "$PWD/upstream/crates" > build/cargo/config.toml
flags="-ffile-prefix-map=$PWD/="
for arch; do
    if [ "$arch" = x86_64 ]; then
        core=pcsx2 out=build/$kind dist=dist/ps2-pogue image=ps2-pogue-build strip=strip overlay=:
        more="-DDISABLE_ADVANCE_SIMD=ON"
    else
        core=armsx2 out=build/$kind-aarch64 dist=dist/aarch64/ps2-pogue image=ps2-pogue-build-arm64 strip=llvm-strip-21
        docker build -q -t $image docker/arm64 >/dev/null
        overlay="nice cargo build --locked --release --lib --target aarch64-unknown-linux-gnu ${JOBS:+-j$JOBS} --manifest-path upstream/pogue-overlay/core/Cargo.toml --target-dir $PWD/$out/cargo"
        more="-DCMAKE_TOOLCHAIN_FILE=/usr/local/aarch64/toolchain.cmake -DCMAKE_PREFIX_PATH=/usr/local/aarch64 -DPOGUE_OVERLAY_LIBRARY=$PWD/$out/cargo/aarch64-unknown-linux-gnu/release/libpogue_overlay.a"
    fi
    mkdir -p $out $dist
    docker run --rm --init --network none -u "$(id -u):$(id -g)" -e HOME=/tmp -e CARGO_HOME="$PWD/build/cargo" -e CARGO_NET_OFFLINE=true -e RUSTFLAGS="--remap-path-prefix=$PWD/=" \
        -v "$PWD:$PWD" -v "$PWD/upstream:$PWD/upstream:ro" -w "$PWD" $image bash -euo pipefail -c "
        export PATH=/opt/cargo/bin:\$PATH
        $overlay
        cmake -S build/$core -B $out -G Ninja -DCMAKE_BUILD_TYPE=Release -DCMAKE_PROJECT_Pcsx2_INCLUDE=$PWD/src/build.cmake \
            -DPOGUE_SRC=$PWD/src -DPOGUE_OVERLAY=$PWD/upstream/pogue-overlay -DPS2_POGUE_VERSION=$version \
            -DCMAKE_C_FLAGS=$flags -DCMAKE_CXX_FLAGS=$flags $more -DLTO_PCSX2_CORE=$lto \
            -DENABLE_QT_UI=OFF -DENABLE_TESTS=OFF -DUSE_BACKTRACE=OFF -DX11_API=ON -DWAYLAND_API=ON \
            > $out/cmake.log 2>&1 || { tail -60 $out/cmake.log; exit 1; }
        nice ninja -C $out ${JOBS:+-j$JOBS} ps2-pogue
        $strip -o $dist/ps2-pogue \$(find $out -name ps2-pogue -type f -perm -u+x)"
    # What the core reads while it runs
    mkdir -p $dist/resources
    rsync -a --delete --include=/GameIndex.yaml --include=/shaders --include='/shaders/opengl/***' --include='/shaders/vulkan/***' \
        --include='/shaders/common/***' --exclude='*' build/$core/bin/resources/ $dist/resources/
    # ARMSX2's own settings for games on ARM's graphics chips
    [ $core = pcsx2 ] || cp build/$core/bin/resources-overlay/armsx2_overrides.yaml $dist/resources/
    du -sh $dist
done
