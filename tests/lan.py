#!/usr/bin/env python3
"""Network play without a game: two copies of the program on a network of their own (a network namespace), each with the program
bridge() of tests/images.py, and this as a third console. Run by tests/run.sh: lan.py PROGRAM DISC BIOS FOLDER"""
import atexit
import fcntl
import glob
import os
import random
import re
import shutil
import socket
import struct
import subprocess
import sys
import tempfile
import threading
import time

if "LAN_TEST" not in os.environ:
    if subprocess.run(["unshare", "-rn", "true"], capture_output=True).returncode or not shutil.which("ip"):
        sys.exit("lan.py: no network namespaces here")
    os.environ["LAN_TEST"] = "1"
    os.execvp("unshare", ["unshare", "-rn", sys.executable, "-I"] + sys.argv)
subprocess.run(["ip", "link", "set", "lo", "up"], check=True)
program, disc, bios, work = sys.argv[1:]
slower = int(os.environ.get("SLOWER", "1"))
MARK, PORT, FRAME, HELLO, ANSWER, BYE = b"ps2lan", 27520, 0, 1, 2, 3
ME, MY_IP, BRIDGE, ALL = bytes.fromhex("00041fabcdef"), bytes([172, 30, 254, 9]), b"\x88\xb5", b"\xff" * 6
OWN = bytes.fromhex("00041f000001")    # what the bridge takes for its address, as after loading a state of another copy's
passed = failed = 0


def check(good, what):
    global passed, failed
    if good: passed += 1
    else:
        failed += 1
        print("FAILED: network play:", what, flush=True)


def packet(kind, data, version=1): return MARK + bytes([version, kind]) + data
def greeting(kind): return packet(kind, ME + MY_IP + b"test")


def checksum(data):
    total = sum(struct.unpack(">%dH" % ((len(data) + 1) // 2), data + b"\0" * (len(data) % 2)))
    while total >> 16: total = (total & 0xFFFF) + (total >> 16)
    return ~total & 0xFFFF


class Copy:
    def __init__(self, name, *options):
        self.folder, self.options, self.stage = os.path.join(work, name), options, 0
        os.makedirs(self.folder, exist_ok=True)
        self.start()

    def start(self):
        self.script = os.path.join(self.folder, "script")
        with open(self.script, "w") as file: file.write("follow\n")
        env = dict(os.environ, HOME=self.folder, PS2_POGUE_DATA=self.folder + "/data", PS2_POGUE_SCRIPT=self.script)
        self.process = subprocess.Popen([program, "launch", disc, "--windowed", "--bios", bios, *self.options], env=env,
                                        stdout=open(self.folder + "/out", "w"), stderr=open(self.folder + "/err", "w"))

        atexit.register(self.process.kill)   # does nothing to one that has ended

    def do(self, line):
        with open(self.script, "a") as file: file.write(line + "\n")

    def log(self):
        try:
            with open(self.folder + "/data/log.txt", errors="replace") as file: return file.read()
        except OSError: return ""

    @property
    def mac(self):
        found = re.search("this console is (.{17})", self.log())
        return found and bytes.fromhex(found[1].replace(":", ""))

    def end(self):
        self.do("quit")
        try: return self.process.wait(20 * slower)
        except subprocess.TimeoutExpired: self.process.kill()


me = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
me.bind(("127.0.0.1", PORT + 7))
me.settimeout(0.05)
places, addresses, said_bye, greeted = {}, {}, set(), 0


def listen(seconds, wanted=lambda source, frame: False):
    """Takes part as a console does, until a frame is the wanted one"""
    global greeted
    until = time.time() + seconds * slower
    while time.time() < until:
        for each in far: each.look()
        if time.time() - greeted > 1:
            greeted = time.time()
            for port in range(PORT, PORT + 7): me.sendto(greeting(HELLO), ("127.0.0.1", port))
        try: data, at = me.recvfrom(4096)
        except TimeoutError: continue
        if data[:7] != MARK + b"\1": continue
        if data[7] == FRAME:
            if wanted(data[14:20], data[8:]): return data[8:]
        elif data[7] == BYE: said_bye.add(data[8:14])
        else: places[data[8:14]], addresses[data[8:14]] = at, data[14:18]
    return None


def send(mac, frame): me.sendto(packet(FRAME, frame), places[mac])


def order(mac, frame): send(mac, mac + ME + BRIDGE + struct.pack("<H", len(frame)) + frame)


def passed_on(mac, good, seconds=3):
    """The frame the bridge at `mac` got, if it is a good one"""
    def wanted(source, frame):
        size = struct.unpack("<H", frame[14:16])[0]
        return source == mac and frame[12:14] == BRIDGE and good(frame[16:16 + size])
    frame = listen(seconds, wanted)
    return frame and frame[16:]


def ip(source, target, kind, data):
    head = struct.pack(">BBHHHBBH4s4s", 0x45, 0, 20 + len(data), 1, 0, 64, kind, 0, source, target)
    return head[:10] + struct.pack(">H", checksum(head)) + head[12:] + data


def goes(a, b, size):
    """A frame of that size from one copy's console to the other's"""
    body = random.randbytes(size - 14)
    order(a, b + OWN + b"\x08\x00" + body)
    return passed_on(b, lambda got: got[:size] == OWN + a + b"\x08\x00" + body) is not None


def ports():
    with open("/proc/net/udp") as file: return {int(line.split()[1].split(":")[1], 16) for line in file.readlines()[1:]} - {PORT + 7, 4000}


# ---- consoles on other networks: one found by a broadcast, one that Tailscale names, one the player named, and one behind a tunnel

class Far:
    """Has sockets on addresses of this computer's own"""
    def __init__(self, name, number, *at):
        self.name, self.mac, self.got, self.home, self.greeted = name, bytes([0, 4, 0x1F, 0xEE, 0, number]), [], None, 0
        self.sockets = [socket.socket(socket.AF_INET, socket.SOCK_DGRAM) for _ in at]
        for one, address in zip(self.sockets, at): one.bind(address), one.setblocking(False)

    def receive(self):
        for one in self.sockets:
            try:
                while True: yield one.recvfrom(4096)
            except BlockingIOError: pass

    def reply(self, data): self.sockets[0].sendto(data, self.home)

    def look(self):
        for data, at in self.receive():
            if data[:7] != MARK + b"\1" or data[8:14] == self.mac: continue
            self.got.append(data[7:])
            if not self.home and data[8:14] == first.mac: self.home = at
        if self.home and time.time() - self.greeted > 2:
            self.greeted = time.time()
            self.reply(packet(HELLO, self.mac + bytes([172, 30, 253, self.mac[5]]) + b"far!"))


class Tunnel:
    """An interface that hands over whole IP packets"""
    def __init__(self):
        self.file, self.came = os.open("/dev/net/tun", os.O_RDWR | os.O_NONBLOCK), {}
        fcntl.ioctl(self.file, 0x400454CA, struct.pack("16sH22x", b"tunnel", 0x1001))

    def take(self, address):
        while True:
            try: data = os.read(self.file, 4096)
            except BlockingIOError: return self.came.pop(address, [])
            if data[0] == 0x45 and data[9] == 17 and data[22:24] == struct.pack(">H", PORT):
                self.came.setdefault(data[16:20], []).append((data[28:], (data[12:16], data[20:22])))


class Behind(Far):
    """At one address of a tunnel"""
    def __init__(self, name, number, tunnel, address):
        super().__init__(name, number)
        self.tunnel, self.address = tunnel, socket.inet_aton(address)

    def receive(self): return self.tunnel.take(self.address)

    def reply(self, data):
        os.write(self.tunnel.file, ip(self.address, self.home[0], 17, struct.pack(">H2sHH", PORT, self.home[1], 8 + len(data), 0) + data))


first = None


def far_consoles():
    def run(line): subprocess.run(["ip", *line.split()], check=True)
    for line in ("link add wide type dummy", "addr add 10.77.0.1/24 brd + dev wide", "link set wide up", "addr add 10.78.0.9/32 dev lo"): run(line)
    status = b'{"TUN":true,"Self":{"Online":true,"TailscaleIPs":["10.78.0.11"]},"Peer":{"a":{"DNSName":"off.","TailscaleIPs":["10.78.0.12"],' \
             b'"Online":false},"b":{"Tags":["x,}"],"DNSName":"on.","TailscaleIPs":["10.80.0.5","fd7a::1"],"Online":true}}}'
    service = socket.socket(socket.AF_UNIX, socket.SOCK_STREAM)
    service.bind(os.environ["LAN_TEST_TAILSCALE"]), service.listen()

    def answer():
        while True:
            one = service.accept()[0]
            one.recv(4096), one.sendall(b"HTTP/1.0 200 OK\r\n\r\n" + status), one.close()
    threading.Thread(target=answer, daemon=True).start()
    consoles = [Far("a broadcast", 1, ("10.77.0.1", PORT + 7), ("10.77.0.255", PORT + 7)), Far("lan_peers", 3, ("10.78.0.9", 4000))]
    try: tunnel = Tunnel()
    except OSError: print("network play: no tunnels here, so finding a console behind one was not tested")
    else:
        consoles += [Behind("a tunnel", 4, tunnel, "10.79.0.77"), Behind("Tailscale", 2, tunnel, "10.80.0.5")]
        for line in ("addr add 10.79.0.1/24 dev tunnel", "link set tunnel mtu 1280 up", "route add default dev tunnel"): run(line)
    return consoles


# (a path as long as `work` can be too long for a socket's address)
short = tempfile.mkdtemp()
atexit.register(shutil.rmtree, short, True)
os.environ["LAN_TEST_TAILSCALE"] = short + "/tailscale"
far = far_consoles()


first, second, off = Copy("lan-1", "--set", "lan_peers=nobody.invalid, 10.78.0.9:4000"), Copy("lan-2"), Copy("lan-off", "--set", "lan_play=off")
until = time.time() + 40 * slower
while time.time() < until and len(places) < 2: listen(0.5)
macs = sorted(places)
check(len(macs) == 2, f"{len(macs)} of 2 consoles say hello")
if len(macs) == 2:
    a, b = sorted(macs, key=lambda mac: mac != first.mac)
    check(all(mac[:3] == b"\0\x04\x1f" for mac in macs), "the adapters' addresses")
    check(len(ports()) == 2, f"open ports: {ports()}")
    listen(1.5)                                                        # until they have been greeted: before that no frame is taken
    order(a, b""), order(b, b"")                                       # so that the bridges know where to send what comes
    listen(0.5)
    for size in (60, 61, 590, 1498): check(goes(a, b, size) and goes(b, a, size), f"a frame of {size} bytes")

    # those on other networks were found, are told what every console is told, and reach this one
    until = time.time() + 15 * slower
    while time.time() < until and not all(each.home for each in far): listen(0.3)
    for each in far:
        check(each.home, f"a console isn't found by {each.name}")
        if not each.home: continue
        each.got.clear()
        body = random.randbytes(1484)
        order(a, ALL + OWN + b"\x08\0" + body)
        listen(0.7)
        # (a tunnel's frame comes in pieces of 1280 bytes, which this doesn't put together)
        if isinstance(each, Behind): each.got.clear(), order(a, ALL + OWN + b"\x08\0" + body[:1000]), listen(0.7)
        copies = sum(got[0] == FRAME and got[1:15] == ALL + a + b"\x08\0" and body.startswith(got[15:1015]) for got in each.got)
        check(copies == 1, f"{copies} copies of a frame for all go to a console found by {each.name}")
        each.reply(packet(FRAME, a + each.mac + b"\x08\0" + body[:900]))
        check(passed_on(a, lambda got: got[6:12] == each.mac and got[14:914] == body[:900]), f"a frame from a console found by {each.name}")

    # a console asks for an address
    def ask(mac, kind, *options):
        message = struct.pack(">BBBBIHH", 1, 1, 6, 0, 0x1234, 0, 0x8000) + bytes(16) + OWN + bytes(10 + 192) + bytes.fromhex("63825363")
        message += bytes([53, 1, kind]) + b"".join(options) + b"\xff"
        order(mac, ALL + OWN + b"\x08\x00" + ip(bytes(4), ALL[:4], 17, struct.pack(">HHHH", 68, 67, 8 + len(message), 0) + message))
        got = passed_on(mac, lambda got: got[:6] == OWN and got[23] == 17 and got[34:36] == b"\0\x43")
        if not got: return None, {}
        found, at = {}, 14 + 28 + 240
        while got[at] != 255: found[got[at]] = got[at + 2:at + 2 + got[at + 1]]; at += 2 + got[at + 1]
        return got[58:62], found
    offered, options = ask(a, 1)
    check(offered and offered[:2] == bytes([172, 30]) and options.get(53) == b"\2", f"an address is offered: {offered}")
    check(3 not in options and 6 not in options, "there is no way to other networks")
    given, options = ask(a, 3, bytes([50, 4]) + (offered or b"none"), bytes([54, 4, 172, 30, 0, 1]))
    check(given == offered and options.get(53) == b"\5", f"an address is given: {given}")
    other, options = ask(b, 1)
    listen(0.3)
    check(other and other != offered and addresses[a] == offered and addresses[b] == other, f"the addresses: {addresses}, not {offered}, {other}")

    # what isn't a frame of a console's does nothing, and those that never said hello aren't taken in
    random.seed(1)
    for _ in range(3000):
        kind = random.randrange(5)
        data = random.randbytes(random.randrange(1600))
        if kind == 1: data = MARK + data
        if kind == 2: data = packet(random.randrange(256), data)
        if kind == 3: data = packet(FRAME, random.choice((a, ALL)) + random.randbytes(6) + random.choice((b"\x08\0", b"\x08\6")) + data)
        if kind == 4: data = packet(FRAME, data, 2)
        me.sendto(data, places[a])
        if not _ % 50: listen(0.01)
    order(a, ALL + OWN + b"\x08\x00" + ip(bytes(4), ALL[:4], 17, struct.pack(">HHHH", 68, 67, 8, 0) + b"\1" + random.randbytes(300)))
    listen(1.5)
    check(first.process.poll() is None, "rubbish ended the program")
    check(goes(a, b, 700), "a frame after rubbish")
    check("another version" in first.log(), "a console with another version")
    known = {bytes.fromhex(mac.replace(":", "")) for mac in re.findall("console (.{17}) at", first.log())}
    check(known == {b, ME} | {each.mac for each in far}, f"consoles that don't exist: {known}")

    # a great many that come and go don't fill the log, and aren't in the way of the others
    for number in range(1500):
        for kind in (HELLO, BYE): me.sendto(packet(kind, b"\0\x04\x1f\xdd" + struct.pack(">H", number) + bytes([172, 30, 252, 1]) + b"many"), places[a])
        if not number % 25: listen(0.01)
    listen(1)
    lines = len(re.findall("(?m)^.*lan: console", first.log()))
    check(100 < lines <= 200, f"{lines} lines about consoles that come and go")
    check(goes(a, b, 300) and goes(b, a, 300), "a frame after many consoles")

    # Gran Turismo 4's race goes on for each step that comes: not faster than 60 a second, however near the others are
    def race(port, count=120, ahead=3):
        """The seconds until so many steps have come, each sent when the one `ahead` before it has"""
        def step(number):
            data = bytes([1, 0x82, 0x44, 0x70]) + struct.pack("<HH", number, 5000 + number) + bytes(66)
            send(a, a + ME + b"\x08\0" + ip(MY_IP, bytes([172, 30, 1, 1]), 17, struct.pack(">HHHH", port, port, 8 + len(data), 0) + data))
        def came(source, frame):
            inner = frame[16:]
            return source == a and inner[6:12] == ME and inner[34:36] == struct.pack(">H", port) and inner[44:46] == b"\x44\x70"
        begun = time.time()
        for number in range(ahead): step(number)
        for number in range(count):
            if not listen(3, came): return None
            if number + ahead < count: step(number + ahead)
        return time.time() - begun
    paced, free = race(5000), race(5001)
    check(paced and paced > 1.85, f"120 steps of a race in {paced} s")
    check(free and (free < 1.5 or slower > 1), f"120 other messages in {free} s")

    # a state has the adapter as it was
    first.do("save 1\n+60 load 1")
    until = time.time() + 40 * slower
    while time.time() < until and "state 1: loaded" not in first.log(): listen(0.5)
    listen(2.5)
    check("the adapter is as it was" in first.log() and "state 1: loaded" in first.log(), "a state with the adapter in use")
    check(goes(a, b, 200) and goes(b, a, 200), "frames after loading a state")

    # the menu doesn't stop a match, and does when there is none
    first.do("menu"), second.do("menu")
    listen(1)
    check(goes(a, b, 100) and goes(b, a, 100), "the menu stops a match")
    second.do("key escape")
    listen(1)
    check(first.process.poll() is None and goes(b, a, 100), "leaving the menu")
    quiet = time.time()
    check(second.end() == 0, "the second copy's end")
    listen(0.5)
    check(b in said_bye, "leaving isn't told")
    del places[b]
    second.start()
    until = time.time() + 40 * slower
    while time.time() < until and b not in places: listen(0.5)
    check(b in places, "another address after another start")
    second.do("save 2")
    listen(1.5)
    second.end()
    # places outside the adapter's memory: once they are inside again they are the same ones
    saved = glob.glob(second.folder + "/data/states/*/slot2.lan")
    check(len(saved) == 1 and os.path.getsize(saved[0]) == 106640, f"the adapter's state: {saved}")
    for path in saved[:1]:
        with open(path, "rb") as file: data = bytearray(file.read())
        struct.pack_into("<I", data, 8 + 0x1004, struct.unpack_from("<I", data, 8 + 0x1004)[0] + 0x40000000)
        data[65546] |= 0xE0
        struct.pack_into("<2i", data, 98424, -5000, -3000)
        with open(path, "wb") as file: file.write(data)
    second.start()
    second.do("300 load 2")
    until = time.time() + 40 * slower
    while time.time() < until and "state 2: loaded" not in second.log(): listen(0.5)
    listen(2.5)
    # (not through the first copy, which has to be without a match for the next check)
    order(b, ME + OWN + b"\x08\0" + bytes(200))
    check("state 2: loaded" in second.log() and listen(3, lambda source, frame: source == b and frame[:6] == ME), "a state loaded in another start")
    listen(max(0, 36 - (time.time() - quiet) / slower))
    order(a, ME + OWN + b"\x08\6" + bytes(46))
    check(listen(1.5, lambda source, frame: source == a) is None, "the menu doesn't stop the console after a match")
    second.end()
check("lan:" not in off.log() and "\nstopped" not in off.log(), "lan_play=off")
check(all(copy.end() == 0 for copy in (first, off)), "the end")
check(not ports(), f"ports still open: {ports()}")
print(f"network play: {passed} passed, {failed} failed")
sys.exit(1 if failed else 0)
