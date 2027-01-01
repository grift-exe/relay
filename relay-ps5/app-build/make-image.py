#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Packs the built app folder as one exFAT image, Relay.exfat, which ShadowMountPlus finds and installs by itself.

usage: make-image.py <app folder> <out.exfat>

mkfs.exfat makes the empty volume; the files are written straight into it here, so nothing is mounted and no root is
needed. Every file lies in one piece, with the app's own files at the top of the volume (/eboot.bin, /sce_sys/...).
"""
import os, struct, subprocess, sys, time

CLUSTER = 64 * 1024          # what ShadowMountPlus recommends
SPARE = 8 * 1024 * 1024      # for the volume's own tables, and a little room
FOLDER, FILE = 0x10, 0x20


def checksum(entries):
    total = 0
    for i, byte in enumerate(entries):
        if i not in (2, 3):  # where the sum itself goes
            total = (((total & 1) << 15) + (total >> 1) + byte) & 0xFFFF
    return total


def name_hash(name):
    total = 0
    for byte in name.upper().encode("utf-16-le"):
        total = (((total & 1) << 15) + (total >> 1) + byte) & 0xFFFF
    return total


def entry_set(name, kind, first, size, when):
    """One file or folder as its folder lists it: what it is, where it lies, and its name in pieces of 15 letters."""
    if not name.isascii() or not 0 < len(name) < 256:
        sys.exit(f"a name this image can't hold: {name!r}")
    t = time.gmtime(max(when, 315532800))  # exFAT's years start at 1980
    stamp = (t.tm_year - 1980) << 25 | t.tm_mon << 21 | t.tm_mday << 16 | t.tm_hour << 11 | t.tm_min << 5 | t.tm_sec // 2
    pieces = [name[i:i + 15] for i in range(0, len(name), 15)]
    data = bytearray(struct.pack("<BBHHHIIIBBBBB7x", 0x85, 1 + len(pieces), 0, kind, 0, stamp, stamp, stamp, 0, 0, 0x80, 0x80, 0x80))
    # 3: has room of its own, in one piece; 1: empty
    data += struct.pack("<BBBBHHQIIQ", 0xC0, 3 if size else 1, 0, len(name), name_hash(name), 0, size, 0, first, size)
    for piece in pieces:
        data += struct.pack("<BB", 0xC1, 0) + piece.encode("utf-16-le").ljust(30, b"\0")
    data[2:4] = struct.pack("<H", checksum(data))
    return bytes(data)


class Volume:
    def __init__(self, path):
        self.f = open(path, "r+b")
        boot = self.f.read(512)
        if boot[3:11] != b"EXFAT   ":
            sys.exit("mkfs.exfat did not make an exFAT volume")
        heap, self.clusters, root = struct.unpack_from("<III", boot, 88)
        sector = 1 << boot[108]
        self.cluster = sector << boot[109]
        if self.cluster != CLUSTER:
            sys.exit(f"the volume came out with clusters of {self.cluster} bytes")
        self.sector, self.heap = sector, heap * sector
        self.root = self.at(root)
        top = self.read(self.root, self.cluster)
        self.root_used = next(i for i in range(0, self.cluster, 32) if top[i] == 0)
        bitmap = next(top[i:i + 32] for i in range(0, self.root_used, 32) if top[i] == 0x81)
        first, size = struct.unpack_from("<IQ", bitmap, 20)
        self.bitmap_at, self.bitmap = self.at(first), bytearray(self.read(self.at(first), size))
        taken = [n for n in range(self.clusters) if self.bitmap[n // 8] >> n % 8 & 1]
        self.next = max(taken) + 1

    def at(self, cluster):
        return self.heap + (cluster - 2) * self.cluster

    def read(self, at, size):
        self.f.seek(at)
        return self.f.read(size)

    def store(self, data):
        """Puts data in the next free clusters, and says which is the first."""
        if not data:
            return 0
        count = -(-len(data) // self.cluster)
        if self.next + count > self.clusters:
            sys.exit("the volume is too small")
        first = self.next + 2
        self.f.seek(self.at(first))
        self.f.write(data.ljust(count * self.cluster, b"\0"))
        for n in range(self.next, self.next + count):
            self.bitmap[n // 8] |= 1 << n % 8
        self.next += count
        return first

    def folder(self, path):
        """What a folder on disk holds, stored, as the entries that list it."""
        out = b""
        for item in sorted(os.scandir(path), key=lambda e: e.name):
            if item.is_symlink():
                sys.exit(f"a link can't go into the image: {item.path}")
            when = int(item.stat().st_mtime)
            if item.is_dir():
                inside = self.folder(item.path)
                inside = inside.ljust(-(-(len(inside) + 32) // self.cluster) * self.cluster, b"\0")
                out += entry_set(item.name, FOLDER, self.store(inside), len(inside), when)
            else:
                with open(item.path, "rb") as f:
                    data = f.read()
                out += entry_set(item.name, FILE, self.store(data), len(data), when)
        return out

    def close(self, entries):
        if self.root_used + len(entries) + 32 > self.cluster:
            sys.exit("too many files at the top of the app")
        self.f.seek(self.root + self.root_used)
        self.f.write(entries)
        self.f.seek(self.bitmap_at)
        self.f.write(self.bitmap)
        for boot in (0, 12):  # how full it is, in both copies of the boot sector; their checksum leaves this out
            self.f.seek(boot * self.sector + 112)
            self.f.write(bytes([self.next * 100 // self.clusters]))
        self.f.close()


def main(app, out):
    if not os.path.isfile(f"{app}/eboot.bin") or not os.path.isfile(f"{app}/sce_sys/param.json"):
        sys.exit(f"{app} is not a built PS5 app")
    need = 0
    for folder, _, files in os.walk(app):
        need += CLUSTER + sum(-(-os.path.getsize(f"{folder}/{name}") // CLUSTER) * CLUSTER for name in files)
    part = out + ".part"
    with open(part, "wb") as f:
        f.truncate(-(-(need + SPARE) // (1 << 20)) * (1 << 20))
    try:
        subprocess.run(["mkfs.exfat", "-q", "-L", "RELAY", "-c", "64K", part], check=True, stdout=subprocess.DEVNULL)
        volume = Volume(part)
        volume.close(volume.folder(app))
        subprocess.run(["fsck.exfat", "-n", part], check=True, stdout=subprocess.DEVNULL)
        os.replace(part, out)
    finally:
        if os.path.exists(part):
            os.remove(part)
    print(f"{out}: {os.path.getsize(out) / 1e6:.1f} MB")


if __name__ == "__main__":
    if len(sys.argv) != 3:
        sys.exit(__doc__)
    main(sys.argv[1].rstrip("/"), sys.argv[2])
