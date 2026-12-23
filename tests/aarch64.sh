#!/bin/bash
# tests/run.sh for dist/aarch64/ps2-pogue on an x86_64 computer: qemu-aarch64 (qemu-user) does its instructions one by
# one, with the libraries of docker/arm64's image, and Mesa draws without a graphics card. It says that the program starts, reads
# discs and plays, and nothing about speed, a real ARM64 processor or a real graphics card.
# usage: [BIOS=FILE] tests/aarch64.sh    What it made stays in build/tests-aarch64/
cd "$(dirname "$0")/.." || exit 1
command -v qemu-aarch64 > /dev/null || { echo "qemu-aarch64 is missing" >&2; exit 2; }
root=$PWD/build/aarch64-libraries image=$(docker image inspect -f '{{.Id}}' ps2-pogue-build-arm64) || exit 2
if [ "$(cat "$root/image" 2> /dev/null)" != "$image" ]; then
    rm -rf "${root:?}"; mkdir -p "$root"
    docker run --rm --init --network none -u "$(id -u):$(id -g)" ps2-pogue-build-arm64 tar -C / -c --exclude='*.a' \
        usr/lib/aarch64-linux-gnu etc/ld.so.cache etc/ld.so.conf etc/ld.so.conf.d usr/share/glvnd \
        usr/share/drirc.d usr/share/vulkan | tar -C "$root" -x || exit 1
    [ -e "$root/lib" ] || ln -s usr/lib "$root/lib"
    ln -sf aarch64-linux-gnu/ld-linux-aarch64.so.1 "$root/usr/lib/ld-linux-aarch64.so.1"
    echo "$image" > "$root/image"
fi
card=$(find "$root/usr/share/vulkan/icd.d" -name 'lvp_icd*.json' | head -1)
export QEMU_LD_PREFIX=$root VK_ICD_FILENAMES=$card VK_DRIVER_FILES=$card LIBGL_ALWAYS_SOFTWARE=1 PS2_POGUE_STOP_SECONDS=120 LP_NUM_THREADS=${LP_NUM_THREADS:-3}
# (named here, not left to the kernel's binfmt_misc, which can name another program)
printf '#!/bin/sh\nexec qemu-aarch64 "%s" "$@"\n' "${PS2_POGUE:-$PWD/dist/aarch64/ps2-pogue/ps2-pogue}" > build/emulated && chmod +x build/emulated
ulimit -c 0 # qemu would leave the console's memory here, with the BIOS in it, after the test that crashes
# (the image has PipeWire's library, but not the modules it needs to reach a server)
NO_PIPEWIRE=1 PS2_POGUE=$PWD/build/emulated WORK=tests-aarch64 SLOWER=${SLOWER:-20} exec nice tests/run.sh
