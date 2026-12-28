#!/usr/bin/env python3
"""Several copies with a controller each (--only-players): players.py PROGRAM DISC BIOS FOLDER
With /dev/uinput it makes controllers of one model. The whole computer sees those, so tests/run.sh leaves it out unless UINPUT=1."""
import atexit
import errno
import fcntl
import json
import os
import re
import struct
import subprocess
import sys
import threading
import time

program, disc, bios, work = sys.argv[1:]
slower = int(os.environ.get("SLOWER", "1"))
passed = failed = 0
EV_SYN, EV_KEY, EV_ABS, EV_FF, EV_UINPUT, FF_RUMBLE = 0, 1, 3, 0x15, 0x101, 0x50
SOUTH, EAST, SELECT = 0x130, 0x131, 0x13A
BUTTONS = [SOUTH, EAST, 0x133, 0x134, 0x136, 0x137, SELECT, 0x13B, 0x13C, 0x13D, 0x13E]
CROSS = "1:6"


def ioctl_number(way, number, size): return way << 30 | size << 16 | ord("U") << 8 | number


CREATE, DESTROY, SETUP, ABS_SETUP = ioctl_number(0, 1, 0), ioctl_number(0, 2, 0), ioctl_number(1, 3, 92), ioctl_number(1, 4, 28)
SET_EV, SET_KEY, SET_ABS, SET_FF = (ioctl_number(1, n, 4) for n in (100, 101, 103, 107))
SET_PHYS = ioctl_number(1, 108, struct.calcsize("P"))
UPLOAD, UPLOADED = ioctl_number(3, 200, 104), ioctl_number(1, 201, 104)
ERASE, ERASED = ioctl_number(3, 202, 12), ioctl_number(1, 203, 12)


def check(good, what):
    global passed, failed
    if good: passed += 1
    else:
        failed += 1
        print("FAILED: players:", what, flush=True)


class Pad:
    """A controller in a socket called `at`; all are of one model"""
    def __init__(self, at):
        self.at, self.file, self.shaken = at, None, 0
        self.plug()

    def plug(self, at=None):
        self.at = at or self.at
        file = self.file = os.open("/dev/uinput", os.O_RDWR | os.O_NONBLOCK)
        for kind in (EV_KEY, EV_ABS, EV_FF): fcntl.ioctl(file, SET_EV, kind)
        for button in BUTTONS: fcntl.ioctl(file, SET_KEY, button)
        for axis in (0, 1, 3, 4): self.axis(axis, -32768, 32767)
        for axis in (2, 5): self.axis(axis, 0, 255)
        for axis in (16, 17): self.axis(axis, -1, 1)
        fcntl.ioctl(file, SET_FF, FF_RUMBLE)
        fcntl.ioctl(file, SET_PHYS, self.at.encode() + b"\0")
        fcntl.ioctl(file, SETUP, struct.pack("4H80sI", 3, 0x1209, 0x5052, 1, b"Test Pad", 16))
        fcntl.ioctl(file, CREATE)
        threading.Thread(target=self.listen, args=(file,), daemon=True).start()

    def axis(self, axis, least, most):
        fcntl.ioctl(self.file, SET_ABS, axis)
        fcntl.ioctl(self.file, ABS_SETUP, struct.pack("Hxx6i", axis, 0, least, most, 0, 0, 0))

    def listen(self, file):
        """Answers as a driver does when a program sends it an effect"""
        while self.file == file:
            try: data = os.read(file, 24)
            except OSError as error:
                if error.errno != errno.EAGAIN: return
                time.sleep(0.01)
                continue
            _, _, kind, code, value = struct.unpack("qqHHi", data)
            if kind == EV_UINPUT:
                begin, end, size = (UPLOAD, UPLOADED, 104) if code == 1 else (ERASE, ERASED, 12)
                request = bytearray(size)
                struct.pack_into("I", request, 0, value)
                fcntl.ioctl(file, begin, request)
                fcntl.ioctl(file, end, request)
            elif kind == EV_FF and value: self.shaken += 1

    def unplug(self):
        file, self.file = self.file, None
        fcntl.ioctl(file, DESTROY)
        os.close(file)

    def button(self, code, down):
        for event in ((EV_KEY, code, down), (EV_SYN, 0, 0)): os.write(self.file, struct.pack("qqHHi", 0, 0, *event))


class Copy:
    def __init__(self, name, *options):
        self.folder = os.path.join(work, name)
        os.makedirs(self.folder, exist_ok=True)
        self.script = self.folder + "/script"
        with open(self.script, "w") as file: file.write("follow\npads 0\n")
        env = dict(os.environ, HOME=self.folder, PS2_POGUE_DATA=self.folder + "/data", PS2_POGUE_SCRIPT=self.script)
        self.process = subprocess.Popen([program, "launch", disc, "--windowed", "--bios", bios, *options], env=env,
                                        stdout=open(self.folder + "/out", "w"), stderr=open(self.folder + "/err", "w"))
        atexit.register(self.process.kill)

    def log(self):
        try:
            with open(self.folder + "/data/log.txt", errors="replace") as file: return file.read()
        except OSError: return ""

    def do(self, line):
        with open(self.script, "a") as file: file.write(line + "\n")

    def until(self, pattern, count=1, seconds=30):
        """The log's lines like this, once there are so many"""
        end = time.time() + seconds * slower
        while time.time() < end:
            if len(found := re.findall(pattern, self.log(), re.M)) >= count: return found
            time.sleep(0.05)
        return re.findall(pattern, self.log(), re.M)

    def held(self):
        before = len(re.findall("^held:", self.log(), re.M))
        self.do("+3 held")
        lines = self.until("^held:(.*)$", before + 1)
        return lines[-1].split() if len(lines) > before else None

    def files(self):
        """The input devices it has open"""
        folder, found = f"/proc/{self.process.pid}/fd", set()
        for each in os.listdir(folder):
            try: path = os.readlink(folder + "/" + each)
            except OSError: continue
            if path.startswith("/dev/input/event"): found.add(path)
        return found


def listed():
    out = subprocess.run([program, "controllers"], capture_output=True, text=True, timeout=30 * slower).stdout
    return [each["id"] for each in json.loads(out) if each["name"] == "Test Pad"]


def who(copies, pad):
    """Which copies hear this controller"""
    pad.button(SOUTH, 1)
    time.sleep(0.3 * slower)
    heard = [n for n, copy in enumerate(copies) if CROSS in (copy.held() or [])]
    pad.button(SOUTH, 0)
    return heard


def ready(pads):
    """Until the system lets this program read them"""
    end = time.time() + 5
    while time.time() < end and len(listed()) < sum(pad.file is not None for pad in pads): time.sleep(0.1)


# plugged in the other way round than their sockets' names
second, first = Pad("test/b"), Pad("test/a")
pads = [first, second]
ready(pads)
ids = listed()
check(len(ids) == 2 and sorted(ids)[1] == sorted(ids)[0] + "#2", f"two of one model are listed as {ids}")
model = sorted(ids)[0]
one = Copy("one", "--only-players", "--player", model + "=1")
one.until("^started in")
# another order for a program that starts now than for one that was there: the first is new to it
first.unplug()
time.sleep(1)
check(who([one], second) == [], "the second one's controller plays for the first copy")
first.plug()
ready(pads)
two = Copy("two", "--only-players", "--player", model + "#2=1")
two.until("^started in")
three = Copy("three", "--only-players", "--player", "keyboard=1")
three.until("^started in")
copies = [one, two, three]
check(who(copies, first) == [0], "the first controller isn't the first copy's alone")
check(who(copies, second) == [1], "the second controller isn't the second copy's alone")
check([len(copy.files()) for copy in copies] == [1, 1, 0], f"open controllers: {[copy.files() for copy in copies]}")

# only its own shakes
for number, copy in enumerate(copies):
    before = [pad.shaken for pad in pads]
    copy.do("shake 1\n+20 shake 1 off")
    time.sleep(1 * slower)
    shaken = [pad.shaken > was for pad, was in zip(pads, before)]
    check(shaken == [number == 0, number == 1], f"copy {number + 1} shakes {shaken}")

# the menu opens in the copy whose controller asks for it
second.button(SELECT, 1), second.button(EAST, 1)
time.sleep(0.3 * slower)
second.button(EAST, 0), second.button(SELECT, 0)
time.sleep(1.5 * slower)
check(who(copies, first) == [0], "another copy's menu takes the first controller")
check(who(copies, second) == [], "the menu doesn't open")   # and its first item leaves it
time.sleep(1.5 * slower)
check(who(copies, second) == [1], "the menu doesn't close")

# both go, and come back the other way round, one of them to another socket
for pad in pads: pad.unplug()
time.sleep(0.5)
second.plug()
time.sleep(0.5)
first.plug("test/c")
ready(pads)
time.sleep(1)
who(copies, first), who(copies, second)     # out of the menu, which has opened as its controller was gone
check(who(copies, second) == [1], "a controller that comes back doesn't play for its copy")
check(who([one, three], second) == [], "a controller that comes back plays for another copy")
check(who([one, three], first) == [0], "a controller in another socket doesn't come back to its copy")
# both come back in other sockets: nothing tells which the first one is, so it waits for the other; then they have the order they had
for pad in pads: pad.unplug()
time.sleep(0.5)
first.plug("test/e")
ready(pads)
time.sleep(1)
check([who(copies, first) for _ in range(2)] == [[], []], "a controller that could be either's plays")
second.plug("test/d")
ready(pads)
time.sleep(1)
who(copies, first), who(copies, second)     # out of the menu
check(who(copies, first) == [0], "the first controller, back with the other, isn't the first copy's alone")
check(who(copies, second) == [1], "the second controller, back with the other, isn't the second copy's alone")
for copy in copies: copy.do("quit")
check([copy.process.wait(30 * slower) for copy in copies] == [0, 0, 0], "the end")
for pad in pads: pad.unplug()
print(f"players: {passed} passed, {failed} failed")
sys.exit(1 if failed else 0)
