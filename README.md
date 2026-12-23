<p align="center"><img src=".github/ps2-pogue.svg" width="128" alt=""></p>

<h1 align="center">ps2-pogue</h1>

<p align="center"><i>PlayStation 2 games for Pogue.</i></p>

Runs PlayStation 2 games for [Pogue](https://github.com/geoffwoollams/pogue). It is [PCSX2](https://github.com/PCSX2/pcsx2)
without an interface: no menus, launcher or settings window. The game opens in a window of its own, with its own name, and the
program ends when the game does.

It needs 64-bit Linux (glibc 2.35 or later) and Vulkan 1.1 or OpenGL 3.3. There are two programs, used in the same way:

- **x86-64**, for processors with SSE4.1 (Intel from 2008, AMD from 2011);
- **ARM64**, around [ARMSX2](https://github.com/ARMSX2/ARMSX2) instead, a fork of PCSX2, as PCSX2 itself is far too slow there. The
  ARM64 program is experimental.

**It also needs the BIOS of a PlayStation 2 of your own.** There is none here, and no link to one.

## Using it

```
ps2-pogue info PATH                # the games at PATH: names, serials, regions, discs (JSON), without starting them
ps2-pogue bios PATH                # which files at PATH are a console's BIOS, the best first (JSON)
    --region NAME        the best for a game from America, Europe, Japan, ...
ps2-pogue patches PATH             # the patches for the game at PATH (JSON)
ps2-pogue settings                 # what --set takes (JSON)
ps2-pogue controllers              # the controllers plugged in (JSON)
ps2-pogue launch PATH --bios PATH  # shows the game, returns when it ends
    --title NAME         the window's title
    --disc PATH          a disc of the game's set, in order; once for each
    --player DEVICE=N    gives a controller's id, or keyboard, to player N; the rest are player 1's
    --only-players       uses nothing but the devices --player names, in front or not
    --windowed           starts in a window rather than full screen
    --set NAME=VALUE     a setting
    --patch NAME         uses one of the game's patches; once for each
ps2-pogue version
```

`PATH` is a disc image (`.iso`, `.chd`, `.cso`, `.zso`, `.gz`, `.cue` with `.bin`, `.img`, `.mdf`, or a list of discs, `.m3u`), a
program (`.elf`), or a folder with games anywhere in it. `launch` finds the other discs of a set by itself when they are beside the
first. `--bios` takes a file, or a folder with several, of which it uses the best for the game's region.

What goes wrong is told as `{"error": {"code": ..., "message": ...}}` with exit status 1.

### Settings

| | |
|---|---|
| `resolution=auto` | times the console's own, `1` to `8`; `auto` fits the display and the graphics card |
| `widescreen=off` | `on`: 3D scenes fill a 16:9 picture, in games with a patch for it |
| `no_interlacing=on` | whole pictures in place of every other line, in games with a patch for it |
| `picture_shape=auto` | `4:3`, `16:9` (for games with a widescreen option of their own), `stretch` |
| `texture_filter=game` | `smooth`, `sharp` |
| `anisotropic_filter=auto` | `off`, `2`, `4`, `8`, `16` |
| `accuracy=normal` | `fast`, `high`, `full`: how exactly light and see-through things are drawn |
| `screen=smooth` | `sharp`, `pixels` |
| `frame_limit=on` | `off`: as fast as it goes |
| `speed=100` | percent, 25 to 400 |
| `fast_boot=on` | `off`: the console's own start first |
| `fast_loading=off` | `on`: the disc is read faster |
| `rumble=on` | |
| `lan_play=on` | `off`: games can't use the network |
| `lan_peers=` | addresses or names of computers to play with that aren't found by themselves, separated by commas |
| `memory_cards=game` | `shared`: one card for all games |
| `second_card=off` | `on`: a card in the second slot |
| `show_fps=off` | |
| `volume=` | 0 to 100; as it was last time without it |
| `renderer=auto` | `vulkan`, `opengl`, `software` |
| `graphics_card=auto` | `fast`, `saving`: which, where there are two |
| `core.SECTION/NAME=VALUE` | any of PCSX2's own |

Some games need settings of their own to look right. PCSX2 knows thousands of them, and ps2-pogue adds those for
Gran Turismo 4; they are used without asking. What is given with `--set` always wins.

### Patches

Thousands of games have patches: a wider picture, 60 frames a second, 480p, no blur, faults mended. `ps2-pogue patches PATH` lists the
ones for a game, and `--patch` uses them by name. The two most common are settings instead: `widescreen` and `no_interlacing`. But for
`no_interlacing`, none is used unless you ask for it.

The patches are PCSX2's ([pcsx2_patches](https://github.com/PCSX2/pcsx2_patches)). `downloads_ps2.txt` says
where they come from, and they go into `patches/` in the data folder.

### Playing

The menu (save and load state, change disc, volume, screenshot, quit) opens with the Guide button, View+B, or Shift+Esc. F11 or
Alt+Enter goes in and out of full screen. Keys: arrows for the direction pad, WASD and IJKL for the sticks, Space, C, R
and F for cross, circle, square and triangle, Q and E for L1 and R1, Z and X for L2 and R2, Enter for start, Tab for select.

### Playing with others

Games for several consoles on a local network find each other by themselves, on one computer, a local network or a VPN such as Tailscale or
WireGuard: choose the game's own mode for it on each. `lan_peers` names computers that can't be found that way, on one side only. The game
isn't paused by the menu while it is played with others. A firewall has to let the UDP ports 27520 to 27527 through.

In Gran Turismo 4 this is Arcade Mode's Multi-LAN Race. One player has to be the host: Options, LAN Settings, Host, and the number of players.
Its races get slower when the way to the others takes long, from about 50 ms there and back; Network Traffic: Light, in the same place, helps.

### Files

Memory cards, states, patches, caches and `log.txt` live in `~/.local/share/ps2-pogue/`, or in the folder `PS2_POGUE_DATA` names.
Nothing is ever written beside a game or a BIOS.

## Licences

ps2-pogue's own work is under the GNU General Public License, version 3 or later ([LICENSE](LICENSE)), with one additional term under its
section 7(b): the attribution **"Based on ps2-pogue by Geoff Woollams, https://github.com/geoffwoollams/ps2-pogue"** must be kept in every copy,
modified version and work based on it. See [NOTICE](NOTICE). PCSX2, ARMSX2 and the other parts in `upstream/` keep their own licences; our changes to them are in `patches/`. A release
has the licences of everything in it in `THIRD-PARTY`, and all the source beside it.

There is nothing of Sony's in this repository or its releases, and no games. PlayStation is a trademark of Sony Interactive
Entertainment, which has no part in this project.
