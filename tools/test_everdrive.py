import io
import json
from pathlib import Path
import struct
import tempfile
import unittest

from everdrive_bridge import BridgeError, Console, Journal, SD, UnknownWrite, digest
from everdrive_fat import Fat32, FatError, Overlay


class Disk:
    def __init__(self):
        self.sectors=75000; self.cid='test-card-cid'; self.blocks={}; self.writes=[]; self.cut=None
        base,res,fatsz,total=2048,32,547,71126
        m=bytearray(512);m[510:]=b'\x55\xaa';m[450]=12
        struct.pack_into('<II',m,454,base,total);self.blocks[0]=bytes(m)
        b=bytearray(512); b[:3]=b'\xeb\x58\x90';b[3:11]=b'MSWIN4.1'
        struct.pack_into('<H',b,11,512);b[13]=1;struct.pack_into('<H',b,14,res)
        b[16]=2;b[21]=248;struct.pack_into('<I',b,32,total);struct.pack_into('<I',b,36,fatsz)
        struct.pack_into('<I',b,44,2);struct.pack_into('<HH',b,48,1,6)
        b[64]=128;b[66]=41;struct.pack_into('<I',b,67,1234)
        b[71:82]=b'TEST CARD  ';b[82:90]=b'FAT32   ';b[510:]=b'\x55\xaa'
        self.blocks[base]=self.blocks[base+6]=bytes(b)
        f=bytearray(512);f[:4]=b'RRaA';f[484:488]=b'rrAa';f[508:]=b'\0\0\x55\xaa'
        struct.pack_into('<II',f,488,69998,4);self.blocks[base+1]=self.blocks[base+7]=bytes(f)
        f=bytearray(512);struct.pack_into('<IIII',f,0,0x0ffffff8,0x0fffffff,0x0fffffff,0x0fffffff)
        self.blocks[base+res]=self.blocks[base+res+fatsz]=bytes(f)
        data=base+res+fatsz*2
        root=bytearray(512);root[:11]=b'GAMES      ';root[11]=16;struct.pack_into('<H',root,26,3)
        self.blocks[data]=bytes(root)
        self.data=data;self.fat=base+res

    def read_sector(self,lba):
        assert 0<=lba<self.sectors
        return self.blocks.get(lba,bytes(512))

    def arm_writes(self): pass

    def write_sector(self,lba,data):
        if self.cut is not None and len(self.writes)==self.cut:
            self.blocks[lba]=data[:213]+b'\xa5'*299
            raise UnknownWrite('simulated torn write')
        self.blocks[lba]=bytes(data);self.writes.append(lba)

    def image(self):
        b=bytearray(self.sectors*512)
        for lba,data in self.blocks.items():b[lba*512:(lba+1)*512]=data
        return b


class FatTests(unittest.TestCase):
    def test_create_long_names_multiple_files_and_external_reader(self):
        disk=Disk();o=Overlay(disk);f=Fat32(o)
        self.assertEqual([e.name for e in f.entries(f.root)],['GAMES'])
        files={'Games/Pokemon Yellow Legacy Test.gbc':bytes(range(256))*20,
               'Games/Pokémon Save.srm':b'SAVE'*8192}
        for name,data in files.items():f.create(name,data)
        f.finish_plan();self.assertEqual(disk.writes,[])
        for lba,a,b,_ in o.changes():disk.write_sector(lba,b)
        f=Fat32(Overlay(disk))
        for name,data in files.items():self.assertEqual(f.read_file(name),data)
        from pyfatfs.PyFatFS import PyFatBytesIOFS
        class ReadOnly(io.BytesIO):
            def writable(self): return False
        fs=PyFatBytesIOFS(ReadOnly(disk.image()),offset=2048*512)
        try:
            for name,data in files.items():self.assertEqual(fs.readbytes(name.replace('Games/','GAMES/')),data)
        finally:fs.close()

    def test_never_overwrites_or_traverses(self):
        d=Disk();f=Fat32(Overlay(d));f.create('Games/Existing.gbc',b'keep')
        for name in ['games/EXISTING.GBC','../x','Games/../x','Games/bad?.gbc']:
            with self.assertRaises(FatError):f.create(name,b'replace')
        alias=Fat32.short_name(f.resolve('Games/Existing.gbc').short)
        with self.assertRaises(FatError):f.create('Games/'+alias,b'replace')
        self.assertEqual(f.read_file('Games/Existing.gbc'),b'keep');self.assertEqual(d.writes,[])

    def test_directory_extends_and_long_filename_crosses_sectors(self):
        d=Disk();o=Overlay(d);f=Fat32(o)
        for i in range(35):f.create(f'Games/Very long file name number {i:03d}.gbc',bytes([i+1])*777)
        f.finish_plan()
        for i in range(35):self.assertEqual(f.read_file(f'Games/Very long file name number {i:03d}.gbc'),bytes([i+1])*777)
        for lba,a,b,_ in o.changes():d.write_sector(lba,b)
        from pyfatfs.PyFatFS import PyFatBytesIOFS
        fs=PyFatBytesIOFS(io.BytesIO(d.image()),offset=2048*512)
        try:self.assertEqual(len(fs.listdir('GAMES')),35)
        finally:fs.close()

    def test_dirty_fat_mirror_mismatch_loop_and_geometry_refused(self):
        d=Disk();b=bytearray(d.blocks[d.fat]);struct.pack_into('<I',b,4,0x0bffffff);d.blocks[d.fat]=bytes(b)
        with self.assertRaises(FatError):Fat32(Overlay(d)).create('Games/x',b'x')
        d=Disk();d.blocks[d.fat+547]=bytes(512)
        with self.assertRaises(FatError):Fat32(Overlay(d)).create('Games/x',b'x')
        d=Disk();b=bytearray(d.blocks[d.fat]);struct.pack_into('<I',b,8,2);d.blocks[d.fat]=bytes(b)
        with self.assertRaises(FatError):list(Fat32(Overlay(d)).chain(2))
        d=Disk();b=bytearray(d.blocks[2048]);b[13]=3;d.blocks[2048]=bytes(b)
        with self.assertRaises(FatError):Fat32(Overlay(d))

    def test_mounted_volume_audited_without_clearing_dirty_flag(self):
        d=Disk();b=bytearray(d.blocks[d.fat]);struct.pack_into('<I',b,4,0x07ffffff)
        d.blocks[d.fat]=d.blocks[d.fat+547]=bytes(b)
        f=Fat32(Overlay(d));f.create('Games/Checked.txt',b'checked')
        self.assertFalse(f.audit_report['clean_shutdown_flag'])
        self.assertEqual(f.audit_report['owned_clusters'],2)
        self.assertEqual(f.fat_entry(1),0x07ffffff)
        self.assertEqual(d.writes,[])

    def test_backup_label_difference_preserved_but_other_differences_refused(self):
        d=Disk();backup=bytearray(d.blocks[2054]);backup[71:82]=b'NO NAME    '
        d.blocks[2054]=bytes(backup)
        o=Overlay(d);f=Fat32(o);f.create('Games/Checked.txt',b'checked')
        self.assertFalse(f.audit_report['backup_boot_label_matches'])
        self.assertNotIn(2048,o.after);self.assertNotIn(2054,o.after)
        for offset in (13,36,67,90,510):
            with self.subTest(offset=offset):
                d=Disk();backup=bytearray(d.blocks[2054]);backup[offset]^=1
                d.blocks[2054]=bytes(backup)
                with self.assertRaisesRegex(FatError,'outside their labels'):
                    Fat32(Overlay(d)).create('Games/Checked.txt',b'checked')
                self.assertEqual(d.writes,[])

    def test_audit_rejects_crosslinks_and_truncated_files(self):
        d=Disk();o=Overlay(d);f=Fat32(o)
        f.create('Games/first.gbc',b'A'*600);f.create('Games/second.gbc',b'B'*600)
        entries=list(f.entries(3));first,second=entries
        for lba,off,b in f.slots(3):
            if b[:11]==second.short:
                bad=bytearray(b);struct.pack_into('<H',bad,26,first.cluster)
                f.put_slot(lba,off,bad);break
        with self.assertRaisesRegex(FatError,'Cross-linked'):f.audit_reachable()
        d=Disk();o=Overlay(d);f=Fat32(o);f.create('Games/long.gbc',b'A'*600)
        e=f.resolve('Games/long.gbc');f.set_fat(e.cluster,0x0fffffff)
        with self.assertRaisesRegex(FatError,'Truncated'):f.audit_reachable()


class JournalTests(unittest.TestCase):
    def make(self):
        t=tempfile.TemporaryDirectory();self.addCleanup(t.cleanup)
        d=Disk();o=Overlay(d);f=Fat32(o);f.create('Games/USB Test.gbc',b'DATA'*700);f.finish_plan()
        j=Journal(t.name);p=j.prepare(d,o.changes(),[]);return d,j,p

    def test_commit_preserves_existing_and_checks_all_originals(self):
        d,j,p=self.make();j.commit(d)
        self.assertEqual(Fat32(Overlay(d)).read_file('Games/USB Test.gbc'),b'DATA'*700)
        self.assertEqual(json.loads((j.path/'write-state.json').read_text())['status'],'committed')
        with self.assertRaises(BridgeError):j.commit(d)
        d,j,p=self.make();d.blocks[p['blocks'][-1]['lba']]=b'X'*512
        with self.assertRaises(BridgeError):j.commit(d)
        self.assertEqual(d.writes,[])

    def test_torn_write_at_every_step_can_be_rolled_back(self):
        _,_,p=self.make()
        for cut in range(len(p['blocks'])):
            with self.subTest(cut=cut):
                d,j,p=self.make();original={b['lba']:d.read_sector(b['lba']) for b in p['blocks']}
                d.cut=cut
                with self.assertRaises(UnknownWrite):j.commit(d)
                d.cut=None;j.recover(d)
                self.assertEqual({n:d.read_sector(n) for n in original},original)

    def test_interrupted_rollback_retains_first_torn_index(self):
        d,j,p=self.make();d.cut=2
        with self.assertRaises(UnknownWrite):j.commit(d)
        # Simulate another known-after block beyond the first torn one; rollback
        # will visit it before reaching the original torn sector.
        after=(j.path/'sectors-after.bin').read_bytes()
        n=len(p['blocks'])-1;d.blocks[p['blocks'][n]['lba']]=after[n*512:(n+1)*512]
        d.cut=len(d.writes)
        with self.assertRaises(UnknownWrite):j.recover(d)
        d.cut=None;j.recover(d)
        self.assertEqual(json.loads((j.path/'write-state.json').read_text())['status'],'rolled-back')

    def test_wrong_card_corrupt_journal_and_unrelated_changes_refused(self):
        d,j,p=self.make();d.cid='another-card'
        with self.assertRaises(BridgeError):j.commit(d)
        d,j,p=self.make();raw=j.path/'sectors-after.bin';b=bytearray(raw.read_bytes());b[0]^=1;raw.write_bytes(b)
        with self.assertRaises(BridgeError):j.commit(d)
        d,j,p=self.make();d.cut=0
        with self.assertRaises(UnknownWrite):j.commit(d)
        d.blocks[p['blocks'][-1]['lba']]=b'?'*512;d.cut=None
        with self.assertRaises(BridgeError):j.recover(d)


class HardwareFixtureTests(unittest.TestCase):
    def test_newest_save_guard_never_restores_an_older_copy(self):
        from everdrive_hardware_check import check_latest_save
        class Captured:
            backup=b'N'*32768+b'X'*98304
        self.assertEqual(check_latest_save(Captured(),b'N'*32768),digest(b'N'*32768))
        with self.assertRaisesRegex(BridgeError,'stopping before SD access'):
            check_latest_save(Captured(),b'O'*32768)
        self.assertEqual(Captured.backup[:32768],b'N'*32768)

    def test_transport_diagnostic_only_rewrites_identical_fixture_data(self):
        from everdrive_hardware_check import check_transport,FIXTURE_MAGIC,FIXTURE_PATH
        d=Disk();o=Overlay(d);f=Fat32(o)
        fixture=FIXTURE_MAGIC.ljust(512,b'\0')+bytes.fromhex('ffffff0f')*128+bytes(range(256))*2
        f.create('Games/Existing.gbc',b'keep this game')
        f.create(FIXTURE_PATH,fixture);f.finish_plan()
        for lba,a,b,_ in o.changes():d.write_sector(lba,b)
        original=dict(d.blocks);d.writes=[]
        f=Fat32(Overlay(d));e=f.resolve(FIXTURE_PATH)
        data_sectors={s for c in f.chain(e.cluster) for s in f.sectors_for(c)}
        with tempfile.TemporaryDirectory() as t:
            r=check_transport(d,f,Path(t)/'transport',fixture,True)
        self.assertTrue(r['verified']);self.assertEqual(r['metadata_sectors_written'],0)
        self.assertEqual(len(d.writes),3);self.assertTrue(set(d.writes)<=data_sectors)
        self.assertEqual(d.blocks,original)
        d.writes=[]
        with tempfile.TemporaryDirectory() as t:
            with self.assertRaisesRegex(BridgeError,'differs from its independent reference'):
                check_transport(d,Fat32(Overlay(d)),Path(t)/'transport',fixture[:-1]+b'X',True)
        self.assertEqual(d.writes,[])


class HostTests(unittest.TestCase):
    def test_crc7_and_unarmed_sd_commands(self):
        self.assertEqual(SD.crc7(bytes.fromhex('4000000000')),0x95)
        self.assertEqual(SD.crc7(bytes.fromhex('48000001aa')),0x87)
        sd=SD(None)
        for cmd in (24,25,32,33,38,59):
            with self.assertRaises(BridgeError):sd.command(cmd)

    def test_bad_or_unstable_save_stops_before_sd(self):
        class Bridge:
            def __init__(self):self.calls=[]
            def rpc(self,op,body=b''):
                self.calls.append(op)
                return b'\4' if op==1 else bytes(512)
        b=Bridge();sd=SD(b)
        with tempfile.TemporaryDirectory() as p:
            with self.assertRaises(BridgeError):sd.backup_save(p)
        self.assertNotIn(3,b.calls);self.assertNotIn(4,b.calls)

    def test_valid_backup_then_changed_sram_is_detected(self):
        save=bytearray(131072)
        save[0x2598:0x259a]=b'\x99\x50';save[0x2f2c]=1;save[0x2f2e]=255
        save[0x3523]=(255-sum(save[0x2598:0x3523]))&255
        class Bridge:
            uncertain=False
            def rpc(self,op,body=b''):
                if op==1:return b'\4'
                self.assert_op=op
                n=int.from_bytes(body,'little');return bytes(save[n*512:(n+1)*512])
        b=Bridge();sd=SD(b)
        with tempfile.TemporaryDirectory() as p:
            result=sd.backup_save(p)
            self.assertTrue(result['pokemon_save_valid'])
            self.assertEqual((Path(p)/'Pokemon_Yellow_Legacy_EverDrive_Backup.sav').read_bytes(),save[:32768])
            self.assertEqual(sd.verify_save(),digest(save))
            save[0]^=1
            with self.assertRaises(BridgeError):sd.verify_save()

    def test_different_capture_passes_are_not_accepted(self):
        class Bridge:
            n=0
            def rpc(self,op,body=b''):
                if op==1:return b'\4'
                self.n+=1
                return bytes([self.n//257])*512
        sd=SD(Bridge())
        with tempfile.TemporaryDirectory() as p:
            with self.assertRaisesRegex(BridgeError,'disagree'):sd.backup_save(p)
        self.assertIsNone(sd.backup)

    def test_console_response_framing_and_sequence(self):
        c=Console.__new__(Console)
        c.timeout=0.1;c.pending=None
        c.buf=b'echo\r\n> CPX 7 P ed/x AQAAAAA=\r\n'
        # seq 1, status 0, length 0
        self.assertEqual(c.response(1),(0,b''));self.assertEqual(c.pending,7)
        c.buf=b'CPX 9 P ed/x AQAAAAA=\n'
        with self.assertRaisesRegex(BridgeError,'sequence'):c.response(2)
        c.buf=b'cart: proxy answer refused (stale or invalid); not retried\n'
        with self.assertRaisesRegex(BridgeError,'Firmware refused'):c.response(2)

    def test_readiness_queries_only_version_before_arming(self):
        class UART:
            commands=[]
            def write(self,raw):self.commands.append(raw);return len(raw)
            def flush(self):pass
        c=Console.__new__(Console);c.uart=UART();c.trace=None;c.timeout=0.1
        c.buf=b'booting\r\n{ "mcu": "v1.1.15", "fpga": "18.36" }\r\n'
        c.wait_ready();self.assertEqual(c.uart.commands,[b'fwversion\r\n'])
        c.buf=b'CPX 1 G ed/hello \r\n'
        with self.assertRaisesRegex(BridgeError,'previous bridge'):c.wait_ready()

    def test_long_console_command_echo_checked_before_submission(self):
        class UART:
            def __init__(self,drop=False,short=False):
                self.writes=[];self.echo=bytearray();self.drop=drop;self.short=short
            def write(self,b):
                self.writes.append(b)
                self.echo+=b[:-1] if self.drop else b
                return len(b)-1 if self.short else len(b)
            def flush(self):pass
            @property
            def in_waiting(self):return len(self.echo)
            def read(self,n):
                b=bytes(self.echo[:n]);del self.echo[:n];return b
        command='cart px 207 0 '+'A'*700
        from unittest.mock import patch
        for drop,short in ((False,False),(True,False),(False,True)):
            c=Console.__new__(Console);c.uart=UART(drop,short);c.trace=None;c.buf=b''
            with patch('everdrive_bridge.time.sleep'),patch('everdrive_bridge.time.monotonic',side_effect=[0,3]):
                if drop or short:
                    with self.assertRaisesRegex(BridgeError,'terminator withheld'):c.send(command)
                    self.assertFalse(any(b'\r' in b or b'\n' in b for b in c.uart.writes))
                else:
                    c.send(command)
                    self.assertEqual(b''.join(c.uart.writes),command.encode()+b'\r\n')
                    self.assertIn(command.encode(),c.buf)
                    self.assertTrue(all(len(b)<=32 for b in c.uart.writes))

    def test_read_crc_failure_and_unknown_write_are_not_replayed(self):
        class Bridge:
            uncertain=False
            calls=[]
            def rpc(self,op,body=b''):
                self.calls.append(body[0])
                if body[0]==24:raise BridgeError('lost answer')
                return b'\0'+b'X'*512+b'\0\0'
        b=Bridge();sd=SD(b);sd.sectors=100
        with self.assertRaisesRegex(BridgeError,'CRC16'):sd.read_sector(0)
        sd.armed=True
        with self.assertRaises(UnknownWrite):sd.write_sector(1,b'Y'*512)
        self.assertTrue(b.uncertain);self.assertEqual(b.calls.count(24),1)
        b.uncertain=False;b.rpc=lambda op,body:b''
        with self.assertRaises(UnknownWrite):sd.write_sector(1,b'Y'*512)
        self.assertTrue(b.uncertain)


if __name__=='__main__':unittest.main()
