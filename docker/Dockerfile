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

# What PCSX2 needs that Ubuntu 22.04 has none of, or too old: all linked in. The versions are newer than those PCSX2 is built with
# (its .github/workflows/scripts/linux/build-dependencies-runner.sh). glslang, SPIRV-Headers and SPIRV-Tools are the commits that
# shaderc's DEPS names. PCSX2 uses rapidyaml's older operators (<<, >>, |=)
RUN cat > /tmp/sums <<'S'
60311d7eb782ba4db8dcf29c01c25e04071973a464a31dd96016dcdbe3ec9427  SDL3-3.4.22.tar.gz
d80dd2a38a37f803cb9b6ac7b14bd6e74ddc3b654780a8380bdf93523fdb4389  libpng-1.6.59.tar.xz
90da509d3f0e5d4c6457ab1046a32c986a8e0785ab899086df1cffbcc2220954  lz4-1.12.0.tar.gz
2ba599ae2a257976278e7e71e998433a387bfd18aa7b78678229fd5d84f5e9b8  zstd-1.6.0.tar.gz
a0ce80a8f4211580c8703e57acb813a28ca6ec80908f6eb926be94be8e98d39d  rapidyaml.v0.16.0.src.tgz
3fc77a44b18ab866009575675fb0cfd0c2953677d78d78e99b787f898c8b0d4b  shaderc-2026.5.tar.gz
74806a9792383a064bff66be49fa205aaef241a13b4fb517ccb3a41b0a089413  glslang.tar.gz
392a1bdee677e72186fa1bebca50231bc66a3c266ea3288a8aec5f2ff61e0074  spirv-headers.tar.gz
a8dc95612d2d8f75b3b5a71030043f3bfb72e5038c446d6ca49a997b50482521  spirv-tools.tar.gz
S
RUN set -e; mkdir /tmp/d && cd /tmp/d && gh=https://github.com \
 && curl -fsSL --retry 5 -o SDL3-3.4.22.tar.gz $gh/libsdl-org/SDL/releases/download/release-3.4.22/SDL3-3.4.22.tar.gz \
 && curl -fsSL --retry 5 -o libpng-1.6.59.tar.xz https://downloads.sourceforge.net/project/libpng/libpng16/1.6.59/libpng-1.6.59.tar.xz \
 && curl -fsSL --retry 5 -o lz4-1.12.0.tar.gz $gh/lz4/lz4/releases/download/v1.12.0/lz4-1.12.0.tar.gz \
 && curl -fsSL --retry 5 -o zstd-1.6.0.tar.gz $gh/facebook/zstd/releases/download/v1.6.0/zstd-1.6.0.tar.gz \
 && curl -fsSL --retry 5 -o rapidyaml.v0.16.0.src.tgz $gh/biojppm/rapidyaml/releases/download/v0.16.0/rapidyaml.v0.16.0.src.tgz \
 && curl -fsSL --retry 5 -o shaderc-2026.5.tar.gz $gh/google/shaderc/archive/v2026.5/shaderc-2026.5.tar.gz \
 && curl -fsSL --retry 5 -o glslang.tar.gz $gh/KhronosGroup/glslang/archive/d1af4663be4afac702c852479b233a93272165b9/shaderc-glslang.tar.gz \
 && curl -fsSL --retry 5 -o spirv-headers.tar.gz $gh/KhronosGroup/SPIRV-Headers/archive/fb1379425b16e58dcbdda7be0f8604a7f5cdce78/shaderc-spirv-headers.tar.gz \
 && curl -fsSL --retry 5 -o spirv-tools.tar.gz $gh/KhronosGroup/SPIRV-Tools/archive/bae21b0eccf2959ae63addd37723403a30eb1070/shaderc-spirv-tools.tar.gz \
 && sha256sum -c /tmp/sums && for f in *.t*z; do tar xf $f; done && rm *.t*z \
 && w=SDL3-3.4.22/src/video/wayland/SDL_waylandevents.c && [ "$(grep -c '^    if (seat->data_device->selection_offer) {$' $w)" = 1 ] \
 && sed -i 's/^    if (seat->data_device->selection_offer) {$/    if (seat->data_device \&\& seat->data_device->selection_offer) { \/\/ ps2-pogue: not every desktop has a clipboard/' $w \
 && mv glslang-* shaderc-2026.5/third_party/glslang && mv SPIRV-Headers-* shaderc-2026.5/third_party/spirv-headers \
 && mv SPIRV-Tools-* shaderc-2026.5/third_party/spirv-tools \
 && export CFLAGS='-ffunction-sections -fdata-sections' CXXFLAGS='-ffunction-sections -fdata-sections' \
 && b() { s=$1; shift; echo "== $s"; cmake -G Ninja -S $s -B /tmp/b -DCMAKE_BUILD_TYPE=Release -DCMAKE_INSTALL_PREFIX=/usr/local -DBUILD_SHARED_LIBS=OFF \
        -DCMAKE_POSITION_INDEPENDENT_CODE=ON "$@" > /tmp/log 2>&1 && nice ninja -C /tmp/b install >> /tmp/log 2>&1 || { tail -40 /tmp/log; exit 1; }; rm -rf /tmp/b; } \
 && apt-get update > /dev/null && apt-get install -y --no-install-recommends zlib1g-dev > /dev/null && rm -rf /var/lib/apt/lists/* \
 && b SDL3-3.4.22 -DSDL_SHARED=OFF -DSDL_STATIC=ON -DSDL_TESTS=OFF -DSDL_EXAMPLES=OFF -DSDL_CAMERA=OFF -DSDL_GPU=OFF -DSDL_RENDER=OFF \
 && b libpng-1.6.59 -DPNG_SHARED=OFF -DPNG_STATIC=ON -DPNG_TESTS=OFF -DPNG_TOOLS=OFF \
 && b lz4-1.12.0/build/cmake -DLZ4_BUILD_CLI=OFF -DLZ4_BUILD_LEGACY_LZ4C=OFF -DBUILD_STATIC_LIBS=ON \
 && b zstd-1.6.0/build/cmake -DZSTD_BUILD_SHARED=OFF -DZSTD_BUILD_STATIC=ON -DZSTD_BUILD_PROGRAMS=OFF \
 && b rapidyaml.v0.16.0 -DRYML_WITH_LEGACY_OPERATORS=ON \
 && b shaderc-2026.5 -DSHADERC_SKIP_TESTS=ON -DSHADERC_SKIP_EXAMPLES=ON -DSHADERC_SKIP_COPYRIGHT_CHECK=ON -DSPIRV_SKIP_EXECUTABLES=ON -DENABLE_GLSLANG_BINARIES=OFF \
 && for l in SDL3-3.4.22/LICENSE.txt libpng-1.6.59/LICENSE lz4-1.12.0/lib/LICENSE zstd-1.6.0/LICENSE rapidyaml.v0.16.0/LICENSE.txt \
        shaderc-2026.5/LICENSE shaderc-2026.5/third_party/glslang/LICENSE.txt shaderc-2026.5/third_party/spirv-headers/LICENSE \
        shaderc-2026.5/third_party/spirv-tools/LICENSE; do install -D -m 644 $l /usr/share/licences/$l; done \
 && rm -rf /tmp/d /usr/local/bin/glslc /usr/local/lib/libshaderc_shared* /usr/local/lib/libSPIRV-Tools-shared*

# Rust, for pogue-overlay
ARG RUST=1.97.1
ENV RUSTUP_HOME=/opt/rustup CARGO_HOME=/opt/cargo PATH=/opt/cargo/bin:$PATH
ENV CARGO_TARGET_X86_64_UNKNOWN_LINUX_GNU_LINKER=clang-21
RUN curl -fsSL https://sh.rustup.rs | sh -s -- -y --profile minimal --default-toolchain $RUST && chmod -R a+rX /opt
