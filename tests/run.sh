#!/bin/bash
# Tests dist/ps2-pogue with small discs of its own (tests/images.py): no games, no window, no sound. About half a minute.
# usage: [BIOS=FILE] tests/run.sh    What it made stays in build/tests/ to look at.
# Without BIOS, the file of a console of yours, only what doesn't start a game is tested.
# UINPUT=1 also tests with controllers that the whole computer sees while it runs (tests/players.py).
# SLOWER=N gives each program N times as long (tests/aarch64.sh).
cd "$(dirname "$0")/.." || exit 1
slower=${SLOWER:-1} work=$PWD/build/${WORK:-tests} program=${PS2_POGUE:-$PWD/dist/ps2-pogue/ps2-pogue}
rm -rf "$work"; mkdir -p "$work/discs"
# No way to the real desktop, its D-Bus or its speakers: without WAYLAND_DISPLAY alone, libwayland would take wayland-0
run=$(mktemp -d); chmod 700 "$run"; trap 'rm -rf "$run"' EXIT
export XDG_RUNTIME_DIR=$run WAYLAND_DISPLAY=/nonexistent DBUS_SESSION_BUS_ADDRESS=unix:path=/nonexistent PIPEWIRE_REMOTE=none \
    PULSE_SERVER=unix:/nonexistent ALSA_CONFIG_PATH=/nonexistent SDL_VIDEO_DRIVER=offscreen SDL_AUDIO_DRIVER=dummy
unset DISPLAY XAUTHORITY
# and no controllers but the script's and those of tests/players.py
export SDL_GAMECONTROLLER_IGNORE_DEVICES_EXCEPT=0xffff/0xffff,0x1209/0x5052
export PS2_POGUE_DATA=$work/none # not the player's own
python3 tests/images.py "$work/discs"
if command -v chdman > /dev/null; then
    chdman createdvd -i "$work/discs/Test Game (Europe).iso" -o "$work/discs/dvd.chd" > /dev/null 2>&1
    chdman createcd -i "$work/discs/cd/Test Game (Europe).cue" -o "$work/discs/cd.chd" > /dev/null 2>&1
fi
before=$(cd "$work/discs" && find . | sort | xargs -d '\n' stat -c '%n %s %Y' | sha256sum)
[ -n "${BIOS:-}" ] && BIOS=$(realpath "$BIOS") && bios_before=$(stat -c '%s %Y' "$BIOS")
# counted in files, since some tests run beside each other
ok() { echo >> "$work/passed"; }
bad() { echo "${1//$'\n'/ | }" >> "$work/failed"; echo "FAILED: $1"; }
# a value in JSON: json FILE EXPRESSION
json() { python3 -I -c 'import json, sys
d = json.load(open(sys.argv[1]))
print(eval(sys.argv[2]))' "$1" "$2" 2>&1 | tail -1; }
info() { # PATH EXPRESSION EXPECTED
    timeout $((30 * slower)) "$program" info "$work/discs/$1" > "$work/info.json" 2> "$work/info.err"
    local got; got=$(json "$work/info.json" "$2")
    [ "$got" = "$3" ] && ok || bad "info $1: $2 is $got, not $3"
}
info "Test Game (Europe).iso" 'd[0]["name"], d[0]["serial"], d[0]["region"], len(d)' "('Test Game', 'SLES-99901', 'Europe', 1)"
for each in cd/"Test Game (Europe).cue" cd/"Test Game (Europe).bin" alone cso gz; do info "$each" 'd[0]["id"]' SLES-99901; done
info alone 'd[0]["path"].split("/")[-1]' "Alone (Europe).bin"
info cd/"Test Game (Europe).cue" 'd[0]["path"].split("/")[-1]' "Test Game (Europe).bin"
[ -f "$work/discs/dvd.chd" ] && info dvd.chd 'd[0]["id"]' SLES-99901 && info cd.chd 'd[0]["id"]' SLES-99901
info named 'd[0]["name"], d[0]["region"]' "('Gran Turismo 4', 'America')"
info "program/Test Program.elf" 'd[0]["serial"] == "" and d[0]["id"].startswith("ELF-")' True
info set 'len(d), len(d[0]["discs"]), d[0]["disc_count"], d[0]["id"]' "(1, 2, 2, 'SLES-99902')"
info "set/Two Discs (Europe) (Disc 2).iso" '[x.split("(")[-1] for x in d[0]["discs"]]' "['Disc 1).iso', 'Disc 2).iso']"
info odd/strange-name.iso 'd[0]["serial"] == "" and d[0]["id"].startswith("DISC-")' True
info odd/short-folder.iso 'd[0]["id"]' SLES-99908
for each in whole.chd long-track.chd; do info odd/$each 'd[0]["id"]' SLES-99901; done
info odd/long-line.iso 'd[0]["id"].startswith("DISC-")' True
for each in ps1.bin:ps1-disc ps1.cue:ps1-disc ps1.iso:ps1-disc other.iso:not-playstation noise.iso:not-playstation noise.elf:not-playstation \
    cut.iso:damaged cut.gz:damaged cut.cso:damaged empty.iso:damaged shift.cso:damaged large-frame.cso:damaged endless.cso:damaged \
    large-blocks.chd:damaged uneven-blocks.chd:damaged noise.chd:damaged noise.cso:damaged noise.zso:damaged noise.gz:damaged \
    no-bin.cue:damaged text.txt:unsupported-image nothing-here.cue:missing; do
    info "odd/${each%:*}" 'd["error"]["code"]' "${each#*:}"
    ! grep "ended with signal" "$work/info.err" && ok || bad "reading ${each%:*} crashed"
done
# A game patch is for one edition's program, which its checksum tells: ours for the test game, one that isn't, and one commented out
sum=$(python3 -I - "$work/discs/program/Test Program.elf" <<'P'
import struct, sys
data = open(sys.argv[1], "rb").read()
total = 0
for (word,) in struct.iter_unpack("<I", data[:len(data) & ~3]): total ^= word
print("%08X" % total)
P
)
mkdir -p "$work/patches/patches"
# (the byte is how blue the program's picture is)
printf '[No-Interlacing]\r\ngsinterlacemode=1\r\npatch=1,EE,001004B2,byte,000000FF\r\n\r\n//[Widescreen 16:9]\r\n' > "$work/patches/patches/SLES-99901_$sum.pnach"
printf '[Widescreen 16:9]\npatch=1,EE,001004B2,byte,000000FF\n[No-Interlacing]\npatch=1,EE,001004B2,byte,000000FF\n' > "$work/patches/patches/SLES-99901_12345678.pnach"
printf '[Widescreen 16:9]\npatch=1,EE,001004B2,byte,000000FF\n' > "$work/patches/patches/SLES-99902_$sum.pnach"
export PS2_POGUE_DATA=$work/patches
for each in "Test Game (Europe).iso" gz cd; do info "$each" 'd[0]["patches"]' "['no_interlacing']"; done
info set 'd[0]["patches"]' "['widescreen']"
info named 'd[0]["patches"]' "[]"
# patches: all the others, off, with what they are; a name twice or that does nothing isn't one, nor what isn't UTF-8
patches() { # PATH EXPRESSION EXPECTED
    timeout $((30 * slower)) "$program" patches "$work/discs/$1" > "$work/patches.json" 2> /dev/null
    local got; got=$(json "$work/patches.json" "$2")
    [ "$got" = "$3" ] && ok || bad "patches $1: $2 is $got, not $3"
}
patches "Test Game (Europe).iso" d "[]"
mkdir -p "$work/more/patches"
blue=patch=1,EE,001004B2,byte,000000FF
{
    printf '\xef\xbb\xbfgametitle=Test\n[Widescreen 16:9]\n%s\n[No-Interlacing]\n%s\n' $blue $blue
    printf '[60 FPS]\r\nauthor=Some "One"\r\ndescription=Blue = fast // not this\r\n%s\r\n[60 FPS]\r\npatch=1,EE,001004B2,byte,00000000\r\n' $blue
    printf '[Widescreen 21:9]\ngsaspectratio=21:9\n%s\n[Remove Blur]\ncomment=Clear\n%s\n[Crane Bug Fix]\n%s\n' $blue $blue $blue
    printf '[Unlock All]\n%s\n[Gr\xc3\xbcn/\\"1"]\n%s\n[Nothing]\ndescription=x\n[Broken]\npatch=1\n[Bad \xff]\n%s\n' $blue $blue $blue
    # numbers whose sum is 0 in 32 bits
    printf '[Wrapped]\ndpatch=0,80000000,80000000\n[Wrapped 2]\ndpatch=0,80000001,7FFFFFFF,0,0\ndpatch=0,80000001,80000000,0,0\n%s\n[\n[]\n]\n==\npatch\n' $blue
} > "$work/more/patches/SLES-99901_$sum.pnach"
head -c 100000 /dev/urandom > "$work/more/patches/${sum}noise.pnach"
mkfifo "$work/more/patches/${sum}pipe.pnach"
export PS2_POGUE_DATA=$work/more
patches "Test Game (Europe).iso" '[x["name"] for x in d]' "['60 FPS', 'Widescreen 21:9', 'Remove Blur', 'Crane Bug Fix', 'Unlock All', 'Grün/\\\\\"1\"', 'Wrapped 2']"
patches "Test Game (Europe).iso" '[x["kind"] for x in d]' "['frame rate', 'widescreen', 'picture', 'fix', 'cheat', 'other', 'other']"
patches "Test Game (Europe).iso" 'd[0]["author"], d[0]["description"], d[2]["description"]' "('Some \"One\"', 'Blue = fast', 'Clear')"
patches "Test Game (Europe).iso" 'any(x["default"] for x in d)' False
info "Test Game (Europe).iso" 'd[0]["patches"]' "['widescreen', 'no_interlacing']"
patches set d "[]"
patches odd/ps1.iso 'd["error"]["code"]' ps1-disc
patches . 'd["error"]["code"]' several-games
export PS2_POGUE_DATA=$work/none
info "Test Game (Europe).iso" 'd[0]["patches"]' "[]"
bios() { # PATH EXPRESSION EXPECTED [OPTION...]
    local path=$1 what=$2 want=$3 got; shift 3
    timeout $((30 * slower)) "$program" bios "$work/discs/bios$path" "$@" > "$work/bios.json" 2> /dev/null
    got=$(json "$work/bios.json" "$what"); [ "$got" = "$want" ] && ok || bad "bios $path $*: $what is $got, not $want"
}
bios "" '[x["id"][:6] for x in d if x["usable"]]' "['0190EC', '0160AC', '0100JC']"
bios "" 'd[0]["region"]' America --region America
bios "" 'd[0]["region"]' Japan --region Japan
bios /Europe.bin '[x.split(".")[-1] for x in d[0]["files"]]' "['nvm', 'rom1']"
bios /cut.bin 'd[0]["usable"] if isinstance(d, list) else False' False
for each in noise ps1; do bios /$each.bin 'd["error"]["code"]' not-a-bios; done
bios /nothing 'd["error"]["code"]' missing

# play NAME PATH EXPECTED-STATUS [OPTION...] < SCRIPT, whose @ is the test's own folder
play() {
    local name=$1 path=$2 status=$3; shift 3
    local dir=$work/$name; mkdir -p "$dir"; sed "s#@#$dir/#g" > "$dir/script"
    env HOME="$dir" ${SCREEN_FOR:-} PS2_POGUE_DATA="${DATA:-$dir/data}" \
        PS2_POGUE_SCRIPT="$dir/script" timeout -k 5 $((90 * slower)) "$program" launch "$path" --windowed --bios "${GIVEN:-$BIOS}" "$@" > "$dir/out" 2> "$dir/err"
    local got=$?
    [ $got = "$status" ] && ok || bad "$name: exit status $got, not $status: $(cat "$dir/err" | head -3)"
}
code() { local got; got=$(json "$work/$1/out" 'd["error"]["code"]'); [ "$got" = "$2" ] && ok || bad "$1: code $got, not $2"; }
colour() { python3 -I - "$@" <<'P'
# the colour in the middle of a PNG, as red green blue
import struct, sys, zlib
data = open(sys.argv[1], "rb").read()
width, height, depth, kind = struct.unpack(">IIBB", data[16:26])
at, packed = 8, b""
while at < len(data):
    size, name = struct.unpack(">I4s", data[at:at + 8])
    if name == b"IDAT": packed += data[at + 8:at + 8 + size]
    at += size + 12
each = {2: 3, 6: 4}[kind]
rows, before = zlib.decompress(packed), bytes(width * each)
for y in range(height // 2 + 1):
    how, row = rows[y * (width * each + 1)], bytearray(rows[y * (width * each + 1) + 1:(y + 1) * (width * each + 1)])
    for i in range(len(row)):
        a, b, c = row[i - each] if i >= each else 0, before[i], before[i - each] if i >= each else 0
        p = a + b - c
        near = min((abs(p - a), 0, a), (abs(p - b), 1, b), (abs(p - c), 2, c))[2]
        row[i] = row[i] + [0, a, b, (a + b) // 2, near][how] & 255
    before = row
print(*before[width // 2 * each:width // 2 * each + 3])
P
}
not_in_log() { grep -q "$2" "$work/$1/data/log.txt" && bad "$1: \"$2\" in log.txt" || ok; }
log() { grep -q "$2" "$work/$1/data/log.txt" && ok || bad "$1: no \"$2\" in log.txt"; }
game="$work/discs/Test Game (Europe).iso"
if [ -n "${BIOS:-}" ]; then
# the program's screen is red with some green, and more green later
# OpenGL needs a window: one on a virtual X server, drawn by the processor
xvfb='xvfb-run -a env SDL_VIDEO_DRIVER=x11 LIBGL_ALWAYS_SOFTWARE=1'
blue() { read -r red green blue <<< "$(colour "$1")"; [ "${blue:-0}" -gt 200 ] && ok || bad "$2: ${red:-no} $green $blue"; }
red() { read -r red green blue <<< "$(colour "$1")"; [ "${red:-0}" -gt 200 ] && [ "$blue" -lt 90 ] && ok || bad "$2: ${red:-no} $green $blue"; }


{
play starts "$game" 0 --title "A Game" <<'S'
fast on
700 shot @1.png
710 save 3
900 shot @2.png
910 load 3
912 shot @3.png
920 menu
940 press down
950 press down
960 press down
970 press down
980 press down
990 press cross
1040 press circle
1100 quit
S
red "$work/starts/1.png" "the picture"; first=$green
red "$work/starts/2.png" "the picture later"; later=$green
red "$work/starts/3.png" "the picture of a loaded state"
[ "$later" != "$first" ] && ok || bad "the picture doesn't change"
[ $((green - first)) -ge -12 ] && [ $((green - first)) -le 12 ] && ok || bad "a loaded state's picture: $green, not about $first"
[ "$(find "$work/starts" -name 'A Game *.png' | wc -l)" = 1 ] && ok || bad "the menu's screenshot"
[ -s "$work/starts/data/states/SLES-99901/slot3.p2s" ] && ok || bad "no state's file"
[ "$(stat -c %s "$work/starts/data/cards/SLES-99901/card1.ps2")" = 8650752 ] && ok || bad "no memory card"
log starts "8 MB, Formatted"; log starts "^stopped"
SCREEN_FOR=$xvfb play opengl "$game" 0 --set renderer=opengl --set resolution=1 <<< "fast on
700 shot @1.png
701 quit"
red "$work/opengl/1.png" "OpenGL's picture"; log opengl "game: .*OpenGL"
touch "$work/1.done"; } > "$work/1.log" 2>&1 &

{
SCREEN_FOR=$xvfb play software "$game" 0 --set renderer=software --set screen=sharp --set show_fps=on <<< "fast on
700 shot @1.png
710 term"
red "$work/software/1.png" "the software renderer's picture"; log software "told to end"
play change "$work/discs/set/Two Discs (Europe) (Disc 1).iso" 0 <<'S'
fast on
300 disc 2
500 save 1
510 disc 1
700 load 1
710 quit
S
log change "disc: 2 of 2"; log change "disc: 1 of 2"; log change "state 1: loaded"
play second "$work/discs/set/Two Discs (Europe) (Disc 2).iso" 0 <<< "1 quit"
for f in "cd/Test Game (Europe).cue" "cso/Test Game (Europe).cso" "gz/Test Game (Europe).iso.gz" dvd.chd cd.chd "program/Test Program.elf"; do
    [ -e "$work/discs/$f" ] || continue
    name="kind-${f%%/*}"
    play "$name" "$work/discs/$f" 0 <<< "fast on
800 shot @1.png
801 quit"
    red "$work/$name/1.png" "$f's picture"
done
# the index of a .gz is kept under its size too, as another can have the same name, and an older one gets that name
size=$(stat -c %s "$work/discs/gz/Test Game (Europe).iso.gz") index=$work/kind-gz/data/core/cache/Test\ Game\ \(Europe\).iso.gz.index
[ -s "$index.$size" ] && [ ! -e "$index" ] && ok || bad "the index of a .gz"
mv "$index.$size" "$index"
play kind-gz "$work/discs/gz/Test Game (Europe).iso.gz" 0 <<< "50 quit"
log kind-gz "index read from disk"; [ -s "$index.$size" ] && [ ! -e "$index" ] && ok || bad "the index of a .gz from before"
# but not one that another image of that name has left
python3 -I - "$index.$size" "$index" "$(stat -c %s "$work/discs/Test Game (Europe).iso")" <<'P'
import struct, sys
data, unpacked = open(sys.argv[1], "rb").read(), struct.pack("<q", int(sys.argv[3]))
assert data.count(unpacked, 0, 60) == 1
open(sys.argv[2], "wb").write(data.replace(unpacked, struct.pack("<q", int(sys.argv[3]) + 2048), 1))
P
rm "$index.$size"
play kind-gz "$work/discs/gz/Test Game (Europe).iso.gz" 0 <<< "50 quit"
not_in_log kind-gz "index read from disk"; [ -s "$index.$size" ] && [ -s "$index" ] && ok || bad "the index of another .gz"
# a block that says it is far larger than its place in memory: the game can't start, but nothing breaks
play long-block "$work/discs/odd/long-block.cso" 0 <<< "300 quit"; log long-block "index is damaged"
touch "$work/2.done"; } > "$work/2.log" 2>&1 &

{
play crash "$game" 139 <<< "100 crash"; code crash crashed
play ps1 "$work/discs/odd/ps1.cue" 1 <<< "1 quit"; code ps1 ps1-disc
play several "$work/discs" 1 <<< "1 quit"; code several several-games
play setting "$game" 1 --set resolution=99 <<< "1 quit"; code setting bad-setting
play setting2 "$game" 1 --set nothing=1 <<< "1 quit"; code setting2 bad-setting
play player "$game" 1 --player keyboard=9 <<< "1 quit"; code player bad-player
GIVEN=/nothing/here play no-bios "$game" 1 <<< "1 quit"; code no-bios no-bios
for each in noise cut; do GIVEN=$work/discs/bios/$each.bin play "bios-$each" "$game" 1 <<< "1 quit"; code "bios-$each" bad-bios; done
DATA=/proc/nothing play folder "$game" 1 <<< "1 quit"; code folder data-folder
play option "$game" 2 --nonsense x <<< "1 quit"
play core "$game" 0 --set core.EmuCore/GS/UserHacks=true --player keyboard=2 <<< "100 quit"
mkdir -p "$work/window"
env SDL_VIDEO_DRIVER=nonsense PS2_POGUE_DATA="$work/window/data" timeout $((20 * slower)) "$program" launch "$game" --bios "$BIOS" > "$work/window/out" 2> /dev/null; code window no-window
# the same game twice, with the same cards
DATA=$work/twice play twice-1 "$game" 0 <<< "500 quit" &
until grep -qs "^core: Loading BIOS" "$work/twice/log.txt" || ! kill -0 $! 2> /dev/null; do sleep 0.1; done
DATA=$work/twice play twice-2 "$game" 1 <<< "1 quit"; code twice-2 already-running; wait $!
# several games started at the same moment
for n in 1 2 3 4; do { play "together-$n" "$game" 0 <<< "50 quit"; } & done; wait
for n in 1 2 3 4; do log "together-$n" "^stopped"; done
# what the game saved on a card and in the console's settings is kept, also when the graphics never finish closing
saves="$work/discs/saves/Saves (Europe).iso"
kept() { # NAME
    local bytes; bytes=$(od -An -tx1 -j 96 -N 2 "$work/$1"/data/bios/*/bios.nvm | tr -d ' ')
    [ "$bytes" = 5aa5 ] && ok || bad "$1: the console's settings are $bytes, not 5aa5"
    [ "$(od -An -v -tx1 -w1 -j $((8000 * 528)) -N 128 "$work/$1/data/cards/SLES-99911/card1.ps2" | sort | uniq -c | xargs)" = "128 5a" ] && ok || bad "$1: the save isn't on the card"
}
play saves "$saves" 0 <<< "fast on
300 quit"; kept saves; not_in_log saves "doesn't stop"
if ! command -v cc > /dev/null; then echo "cc is missing, so graphics that never close were not tested"
elif cc -shared -fPIC tests/stuck.c -o "$work/stuck.so" -ldl; then
    stuck=build/${WORK:-tests}/stuck # without the whole path, which can have spaces
    SCREEN_FOR="env STUCK_FILE=$stuck.txt LD_PRELOAD=$stuck.so" play stuck "$saves" 0 <<< "fast on
300 quit"
    kept stuck; log stuck "doesn't stop, but"; [ ! -s "$work/stuck/out" ] && ok || bad "stuck: $(cat "$work/stuck/out")"
    # but it is an error when something couldn't be written
    mkdir -p "$work/stuck-2"; cp -r "$work/saves/data" "$work/stuck-2/"; rm -r "$work/stuck-2/data/core/cache"
    for nvm in "$work/stuck-2"/data/bios/*/bios.nvm; do head -c 1024 /dev/zero > "$nvm"; chmod a-w "$nvm"; done
    SCREEN_FOR="env STUCK_FILE=$stuck.txt LD_PRELOAD=$stuck.so" play stuck-2 "$saves" 1 <<< "fast on
300 quit"; code stuck-2 core-failed
    [ "$(cat "$work/stuck.txt" 2> /dev/null | wc -l)" = 2 ] && ok || bad "stuck: the graphics did close"
else bad "tests/stuck.c can't be compiled"; fi
# files of the player's that are broken
mkdir -p "$work/broken/data/cards/SLES-99901" "$work/broken/data/states/SLES-99901"
echo x > "$work/broken/data/cards/SLES-99901/card1.ps2"; echo x > "$work/broken/data/states/SLES-99901/slot1.p2s"
head -c 200000 /dev/urandom > "$work/broken/data/states/SLES-99901/slot2.p2s"
play broken "$game" 0 <<< "fast on
100 load 1
110 load 2
120 load 3
800 shot @1.png
801 quit"
[ "$(cat "$work/broken/data/cards/SLES-99901/card1.ps2.damaged" 2> /dev/null)" = x ] && ok || bad "a broken card is kept"
red "$work/broken/1.png" "the game goes on after a broken state"
# our own fixes (src/fixes.cpp): for the games they are for, together with PCSX2's own, and never over what the player set
play fixed "$work/discs/named/whatever.iso" 0 <<< "fast on
300 quit"
log fixed "fix for SCUS-97328: core.EmuCore/GS/UserHacks=true$"; not_in_log fixed "Skipping GS Hardware Fix"
log fixed "Enabled GS Hardware Fix: getSkipCount"; not_in_log fixed "fix for.*error"
play own "$work/discs/named/whatever.iso" 0 --set core.EmuCore/GS/UserHacks=false <<< "fast on
300 quit"
log own "UserHacks=true, but the player has set it"; log own "Enabled GS Hardware Fix: halfPixelOffset"
play unfixed "$game" 0 <<< "fast on
300 quit"
not_in_log unfixed "^fix for"; not_in_log unfixed "Enabled patch"
# game patches: no_interlacing by itself, widescreen only when asked for, and only the ones for this program
for n in 1 2 3; do mkdir -p "$work/patched-$n/data"; cp -r "$work/patches/patches" "$work/patched-$n/data/"; done
play patched-1 "$game" 0 <<< "fast on
299 shot @1.png
300 quit"
blue "$work/patched-1/1.png" "the picture of patched-1"
log patched-1 "Enabled patch: No-Interlacing"; not_in_log patched-1 "Enabled patch: Widescreen"
play patched-2 "$game" 0 --set no_interlacing=off --set widescreen=on <<< "fast on
299 shot @1.png
300 quit"
red "$work/patched-2/1.png" "the picture of patched-2"
not_in_log patched-2 "Enabled patch"
play patched-3 "$work/discs/set/Two Discs (Europe) (Disc 1).iso" 0 --set widescreen=on <<< "fast on
299 shot @1.png
300 quit"
blue "$work/patched-3/1.png" "the picture of patched-3"
log patched-3 "Enabled patch: Widescreen 16:9"
# --patch: the ones named, letter for letter, and the game starts without one that isn't there
for n in 4 5; do mkdir -p "$work/patched-$n/data"; cp "$work/more/patches/SLES-99901_$sum.pnach" -t "$work/patched-$n/data/" ; mkdir "$work/patched-$n/data/patches"; mv "$work/patched-$n/data/"*.pnach "$work/patched-$n/data/patches/"; done
play patched-4 "$game" 0 --set no_interlacing=off --patch "60 FPS" --patch 'Grün/\"1"' --patch "Gone" <<< "fast on
299 shot @1.png
300 quit"
blue "$work/patched-4/1.png" "the picture of patched-4"
log patched-4 "Enabled patch: 60 FPS"; log patched-4 'Enabled patch: Grün/\\"1"'; log patched-4 "patch: Gone: left out"
not_in_log patched-4 "Enabled patch: \(Remove\|Wide\|No-\|Crane\|Unlock\)"
play patched-5 "$game" 0 --set no_interlacing=off <<< "fast on
299 shot @1.png
300 quit"
red "$work/patched-5/1.png" "the picture of patched-5"
not_in_log patched-5 "Enabled patch"
# a picture taken while the console shows none, of a game whose borders are cut off. The patch turns its screens off once some frames are drawn
mkdir -p "$work/blank/data/patches"
printf '[Blank]\npatch=1,EE,E00160FF,extended,301004B0\npatch=1,EE,201000B0,extended,FE000000\n' > "$work/blank/data/patches/SLES-99901_$sum.pnach"
play blank "$game" 0 --set core.EmuCore/GS/CropBottom=2 --patch Blank <<< "fast on
60 shot @1.png
400 shot @2.png
402 quit"
red "$work/blank/1.png" "the picture before the screen is blank"; log blank "^stopped"
touch "$work/3.done"; } > "$work/3.log" 2>&1 &

{
lan=$(SLOWER=$slower python3 tests/lan.py "$program" "$work/discs/network/Network (Europe).iso" "$BIOS" "$work/lan" 2>&1)
if grep -q "^lan.py: " <<< "$lan"; then echo "$lan, so playing together was not tested"
else grep "^FAILED" <<< "$lan"; grep -q "^network play: .* 0 failed" <<< "$lan" && ok || bad "$lan"; fi
netconf=$(SLOWER=$slower python3 -I tests/netconf.py "$program" "$work/discs/named/whatever.iso" "$game" "$BIOS" "$work/netconf" 2>&1)
grep "^FAILED" <<< "$netconf"; grep -q "^network configuration: .* 0 failed" <<< "$netconf" && ok || bad "$netconf"
# two computers with several copies on each: in one network, and over a VPN that has no broadcasts and room for many others
for network in "cable 2 2" "vpn 2 2" "vpn 1 3"; do
    two=$(SLOWER=$slower python3 tests/computers.py "$program" "$work/discs/network/Network (Europe).iso" "$BIOS" "$work/${network// /-}" $network 2>&1)
    if grep -q "^computers.py: " <<< "$two"; then echo "$two, so two computers ($network) were not tested"
    else grep "^FAILED" <<< "$two"; grep -q "^two computers: .* 0 failed" <<< "$two" && ok || bad "$two"; fi
done
touch "$work/4.done"; } > "$work/4.log" 2>&1 &

{
# who plays with what. Two controllers, the second by its id; "held" tells what the console hears, as PLAYER:BUTTON (6 is the cross)
heard="pads 2
fast on
20 hold 1:cross
30 held
40 release 1:cross
50 hold 2:cross
60 held
70 release 2:cross
80 keydown Space
90 held
100 keyup Space
110 shake 1
130 shake 1 off"
after="
150 hold 1:select
151 hold 1:circle
160 release 1:circle
161 release 1:select
180 hold 2:cross
190 held
200 quit"
hears() { # NAME WHAT-WAS-HELD CONTROLLERS-THAT-SHOOK
    local got shook; got=$(sed -n 's/^held: //p' "$work/$1/data/log.txt" | paste -sd,)
    shook=$(sed -n 's/^script: rumble 65535 65535 .*, //p' "$work/$1/data/log.txt" | sort -u | paste -sd,)
    [ "$got" = "$2" ] && ok || bad "$1: the console heard $got, not $2"
    [ "$shook" = "$3" ] && ok || bad "$1: \"$shook\" shook, not \"$3\""
}
play everybody "$game" 0 <<< "$heard
140 quit"
hears everybody 1:6,1:6,1:6 "Script 1,Script 2"
id=$(sed -n 's/^controller: \(ff00[^,]*\), .*/\1/p' "$work/everybody/data/log.txt" | sed -n 2p) # ff: one that SDL makes
play two "$game" 0 --player "$id=2" <<< "$heard
140 quit"
hears two 1:6,2:6,1:6 "Script 1"
# the first one's View and B don't open this one's menu, which would keep the cross for itself
play only "$game" 0 --only-players --player "$id=1" <<< "$heard$after"
hears only nothing,1:6,nothing,1:6 "Script 2"
play only-keys "$game" 0 --only-players --player keyboard=1 <<< "$heard$after"
hears only-keys nothing,nothing,1:6,nothing ""
play only-nobody "$game" 0 --set only_players=on <<< "$heard$after"
hears only-nobody nothing,nothing,nothing,nothing ""
# Two of one model, by the sockets they are in, whichever came first. The first press after they were gone closes the menu, which has opened then.
# Both come back in other sockets: neither plays until both are there, then in the order they had. Later one alone, which can only be the missing one.
# View and B at the end open the menu, also with the one that had to wait
twins="sockets b a
fast on
20 hold 1:cross
30 held
31 release 1:cross
40 hold 2:cross
50 held
51 release 2:cross
60 unplug 1
60 unplug 2
70 plug 1 y
80 hold 1:cross
90 held
91 release 1:cross
100 plug 2 x
110 press 2:cross
120 press 1:cross
140 hold 1:cross
150 held
151 release 1:cross
160 hold 2:cross
170 held
171 release 2:cross
180 unplug 2
190 plug 2 z
200 press 2:cross
220 hold 2:cross
230 held
231 release 2:cross
240 hold 1:select
241 hold 1:circle
250 release 1:circle
251 release 1:select
270 hold 1:cross
280 held
290 quit"
play twins "$game" 0 <<< "$twins"
id=$(sed -n 's/^controller: \(ff00[^,#]*\),.*/\1/p' "$work/twins/data/log.txt" | head -1)
play twin-1 "$game" 0 --only-players --player "$id=1" <<< "$twins"
hears twin-1 nothing,1:6,nothing,nothing,1:6,1:6,nothing ""
play twin-2 "$game" 0 --only-players --player "$id#2=1" <<< "$twins"
hears twin-2 1:6,nothing,nothing,1:6,nothing,nothing,nothing ""
# its window inside another program's
if python3 -c 'import ctypes; ctypes.CDLL("libX11.so.6")' 2> /dev/null; then
    parts=$(SLOWER=$slower xvfb-run -a -s "-screen 0 1280x800x24" env SDL_VIDEO_DRIVER=x11 LIBGL_ALWAYS_SOFTWARE=1 \
        python3 tests/parts.py "$program" "$game" "$BIOS" "$work/parts" 2>&1)
    grep "^FAILED" <<< "$parts"; grep -q "^parts: .* 0 failed" <<< "$parts" && ok || bad "$parts"
fi
SCREEN_FOR="$xvfb POGUE_WINDOW_PARENT=12345" play no-parent "$game" 1 <<< "1 quit"; code no-parent no-window
SCREEN_FOR="$xvfb POGUE_WINDOW_PARENT=" play empty-parent "$game" 0 <<< "1 quit"
# its window opens also when another thread has read its first event before libdecor looks for it
if ! command -v gamescope > /dev/null || ! command -v cc > /dev/null; then echo "gamescope or cc is missing, so a window with a late libdecor was not tested"
elif cc -shared -fPIC tests/late.c -o "$work/late.so" -ldl; then
    late=build/${WORK:-tests}/late # without the whole path, which can have spaces
    SCREEN_FOR="tests/hidden-desktop.sh wayland env DISABLE_GAMESCOPE_WSI=1 LATE_FILE=$late.txt LD_PRELOAD=$late.so" play late "$game" 0 <<< "60 quit"
    [ -s "$work/late.txt" ] && ok || bad "late: libdecor wasn't"
else bad "tests/late.c can't be compiled"; fi
# several copies side by side: each made-up controller (pads.c) is for one of them, and the computer's own are out of sight
if ! command -v cc > /dev/null || ! command -v xvfb-run > /dev/null; then echo "no xvfb-run or no C compiler here: whose the controllers are isn't tested"
elif cc -shared -fPIC -O1 tests/pads.c -o "$work/pads.so"; then
    mkdir "$work/shared"
    shared=$(SCREEN=1920x1080 timeout -k 5 $((400 * slower)) unshare --map-current-user --keep-caps -m sh -c \
        'mount -t tmpfs -o mode=1777 none /tmp/.X11-unix && mount -t tmpfs none /dev/input && exec "$@"' - \
        env VK_DRIVER_FILES=/nonexistent LIBGL_ALWAYS_SOFTWARE=1 __GLX_VENDOR_LIBRARY_NAME=mesa tests/hidden-desktop.sh x11 \
        python3 -I tests/shared.py "$program" "$game" "$BIOS" "$work/shared" "$work/pads.so" 2>&1)
    grep "^FAILED" <<< "$shared"; grep -q "^[1-9][0-9]* 0$" <<< "$shared" && ok || bad "$shared"
else bad "tests/pads.c can't be compiled"; fi
if [ -n "${UINPUT:-}" ]; then
    players=$(SLOWER=$slower $xvfb python3 tests/players.py "$program" "$game" "$BIOS" "$work/players" 2>&1)
    grep "^FAILED" <<< "$players"; grep -q "^players: .* 0 failed" <<< "$players" && ok || bad "$players"
fi
touch "$work/5.done"; } > "$work/5.log" 2>&1 &
wait
# A part of the program gets stuck, and the game is told to end: it has to be gone in MOST milliseconds, counted from the signal, or
# from the "hang" in the log where the script does what the player does, a second later. After the others, as this measures time.
# stuck NAME EXPECTED-STATUS MOST term|script < SCRIPT
stuck() {
    local name=$1 status=$2 most=$3 how=$4 dir=$work/$1
    mkdir -p "$dir"; cat > "$dir/script"
    env HOME="$dir" PS2_POGUE_DATA="$dir/data" PS2_POGUE_STOP_SECONDS=$((2 * slower)) \
        PS2_POGUE_SCRIPT="$dir/script" "$program" launch "$game" --windowed --bios "$BIOS" > "$dir/out" 2> "$dir/err" &
    local pid=$! start took got
    for ((i = 0; i < 1200 * slower; i++)); do grep -qs "^hang" "$dir/data/log.txt" && break; sleep 0.05; done
    if [ "$how" = term ]; then sleep 0.5; start=${EPOCHREALTIME/./}; kill -TERM $pid; else start=${EPOCHREALTIME/./}; fi
    while kill -0 $pid 2> /dev/null; do [ $(((${EPOCHREALTIME/./} - start) / 1000)) -lt $((30000 * slower)) ] || kill -9 $pid; sleep 0.02; done
    wait $pid; got=$?; took=$(((${EPOCHREALTIME/./} - start) / 1000))
    echo "$name: $got after $took ms" >> "$work/times"
    [ $got = "$status" ] && [ $took -lt $((most * slower)) ] && ok || bad "$name: exit status $got after $took ms"
    [ "$status" = 0 ] || code "$name" core-failed
}
# the card's last bytes, which the script's "card" wrote just before
written() {
    [ "$(stat -c %s "$work/$1/data/cards/SLES-99901/card1.ps2")" = 8650752 ] && [ "$(tail -c 16 "$work/$1/data/cards/SLES-99901/card1.ps2" | tr -d '\0' | wc -c)" = 0 ] && ok || bad "$1: the card isn't written"
}
{
for part in console drawing; do
    { stuck "stuck-$part" 1 3500 term <<< "50 card
50 hang $part"; written "stuck-$part"; log "stuck-$part" "error the console doesn't stop$"; } &
done
stuck stuck-menu 1 3500 term <<< "50 hang menu" &
# (this game doesn't use the vector units, so the console goes on, all is kept, and only closing the thread takes for ever)
{ stuck stuck-vectors 0 7500 term <<< "50 card
50 hang vectors"; written stuck-vectors; log stuck-vectors "doesn't stop, but"; } &
wait
{ stuck stuck-disk 1 7500 script <<< "50 card
50 hang disk
51 quit"; written stuck-disk; } &
stuck stuck-end 0 7000 script <<< "50 hang end
51 quit" &
# the graphics are stuck while the game is paused: it can still be kept
{ stuck stuck-paused 0 3500 script <<< "50 card
51 menu
90 hang drawing
91 quit"; written stuck-paused; } &
wait
for part in console drawing menu; do
    for how in close button; do { stuck "$how-$part" 1 4500 script <<< "50 later 1 $how
50 hang $part"; } & done
done
wait
# this opens the menu if the game is only held up, so it ends one that is frozen for ten seconds
stuck keys 1 14000 script <<< "50 later 1 keys
50 hang console"
touch "$work/6.done"; } > "$work/6.log" 2>&1
not_in_log starts "lan:" # a game that doesn't use the network opens nothing
names=$(SLOWER=$slower "$PWD/tests/names.sh" "$program" "$game" "$BIOS" 2>&1)
if grep -q "^names.sh: .* is missing" <<< "$names"; then echo "$names, so the names a desktop shows were not looked at"
else grep -q "^names: all right" <<< "$names" && ok || bad "$names"; fi
[ "$(stat -c '%s %Y' "$BIOS")" = "$bios_before" ] && ok || bad "the BIOS was changed"
else echo "no BIOS given: nothing was started"; fi

"$program" update now 2> /dev/null; [ $? = 2 ] && ok || bad "update takes nothing else"
mkdir -p "$work/pogue/a/runtime"; cp "$program" "$work/pogue/a/runtime/ps2-pogue"
got=$("$work/pogue/a/runtime/ps2-pogue" update 2>&1); [ "$? $got" = "1 ps2-pogue: this one belongs to Pogue, which updates it" ] && ok || bad "update of Pogue's own copy: $got"
"$program" settings > "$work/settings.json" && [ "$(json "$work/settings.json" 'all("default" in x for x in d)')" = True ] && ok || bad settings
"$program" controllers > "$work/controllers.json" && [ "$(json "$work/controllers.json" 'type(d).__name__')" = list ] && ok || bad controllers
after=$(cd "$work/discs" && find . | sort | xargs -d '\n' stat -c '%n %s %Y' | sha256sum)
[ "$before" = "$after" ] && ok || bad "something was written beside the discs"
if [ -n "${BIOS:-}" ]; then
    # The picture of the window and what the desktop knows it by
    mkdir -p "$work/icon"
    env -u VK_DRIVER_FILES HOME="$work/icon" XDG_CONFIG_HOME="$work/icon" XDG_CACHE_HOME="$work/icon/cache" SDL_AUDIO_DRIVER=dummy PS2_POGUE_DATA="$work/icon/data" \
        timeout -k 5 $((400 * ${slower:-1})) tests/hidden-desktop.sh x11 python3 -I tests/icon.py "$program" launch "$game" --windowed --bios "$BIOS" --set renderer=software --set resolution=1
    case $? in 0) ok ;; 77) echo "(not tried: the window's picture or what the desktop knows it by, which needs an X server with xprop and xwininfo)" ;; *) bad "the window's picture or what the desktop knows it by" ;; esac
fi
for n in 1 2 3 4 5 6; do
    [ -f "$work/$n.log" ] || continue
    cat "$work/$n.log"
    [ -e "$work/$n.done" ] || bad "part $n of the tests stopped in the middle"
done
echo "$(cat "$work/passed" 2> /dev/null | wc -l) passed, $(cat "$work/failed" 2> /dev/null | wc -l) failed"
[ -s "$work/passed" ] && [ ! -e "$work/failed" ]
