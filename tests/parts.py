#!/usr/bin/env python3
"""Windows inside another program's (POGUE_WINDOW_PARENT): parts.py PROGRAM DISC BIOS FOLDER, on an X server of its own.
This is the other program: a window with two parts, which it gives new sizes while a game runs in each."""
import atexit
import ctypes
import os
import re
import signal
import subprocess
import sys
import time

program, disc, bios, work = sys.argv[1:]
slower = int(os.environ.get("SLOWER", "1"))
passed = failed = 0
WIDTH, HEIGHT = 1280, 720
CONFIGURE_REQUEST, MAP_REQUEST = 23, 20
REDIRECT = 1 << 20

x11 = ctypes.CDLL("libX11.so.6")
Id, Pointer, Int = ctypes.c_ulong, ctypes.c_void_p, ctypes.c_int
x11.XOpenDisplay.restype = Pointer
x11.XCreateSimpleWindow.restype = x11.XInternAtom.restype = x11.XGetPixel.restype = Id
x11.XGetImage.restype = Pointer
x11.XGetPixel.argtypes = [Pointer, Int, Int]
x11.XDestroyImage.argtypes = [Pointer]
Handler = ctypes.CFUNCTYPE(Int, Pointer, Pointer)
ignore = Handler(lambda display, error: 0)  # a game's window may be gone already
x11.XSetErrorHandler(ignore)
display = Pointer(x11.XOpenDisplay(None))
if not display: sys.exit("parts.py: no X server")
root = Id(x11.XDefaultRootWindow(display))


def check(good, what):
    global passed, failed
    if good: passed += 1
    else:
        failed += 1
        print("FAILED: parts:", what, flush=True)


def window(parent, x, y, width, height):
    made = Id(x11.XCreateSimpleWindow(display, parent, x, y, width, height, 0, Id(0), Id(0x0000FF)))
    x11.XMapWindow(display, made)
    return made


def geometry(of):
    """x, y, width, height"""
    top, x, y, width, height, border, depth = Id(), Int(), Int(), *(ctypes.c_uint() for _ in range(4))
    if not x11.XGetGeometry(display, of, *map(ctypes.byref, (top, x, y, width, height, border, depth))): return None
    return x.value, y.value, width.value, height.value


def children(of):
    top, above, list_, count = Id(), Id(), ctypes.POINTER(Id)(), ctypes.c_uint()
    x11.XQueryTree(display, of, *map(ctypes.byref, (top, above, list_, count)))
    found = [list_[i] for i in range(count.value)]
    if found: x11.XFree(list_)
    return found


def focus():
    held, how = Id(), Int()
    x11.XGetInputFocus(display, ctypes.byref(held), ctypes.byref(how))
    return held.value


def pixel(of, x, y):
    image = x11.XGetImage(display, of, x, y, 1, 1, Id(0xFFFFFFFF), 2)
    if not image: return None
    value = x11.XGetPixel(image, 0, 0)
    x11.XDestroyImage(image)
    return value >> 16 & 255, value >> 8 & 255, value & 255


class Part:
    def __init__(self, name, x, y, width, height, *options):
        self.asked = 0  # how often its game's window wanted to be elsewhere or larger
        self.size = width, height
        self.window = window(whole, x, y, width, height)
        x11.XSelectInput(display, self.window, ctypes.c_long(REDIRECT))
        self.folder = os.path.join(work, name)
        os.makedirs(self.folder, exist_ok=True)
        self.script = self.folder + "/script"
        with open(self.script, "w") as file: file.write("follow\npads 1\n")
        env = dict(os.environ, HOME=self.folder, PS2_POGUE_DATA=self.folder + "/data", PS2_POGUE_SCRIPT=self.script,
                   POGUE_WINDOW_PARENT=str(self.window.value), SDL_WINDOW_ACTIVATE_WHEN_SHOWN="0")
        # (without --windowed: it would be full screen)
        self.process = subprocess.Popen([program, "launch", disc, "--bios", bios, *options], env=env,
                                        stdout=open(self.folder + "/out", "w"), stderr=open(self.folder + "/err", "w"))
        atexit.register(self.process.kill)

    def resize(self, x, y, width, height):
        self.size = width, height
        x11.XMoveResizeWindow(display, self.window, x, y, width, height)
        for child in children(self.window): x11.XMoveResizeWindow(display, Id(child), 0, 0, width, height)

    def log(self):
        try:
            with open(self.folder + "/data/log.txt", errors="replace") as file: return file.read()
        except OSError: return ""

    def do(self, line):
        with open(self.script, "a") as file: file.write(line + "\n")

    def fills(self):
        """One window, all of the part, and in it the console's picture: 4:3, in the middle, black beside or above it"""
        inside = children(self.window)
        if len(inside) != 1 or geometry(Id(inside[0])) != (0, 0, *self.size): return False
        width, height = self.size
        wide = min(width, height * 4 // 3)
        high = wide * 3 // 4
        left, top = (width - wide) // 2, (height - high) // 2
        # the program's picture is red, but for its edges
        red = all((pixel(Id(inside[0]), x, y) or (0, 0, 0))[0] > 200
                  for x in (left + wide // 6, left + wide * 5 // 6) for y in (top + high // 5, top + high * 4 // 5))
        black = left < 8 or pixel(Id(inside[0]), left // 2, height // 2) == pixel(Id(inside[0]), width - left // 2, height // 2) == (0, 0, 0)
        return red and black and (top < 8 or pixel(Id(inside[0]), width // 2, top // 2) == (0, 0, 0))


parts = []


def serve(seconds, until=lambda: False):
    """Does what a window manager does, until something is so"""
    end = time.monotonic() + seconds * slower
    event = (ctypes.c_long * 24)()
    while time.monotonic() < end:
        while x11.XPending(display):
            x11.XNextEvent(display, event)
            kind = ctypes.cast(event, ctypes.POINTER(Int))[0]
            part = next((part for part in parts if part.window.value == event[4]), None)
            if not part: continue
            if kind == MAP_REQUEST:
                x11.XMoveResizeWindow(display, Id(event[5]), 0, 0, *part.size)
                x11.XMapWindow(display, Id(event[5]))
            elif kind == CONFIGURE_REQUEST: part.asked += 1
        if until(): return True
        time.sleep(0.05)
    return bool(until())


whole = window(root, 0, 0, WIDTH, HEIGHT)
# as on a desktop with a window manager: without one SDL takes the keyboard's focus by itself
for name, of in (("_NET_SUPPORTING_WM_CHECK", root), ("_NET_SUPPORTING_WM_CHECK", whole)):
    x11.XChangeProperty(display, of, Id(x11.XInternAtom(display, name.encode(), 0)), Id(33), 32, 0, ctypes.byref(whole), 1)
x11.XSync(display, 0)
x11.XSetInputFocus(display, whole, 1, Id(0))
half = WIDTH // 2
renderers = os.environ.get("RENDERERS", "auto opengl").split()
for i, renderer in enumerate(renderers):
    parts.append(Part(f"part-{i + 1}", i * half, 0, half, HEIGHT, "--set", f"renderer={renderer}"))
    x11.XSync(display, 0)
for part, renderer in zip(parts, renderers):
    check(serve(180, part.fills), f"{renderer}: doesn't fill its half: {[geometry(Id(child)) for child in children(part.window)]}")
    check(f"window: in {part.window.value}, {half}x{HEIGHT}" in part.log(), f"{renderer}: doesn't know its size at the start")
    check(re.search(r"game: .*, [12] times the resolution", part.log()), f"{renderer}: the resolution isn't Automatic's")
asked = [part.asked for part in parts]
# another size, twice: a quarter, then all the width
for sizes in (((0, 0, half, HEIGHT // 2), (half, 0, half, HEIGHT // 2)), ((0, 0, WIDTH, HEIGHT // 2), (0, HEIGHT // 2, WIDTH, HEIGHT // 2))):
    for part, size in zip(parts, sizes): part.resize(*size)
    for part, renderer in zip(parts, renderers): check(serve(20, part.fills), f"{renderer}: isn't {part.size} after a change")
# what would change a window of its own
for part in parts:
    for line in ("key F11", "+20 keydown Left Alt", "+2 key Return", "+4 keyup Left Alt", "+20 menu", "+60 press circle"): part.do(line)
serve(3)
for part, renderer in zip(parts, renderers):
    check(serve(10, part.fills), f"{renderer}: isn't as it was after F11, Alt+Enter and the menu")
check([part.asked for part in parts] == asked, "a game wants its window elsewhere")
check(focus() == whole.value, "a game has taken the keyboard's focus")
# one is told to end, and the other gets the room
last = parts[-1]
for part in parts:
    part.process.send_signal(signal.SIGTERM)
    check(serve(20, lambda: part.process.poll() is not None) and part.process.returncode == 0, f"SIGTERM: status {part.process.poll()}")
    check("\nstopped" in part.log(), "a game that was told to end hasn't stopped properly")
    card = part.folder + "/data/cards/SLES-99901/card1.ps2"
    check(os.path.exists(card) and os.path.getsize(card) == 8650752, "no memory card")
    if part is not last:
        last.resize(0, 0, WIDTH, HEIGHT)
        check(serve(20, last.fills), "the last one doesn't fill the whole window")
# the other program is gone, and its windows with it
for renderer in renderers:
    for i in range(int(os.environ.get("GONE", "3"))):
        part = Part(f"gone-{renderer}-{i + 1}", 0, 0, half, HEIGHT, "--set", f"renderer={renderer}")
        parts.append(part)
        x11.XSync(display, 0)
        check(serve(180, part.fills), f"{renderer}: doesn't fill its half again")
        x11.XDestroyWindow(display, part.window)
        x11.XSync(display, 0)
        started = time.monotonic()
        ended = serve(20, lambda: part.process.poll() is not None)
        print(f"{renderer}: without its parent it ran for {time.monotonic() - started:.1f} s", flush=True)
        check(ended and part.process.returncode == 0, f"{renderer}: status {part.process.poll()} without its parent")
        check("\nstopped" in part.log(), f"{renderer}: hasn't stopped properly without its parent")
        if not ended: part.process.kill()
print(f"parts: {passed} passed, {failed} failed")
