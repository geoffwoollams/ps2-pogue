#!/usr/bin/env python3
"""Network play between two computers with several copies on each (two network namespaces), each with the program bridge() of
tests/images.py. Run by tests/run.sh: computers.py PROGRAM DISC BIOS FOLDER cable|vpn HERE THERE"""
import atexit
import os
import re
import shutil
import socket
import struct
import subprocess
import sys
import time

if "LAN_TEST" not in os.environ:
    if subprocess.run(["unshare", "-rn", "true"], capture_output=True).returncode or not shutil.which("ip"):
        sys.exit("computers.py: no network namespaces here")
    os.environ["LAN_TEST"] = "1"
    os.execvp("unshare", ["unshare", "-rn", sys.executable, "-I"] + sys.argv)
program, disc, bios, work, kind, *counts = sys.argv[1:]
slower = int(os.environ.get("SLOWER", "1"))
MARK, PORT, FRAME, HELLO, BRIDGE, OWN = b"ps2lan", 27520, 0, 1, b"\x88\xb5", bytes.fromhex("00041f000001")
SOON = 20    # seconds until the last one knows all others


def run(*line, **more): return subprocess.run(line, check=True, capture_output=True, text=True, **more).stdout.strip()


# ---- the computers

class Computer:
    def __init__(self, number, pid):
        self.number, self.space = number, f"/proc/{pid}/ns/net"
        self.enter = ["nsenter", "--net=" + self.space]
        self.ip("link set lo up")

    def ip(self, line): run(*self.enter, "ip", *line.split())

    def listen(self):
        """A console of this test's own on this computer, whom only its copies know"""
        if hasattr(self, "socket"): return
        home = os.open("/proc/self/ns/net", os.O_RDONLY)
        with open(self.space) as space: os.setns(space.fileno(), 0)
        self.socket = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
        os.setns(home, 0)
        self.socket.bind(("127.0.0.1", PORT + 7))
        self.socket.settimeout(0.05)
        self.mac = bytes([0, 4, 0x1F, 0xAB, 0xCD, self.number])


other = subprocess.Popen(["unshare", "-n", "sleep", "infinity"])
atexit.register(other.kill)
while os.readlink(f"/proc/{other.pid}/ns/net") == os.readlink("/proc/self/ns/net"): time.sleep(0.05)
computers = [Computer(1, os.getpid()), Computer(2, other.pid)]
run("ip", "link", "add", "cable", "type", "veth", "peer", "name", "cable", "netns", str(other.pid))
for each in computers: each.ip(f"addr add 10.9.0.{each.number}/24 brd + dev cable"), each.ip("link set cable up")
os.environ["LAN_TEST_TAILSCALE"] = "/nonexistent"
os.environ["LAN_TEST_INTERFACES"] = kind
if kind == "vpn":
    try:
        for each in computers: each.ip("link add vpn type wireguard"), setattr(each, "key", run("wg", "genkey"))
    except (OSError, subprocess.CalledProcessError): sys.exit("computers.py: no WireGuard here")
    for one, two in (computers, computers[::-1]):
        run(*one.enter, "wg", "set", "vpn", "listen-port", "51820", "private-key", "/dev/stdin", "peer", run("wg", "pubkey", input=two.key),
            "allowed-ips", f"10.7.0.{two.number}/32", "endpoint", f"10.9.0.{two.number}:51820", input=one.key)
        one.ip(f"addr add 10.7.0.{one.number}/24 dev vpn"), one.ip("link set vpn up")


# ---- the copies

class Copy:
    def __init__(self, name, computer):
        self.name, self.computer, self.folder = name, computer, os.path.join(work, name)
        shutil.rmtree(self.folder, True)
        os.makedirs(self.folder)
        self.start()

    def start(self):
        if os.path.exists(self.folder + "/data/log.txt"): os.rename(self.folder + "/data/log.txt", self.folder + "/before.txt")
        self.script = os.path.join(self.folder, "script")
        with open(self.script, "w") as file: file.write("follow\n")
        env = dict(os.environ, HOME=self.folder, PS2_POGUE_DATA=self.folder + "/data", PS2_POGUE_SCRIPT=self.script)
        self.process = subprocess.Popen([*self.computer.enter, program, "launch", disc, "--windowed", "--bios", bios], env=env,
                                        stdout=open(self.folder + "/out", "w"), stderr=open(self.folder + "/err", "w"))
        atexit.register(self.process.kill)

    def log(self):
        try:
            with open(self.folder + "/data/log.txt", errors="replace") as file: return file.read()
        except OSError: return ""

    @property
    def mac(self):
        found = re.search("this console is (.{17})", self.log())
        return found and found[1]

    def knows(self):
        known = set()
        for mac, what in re.findall("lan: console (.{17}) (at|has gone)", self.log()): (known.add if what == "at" else known.discard)(mac)
        return known

    def end(self):
        with open(self.script, "a") as file: file.write("quit\n")
        try: return self.process.wait(20 * slower)
        except subprocess.TimeoutExpired: self.process.kill()


def meet(copies, seconds):
    """Whether all know all others soon after the last one is on the network"""
    until = time.time() + 40 * slower
    while time.time() < until and not all(copy.mac for copy in copies): time.sleep(0.1)
    begun = time.time()
    while time.time() - begun < min(seconds * slower, 45):    # after a minute one could be found by chance
        if all(copy.mac and {each.mac for each in copies} - {copy.mac} <= copy.knows() for copy in copies):
            took.append(f"{time.time() - begun:.1f} s")
            return True
        time.sleep(0.1)
    for copy in copies:
        port = re.search("UDP port ([0-9]+)", copy.log())
        print(f"{copy.name} at port {port and port[1]} doesn't know:", *(each.name for each in copies if each is not copy and each.mac not in copy.knows()))
    return False


def heard(copies):
    """What doesn't arrive, of a frame from each to each"""
    raw = lambda copy: bytes.fromhex(copy.mac.replace(":", ""))
    greeted = lambda one: b"ps2lan" + bytes([1, HELLO]) + one.mac + bytes([172, 30, 254, one.number]) + b"test"
    def order(copy, frame):
        one = copy.computer
        one.socket.sendto(MARK + bytes([1, FRAME]) + raw(copy) + one.mac + BRIDGE + struct.pack("<H", len(frame)) + frame, places[copy])
    told = 0
    def greet():
        """Again and again, as consoles do: one that says nothing for a while is forgotten"""
        nonlocal told
        if time.time() - told < 2: return
        told = time.time()
        for copy in copies: copy.computer.socket.sendto(greeted(copy.computer), places[copy])
    def wait(one, wanted, seconds):
        until = time.time() + seconds * slower
        while time.time() < until:
            greet()
            try: data = one.socket.recv(4096)
            except TimeoutError: continue
            if data[:8] == MARK + bytes([1, FRAME]) and wanted(data[8:]): return True
        return False
    places = {copy: ("127.0.0.1", int(re.search("UDP port ([0-9]+)", copy.log())[1])) for copy in copies}
    for each in computers: each.listen()
    greet()
    time.sleep(1.5)
    for copy in copies: order(copy, b"")    # so that the bridges know where to send what comes
    time.sleep(0.5)
    missing = []
    for a in copies:
        for b in copies:
            if a is b: continue
            body = os.urandom(500)
            order(a, raw(b) + OWN + b"\x08\x00" + body)
            if not wait(b.computer, lambda frame: frame[6:14] == raw(b) + BRIDGE and body in frame, 3): missing.append(f"{a.name} to {b.name}")
    return missing


copies = [Copy(f"{kind}-{computer.number}-{i + 1}", computer) for computer, count in zip(computers, counts) for i in range(int(count))]
passed = failed = 0
took = []


def check(good, what):
    global passed, failed
    if good: passed += 1
    else:
        failed += 1
        print(f"FAILED: {' and '.join(counts)} copies on two computers, {kind}: {what}", flush=True)


check(meet(copies, SOON), "not all know each other")
if not failed:
    missing = heard(copies)
    check(not missing, f"frames that don't arrive: {missing}")
    last = copies[-1]
    check(last.end() == 0, f"the end of one: {last.log().splitlines()[-1:]}")
    until = time.time() + 5 * slower
    while time.time() < until and any(last.mac in copy.knows() for copy in copies[:-1]): time.sleep(0.1)
    check(not any(last.mac in copy.knows() for copy in copies[:-1]), "the others aren't told that one has gone")
    missing = heard(copies[:-1])
    check(not missing, f"frames that don't arrive after one has gone: {missing}")
    last.start()
    check(meet(copies, SOON), "not all know the one that came back")
    missing = heard(copies)
    check(not missing, f"frames that don't arrive once it is back: {missing}")
for copy in copies: check(copy.end() == 0, f"the end of {copy.name}: {copy.log().splitlines()[-1:]}")
print(f"two computers: {passed} passed, {failed} failed (all knew each other after {', '.join(took)})")
sys.exit(1 if failed else 0)
