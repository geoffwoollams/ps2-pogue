#!/bin/bash
# tests/screen.sh FILE: a picture of the hidden desktop (tests/hidden-desktop.sh), from inside it
if [ -n "${GAMESCOPE_WAYLAND_DISPLAY:-}" ]; then
    gamescopectl screenshot "$1"
    for _ in {1..30}; do [ -s "$1" ] && break; sleep 0.1; done
else import -window root "$1"; fi > /dev/null 2>&1
