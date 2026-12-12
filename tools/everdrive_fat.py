"""Small FAT32 reader and create-only planner for an exclusively owned X7 card.

All edits stay in Overlay until a separately journaled commit. Never formats,
deletes, truncates or overwrites an existing file. 512-byte sectors only.
"""
from __future__ import annotations
from dataclasses import dataclass
import datetime
import hashlib
import struct


class FatError(RuntimeError):
    pass


def u16(b, o): return struct.unpack_from('<H', b, o)[0]
def u32(b, o): return struct.unpack_from('<I', b, o)[0]


class Overlay:
    def __init__(self, disk):
        self.disk = disk
        self.before, self.after, self.phases = {}, {}, {}
        self.cache = {}

    def read(self, lba):
        if lba in self.after:
            return self.after[lba]
        if lba not in self.cache:
            b = self.disk.read_sector(lba)
            if len(b) != 512:
                raise FatError('Short sector read')
            self.cache[lba] = b
        return self.cache[lba]

    def edit(self, lba, data, phase):
        if len(data) != 512:
            raise FatError('Sector edit must be exactly 512 bytes')
        if lba not in self.before:
            self.before[lba] = self.read(lba)
        self.after[lba] = bytes(data)
        self.phases[lba] = max(phase, self.phases.get(lba, 0))

    def changes(self):
        return [(lba, self.before[lba], self.after[lba], self.phases[lba])
                for lba in sorted(self.after, key=lambda n: (self.phases[n], n))
                if self.before[lba] != self.after[lba]]


@dataclass
class Entry:
    name: str
    short: bytes
    attr: int
    cluster: int
    size: int

    @property
    def directory(self): return bool(self.attr & 16)


class Fat32:
    DATA, FAT, DIRECTORY, FSINFO = 0, 1, 2, 3

    def __init__(self, overlay):
        self.io = overlay
        mbr = self.io.read(0)
        if mbr[510:] != b'\x55\xaa':
            raise FatError('Missing MBR signature')
        parts = [(u32(mbr, o+8), u32(mbr, o+12)) for o in range(446, 510, 16)
                 if mbr[o+4] in (0x0B, 0x0C)]
        if len(parts) != 1:
            raise FatError('Expected exactly one FAT32 partition')
        self.base, self.partition_sectors = parts[0]
        b = self.io.read(self.base)
        if b[510:] != b'\x55\xaa' or u16(b, 11) != 512 or u16(b, 17) or u16(b, 22):
            raise FatError('Unsupported FAT32 geometry')
        self.boot = b
        self.spc, self.reserved, self.nfats = b[13], u16(b, 14), b[16]
        self.fatsz, self.total = u32(b, 36), u32(b, 32)
        self.root, self.fsinfo = u32(b, 44), u16(b, 48)
        self.backup = u16(b, 50)
        self.extflags = u16(b, 40)
        if (not self.spc or self.spc & (self.spc-1) or self.spc > 128
                or self.nfats not in (1, 2) or not self.reserved or not self.fatsz
                or self.extflags or u16(b, 42) or not self.base or not self.total
                or self.total > self.partition_sectors
                or self.base + self.partition_sectors > overlay.disk.sectors):
            raise FatError('Unsupported FAT32 layout or active-FAT mode')
        self.fat = self.base + self.reserved
        self.data = self.fat + self.nfats * self.fatsz
        self.clusters = (self.base + self.total - self.data) // self.spc
        if not 65525 <= self.clusters < 0x0FFFFFF5 or self.clusters + 2 > self.fatsz * 128:
            raise FatError('Invalid FAT32 cluster count')
        self.valid_cluster(self.root)
        self.next_free = 2
        self.allocated = 0
        self.write_checked = False
        if 0 < self.fsinfo < self.reserved:
            f = self.io.read(self.base + self.fsinfo)
            if self.info_valid(f) and 2 <= u32(f, 492) < self.clusters+2:
                self.next_free = u32(f, 492)

    @staticmethod
    def info_valid(b):
        return b[:4] == b'RRaA' and b[484:488] == b'rrAa' and b[508:] == b'\0\0\x55\xaa'

    def valid_cluster(self, n):
        if not 2 <= n < self.clusters + 2:
            raise FatError('Cluster outside the data region')

    def fat_entry(self, n, copy=0):
        if not 0 <= n < self.clusters+2:
            raise FatError('FAT index outside the volume')
        return u32(self.io.read(self.fat + copy*self.fatsz + n//128), (n % 128)*4) & 0x0FFFFFFF

    def chain(self, n):
        seen = set()
        while n < 0x0FFFFFF8:
            self.valid_cluster(n)
            if n in seen:
                raise FatError('FAT chain loop')
            seen.add(n)
            yield n
            n = self.fat_entry(n)

    def sectors_for(self, cluster):
        self.valid_cluster(cluster)
        first = self.data + (cluster-2)*self.spc
        return range(first, first+self.spc)

    @staticmethod
    def short_checksum(short):
        s = 0
        for c in short:
            s = (((s & 1) << 7) | (s >> 1)) + c
            s &= 255
        return s

    @staticmethod
    def short_name(short):
        return short[:8].decode('cp437').rstrip() + ('.' + short[8:].decode('cp437').rstrip() if short[8:].strip() else '')

    def slots(self, directory):
        for cluster in self.chain(directory):
            for lba in self.sectors_for(cluster):
                b = self.io.read(lba)
                for off in range(0, 512, 32):
                    yield lba, off, b[off:off+32]

    def entries(self, directory):
        lfn, checksum, expected = {}, None, 0
        for _, _, b in self.slots(directory):
            if b[0] == 0:
                break
            if b[0] == 0xE5:
                lfn, expected = {}, 0
                continue
            if b[11] == 0x0F:
                index = b[0] & 31
                if b[0] & 0x40:
                    lfn, checksum, expected = {}, b[13], index
                if not index or index != expected or b[13] != checksum or b[12] or u16(b, 26):
                    lfn, expected = {}, 0
                    continue
                lfn[index] = b[1:11] + b[14:26] + b[28:32]
                expected -= 1
                continue
            short = b[:11]
            name = self.short_name(short)
            if lfn and expected == 0 and self.short_checksum(short) == checksum:
                raw = b''.join(lfn[i] for i in sorted(lfn))
                units = [raw[i:i+2] for i in range(0, len(raw), 2)]
                raw = b''.join(units[:next((i for i, x in enumerate(units) if x == b'\0\0'), len(units))])
                try: name = raw.decode('utf-16le')
                except UnicodeDecodeError: raise FatError('Invalid long filename')
            lfn, expected = {}, 0
            if not b[11] & 8:
                yield Entry(name, short, b[11], (u16(b, 20)<<16) | u16(b, 26), u32(b, 28))

    def resolve(self, path):
        current = Entry('/', b' '*11, 16, self.root, 0)
        for part in self.parts(path):
            if not current.directory:
                raise FatError('Path component is not a directory')
            matches = [e for e in self.entries(current.cluster) if e.name.casefold() == part.casefold()]
            if len(matches) != 1:
                raise FatError('Path missing or ambiguous: ' + path)
            current = matches[0]
        return current

    @staticmethod
    def parts(path):
        parts = [p for p in path.replace('\\', '/').split('/') if p]
        if any(p in ('.', '..') for p in parts):
            raise FatError('Relative traversal is not permitted')
        return parts

    def read_file(self, path):
        e = self.resolve(path)
        if e.directory:
            raise FatError('Cannot read a directory as a file')
        if e.size > 8*1024*1024:
            raise FatError('Transfer limit is 8 MiB per file')
        if e.size == 0:
            return b''
        data = bytearray()
        for cluster in self.chain(e.cluster):
            for lba in self.sectors_for(cluster):
                data += self.io.read(lba)
                if len(data) >= e.size:
                    return bytes(data[:e.size])
        raise FatError('File chain is shorter than its size')

    def check_write(self):
        if self.write_checked:
            return
        if not self.fat_entry(1) & 0x04000000:
            raise FatError('FAT32 records an I/O error; check it with a card reader first')
        if not 0 < self.backup < self.reserved:
            raise FatError('FAT32 backup boot sector is outside the reserved region')
        backup = self.io.read(self.base+self.backup)
        # Renaming a volume may update only the primary boot sector's display
        # label. It does not change addressing or allocation. Require every
        # other byte to agree and preserve both boot sectors unchanged.
        if backup[:71] != self.boot[:71] or backup[82:] != self.boot[82:]:
            raise FatError('FAT32 primary and backup boot sectors differ outside their labels')
        # EverDrive hands over a mounted volume and can leave the clean-shutdown
        # bit clear. Audit every reachable chain instead of treating that bit
        # alone as corruption. Never mark the volume clean or reclaim orphans.
        self.audit_report=self.audit_reachable()
        self.audit_report['backup_boot_label_matches'] = backup[71:82] == self.boot[71:82]
        self.write_checked = True

    def audit_reachable(self):
        owners={}
        fat_sectors={self.fat}
        files=directories=0
        def claim(start,path):
            chain=list(self.chain(start))
            for n in chain:
                if n in owners:raise FatError('Cross-linked cluster: '+path+' and '+owners[n])
                owners[n]=path
                fat_sectors.add(self.fat+n//128)
            return chain
        pending=[(self.root,self.root,'/')]
        seen_dirs=set()
        while pending:
            current,parent,path=pending.pop()
            if current in seen_dirs:raise FatError('Repeated directory or directory loop')
            seen_dirs.add(current);directories+=1
            claim(current,path)
            namespace={}
            for e in self.entries(current):
                if e.short[:8].rstrip() in (b'.',b'..'):
                    expected=current if e.short[:8].rstrip()==b'.' else parent
                    if not e.directory or e.cluster not in (expected,0 if expected==self.root else expected):
                        raise FatError('Invalid directory parent entry')
                    continue
                for name in {e.name.casefold(),self.short_name(e.short).casefold()}:
                    if name in namespace:raise FatError('Ambiguous directory filename: '+e.name)
                    namespace[name]=e
                child=path.rstrip('/')+'/'+e.name
                if e.directory:
                    pending.append((e.cluster,current,child))
                else:
                    files+=1
                    if not e.cluster:
                        if e.size:raise FatError('Nonempty file has no cluster chain')
                        continue
                    chain=claim(e.cluster,child)
                    if len(chain)*self.spc*512<e.size:raise FatError('Truncated file chain: '+child)
        for lba in fat_sectors:
            source=self.io.read(lba)
            for copy in range(1,self.nfats):
                if self.io.read(lba+copy*self.fatsz)!=source:
                    raise FatError('Reachable FAT metadata copies disagree')
        return {'files':files,'directories':directories,'owned_clusters':len(owners),
                'fat_sectors_checked':len(fat_sectors)*self.nfats,
                'clean_shutdown_flag':bool(self.fat_entry(1)&0x08000000),
                'orphan_clusters_reclaimed':0}

    def set_fat(self, n, value):
        lba = self.fat + n//128
        copies = [self.io.read(lba + i*self.fatsz) for i in range(self.nfats)]
        if any(b != copies[0] for b in copies):
            raise FatError('FAT copies disagree; refusing to edit')
        for i, old in enumerate(copies):
            b = bytearray(old)
            off = (n % 128)*4
            struct.pack_into('<I', b, off, (u32(b, off) & 0xF0000000) | value)
            self.io.edit(lba+i*self.fatsz, b, self.FAT)

    def allocate(self, count):
        found = []
        cursor = self.next_free
        for _ in range(self.clusters):
            if len(found) == count:
                break
            if self.fat_entry(cursor) == 0:
                # Reserve immediately in the host overlay so a subsequent file
                # cannot allocate the same cluster. Physical SD remains unchanged.
                self.set_fat(cursor, 0x0FFFFFFF)
                found.append(cursor)
            cursor += 1
            if cursor == self.clusters+2: cursor = 2
        if len(found) != count:
            raise FatError('Insufficient free clusters')
        for a, b in zip(found, found[1:]): self.set_fat(a, b)
        self.next_free, self.allocated = cursor, self.allocated+count
        return found

    def put_slot(self, lba, off, entry):
        b = bytearray(self.io.read(lba))
        b[off:off+32] = entry
        self.io.edit(lba, b, self.DIRECTORY)

    def directory_space(self, cluster, count):
        run, ended = [], False
        all_slots = list(self.slots(cluster))
        for lba, off, b in all_slots:
            ended |= b[0] == 0
            if ended or b[0] == 0xE5:
                run.append((lba, off))
                if len(run) == count:
                    return run, ended
            else: run = []
        tail = list(self.chain(cluster))[-1]
        added = self.allocate(1)[0]
        self.set_fat(tail, added)
        for lba in self.sectors_for(added):
            self.io.edit(lba, bytes(512), self.DATA)
        return self.directory_space(cluster, count)

    def create(self, path, data):
        self.check_write()
        parts = self.parts(path)
        if not parts or not data or len(data) > 8*1024*1024:
            raise FatError('New files must contain 1 byte to 8 MiB')
        leaf = parts[-1]
        raw = leaf.encode('utf-16le')
        if (len(raw)//2 > 255 or leaf[-1] in '. ' or any(ord(c)<32 or c in '\\/:*?"<>|' for c in leaf)):
            raise FatError('Invalid FAT filename')
        parent = self.resolve('/'.join(parts[:-1]))
        if not parent.directory:
            raise FatError('Parent directory is not a directory')
        existing = list(self.entries(parent.cluster))
        if any(leaf.casefold() in (e.name.casefold(), self.short_name(e.short).casefold()) for e in existing):
            raise FatError('Refusing to overwrite an existing file: ' + path)
        extension = leaf.rsplit('.', 1)[1].upper() if '.' in leaf else ''
        if len(extension)>3 or not extension.isascii() or not extension.isalnum(): extension = ''
        for counter in range(256):
            alias = 'EDX' + hashlib.sha256((leaf+str(counter)).encode()).hexdigest()[:5].upper()
            short = (alias + extension.ljust(3)).encode('ascii')
            if all(e.short != short for e in existing): break
        else: raise FatError('No unique short filename')
        checksum = self.short_checksum(short)
        units = [raw[i:i+2] for i in range(0,len(raw),2)] + [b'\0\0']
        while len(units)%13: units.append(b'\xff\xff')
        lfns = []
        for i in reversed(range(len(units)//13)):
            b = bytearray(32)
            b[0] = (i+1) | (0x40 if i == len(units)//13-1 else 0)
            b[11], b[13] = 15, checksum
            chunk = b''.join(units[i*13:(i+1)*13])
            b[1:11], b[14:26], b[28:32] = chunk[:10], chunk[10:22], chunk[22:]
            lfns.append(b)
        clusters = self.allocate((len(data)+self.spc*512-1)//(self.spc*512))
        pos = 0
        for cluster in clusters:
            for lba in self.sectors_for(cluster):
                self.io.edit(lba, data[pos:pos+512].ljust(512,b'\0'), self.DATA)
                pos += 512
        b = bytearray(32)
        b[:11], b[11] = short, 32
        now = datetime.datetime.now()
        date = ((now.year-1980)<<9) | (now.month<<5) | now.day
        tm = (now.hour<<11) | (now.minute<<5) | now.second//2
        for off, value in [(14,tm),(16,date),(18,date),(20,clusters[0]>>16),(22,tm),(24,date),(26,clusters[0]&65535)]:
            struct.pack_into('<H',b,off,value)
        struct.pack_into('<I',b,28,len(data))
        entries = lfns + [b]
        space, ended = self.directory_space(parent.cluster, len(entries)+1)
        for (lba,off), entry in zip(space,entries): self.put_slot(lba,off,entry)
        if ended: self.put_slot(*space[len(entries)],bytes(32))

    def finish_plan(self):
        if not self.allocated:
            return
        for relative in (self.fsinfo, self.backup+self.fsinfo):
            if not 0 < relative < self.reserved: continue
            lba = self.base+relative
            old = self.io.read(lba)
            if not self.info_valid(old): continue
            b = bytearray(old)
            free = u32(b,488)
            struct.pack_into('<I',b,488,free-self.allocated if self.allocated<=free<=self.clusters else 0xFFFFFFFF)
            struct.pack_into('<I',b,492,self.next_free)
            self.io.edit(lba,b,self.FSINFO)
