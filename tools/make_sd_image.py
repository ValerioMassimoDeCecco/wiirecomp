#!/usr/bin/env python3
"""Create a FAT16 SD card image for WiiRecomp / Dolphin-style /dev/sdio.

The image has an MBR with one FAT16 partition (type 0x06), a VBR, two FATs,
a fixed 512-entry root directory and VFAT long file name entries, so that
libogc's fatInitDefault() can mount it and open paths like
"sd:/apps/SpaceCadetPinball/Data/PINBALL.DAT".

Usage:
  python tools/make_sd_image.py --out sd.img \
      --source path/to/Data --dest apps/SpaceCadetPinball/Data
"""
import argparse
import os
import struct
import sys

SECTOR = 512
ATTR_READ_ONLY = 0x01
ATTR_HIDDEN = 0x02
ATTR_SYSTEM = 0x04
ATTR_VOLUME_ID = 0x08
ATTR_DIRECTORY = 0x10
ATTR_ARCHIVE = 0x20
ATTR_LFN = 0x0F

VALID_CHARS = set("ABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789!#$%&'()-@^_`{}~")


class Fat16Builder:
    def __init__(self, total_sectors=262144, part_start=2048, spc=8,
                 root_entries=512, num_fats=2, reserved=1, label="WII SD"):
        self.total_sectors = total_sectors
        self.part_start = part_start
        self.part_sectors = total_sectors - part_start
        self.spc = spc
        self.root_entries = root_entries
        self.num_fats = num_fats
        self.reserved = reserved
        self.label = label
        self.cluster_bytes = spc * SECTOR

        root_dir_sectors = (root_entries * 32 + SECTOR - 1) // SECTOR
        self.root_dir_sectors = root_dir_sectors

        fat_size = 1
        while True:
            data_start = reserved + num_fats * fat_size + root_dir_sectors
            clusters = (self.part_sectors - data_start) // spc
            needed = ((clusters + 2) * 2 + SECTOR - 1) // SECTOR
            if needed <= fat_size:
                break
            fat_size = needed
        self.fat_size = fat_size
        self.data_start = reserved + num_fats * fat_size + root_dir_sectors
        self.clusters = (self.part_sectors - self.data_start) // spc
        if self.clusters < 4085 or self.clusters > 65524:
            raise ValueError(f"cluster count {self.clusters} is not FAT16")
        self.fat = [0] * (self.clusters + 2)
        self.fat[0] = 0xFFF8
        self.fat[1] = 0xFFFF
        self.next_free = 2
        self.image = bytearray(total_sectors * SECTOR)

    # -- low level ---------------------------------------------------------
    def part_off(self, rel_sector=0):
        return (self.part_start + rel_sector) * SECTOR

    def root_off(self):
        return self.part_off(self.reserved + self.num_fats * self.fat_size)

    def cluster_off(self, cluster):
        off = self.part_off(self.data_start) + (cluster - 2) * self.cluster_bytes
        return off

    def alloc_cluster(self):
        if self.next_free >= self.clusters + 2:
            raise RuntimeError("FAT16 image is full")
        c = self.next_free
        self.next_free += 1
        self.fat[c] = 0xFFFF
        return c

    def write_cluster(self, cluster, data):
        off = self.cluster_off(cluster)
        assert len(data) <= self.cluster_bytes
        self.image[off:off + len(data)] = data

    def store_chain(self, data, first=None):
        if len(data) == 0:
            return 0
        need = (len(data) + self.cluster_bytes - 1) // self.cluster_bytes
        cur = self.alloc_cluster() if first is None else first
        start = cur
        for i in range(need):
            if i > 0:
                nxt = self.alloc_cluster()
                self.fat[cur] = nxt
                cur = nxt
            chunk = data[i * self.cluster_bytes:(i + 1) * self.cluster_bytes]
            self.write_cluster(cur, chunk)
        self.fat[cur] = 0xFFFF
        return start

    # -- directory entries -------------------------------------------------
    @staticmethod
    def lfn_checksum(short11):
        s = 0
        for b in short11:
            s = (((s & 1) << 7) + (s >> 1) + b) & 0xFF
        return s

    def make_short(self, name, used):
        upper = name.upper()
        base, dot, ext = upper.rpartition('.')
        if not dot:
            base, ext = upper, ''
        def sanitize(s):
            return ''.join(c for c in s if c in VALID_CHARS)
        b = sanitize(base)
        e = sanitize(ext)[:3]
        if b and len(b) <= 8 and b == base and base == base.strip() and \
           (not dot or (e == ext and 1 <= len(e) <= 3)) and \
           len(upper) <= 12 and upper.count('.') <= 1:
            short11 = b.ljust(8).encode('ascii') + e.ljust(3).encode('ascii')
            if short11 not in used:
                used.add(short11)
                return short11, True
        stem = b[:6] if b else 'FILE'
        for n in range(1, 1000000):
            tail = f"~{n}"
            cand = (stem[:8 - len(tail)] + tail).ljust(8).encode('ascii') + e.ljust(3).encode('ascii')
            if cand not in used:
                used.add(cand)
                return cand, False
        raise RuntimeError(f"cannot generate short name for {name!r}")

    @staticmethod
    def lfn_entries(short11, long_name):
        units = list(long_name.encode('utf-16-le'))
        chars = [units[i] | (units[i + 1] << 8) for i in range(0, len(units), 2)]
        chars.append(0x0000)
        while len(chars) % 13 != 0:
            chars.append(0xFFFF)
        count = len(chars) // 13
        chk = Fat16Builder.lfn_checksum(short11)
        out = bytearray()
        for seq in range(count, 0, -1):
            c = chars[(seq - 1) * 13:seq * 13]
            ordv = seq | (0x40 if seq == count else 0)
            ent = bytearray(32)
            ent[0] = ordv
            ent[1:11] = struct.pack('<5H', *c[0:5])
            ent[11] = ATTR_LFN
            ent[12] = 0
            ent[13] = chk
            ent[14:26] = struct.pack('<6H', *c[5:11])
            ent[26:28] = b'\x00\x00'
            ent[28:32] = struct.pack('<2H', *c[11:13])
            out += ent
        return bytes(out)

    @staticmethod
    def short_entry(short11, attr, cluster, size, ntres=0):
        date = ((2026 - 1980) << 9) | (1 << 5) | 1
        return struct.pack('<11sBBBHHHHHHHL',
                           short11, attr, ntres, 0,
                           0, date, date, 0, 0, date, cluster & 0xFFFF, size)

    @staticmethod
    def name_is_upper_83(name):
        if not name or name != name.upper() or name != name.strip(' .'):
            return False
        if name.count('.') > 1:
            return False
        if '.' in name:
            base, ext = name.split('.', 1)
            if not (1 <= len(base) <= 8 and 1 <= len(ext) <= 3):
                return False
        else:
            base, ext = name, ''
            if not (1 <= len(base) <= 8):
                return False
        return all(c in VALID_CHARS for c in base + ext)

    def entry_bytes(self, name, attr, used, cluster=0, size=0):
        short11, was_native = self.make_short(name, used)
        out = bytearray()
        if not (was_native and self.name_is_upper_83(name)):
            out += self.lfn_entries(short11, name)
        out += self.short_entry(short11, attr, cluster, size)
        return bytes(out)

    # -- tree --------------------------------------------------------------
    def build_dir_entries(self, children, parent_cluster, start_cluster, used):
        """children: list of ('dir', name, children) or ('file', name, bytes)."""
        entries = bytearray()
        if start_cluster is not None:
            dot = b'.          '
            dotdot = b'..         '
            entries += self.short_entry(dot, ATTR_DIRECTORY, start_cluster, 0)
            entries += self.short_entry(dotdot, ATTR_DIRECTORY, parent_cluster, 0)
        for kind, name, payload in children:
            if kind == 'dir':
                child_start = self.build_dir(name, start_cluster or 0, payload)
                entries += self.entry_bytes(name, ATTR_DIRECTORY, used, child_start, 0)
            else:
                data = payload
                child_start = self.store_chain(data)
                entries += self.entry_bytes(name, ATTR_ARCHIVE, used, child_start, len(data))
        return bytes(entries)

    def build_dir(self, name, parent_cluster, children, is_root=False):
        used = set()
        if is_root:
            entries = bytearray()
            lbl = self.label.upper().encode('ascii', 'replace')[:11].ljust(11, b' ')
            entries += self.short_entry(lbl, ATTR_VOLUME_ID, 0, 0)
            entries += self.build_dir_entries(children, 0, None, used)
            entries += b'\x00' * (32 - len(entries) % 32) if len(entries) % 32 else b''
            cap = self.root_entries * 32
            if len(entries) > cap:
                raise RuntimeError("root directory full")
            off = self.root_off()
            self.image[off:off + len(entries)] = entries
            return 0
        start = self.alloc_cluster()
        entries = self.build_dir_entries(children, parent_cluster, start, used)
        need = (len(entries) + self.cluster_bytes - 1) // self.cluster_bytes
        if need > 1:
            # first cluster already allocated; store_chain writes remainder
            cur = start
            for i in range(need):
                if i > 0:
                    nxt = self.alloc_cluster()
                    self.fat[cur] = nxt
                    cur = nxt
                self.write_cluster(cur, entries[i * self.cluster_bytes:(i + 1) * self.cluster_bytes])
            self.fat[cur] = 0xFFFF
        else:
            self.write_cluster(start, entries)
            self.fat[start] = 0xFFFF
        return start

    # -- finalize ----------------------------------------------------------
    def finalize(self):
        # VBR
        vbr = bytearray(SECTOR)
        vbr[0:3] = b'\xEB\x3C\x90'
        vbr[3:11] = b'MSDOS5.0'
        struct.pack_into('<HBHBHHBHHHLL', vbr, 11,
                         SECTOR, self.spc, self.reserved, self.num_fats,
                         self.root_entries, 0, 0xF8, self.fat_size, 63, 255,
                         self.part_start, self.part_sectors)
        vbr[36] = 0x80
        vbr[37] = 0
        vbr[38] = 0x29
        struct.pack_into('<L', vbr, 39, 0x57494953)
        vbr[43:54] = self.label.upper().encode('ascii', 'replace')[:11].ljust(11, b' ')
        vbr[54:62] = b'FAT16   '
        vbr[510:512] = b'\x55\xAA'
        off = self.part_off(0)
        self.image[off:off + SECTOR] = vbr

        # FATs
        fat_bytes = bytearray(self.fat_size * SECTOR)
        for i, v in enumerate(self.fat):
            struct.pack_into('<H', fat_bytes, i * 2, v & 0xFFFF)
        for f in range(self.num_fats):
            off = self.part_off(self.reserved + f * self.fat_size)
            self.image[off:off + len(fat_bytes)] = fat_bytes

        # MBR
        mbr = bytearray(SECTOR)
        struct.pack_into('<L', mbr, 440, 0x57494953)
        # CHS fields use the safe "LBA only" marker 0xFE 0xFF 0xFF.
        part = struct.pack('<B3sB3sLL', 0x00, b'\xFE\xFF\xFF', 0x06,
                           b'\xFE\xFF\xFF', self.part_start, self.part_sectors)
        mbr[446:446 + 16] = part
        mbr[510:512] = b'\x55\xAA'
        self.image[0:SECTOR] = mbr

    def write(self, path):
        self.finalize()
        with open(path, 'wb') as f:
            f.write(self.image)

    def info(self):
        return dict(total_sectors=self.total_sectors, part_start=self.part_start,
                    part_sectors=self.part_sectors, fat_size=self.fat_size,
                    data_start=self.data_start, clusters=self.clusters,
                    free_clusters=self.clusters + 2 - self.next_free,
                    spc=self.spc)


def collect_tree(source):
    """Return children list and optionally extra empty directories."""
    def scan(path):
        children = []
        for ent in sorted(os.scandir(path), key=lambda e: e.name):
            if ent.name in ('.', '..'):
                continue
            if ent.is_dir():
                children.append(('dir', ent.name, scan(ent.path)))
            elif ent.is_file():
                with open(ent.path, 'rb') as f:
                    children.append(('file', ent.name, f.read()))
        return children
    return scan(source)


def add_children_at(tree, parts, children):
    """Insert children under directory path parts, creating dirs as needed."""
    if not parts:
        tree.extend(children)
        return
    head, rest = parts[0], parts[1:]
    for i, (kind, name, payload) in enumerate(tree):
        if kind == 'dir' and name.upper() == head.upper():
            add_children_at(payload, rest, children)
            return
    newdir = []
    tree.append(('dir', head, newdir))
    add_children_at(newdir, rest, children)


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('--out', required=True)
    ap.add_argument('--size-mb', type=int, default=128)
    ap.add_argument('--source', help='directory whose contents are copied under --dest')
    ap.add_argument('--dest', default='', help='destination path inside the image, e.g. apps/MyApp/Data')
    ap.add_argument('--mkdir', action='append', default=[], help='extra empty directory to create')
    ap.add_argument('--files', action='append', default=[],
                    help='extra SRC=DESTFILE copy (DESTFILE is a path inside the image)')
    ap.add_argument('--label', default='WII SD')
    args = ap.parse_args()

    total_sectors = args.size_mb * 1024 * 1024 // SECTOR
    b = Fat16Builder(total_sectors=total_sectors, label=args.label)
    tree = []
    if args.source:
        children = collect_tree(args.source)
        add_children_at(tree, [p for p in args.dest.split('/') if p], children)
    for d in args.mkdir:
        parts = [p for p in d.split('/') if p]
        if not parts:
            continue
        # create directory path with a marker directory at the end via placeholder
        def ensure(t, ps):
            if not ps:
                return
            for kind, name, payload in t:
                if kind == 'dir' and name.upper() == ps[0].upper():
                    ensure(payload, ps[1:])
                    return
            sub = []
            t.append(('dir', ps[0], sub))
            ensure(sub, ps[1:])
        ensure(tree, parts)
    for spec in args.files:
        src, _, dst = spec.partition('=')
        if not dst:
            raise SystemExit(f"--files expects SRC=DEST: {spec!r}")
        with open(src, 'rb') as f:
            data = f.read()
        parts = [p for p in dst.split('/') if p]
        if len(parts) < 2:
            raise SystemExit(f"destination must include a path: {dst!r}")
        add_children_at(tree, parts[:-1], [('file', parts[-1], data)])

    b.build_dir('', 0, tree, is_root=True)
    b.write(args.out)
    print(f"Wrote {args.out}: {os.path.getsize(args.out)} bytes, {b.info()}")


if __name__ == '__main__':
    main()
