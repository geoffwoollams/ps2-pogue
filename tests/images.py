#!/usr/bin/env python3
"""Makes small disc images for tests/run.sh, so that no game is needed: images.py FOLDER

The PlayStation 2 ones hold a program of our own that fills the screen with a colour that changes."""
import gzip
import os
import struct
import sys
import zlib

out = sys.argv[1]


def bridge():
    """Goes on with the network adapter instead: whoever sends the console a frame of type 88B5 has the frame in it sent on, and
    gets every other frame that comes, in one of type 88B5. The length is after the type, and the frame after that. It starts by
    sending a frame of its own, from an address that isn't the adapter's (tests/lan.py)."""
    zero, dev, buf, head, rxi, txi, a, b, c, src, dst, n, peer, bd = 0, 16, 17, 18, 19, 20, 8, 9, 10, 11, 12, 13, 21, 14
    lui, ori, addiu, andi, lw, sw, lbu, sb, lhu, sh, beq, bne = 15, 13, 9, 12, 35, 43, 36, 40, 37, 41, 4, 5
    code, labels, jumps = [], {}, []
    def i(op, rs, rt, value): code.append(op << 26 | rs << 21 | rt << 16 | value & 0xFFFF)
    def add(rd, rs, rt): code.append(rs << 21 | rt << 16 | rd << 11 | 0x21)
    def shift(rd, rt, by): code.append(rt << 16 | rd << 11 | abs(by) << 6 | (0 if by > 0 else 2))
    def go(op, rs, rt, label): jumps.append((len(code), label)); i(op, rs, rt, 0); code.append(0)
    def label(name): labels[name] = len(code)
    i(lui, 0, dev, 0xB400); i(lui, 0, buf, 0x0020); i(lui, 0, head, 0x0021)
    add(rxi, zero, zero); add(txi, zero, zero); add(peer, zero, zero)
    i(addiu, zero, a, 1); i(sb, dev, a, 0x1000); i(sb, dev, a, 0x1030); i(sb, dev, zero, 0x0102)      # both queues are empty
    i(ori, zero, b, 0x8000); i(addiu, dev, c, 0x3200); i(addiu, dev, n, 0x3400)
    label("empty"); i(sh, c, b, 0); i(sh, c, zero, -0x200); i(addiu, c, c, 8); go(bne, c, n, "empty")
    for at, word in enumerate((0xFFFFFFFF, 0x0400FFFF, 0x0100001F, 0x01000608)):
        i(lui, 0, a, word >> 16); i(ori, a, a, word); i(sw, buf, a, at * 4)
    for at in range(16, 60, 4): i(sw, buf, zero, at)
    add(src, buf, zero); i(addiu, zero, n, 60)

    label("send")                                                                                  # n bytes from src
    i(lw, dev, a, 0x1004); i(andi, txi, b, 63); shift(b, b, 3); add(bd, dev, b)
    i(sh, bd, n, 0x3004); i(addiu, a, a, 0x1000); i(sh, bd, a, 0x3006)
    i(addiu, n, c, 3); shift(c, c, -2)
    label("out"); i(lw, src, a, 0); i(sw, dev, a, 0x1100); i(addiu, src, src, 4); i(addiu, c, c, -1); go(bne, c, zero, "out")
    i(ori, zero, a, 0x8000); i(sh, bd, a, 0x3000); i(sb, dev, a, 0x1010); i(sw, dev, a, 0x2008); i(addiu, txi, txi, 1)

    label("wait"); i(addiu, zero, c, 0x4000)                                                       # each look is a line in the log
    label("pause"); i(addiu, c, c, -1); go(bne, c, zero, "pause")
    i(lbu, dev, a, 0x103C); go(beq, a, zero, "wait")
    i(andi, rxi, b, 63); shift(b, b, 3); add(bd, dev, b); i(lhu, bd, n, 0x3204)
    i(addiu, n, c, 3); shift(c, c, -2); add(dst, buf, zero)
    label("in"); i(lw, dev, a, 0x1200); i(sw, dst, a, 0); i(addiu, dst, dst, 4); i(addiu, c, c, -1); go(bne, c, zero, "in")
    i(ori, zero, a, 0x8000); i(sh, bd, a, 0x3200); i(sb, dev, a, 0x1040); i(addiu, rxi, rxi, 1)
    i(lhu, buf, a, 12); i(ori, zero, b, 0xB588); go(bne, a, b, "other")
    for at in range(0, 6, 2): i(lhu, buf, a, 6 + at); i(sh, head, a, at); i(lhu, buf, a, at); i(sh, head, a, 6 + at)
    i(sh, head, b, 12); i(addiu, zero, peer, 1)
    i(lhu, buf, n, 14); i(addiu, buf, src, 16); go(bne, n, zero, "send"); go(beq, zero, zero, "wait")
    label("other"); go(beq, peer, zero, "wait")
    i(sh, head, n, 14); i(addiu, buf, src, -16)
    for at in range(0, 16, 4): i(lw, head, a, at); i(sw, src, a, at)
    i(addiu, n, n, 16); go(beq, zero, zero, "send")
    for at, name in jumps: code[at] |= labels[name] - at - 1 & 0xFFFF
    return code


def saving():
    """Writes to the console itself, as its own programs would through the other processor: a word of its settings (0x60: 5A A5), and
    128 bytes of 0x5A to page 8000 of the first memory card, which a new card has free"""
    zero, disc, card, a, b = 0, 12, 13, 14, 15
    lui, ori, addiu, sb, sw, bne = 15, 13, 9, 40, 43, 5
    def i(op, rs, rt, value): return op << 26 | rs << 21 | rt << 16 | value & 0xFFFF
    code = [i(lui, 0, disc, 0xBF40), i(lui, 0, card, 0xBF81)]
    for byte in (0, 0x30, 0xA5, 0x5A): code += [i(addiu, zero, a, byte), i(sb, disc, a, 0x2017)]
    code += [i(addiu, zero, a, 0x0B), i(sb, disc, a, 0x2016)]
    def send(*parts):
        out = [i(ori, zero, a, sum(count for _, count in parts) << 8 | 2), i(sw, card, a, -0x7E00)]
        for byte, count in parts:
            out += [i(addiu, zero, a, byte), i(addiu, zero, b, count)]
            out += [i(sb, card, a, -0x7DA0), i(addiu, b, b, -1), i(bne, b, zero, -3), 0]
        return out
    page = (8000).to_bytes(4, "little")
    code += send((0x81, 1), (0x22, 1), *((byte, 1) for byte in page), (page[0] ^ page[1], 1), (0, 2))
    return code + send((0x81, 1), (0x42, 1), (128, 1), (0x5A, 128), (0, 3)) + send((0x81, 2), (0, 2))


def program(network=False, saves=False):
    """An ELF for the console's main processor: shows a 640x224 picture for NTSC, and fills it with one more colour each
    time round. It uses nothing but the kernel's call for the video mode."""
    def i(op, rs, rt, value): return op << 26 | rs << 21 | rt << 16 | value & 0xFFFF
    zero, v1, a0, a1, a2, t0, t1, t2, t3, s0, s1, sp = 0, 3, 4, 5, 6, 8, 9, 10, 11, 16, 17, 29
    lui, ori, addiu, lw, sw, bne, lq, sq, ld, sd = 15, 13, 9, 35, 43, 5, 30, 31, 55, 63
    base, data = 0x00100000, 0x00100800 if network or saves else 0x00100400
    screen = 0x1200
    values = [
        (0x0000, 0xFF66),                                                             # PMODE: the second picture
        (0x0090, 10 << 9),                                                            # DISPFB2: 640 wide, from the start
        (0x00A0, 636 | 50 << 12 | 3 << 23 | 2559 << 32 | 447 << 44),                  # DISPLAY2
    ]
    draw = [
        (0x4C, 10 << 16), (0x4E, 1 << 32), (0x40, 639 << 16 | 223 << 48), (0x18, 0), (0x47, 0x30000), (0x1A, 1),
        (0x00, 6), (0x01, 0x3F800000804020FF), (0x05, 0), (0x05, 640 * 16 | 224 * 16 << 16),
    ]
    block = b"".join(struct.pack("<QQ", value, 0) for _, value in values)
    packet = struct.pack("<QQ", len(draw) | 1 << 15 | 1 << 60, 0xE)
    packet += b"".join(struct.pack("<QQ", value, register) for register, value in draw)
    first = data + len(block)                       # the packet
    colour = first + 16 * (1 + 7)
    code = [
        i(lui, 0, sp, 0x01F0),
        i(addiu, zero, v1, 2), i(addiu, zero, a0, 1), i(addiu, zero, a1, 2), i(addiu, zero, a2, 1), 0x0C,  # SetGsCrt
        i(lui, 0, s0, screen), i(lui, 0, t0, data >> 16), i(ori, t0, t0, data & 0xFFFF),
    ]
    for n, (register, _) in enumerate(values): code += [i(ld, t0, t1, n * 16), i(sd, s0, t1, register)]
    code += [i(lui, 0, s1, 0x1000), i(ori, s1, s1, 0x6000)]                                               # the GIF's FIFO
    loop = len(code)
    if saves: code += saving()                              # each time round, as a card is out for a moment when a game starts
    for n in range(len(packet) // 16): code += [i(lq, t0, t1, first - data + n * 16), i(sq, s1, t1, 0)]
    code += [
        i(lw, t0, t1, colour - data), i(addiu, t1, t1, 0x0100), i(sw, t0, t1, colour - data),
        i(lui, 0, t2, 0x20), i(addiu, t2, t2, -1), 0, 0, 0, i(bne, t2, zero, -5), 0,
    ]
    code += [i(4, 0, 0, loop - len(code) - 1), 0]
    if network: code[loop + 2 * (len(packet) // 16):] = bridge()
    body = b"".join(struct.pack("<I", w) for w in code).ljust(data - base, b"\0") + block + packet
    head = b"\x7fELF\1\1\1" + bytes(9)
    head += struct.pack("<HHIIIIIHHHHHH", 2, 8, 1, base, 52, 0, 0x20924001, 52, 32, 1, 40, 0, 0)
    head += struct.pack("<IIIIIIII", 1, 4096, base, base, len(body), len(body), 7, 4096)
    return head.ljust(4096, b"\0") + body


def bios(version=b"0190EC20030623", size=4 << 20, whole=True):
    """The directory of a console's BIOS as every one has it, with nothing in the files: for `bios` alone"""
    files = [(b"RESET", 0x2000), (b"ROMDIR", 0), (b"EXTINFO", 0), (b"ROMVER", 16), (b"KERNEL", 0x20000)]
    table = b""
    for name, length in files:
        if name == b"ROMDIR": length = (len(files) + 1) * 16
        table += name.ljust(10, b"\0") + struct.pack("<HI", 0, length)
    table += bytes(16)
    image = bytes(0x2000) + table + version.ljust(16, b"\n") + bytes(0x20000)
    return image.ljust(size, b"\0") if whole else image[:0x9000]


def cso(data):
    """Compressed as .cso files are"""
    blocks, index, at = b"", [], 24 + 4 * (len(data) // 2048 + 1)
    for n in range(0, len(data), 2048):
        pack = zlib.compressobj(9, zlib.DEFLATED, -15)
        block = pack.compress(data[n:n + 2048]) + pack.flush()
        index.append(at + len(blocks))
        blocks += block
    index.append(at + len(blocks))
    return b"CISO" + struct.pack("<IQIBBH", 24, len(data), 2048, 1, 0, 0) + struct.pack(f"<{len(index)}I", *index) + blocks


def cso_long_block(data):
    """One whose program has a compressed block that is said to be larger than anything that reads it makes room for"""
    whole = bytearray(cso(data))
    count = len(data) // 2048
    index = list(struct.unpack_from(f"<{count + 1}I", whole, 24))
    at = data.index(b"\x7fELF") // 2048 + 1
    whole += bytes(range(256)) * (24 << 12)             # so much there is to read
    index[at + 1:] = [index[at] + (20 << 20)] * (count - at)
    struct.pack_into(f"<{count + 1}I", whole, 24, *index)
    return bytes(whole)


def cso_head(size=1 << 20, frame=2048, shift=0):
    """Nothing but a head with these sizes, and zeros"""
    return b"CISO" + struct.pack("<IQIBBH", 24, size, frame, 1, shift, 0) + bytes(1 << 16)


def chd(hunk, unit, data, tracks=b""):
    """A .chd that isn't compressed, with hunks and blocks of any size"""
    hunks = -(-len(data) // hunk)
    first = (1 << 16) // hunk + 1                       # the data starts at a hunk's place in the file
    head = b"MComprHD" + struct.pack(">II", 124, 5) + bytes(16) + struct.pack(">QQQII", len(data), 124, 0, hunk, unit)
    table = b"".join(struct.pack(">I", first + n) for n in range(hunks))
    place = 124 + len(table)
    if tracks: head = head[:48] + struct.pack(">Q", place) + head[56:]
    note = b"CHT2" + struct.pack(">IQ", 1 << 24 | len(tracks), 0) + tracks if tracks else b""
    return ((head.ljust(124, b"\0") + table + note).ljust(first * hunk, b"\0") + data.ljust(hunks * hunk, b"\0"))


def both(value): return struct.pack("<I", value) + struct.pack(">I", value)


def entry(name, sector, size, folder=False):
    data = bytes([0, 0]) + both(sector) + both(size) + bytes(7) + bytes([2 if folder else 0, 0, 0, 1, 0, 0, 1])
    data += bytes([len(name)]) + name
    data += bytes(len(data) % 2)
    return bytes([len(data)]) + data[1:]


def sectors(files, boot=b"PLAYSTATION", folder=2048):
    """An ISO 9660 disc of these files, in one folder, as sectors of 2048 bytes. PlayStation 2 discs give the size of
    their folder as it is, others in whole sectors"""
    at, places, bodies = 24, [], []
    for name, data in files:
        places.append(entry(name + b";1", at, len(data)))
        count = max(1, -(-len(data) // 2048))
        bodies.append(data.ljust(count * 2048, b"\0"))
        at += count
    root = entry(b"\0", 20, folder, True)
    descriptor = bytearray(2048)
    descriptor[:8] = b"\1CD001\1\0"
    descriptor[8:40] = boot.ljust(32)
    descriptor[40:72] = b"TEST".ljust(32)
    descriptor[80:88] = both(at + 150)
    descriptor[128:132] = struct.pack("<H", 2048) + struct.pack(">H", 2048)
    # the BIOS finds folders by the path table, in sector 22
    table = struct.pack("<BBIHH", 1, 0, 20, 1, 0)
    descriptor[132:140] = both(len(table))
    descriptor[140:144] = struct.pack("<I", 22)
    descriptor[156:156 + len(root)] = root
    end = bytearray(2048)
    end[:7] = b"\xffCD001\1"
    system = bytearray(2048 * 16)
    system[4 * 2048:4 * 2048 + 64] = b"          Licensed  by          Sony Computer Entertainment Euro"
    data = bytes(system) + bytes(descriptor) + bytes(end) + bytes(2048 * 2)
    data += (root + entry(b"\1", 20, 2048, True) + b"".join(places)).ljust(2048, b"\0")
    data += bytes(2048) + table.ljust(2048, b"\0") + bytes(2048)
    data += b"".join(bodies) + bytes(2048 * 600)
    return [data[i:i + 2048] for i in range(0, len(data), 2048)]


def raw(data):
    """As a .bin has them: 2352 bytes, mode 2"""
    def bcd(n): return n // 10 << 4 | n % 10
    whole = b""
    for n, sector in enumerate(data):
        lba = n + 150
        head = b"\0" + b"\xff" * 10 + b"\0" + bytes([bcd(lba // 4500), bcd(lba // 75 % 60), bcd(lba % 75), 2])
        whole += head + bytes([0, 0, 8, 0] * 2) + sector + bytes(280)
    return whole


def write(name, data):
    path = os.path.join(out, name)
    os.makedirs(os.path.dirname(path), exist_ok=True)
    with open(path, "wb") as file:
        file.write(data)


def cue(name, track="MODE2/2352"):
    write(name + ".cue", f'FILE "{os.path.basename(name)}.bin" BINARY\n  TRACK 01 {track}\n    INDEX 01 00:00:00\n'.encode())


def disc(serial, network=False, saves=False):
    line = b"BOOT2 = cdrom0:\\" + serial + b";1\r\nVER = 1.00\r\nVMODE = NTSC\r\n"
    return sectors([(b"SYSTEM.CNF", line), (serial, program(network, saves))])


one = b"".join(disc(b"SLES_999.01"))
write("Test Game (Europe).iso", one)
write("alone/Alone (Europe).bin", raw(disc(b"SLES_999.01")))
write("cd/Test Game (Europe).bin", raw(disc(b"SLES_999.01")))
cue("cd/Test Game (Europe)")
write("cso/Test Game (Europe).cso", cso(one))
write("gz/Test Game (Europe).iso.gz", gzip.compress(one))
write("program/Test Program.elf", program())
write("set/Two Discs (Europe) (Disc 1).iso", b"".join(disc(b"SLES_999.02")))
write("set/Two Discs (Europe) (Disc 2).iso", b"".join(disc(b"SLES_999.03")))
write("network/Network (Europe).iso", b"".join(disc(b"SLES_999.10", True)))
write("saves/Saves (Europe).iso", b"".join(disc(b"SLES_999.11", saves=True)))
write("named/whatever.iso", b"".join(disc(b"SCUS_973.28")))

ps1 = sectors([(b"SYSTEM.CNF", b"BOOT = cdrom:\\SLES_999.01;1\r\n"), (b"SLES_999.01", b"PS-X EXE")])
write("odd/ps1.bin", raw(ps1))
cue("odd/ps1")
write("odd/ps1.iso", b"".join(ps1))
write("odd/short-folder.iso", b"".join(sectors([(b"SYSTEM.CNF", b"BOOT2 = cdrom0:\\SLES_999.08;1\r\n")], folder=444)))
write("odd/other.iso", b"".join(sectors([(b"README.TXT", b"nothing")], b"LINUX")))
write("odd/no-program.iso", b"".join(sectors([(b"SYSTEM.CNF", b"BOOT2 = cdrom0:\\SLES_999.09;1\r\n")])))
write("odd/long-line.iso", b"".join(sectors([(b"SYSTEM.CNF", b"BOOT2 = " + b"A" * 100000)])))
write("odd/strange-name.iso", b"".join(sectors([(b"SYSTEM.CNF", b"BOOT2 = cdrom0:\\../../x\xff\"<b>;1\r\n")])))
write("odd/cut.iso", one[:2048 * 18 + 100])
write("odd/cut.gz", gzip.compress(one)[:300])
write("odd/cut.cso", cso(one)[:3000])
write("odd/empty.iso", b"")
# (with so much before the program that it isn't read with what is before it)
line = b"BOOT2 = cdrom0:\\SLES_999.01;1\r\nVER = 1.00\r\nVMODE = NTSC\r\n"
write("odd/long-block.cso", cso_long_block(b"".join(sectors([(b"SYSTEM.CNF", line), (b"REST.DAT", bytes(1 << 21)), (b"SLES_999.01", program())]))))
write("odd/shift.cso", cso_head(shift=33))
write("odd/large-frame.cso", cso_head(frame=1 << 31))
write("odd/endless.cso", cso_head(size=(1 << 43) + 2048))
write("odd/whole.chd", chd(4096, 2048, one))
write("odd/large-blocks.chd", chd(4096, 65536, one))
write("odd/uneven-blocks.chd", chd(5000, 2048, one))
write("odd/long-track.chd", chd(4096, 2048, one, b"TRACK:1 TYPE:" + b"A" * 2000))
noise = bytes(i * 7919 >> 5 & 255 for i in range(2352 * 40))
write("odd/noise.iso", noise)
write("odd/noise.chd", b"MComprHD" + noise[:5000])
write("odd/noise.cso", b"CISO" + noise[:5000])
write("odd/noise.zso", b"ZISO" + noise[:5000])
write("odd/noise.gz", b"\x1f\x8b\x08\0" + noise[:5000])
write("odd/noise.elf", b"\x7fELF" + noise[:5000])
write("odd/no-bin.cue", b'FILE "gone.bin" BINARY\n  TRACK 01 MODE2/2352\n    INDEX 01 00:00:00\n')
write("odd/text.txt", b"hello")

write("bios/Europe.bin", bios())
write("bios/Europe.nvm", bytes(1024))
write("bios/Europe.rom1", bytes(4096))
write("bios/usa.bin", bios(b"0160AC20020207"))
write("bios/japan-old.bin", bios(b"0100JC20000117"))
write("bios/cut.bin", bios(whole=False))
write("bios/noise.bin", noise)
write("bios/ps1.bin", bytes(512 << 10))
