# What docker/Dockerfile has (its image is ps2-pogue-build), and the libraries of an ARM64 Ubuntu 22.04 beside its own:
# clang there builds for either.
FROM ps2-pogue-build
RUN sed -i 's/^deb http/deb [arch=amd64] http/' /etc/apt/sources.list /etc/apt/sources.list.d/llvm.list \
 && for s in jammy jammy-updates jammy-security; do \
        echo "deb [arch=arm64] http://ports.ubuntu.com/ubuntu-ports $s main universe"; done > /etc/apt/sources.list.d/arm64.list \
 && dpkg --add-architecture arm64 \
 && apt-get update && apt-get install -y --no-install-recommends \
    libstdc++-14-dev:arm64 libc6-dev:arm64 \
    libx11-dev:arm64 libx11-xcb-dev:arm64 libxcb1-dev:arm64 libxext-dev:arm64 libxrandr-dev:arm64 libxinerama-dev:arm64 \
    libxcursor-dev:arm64 libxi-dev:arm64 libxss-dev:arm64 libxtst-dev:arm64 libxfixes-dev:arm64 libxkbcommon-dev:arm64 \
    libwayland-dev:arm64 libegl-dev:arm64 libgl-dev:arm64 libdecor-0-dev:arm64 libasound2-dev:arm64 libpulse-dev:arm64 \
    libpipewire-0.3-dev:arm64 libudev-dev:arm64 libdbus-1-dev:arm64 libfontconfig1-dev:arm64 zlib1g-dev:arm64 \
 && rm -rf /var/lib/apt/lists/*
RUN rustup target add aarch64-unknown-linux-gnu && chmod -R a+rX /opt
COPY toolchain.cmake /usr/local/aarch64/toolchain.cmake

# The libraries docker/Dockerfile builds, the same versions, for ARM64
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
 && b() { s=$1; shift; echo "== $s"; cmake -G Ninja -S $s -B /tmp/b -DCMAKE_BUILD_TYPE=Release -DCMAKE_INSTALL_PREFIX=/usr/local/aarch64 -DBUILD_SHARED_LIBS=OFF \
        -DCMAKE_TOOLCHAIN_FILE=/usr/local/aarch64/toolchain.cmake \
        -DCMAKE_POSITION_INDEPENDENT_CODE=ON "$@" > /tmp/log 2>&1 && nice ninja -C /tmp/b install >> /tmp/log 2>&1 || { tail -40 /tmp/log; exit 1; }; rm -rf /tmp/b; } \
 && b SDL3-3.4.14 -DSDL_SHARED=OFF -DSDL_STATIC=ON -DSDL_TESTS=OFF -DSDL_EXAMPLES=OFF -DSDL_CAMERA=OFF -DSDL_GPU=OFF -DSDL_RENDER=OFF \
 && b libpng-1.6.51 -DPNG_SHARED=OFF -DPNG_STATIC=ON -DPNG_TESTS=OFF -DPNG_TOOLS=OFF \
 && b lz4-1.10.0/build/cmake -DLZ4_BUILD_CLI=OFF -DLZ4_BUILD_LEGACY_LZ4C=OFF -DBUILD_STATIC_LIBS=ON \
 && b zstd-1.5.7/build/cmake -DZSTD_BUILD_SHARED=OFF -DZSTD_BUILD_STATIC=ON -DZSTD_BUILD_PROGRAMS=OFF \
 && b rapidyaml-0.12.1-src \
 && b shaderc-2025.4 -DSHADERC_SKIP_TESTS=ON -DSHADERC_SKIP_EXAMPLES=ON -DSHADERC_SKIP_COPYRIGHT_CHECK=ON -DSPIRV_SKIP_EXECUTABLES=ON -DENABLE_GLSLANG_BINARIES=OFF \
 && rm -rf /tmp/d /usr/local/aarch64/bin /usr/local/aarch64/lib/libshaderc_shared* /usr/local/aarch64/lib/libSPIRV-Tools-shared*

# For tests/aarch64.sh, not the program: Mesa's drivers, which draw without a graphics card
RUN apt-get update && apt-get install -y --no-install-recommends mesa-vulkan-drivers:arm64 libgl1-mesa-dri:arm64 libegl-mesa0:arm64 \
    libglx-mesa0:arm64 && rm -rf /var/lib/apt/lists/*
