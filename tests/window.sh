#!/bin/bash
# Pictures of the menu and the title bar, in windows on a hidden desktop. Someone has to look at them.
# usage: BIOS=FILE tests/window.sh [GAME]    writes build/window/*.png
cd "$(dirname "$0")/.." || exit 1
work=$PWD/build/window game=$(realpath "${1:-build/tests/discs/Test Game (Europe).iso}"); mkdir -p "$work"
# gamescope's Vulkan layer is off: with it the program crashes on Wayland as the very last thing
one() { # NAME wayland|x11 [OPTION...]
    local name=$1 kind=$2 dir=$work/$1; shift 2; mkdir -p "$dir"
    for n in 1 2 3; do printf '#!/bin/bash\n%q %q\n' "$PWD/tests/screen.sh" "$work/$name-$n.png" > "$dir/$n.sh"; chmod +x "$dir/$n.sh"; done
    printf '%s\n' "fast on" "600 fast off" "+20 run $dir/1.sh" "+20 menu" "+60 run $dir/2.sh" "+10 press down" "+30 run $dir/3.sh" "+10 quit" > "$dir/script"
    timeout -k 5 60 tests/hidden-desktop.sh "$kind" env HOME="$dir" DISABLE_GAMESCOPE_WSI=1 SDL_AUDIO_DRIVER=dummy PS2_POGUE_DATA="$dir/data" \
        PS2_POGUE_SCRIPT="$dir/script" dist/ps2-pogue/ps2-pogue launch "$game" --bios "$BIOS" "$@" > "$dir/out" 2>&1 || echo "$name failed: $(cat "$dir/out")"
}
one wayland-vulkan wayland --windowed & one x11-opengl x11 --windowed --set renderer=opengl & one x11-vulkan x11 --windowed & one wayland-opengl wayland --set renderer=opengl &
one full-vulkan wayland --set show_fps=on & wait
ls "$work"/*.png
