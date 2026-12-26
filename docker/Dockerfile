# Build environment for ps2-pogue: clang 21 on Ubuntu 22.04, so the program runs on glibc 2.35 and later (2022 on).
# PCSX2 supports no other compiler on Linux. libstdc++ 14 is linked statically.
FROM ubuntu:22.04
ENV DEBIAN_FRONTEND=noninteractive
RUN apt-get update && apt-get install -y --no-install-recommends ca-certificates curl gnupg software-properties-common \
 && add-apt-repository -y ppa:ubuntu-toolchain-r/test \
 && curl -fsSL https://apt.llvm.org/llvm-snapshot.gpg.key -o /etc/apt/trusted.gpg.d/llvm.asc \
 && echo "deb http://apt.llvm.org/jammy/ llvm-toolchain-jammy-21 main" > /etc/apt/sources.list.d/llvm.list \
 && apt-get update && apt-get install -y --no-install-recommends \
    clang-21 lld-21 llvm-21 g++-14 ninja-build git python3 python3-pip pkg-config make patch xz-utils nasm \
    libx11-dev libx11-xcb-dev libxcb1-dev libxext-dev libxrandr-dev libxinerama-dev libxcursor-dev libxi-dev \
    libxss-dev libxtst-dev libxfixes-dev libxkbcommon-dev libwayland-dev wayland-protocols libegl-dev libgl-dev \
    libdecor-0-dev libasound2-dev libpulse-dev libpipewire-0.3-dev libudev-dev libdbus-1-dev \
    libfontconfig1-dev liblz4-dev \
 && pip3 install --no-cache-dir cmake==3.31.6 && rm -rf /var/lib/apt/lists/*
ENV CC=clang-21 CXX=clang++-21

# What PCSX2 needs that Ubuntu 22.04 has none of, or too old: all linked in. The versions are those PCSX2 is built with
# (its .github/workflows/scripts/linux/build-dependencies-runner.sh), but for SDL
RUN cat > /tmp/sums <<'S'
30d4aa2b3037718142b32dffd4e72f917ebb6cc5227150e7bb9c45efb2153aeb  SDL3-3.4.14.tar.gz
a050a892d3b4a7bb010c3a95c7301e49656d72a64f1fc709a90b8aded192bed2  libpng-1.6.51.tar.xz
537512904744b35e232912055ccf8ec66d768639ff3abe5788d90d792ec5f48b  lz4-1.10.0.tar.gz
eb33e51f49a15e023950cd7825ca74a4a2b43db8354825ac24fc1b7ee09e6fa3  zstd-1.5.7.tar.gz
e9efcdd17f86287748793cf21d106e461fcad8d103a3e5a23632afe93828660d  rapidyaml-0.12.1-src.tgz
8a89fb6612ace8954470aae004623374a8fc8b7a34a4277bee5527173b064faf  shaderc-2025.4.tar.gz
272d2725b140e09e85b96eecdc59c2e00c1a14cda2301767e1bf3c363a44b931  glslang.tar.gz
c693867f10a7760ef1bcf85419d51783586768cc2c601d03841bc6a8b2554b9c  spirv-headers.tar.gz
06b0a042f2e121e954badb4fd78c9e2d4bc7ed6087eceb26ab559c23cf94334f  spirv-tools.tar.gz
S
RUN set -e; mkdir /tmp/d && cd /tmp/d && gh=https://github.com \
 && curl -fsSL --retry 5 -o SDL3-3.4.14.tar.gz $gh/libsdl-org/SDL/releases/download/release-3.4.14/SDL3-3.4.14.tar.gz \
 && curl -fsSL --retry 5 -o libpng-1.6.51.tar.xz https://downloads.sourceforge.net/project/libpng/libpng16/1.6.51/libpng-1.6.51.tar.xz \
 && curl -fsSL --retry 5 -o lz4-1.10.0.tar.gz $gh/lz4/lz4/releases/download/v1.10.0/lz4-1.10.0.tar.gz \
 && curl -fsSL --retry 5 -o zstd-1.5.7.tar.gz $gh/facebook/zstd/releases/download/v1.5.7/zstd-1.5.7.tar.gz \
 && curl -fsSL --retry 5 -o rapidyaml-0.12.1-src.tgz $gh/biojppm/rapidyaml/releases/download/v0.12.1/rapidyaml-0.12.1-src.tgz \
 && curl -fsSL --retry 5 -o shaderc-2025.4.tar.gz $gh/google/shaderc/archive/v2025.4/shaderc-2025.4.tar.gz \
 && curl -fsSL --retry 5 -o glslang.tar.gz $gh/KhronosGroup/glslang/archive/7a47e2531cb334982b2a2dd8513dca0a3de4373d/shaderc-glslang.tar.gz \
 && curl -fsSL --retry 5 -o spirv-headers.tar.gz $gh/KhronosGroup/SPIRV-Headers/archive/b824a462d4256d720bebb40e78b9eb8f78bbb305/shaderc-spirv-headers.tar.gz \
 && curl -fsSL --retry 5 -o spirv-tools.tar.gz $gh/KhronosGroup/SPIRV-Tools/archive/971a7b6e8d7740035bbff089bbbf9f42951ecfd5/shaderc-spirv-tools.tar.gz \
 && sha256sum -c /tmp/sums && for f in *.t*z; do tar xf $f; done && rm *.t*z \
 && u=SDL3-3.4.14/src/core/linux/SDL_udev.c && [ "$(grep -A1 'Do an initial scan' $u | grep -c 'SDL_UDEV_Scan();')" = 1 ] \
 && sed -i -e '/^ *SDL_UDEV_Scan();$/d' -e 's|// Do an initial scan of existing devices|// ps2-pogue: no look at all devices here. Nobody listens yet, and those who need one ask for it once they do|' $u \
 && mv glslang-* shaderc-2025.4/third_party/glslang && mv SPIRV-Headers-* shaderc-2025.4/third_party/spirv-headers \
 && mv SPIRV-Tools-* shaderc-2025.4/third_party/spirv-tools \
 && export CFLAGS='-ffunction-sections -fdata-sections' CXXFLAGS='-ffunction-sections -fdata-sections' \
 && b() { s=$1; shift; echo "== $s"; cmake -G Ninja -S $s -B /tmp/b -DCMAKE_BUILD_TYPE=Release -DCMAKE_INSTALL_PREFIX=/usr/local -DBUILD_SHARED_LIBS=OFF \
        -DCMAKE_POSITION_INDEPENDENT_CODE=ON "$@" > /tmp/log 2>&1 && nice ninja -C /tmp/b install >> /tmp/log 2>&1 || { tail -40 /tmp/log; exit 1; }; rm -rf /tmp/b; } \
 && apt-get update > /dev/null && apt-get install -y --no-install-recommends zlib1g-dev > /dev/null && rm -rf /var/lib/apt/lists/* \
 && b SDL3-3.4.14 -DSDL_SHARED=OFF -DSDL_STATIC=ON -DSDL_TESTS=OFF -DSDL_EXAMPLES=OFF -DSDL_CAMERA=OFF -DSDL_GPU=OFF -DSDL_RENDER=OFF \
 && b libpng-1.6.51 -DPNG_SHARED=OFF -DPNG_STATIC=ON -DPNG_TESTS=OFF -DPNG_TOOLS=OFF \
 && b lz4-1.10.0/build/cmake -DLZ4_BUILD_CLI=OFF -DLZ4_BUILD_LEGACY_LZ4C=OFF -DBUILD_STATIC_LIBS=ON \
 && b zstd-1.5.7/build/cmake -DZSTD_BUILD_SHARED=OFF -DZSTD_BUILD_STATIC=ON -DZSTD_BUILD_PROGRAMS=OFF \
 && b rapidyaml-0.12.1-src \
 && b shaderc-2025.4 -DSHADERC_SKIP_TESTS=ON -DSHADERC_SKIP_EXAMPLES=ON -DSHADERC_SKIP_COPYRIGHT_CHECK=ON -DSPIRV_SKIP_EXECUTABLES=ON -DENABLE_GLSLANG_BINARIES=OFF \
 && for l in SDL3-3.4.14/LICENSE.txt libpng-1.6.51/LICENSE lz4-1.10.0/lib/LICENSE zstd-1.5.7/LICENSE rapidyaml-0.12.1-src/LICENSE.txt \
        shaderc-2025.4/LICENSE shaderc-2025.4/third_party/glslang/LICENSE.txt shaderc-2025.4/third_party/spirv-headers/LICENSE \
        shaderc-2025.4/third_party/spirv-tools/LICENSE; do install -D -m 644 $l /usr/share/licences/$l; done \
 && rm -rf /tmp/d /usr/local/bin/glslc /usr/local/lib/libshaderc_shared* /usr/local/lib/libSPIRV-Tools-shared*

# Rust, for pogue-overlay
ARG RUST=1.97.1
ENV RUSTUP_HOME=/opt/rustup CARGO_HOME=/opt/cargo PATH=/opt/cargo/bin:$PATH
ENV CARGO_TARGET_X86_64_UNKNOWN_LINUX_GNU_LINKER=clang-21
RUN curl -fsSL https://sh.rustup.rs | sh -s -- -y --profile minimal --default-toolchain $RUST && chmod -R a+rX /opt
