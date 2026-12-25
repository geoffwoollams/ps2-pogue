#!/usr/bin/env python3
"""The network configuration on Gran Turismo 4's memory card, without the game: a small disc with its number, and cards made here.
Nothing is shown: the program ends when it finds no screen, after the card is ready. Run by tests/run.sh:
netconf.py PROGRAM DISC OTHER_DISC BIOS FOLDER"""
import glob
import os
import random
import resource
import shutil
import signal
import struct
import subprocess
import sys
import time

program, disc, other_disc, bios, work = sys.argv[1:]
slower = int(os.environ.get("SLOWER", "1"))
NAMES = {b"BWNETCNF", b"net000.cnf", b"ifc000.dat", b"dev000.dat"}
END, USED, FREE = 0xFFFFFFFF, 0x80000000, 0x7FFFFFFF
passed = failed = 0


def check(good, what):
    global passed, failed
    if good: passed += 1
    else:
        failed += 1
        print("FAILED: network configuration:", what, flush=True)


COLUMNS = [0] * 256
for _byte in range(1, 256):
    _low = (_byte & -_byte).bit_length() - 1
    COLUMNS[_byte] = COLUMNS[_byte & _byte - 1] ^ (0x07, 0x16, 0x25, 0x34, 0x43, 0x52, 0x61, 0x70)[_low]
ODD = [bin(byte).count("1") & 1 for byte in range(256)]


def codes(page):
    """The 12 bytes for finding mistakes in 512"""
    out = b""
    for part in range(0, 512, 128):
        columns, line_0, line_1 = 0x77, 0x7F, 0x7F
        for i, byte in enumerate(page[part:part + 128]):
            columns ^= COLUMNS[byte]
            if ODD[byte]: line_0 ^= ~i & 0x7F; line_1 ^= i
        out += bytes([columns, line_0, line_1])
    return out


class Card:
    """A card's file system, read and written without the program's code"""
    def __init__(self, data):
        self.page = 528 if len(data) % 528 == 0 else 512
        self.data = bytearray(data)
        self.first, self.last = struct.unpack_from("<II", data, 0x34)
        self.index = struct.unpack_from("<I", data, 0x50)[0]

    def get(self, n): return b"".join(bytes(self.data[(n * 2 + i) * self.page:(n * 2 + i) * self.page + 512]) for i in (0, 1))

    def put(self, n, what):
        what = what.ljust(1024, b"\0")
        for i in (0, 1):
            half, at = what[i * 512:i * 512 + 512], (n * 2 + i) * self.page
            self.data[at:at + self.page] = half + (codes(half) + bytes(4) if self.page == 528 else b"")

    def table(self, n): return struct.unpack_from("<I", self.get(self.index), n // 256 * 4)[0]
    def next(self, n): return struct.unpack_from("<I", self.get(self.table(n)), n % 256 * 4)[0]

    def link(self, n, to):
        data = bytearray(self.get(self.table(n)))
        struct.pack_into("<I", data, n % 256 * 4, to)
        self.put(self.table(n), bytes(data))

    def free(self):
        whole = b"".join(self.get(self.table(n)) for n in range(0, self.last, 256))
        return [n for n, to in enumerate(struct.unpack_from("<%dI" % self.last, whole)) if to == FREE]

    def chain(self, n):
        out = [n]
        while (n := self.next(n)) != END:
            assert n & USED and len(out) <= self.last, "a chain leads nowhere"
            out.append(n := n & ~USED)
        return out

    def read(self, n): return b"".join(self.get(self.first + i) for i in self.chain(n))

    def store(self, what):
        parts = [what[i:i + 1024] for i in range(0, len(what), 1024)] or [b""]
        places = self.free()[:len(parts)]
        for i, (place, part) in enumerate(zip(places, parts)):
            self.put(self.first + place, part)
            self.link(place, places[i + 1] | USED if i + 1 < len(places) else END)
        return places[0]

    @staticmethod
    def entry(mode, length, place, name): return struct.pack("<HHI8sII8s", mode, 0, length, bytes(8), place, 0, bytes(8)).ljust(64, b"\0") + name.ljust(448, b"\0")

    def add(self, name, files):
        inside = [self.entry(0x8427, 0, 0, b"."), self.entry(0x8427, 0, 0, b"..")]
        inside += [self.entry(0x8497, len(data), self.store(data), file) for file, data in files.items()]
        place, count = self.store(b"".join(inside)), struct.unpack_from("<I", self.get(self.first), 4)[0]
        chain = self.chain(0)
        if count // 2 == len(chain):
            new = self.store(b"")
            self.link(chain[-1], new | USED)
            chain.append(new)
        at = self.first + chain[count // 2]
        data = bytearray(self.get(at))
        data[count % 2 * 512:count % 2 * 512 + 512] = self.entry(0x8427, len(inside), place, name)
        self.put(at, bytes(data))
        data = bytearray(self.get(self.first))
        struct.pack_into("<I", data, 4, count + 1)
        self.put(self.first, bytes(data))

    def fill(self, left):
        full = self.free()[left:]
        for part in {n // 256 for n in full}:
            data = bytearray(self.get(self.table(part * 256)))
            for n in full:
                if n // 256 == part: struct.pack_into("<I", data, n % 256 * 4, END)
            self.put(self.table(part * 256), bytes(data))

    def tree(self):
        """Each folder's entry, and its files' entries and contents"""
        out, root = {}, self.read(0)
        for i in range(2, struct.unpack_from("<I", root, 4)[0]):
            folder = root[i * 512:i * 512 + 512]
            _, _, count, _, place = struct.unpack_from("<HHI8sI", folder)
            inside, files = self.read(place), {}
            for k in range(2, count):
                file = inside[k * 512:k * 512 + 512]
                _, _, length, _, at = struct.unpack_from("<HHI8sI", file)
                files[file[64:96].rstrip(b"\0")] = file, self.read(at)[:length]
            out[folder[64:96].rstrip(b"\0")] = folder, files
        return out

    def sound(self):
        """No cluster in two chains, and every page that was written has the right codes"""
        seen, root = self.chain(0), self.read(0)
        for folder, files in self.tree().values():
            for entry in [folder] + [file for file, _ in files.values()]: seen += self.chain(struct.unpack_from("<I", entry, 16)[0])
        if len(seen) != len(set(seen)): return False
        if self.page == 512: return True
        used = [self.first + n for n in seen] + [self.index] + [self.table(n) for n in range(0, self.last, 256)]
        pages = [bytes(self.data[at:at + 524]) for n in used for at in (n * 1056, n * 1056 + 528)]
        return all(page[512:] == codes(page[:512]) for page in pages)


def start(name, card=None, game=disc, options=(), wait=None, limit=None):
    """The card after a start: `wait` ends the program after so many seconds, `limit` is the longest file it can write"""
    data = os.path.join(work, name)
    folder = glob.glob(data + "/cards/*/card1.ps2")
    if card is not None:
        path = os.path.join(data, "cards", "SCUS-97328" if game == disc else "SLES-99901", "card1.ps2")
        os.makedirs(os.path.dirname(path), exist_ok=True)
        with open(path, "wb") as file: file.write(card)
    else: path = folder[0] if folder else os.path.join(data, "cards/SCUS-97328/card1.ps2")
    def limited():
        if limit is not None: resource.setrlimit(resource.RLIMIT_FSIZE, (limit, limit)); resource.setrlimit(resource.RLIMIT_CORE, (0, 0))
    os.makedirs(data, exist_ok=True)
    env = dict(os.environ, HOME=data, PS2_POGUE_DATA=data, SDL_VIDEO_DRIVER="none-here")
    process = subprocess.Popen([program, "launch", game, "--windowed", "--bios", bios, *options], env=env, preexec_fn=limited,
                               stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    try: process.wait(wait if wait is not None else 60 * slower)
    except subprocess.TimeoutExpired: process.kill(); process.wait()
    with open(path, "rb") as file: return file.read()


def only_added(before, after):
    old, new = Card(before), Card(after)
    was, now = old.tree(), new.tree()
    added = now.pop(b"BWNETCNF", None)
    return added is not None and set(added[1]) == NAMES and now == was and b"BWNETCNF" not in was and len(before) == len(after) and new.sound()


shutil.rmtree(work, ignore_errors=True)
empty = start("off", options=("--set", "lan_play=off"))
check(b"BWNETCNF" not in empty and Card(empty).tree() == {}, "a new card with lan_play off is empty")
first = start("new")
check(only_added(empty, first), "a new card gets one")
check(start("new") == first, "the next start changes nothing")
before = os.path.join(work, "new/cards/SCUS-97328/card1.ps2.before")
kept = os.stat(before).st_ino
check(start("new") == first and os.stat(before).st_ino == kept, "the copy of a card isn't written again for nothing")

random.seed(4)
saves = Card(empty)
saves.add(b"BASCUS-97328GAMEDATA", {b"garage": random.randbytes(200000), b"icon.sys": random.randbytes(964), b"nothing": b""})
check(only_added(bytes(saves.data), start("saves", saves.data)), "a card with a save keeps it as it was")
saves.add(b"BESLES-00001", {b"BESLES-00001": random.randbytes(5000)})
two = bytes(saves.data)
with_two = start("saves", two)
check(only_added(two, with_two), "a card with two saves keeps them as they were")
plain = b"".join(two[i:i + 512] for i in range(0, len(two), 528))
got = start("plain", plain)
check(only_added(plain, got) and got == b"".join(with_two[i:i + 512] for i in range(0, len(with_two), 528)), "a card without check codes")
check(start("option", two, options=("--set", "lan_play=off")) == two, "lan_play off leaves a card alone")
check(start("game", two, game=other_disc) == two, "another game's card is left alone")

for left, fits in ((0, False), (6, False), (7, False), (8, True)):
    full = Card(two)
    full.fill(left)
    after = start("full", full.data)
    check(only_added(bytes(full.data), after) if fits else after == full.data, f"a card with {left} KB free")

ours = {name: data for name, (_, data) in Card(first).tree()[b"BWNETCNF"][1].items()}
for name, files in {"a console's own": {**ours, b"icon.sys": bytes(964)}, "one with a list of its own": {**ours, b"BWNETCNF": ours[b"BWNETCNF"][::-1]},
                    "one with other files": {b"BWNETCNF": b"0,1,net000.cnf,Mine\n"}, "an empty one": {}}.items():
    theirs = Card(two)
    theirs.add(b"BWNETCNF", files)
    check(start("theirs", theirs.data) == theirs.data, f"a configuration that is there stays: {name}")

bad = Card(two)
bad.link(0, 0 | USED)
check(start("bad", bad.data) == bad.data, "a card whose root folder has no end is left alone")
longer = Card(two)
data = bytearray(longer.get(longer.first))
struct.pack_into("<I", data, 4, 900)
longer.put(longer.first, bytes(data))
check(start("longer", longer.data) == longer.data, "a card whose root folder is shorter than it says is left alone")
with open(os.path.join(work, "longer/cards/SCUS-97328/card1.ps2.before"), "rb") as file: check(file.read() == longer.data, "the copy of a card is of this one")
struct.pack_into("<I", data, 4, 2 * len(longer.chain(0)) + 1)
longer.put(longer.first, bytes(data))
check(start("longer", longer.data) == longer.data, "a card whose root folder says it has one entry too many is left alone")
start("longer", two)
with open(os.path.join(work, "longer/cards/SCUS-97328/card1.ps2.before"), "rb") as file: check(file.read() == two, "the copy of a card is renewed")
for name, card in (("cut", two[:528 * 1000]), ("noise", two[:1024] + random.randbytes(len(two) - 1024))):
    path = os.path.join(work, name, "cards/SCUS-97328/card1.ps2")
    start(name, card)
    kept = [p for p in (path, path + ".damaged") if os.path.exists(p) and open(p, "rb").read() == card]
    check(kept, f"a card that is only {name} is kept")

# With another console's settings beside the BIOS, whose number the files are for
settings = glob.glob(work + "/saves/**/*.nvm", recursive=True)
place = os.path.dirname(settings[0]) if settings else next(d for d, _, f in os.walk(work + "/saves/bios") if f)
number = bytearray(1024)
number[0x1C0:0x1C8] = number[0x1E0:0x1E8] = bytes([1, 2, 3, 4, 5, 6, 7, 8])
number[0x2C0:0x2D0] = number[0x310:0x320] = b"\1" * 16
with open(settings[0] if settings else place + "/bios.nvm", "wb") as file: file.write(number)
renewed = start("saves")
was, now = Card(with_two).tree(), Card(renewed).tree()
old, new = was.pop(b"BWNETCNF"), now.pop(b"BWNETCNF")
check(was == now and Card(renewed).sound() and old[0] == new[0] and {n for n in NAMES if old[1][n] != new[1][n]} == {b"ifc000.dat", b"dev000.dat"},
      "another console's number changes these two files alone")

# Cut short: no room for the file, and the program ended at any moment
cards = os.path.join(work, "short/cards/SCUS-97328")
os.makedirs(cards + "/card1.ps2.before.new")    # so that the copy of the card as it was isn't what ends
for limit in (1 << 16, 1 << 20, 5 << 20, len(two) - 1):
    card, draft = start("short", two, limit=limit), cards + "/card1.ps2.new"
    check(card == two and os.path.exists(draft) and os.path.getsize(draft) == limit, f"a write that ends after {limit} bytes")
check(start("short") == with_two, "and what it left doesn't matter to the next start")
begun = time.time()
start("killed", two)
whole, seen = time.time() - begun, set()
kills = 40 if slower == 1 else 8
for i in range(kills):
    card = start("killed", two, wait=whole * 1.2 * i / kills)
    seen.add(card)
    if card not in (two, with_two): break
check(seen <= {two, with_two}, "a program ended at any moment leaves the old card or the new one")
check(start("killed") == with_two, "and the start after that is as ever")
print(f"network configuration: {passed} passed, {failed} failed")
sys.exit(failed > 0)
