#!/bin/bash
# tests/names.sh PROGRAM GAME BIOS: the names a desktop shows for a game: its window, its sound in the volume mixer (through PipeWire and
# PulseAudio), and what keeps the computer awake. On a virtual X server, a sound server whose output goes nowhere and a D-Bus with nobody
# on it. Prints what is wrong and ends with 1 then, or with 2 if a program it needs is missing.
# SLOWER=N gives the program N times as long, and NO_PIPEWIRE=1 has it use PulseAudio alone (tests/aarch64.sh).
if [ "$1" != inside ]; then
    for each in pipewire wireplumber pipewire-pulse pactl dbus-daemon dbus-monitor xvfb-run xprop; do
        command -v $each > /dev/null || { echo "names.sh: $each is missing"; exit 2; }
    done
    here=$(cd "$(dirname "$0")" && pwd)
    unset PIPEWIRE_REMOTE # sound.sh has a server of its own, in a folder where there is no other
    exec "$here/sound.sh" xvfb-run -a "$here/names.sh" inside "$@"
fi
program=$2 game=$3 bios=$4 wrong=0 d=$(mktemp -d)
trap 'kill $(jobs -p) 2> /dev/null; rm -rf "$d"' EXIT
wrong() { echo "names: $1"; wrong=1; }
# (sound.sh's own output isn't one that SDL's PipeWire driver takes)
pactl load-module module-null-sink sink_name=quiet > /dev/null && pactl set-default-sink quiet || wrong "no sound server"
# without the services of the real one, which D-Bus would start here
cat > "$d/bus.conf" <<C
<busconfig><type>session</type><listen>unix:path=$d/bus</listen><auth>EXTERNAL</auth>
<policy context="default"><allow send_destination="*" eavesdrop="true"/><allow eavesdrop="true"/><allow own="*"/></policy></busconfig>
C
dbus-daemon --config-file="$d/bus.conf" --nofork 2> /dev/null &
export DBUS_SESSION_BUS_ADDRESS=unix:path=$d/bus
for ((i = 0; i < 50; ++i)); do [ -S "$d/bus" ] && break; sleep .1; done

names() { # NAME DRIVER [OPTION...]: starts the game, which must be called NAME everywhere
    local name=$1 driver=$2 home awake sound window pid monitor i; shift 2
    home=$(mktemp -d -p "$d") awake=$home/awake
    echo "1000000 quit" > "$home/script"
    dbus-monitor "member='Inhibit'" > "$awake" 2> /dev/null & monitor=$!
    sleep .5
    env HOME="$home" PS2_POGUE_DATA="$home/data" PS2_POGUE_SCRIPT="$home/script" SDL_VIDEO_DRIVER=x11 SDL_AUDIO_DRIVER="$driver" LIBGL_ALWAYS_SOFTWARE=1 \
        "$program" launch "$game" --windowed --bios "$bios" --set renderer=software --set resolution=1 "$@" > "$home/out" 2>&1 & pid=$!
    for ((i = 0; i < 60 * ${SLOWER:-1}; ++i)); do
        sleep .5
        sound=$(LC_ALL=C pactl list sink-inputs) window=$(xprop -name "$name" WM_CLASS WM_NAME _NET_WM_NAME 2>&1)
        [ -n "$sound" ] || ! kill -0 $pid 2> /dev/null && break
    done
    kill $pid 2> /dev/null; wait $pid; kill $monitor; wait $monitor 2> /dev/null
    for each in application.name media.name; do
        grep -qF "$each = \"$name\"" <<< "$sound" || wrong "$driver: $each isn't \"$name\": $(grep -F "$each =" <<< "$sound" || head -3 "$home/out")"
    done
    grep -q '^WM_CLASS(STRING) = ".*", "pogue-game"$' <<< "$window" && grep -qF "WM_NAME(UTF8_STRING) = \"$name\"" <<< "$window" || wrong "the window's class or title for \"$name\": $window"
    grep -A9 Inhibit "$awake" | grep -qF "string \"$name\"" || wrong "what keeps the computer awake isn't \"$name\": $(cat "$awake")"
    ! grep -i "pcsx\|armsx" <<< "$sound$window$(cat "$awake")" || wrong "the emulator's name is there"
}
names "A Game" $([ "${NO_PIPEWIRE:-}" = 1 ] && echo pulseaudio || echo pipewire) --title "A Game"
POGUE_OVERLAY_TITLE="Another Game" names "Another Game" pulseaudio # as Pogue gives it
POGUE_OVERLAY_TITLE=" " POGUE_OVERLAY_LANGUAGE=en names "PlayStation 2 game" pulseaudio
POGUE_OVERLAY_TITLE=" " POGUE_OVERLAY_LANGUAGE=de names "PlayStation-2-Spiel" pulseaudio
# (xvfb-run sometimes has an exit status of its own)
[ $wrong = 0 ] && echo "names: all right"
exit $wrong
