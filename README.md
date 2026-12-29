<p align="center"><img src=".github/ps2-pogue.svg" width="128" alt=""></p>

<h1 align="center">ps2-pogue</h1>

<p align="center"><i>PlayStation 2 games for Pogue.</i></p>

Runs PlayStation 2 games for [Pogue](https://github.com/geoffwoollams/pogue). It is [PCSX2](https://github.com/PCSX2/pcsx2)
without an interface: no menus, launcher or settings window. The game opens in a window of its own, with its own name, and the
program ends when the game does.

It needs 64-bit Linux on x86-64 (glibc 2.35 or later), a processor with SSE4.1 (Intel from 2008, AMD from 2011), and Vulkan 1.1 or
OpenGL 3.3.

**It also needs the BIOS of a PlayStation 2 of your own.** There is none here, and no link to one. Which file it is: [The BIOS](https://github.com/geoffwoollams/ps2-pogue/wiki/Home#the-bios).

## Using it

```
ps2-pogue launch "My Game.iso" --bios my-bios.bin --set widescreen=on
```

It plays disc images (`.iso`, `.chd`, `.cso`, `.zso`, `.gz`, `.cue` with `.bin`, `.img`, `.mdf`, or a list of discs, `.m3u`) and programs
(`.elf`), and finds the other discs of a set by itself when they are beside the first. The other commands and options, the keys and patches are in
[Using it without Pogue](https://github.com/geoffwoollams/ps2-pogue/wiki/Using-it-without-Pogue), and all the settings in [Settings](https://github.com/geoffwoollams/ps2-pogue/wiki/Settings).

`ps2-pogue update` gets the newest release and puts it in place of this one; saves, states and settings stay. Pogue updates
the copy it has by itself.

The menu (save and load state, change disc, volume, screenshot, quit) opens with View+B on a controller or Shift+Esc. F11 or
Alt+Enter goes in and out of full screen.

Games for several consoles on a local network find each other by themselves, on one computer, a local network or a VPN such as Tailscale or
WireGuard: choose the game's own mode for it on each. A firewall has to let the UDP ports 27520 to 27527 through. More, with Gran Turismo 4's
LAN race step by step, is in [Playing together](https://github.com/geoffwoollams/ps2-pogue/wiki/Playing-together).

Memory cards, states, patches and `log.txt` live in `~/.local/share/pogue/runnerdata/ps2-pogue/`. Nothing is ever written beside a game or a BIOS. When something
goes wrong, see [Troubleshooting](https://github.com/geoffwoollams/ps2-pogue/wiki/Troubleshooting).

The patches are PCSX2's ([pcsx2_patches](https://github.com/PCSX2/pcsx2_patches)).

## Compared to PCSX2

- A game starts from Pogue or with one command, without menus or a launcher to go through, and the program ends when the game does.
- Games with a mode for several consoles find each other on a local network or a VPN, with no network adapter to set up. Several copies can
  also play on one computer, each with its own controller.
- A game that is stuck still ends within seconds, and what it wrote to its memory cards is written first.
- Repaired: a game no longer crashes when its picture is taken while the screen is blank, and two `.gz` images with the same name no longer
  share an index.
- Less processor time while waiting for the next frame: 5 to 6 points less of one processor thread at normal speed, measured on a laptop.
- Shorter stutters the first time something is drawn: in a racing game on that laptop, with NVIDIA graphics, the longest went from 114 ms to
  86 ms.
- The network's thread sleeps while a game doesn't use the network.
- Damaged disc images are refused rather than breaking the program, and what comes from patch files, saved states and the network is checked
  more closely.

## Thanks

To the developers of [PCSX2](https://github.com/PCSX2/pcsx2), whose years of work run these games, and to the people who make its
[patches](https://github.com/PCSX2/pcsx2_patches). To the developers of [ARMSX2](https://github.com/ARMSX2/ARMSX2), whose code is part of the
source here. And to the authors of SDL and of the other libraries it is built with.

## Licences

ps2-pogue's own work is under the GNU General Public License, version 3 or later ([LICENSE](LICENSE)), with one additional term under its
section 7(b): the attribution **"Based on ps2-pogue by Geoff Woollams, https://github.com/geoffwoollams/ps2-pogue"** must be kept in every copy,
modified version and work based on it. See [NOTICE](NOTICE). PCSX2, ARMSX2 and the other parts in `upstream/` keep their own licences; our changes to them are in `patches/`. A release
has the licences of everything in it in `THIRD-PARTY`, and all the source beside it.

There is nothing of Sony's in this repository or its releases, and no games. PlayStation is a trademark of Sony Interactive
Entertainment, which has no part in this project.
