"""Run the firmware's actual FatFs/planner on disposable card images."""
import io
import os
import re
import runpy
import struct
import subprocess
import tempfile
import unittest
from pathlib import Path

from test_everdrive import Disk
from everdrive_fat import Fat32, Overlay
from pyfatfs.PyFatFS import PyFatBytesIOFS

ROOT = Path(__file__).resolve().parents[1]
EXE = ROOT / 'mcu/components/nw/cartflash/host/cf_x7_fs_test'
RUNTIME = EXE.with_name('cf_x7_runtime_test')


def fixture():
    d=Disk()
    fat=bytearray(d.blocks[d.fat]);struct.pack_into('<II',fat,16,0x0fffffff,0x0fffffff)
    d.blocks[d.fat]=d.blocks[d.fat+547]=bytes(fat)
    def entry(name,cluster):
        b=bytearray(32);b[:11]=name;b[11]=16;struct.pack_into('<H',b,26,cluster);return b
    root=bytearray(d.blocks[d.data]);root[32:64]=entry(b'GBCSYS     ',4);d.blocks[d.data]=bytes(root)
    sys=bytearray(512);sys[:32]=entry(b'.          ',4);sys[32:64]=entry(b'..         ',2);sys[64:96]=entry(b'SAVE       ',5)
    sav=bytearray(512);sav[:32]=entry(b'.          ',5);sav[32:64]=entry(b'..         ',4)
    d.blocks[d.data+2]=bytes(sys);d.blocks[d.data+3]=bytes(sav)
    o=Overlay(d);f=Fat32(o)
    for name,data in [('Games/Existing.gbc',b'original game'*100),('GBCSYS/SAVE/Existing.srm',b'newest adventure'*2000)]:f.create(name,data)
    f.finish_plan()
    for lba,a,b,_ in o.changes():d.write_sector(lba,b)
    return d


class DestinationTests(unittest.TestCase):
    def run_firmware(self,d,payload,name='New Game.gbc',save=0,cut=-1,save_only=False):
        with tempfile.TemporaryDirectory() as folder:
            p=Path(folder);(p/'disk').write_bytes(d.image());(p/'payload').write_bytes(payload)
            r=subprocess.run([str(EXE),str(p/'disk'),str(p/'payload'),name,str(save),str(cut),str(int(save_only))],capture_output=True,text=True)
            return r,(p/'disk').read_bytes()

    def reader(self,image):return PyFatBytesIOFS(io.BytesIO(image),offset=2048*512)

    def test_rom_and_paired_save_have_matching_new_names(self):
        d=fixture();rom=bytes(range(256))*128;save=b'save'*8192
        r,image=self.run_firmware(d,rom+save,'Existing.gbc',len(save))
        self.assertEqual(r.returncode,0,r.stdout+r.stderr)
        self.assertIn('Existing (1).gbc',r.stdout)
        fs=self.reader(image)
        try:
            self.assertEqual(fs.readbytes('GAMES/Existing (1).gbc'),rom)
            self.assertEqual(fs.readbytes('GBCSYS/SAVE/Existing (1).srm'),save)
            self.assertEqual(fs.readbytes('GAMES/Existing.gbc'),b'original game'*100)
            self.assertEqual(fs.readbytes('GBCSYS/SAVE/Existing.srm'),b'newest adventure'*2000)
        finally:fs.close()

    def test_save_alone_never_replaces_active_save(self):
        r,image=self.run_firmware(fixture(),b'imported'*4096,'Existing.sav',save_only=True)
        self.assertEqual(r.returncode,0,r.stdout+r.stderr)
        fs=self.reader(image)
        try:
            self.assertEqual(fs.readbytes('GBCSYS/SAVE/Existing (1).srm'),b'imported'*4096)
            self.assertEqual(fs.readbytes('GBCSYS/SAVE/Existing.srm'),b'newest adventure'*2000)
        finally:fs.close()

    def test_save_collision_alone_versions_both_names(self):
        d=fixture();o=Overlay(d);f=Fat32(o);f.create('GBCSYS/SAVE/New Game.srm',b'keep');f.finish_plan()
        for lba,a,b,_ in o.changes():d.write_sector(lba,b)
        r,image=self.run_firmware(d,b'R'*32768+b'S'*32768,save=32768)
        self.assertEqual(r.returncode,0,r.stdout+r.stderr);self.assertIn('New Game (1).gbc',r.stdout)

    def test_partial_final_sector_and_full_color_rom_size(self):
        payload=bytes(range(253))*8290
        r,image=self.run_firmware(fixture(),payload)
        self.assertEqual(r.returncode,0,r.stdout+r.stderr)
        fs=self.reader(image)
        try:self.assertEqual(fs.readbytes('GAMES/New Game.gbc'),payload)
        finally:fs.close()

    def test_all_torn_write_cutpoints_preserve_existing_files_after_undo(self):
        d=fixture();payload=b'R'*3072+b'S'*1024
        r,_=self.run_firmware(d,payload,save=1024)
        self.assertEqual(r.returncode,0,r.stdout+r.stderr)
        count=int(re.search(r'writes=(\d+)',r.stdout)[1])
        for cut in range(count):
            with self.subTest(cut=cut):
                r,image=self.run_firmware(d,payload,save=1024,cut=cut)
                self.assertEqual(r.returncode,1,r.stdout+r.stderr)
                self.assertEqual(int(re.search(r'writes=(\d+)',r.stdout)[1]),cut+1)
                fs=self.reader(image)
                try:
                    self.assertEqual(fs.readbytes('GAMES/Existing.gbc'),b'original game'*100)
                    self.assertEqual(fs.readbytes('GBCSYS/SAVE/Existing.srm'),b'newest adventure'*2000)
                    self.assertFalse(fs.exists('GAMES/New Game.gbc'))
                finally:fs.close()

    def test_bad_volume_mirrors_crosslink_and_name_refused_without_writes(self):
        cases=[]
        d=fixture();b=bytearray(d.blocks[d.fat]);b[4]^=1;d.blocks[d.fat]=bytes(b);cases.append((d,'New.gbc'))
        d=fixture();b=bytearray(d.blocks[2048+6]);b[82]^=1;d.blocks[2048+6]=bytes(b);cases.append((d,'New.gbc'))
        cases.append((fixture(),'../Existing.gbc'));cases.append((fixture(),'bad?.gbc'))
        d=fixture();b=bytearray(d.blocks[d.data]);b[26:28]=struct.pack('<H',4);d.blocks[d.data]=bytes(b);cases.append((d,'New.gbc'))
        for d,name in cases:
            with self.subTest(name=name):
                r,image=self.run_firmware(d,b'R'*32768,name)
                self.assertEqual(r.returncode,1,r.stdout+r.stderr);self.assertIn('writes=0',r.stdout)
                self.assertEqual(image,d.image())

    def test_dirty_flag_and_stale_label_preserved(self):
        d=fixture();b=bytearray(d.blocks[d.fat]);struct.pack_into('<I',b,4,0x07ffffff)
        d.blocks[d.fat]=d.blocks[d.fat+547]=bytes(b)
        boot=bytearray(d.blocks[2054]);boot[71:82]=b'NO NAME    ';d.blocks[2054]=bytes(boot)
        r,image=self.run_firmware(d,b'X'*32768)
        self.assertEqual(r.returncode,0,r.stdout+r.stderr)
        self.assertEqual(image[d.fat*512+4:d.fat*512+8],b[4:8])
        self.assertEqual(image[2054*512:2055*512],boot)

    def test_directory_expansion_and_long_name(self):
        d=fixture();o=Overlay(d);f=Fat32(o)
        for i in range(20):f.create(f'Games/Long existing file name {i:02}.gbc',bytes([i])*513)
        f.finish_plan()
        for lba,a,b,_ in o.changes():d.write_sector(lba,b)
        name='A long incoming game name that crosses directory sectors.gbc'
        payload=bytes(range(251))*200
        r,image=self.run_firmware(d,payload,name)
        self.assertEqual(r.returncode,0,r.stdout+r.stderr)
        fs=self.reader(image)
        try:
            self.assertEqual(fs.readbytes('GAMES/'+name),payload)
            for i in range(20):self.assertEqual(fs.readbytes(f'GAMES/Long existing file name {i:02}.gbc'),bytes([i])*513)
        finally:fs.close()


class RuntimeTests(unittest.TestCase):
    def test_controller_backup_commit_and_faults(self):
        for mode in ['ok','torn','backup-diff','hash-diff','readback-diff','exit-lost','log-corrupt']:
            with self.subTest(mode=mode),tempfile.TemporaryDirectory() as folder:
                p=Path(folder);image=fixture().image();image.extend(bytes((-len(image))%(1024*512)))
                (p/'disk').write_bytes(image);(p/'payload').write_bytes(bytes(range(256))*512)
                env=dict(os.environ,X7_EXPORT='1') if mode=='ok' else os.environ
                r=subprocess.run([str(RUNTIME),str(p/'disk'),str(p/'payload'),mode],capture_output=True,text=True,env=env)
                self.assertEqual(r.returncode,0,r.stdout+r.stderr)
                if mode=='ok':
                    decode=runpy.run_path(str(ROOT/'tools/chromatic-x7-backup'))['decode']
                    report,store,sram=decode(r.stdout.encode())
                    self.assertEqual(len(sram),131072);self.assertFalse(report['recovery_pending'])
                    self.assertGreater(len(report['metadata']),0)
                    with self.assertRaises(ValueError):decode(r.stdout.encode().replace(b'x7: store 00000 ',b'x7: store 00060 ',1))
                    fs=PyFatBytesIOFS(io.BytesIO((p/'disk').read_bytes()),offset=2048*512)
                    try:self.assertEqual(fs.readbytes('GAMES/Runtime test.gbc'),(p/'payload').read_bytes())
                    finally:fs.close()
                if mode in ['backup-diff','hash-diff','log-corrupt']:self.assertEqual((p/'disk').read_bytes(),image)


if __name__=='__main__':unittest.main()
