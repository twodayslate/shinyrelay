"""Execute the assembled WRAM bridge in SameBoy with modeled NW/X7 registers.

SAMEBOY_LIB must point to a built SameBoy dylib/shared library. The SPI model is
deliberately separate from the host implementation; this does not prove hardware
timing or board compatibility.
"""
import binascii
import ctypes as C
import os
from pathlib import Path
import struct
import unittest

from everdrive_bridge import SD, BridgeError

LIB=os.environ.get('SAMEBOY_LIB')
ROOT=Path(__file__).resolve().parents[1]


class CPU:
    def __init__(self,write=False,foreign=False,openbus=False):
        self.lib=C.CDLL(LIB)
        ptr=C.c_void_p
        for name,args,restype in [('GB_alloc',[],ptr),('GB_init',[ptr,C.c_int],ptr),
            ('GB_load_rom_from_buffer',[ptr,ptr,C.c_size_t],None),
            ('GB_write_memory',[ptr,C.c_uint16,C.c_uint8],None),
            ('GB_get_registers',[ptr],C.POINTER(C.c_uint16)),('GB_run',[ptr],C.c_uint),
            ('GB_free',[ptr],None),('GB_dealloc',[ptr],None)]:
            f=getattr(self.lib,name); f.argtypes=args; f.restype=restype
        self.gb=self.lib.GB_init(self.lib.GB_alloc(),0x205)
        self.pixels=(C.c_uint32*(160*144))()
        self.rgb_cb=C.CFUNCTYPE(C.c_uint32,ptr,C.c_uint8,C.c_uint8,C.c_uint8)(lambda gb,r,g,b:(r<<16)|(g<<8)|b)
        self.lib.GB_set_pixels_output.argtypes=[ptr,C.POINTER(C.c_uint32)]
        self.lib.GB_set_rgb_encode_callback.argtypes=[ptr,type(self.rgb_cb)]
        self.lib.GB_set_pixels_output(self.gb,self.pixels)
        self.lib.GB_set_rgb_encode_callback(self.gb,self.rgb_cb)
        rom=bytearray(32768); rom[0x134:0x137]=b'BAD' if foreign else b'GBX'
        rom[0x13f:0x143]=b'KRKZ'; rom[0x104]=0xce; rom[0x143]=0x80
        buf=C.create_string_buffer(bytes(rom)); self.lib.GB_load_rom_from_buffer(self.gb,buf,len(rom))
        image=(ROOT/'mcu/components/nw/cartflash/sm83/build'/('cf_everdrive_rw_bin.bin' if write else 'cf_everdrive_ro_bin.bin')).read_bytes()
        for i,b in enumerate(image): self.lib.GB_write_memory(self.gb,0xc000+i,b)
        self.lib.GB_write_memory(self.gb,0xff40,0)
        self.lib.GB_write_memory(self.gb,0xfffc,0x00)
        self.lib.GB_write_memory(self.gb,0xfffd,0x01)
        r=self.lib.GB_get_registers(self.gb); r[4]=0xfffc; r[5]=0xc004
        self.read_cb=C.CFUNCTYPE(C.c_uint8,ptr,C.c_uint16,C.c_uint8)(self.read)
        self.write_cb=C.CFUNCTYPE(C.c_bool,ptr,C.c_uint16,C.c_uint8)(self.write)
        self.lib.GB_set_read_memory_callback.argtypes=[ptr,type(self.read_cb)]
        self.lib.GB_set_write_memory_callback.argtypes=[ptr,type(self.write_cb)]
        self.lib.GB_set_read_memory_callback(self.gb,self.read_cb)
        self.lib.GB_set_write_memory_callback(self.gb,self.write_cb)
        self.np=0; self.tx=bytearray(2048); self.rx=b''; self.ready=False
        self.pending=None; self.seq=0; self.write_capable=write; self.uncertain=False
        self.reg={0xbd02:37,0xbd03:0,0xbd06:4,0xbd0a:0,0xbd01:3,0xbd00:255}
        self.openbus=openbus; self.key_writes=[]; self.payload_writes=[]
        self.save=bytearray((i*29+i//512)&255 for i in range(131072))
        self.commands=[]; self.frame=bytearray(); self.queue=[]; self.write_data=None
        self.blocks={7:bytes((i*17)&255 for i in range(512))}
        self.busy_forever=False; self.idle=True; self.exited=False
        self.stuck_after_write=False
        self.cmd0_failures=0
        self.header=None
        self.wait()

    def reply(self,body):
        self.rx=struct.pack('<BBBBHI',1,0,0,0,len(body),len(body))+body
        self.ready=True

    def nw_send(self):
        tx=bytes(self.tx[:self.np]); self.ready=False
        if tx[1]==2: self.reply(b''); return
        path,body=tx[4:].split(b'\0',1)
        if path==b'ed/hello': self.reply(b'EDXBRIDGE0001')
        elif path==b'ed/end': self.exited=True; self.reply(b'OK')
        elif path==b'ed/x': self.pending=body
        else: raise AssertionError(tx)

    def read(self,gb,a,d):
        if a==0xff58: return 0x4e
        if a==0xff5b: return 2 if self.ready else 1
        if a==0xff5e:
            b=self.rx[self.np] if self.np<len(self.rx) else 255
            self.np+=1; return b
        if 0xbe00<=a<=0xbfff and self.reg[0xbd06]&2:
            sector=self.reg[0xbd02]|self.reg[0xbd03]<<8
            return self.save[(sector*512+a-0xbe00)%len(self.save)]
        if a in self.reg:
            return 0xce if self.openbus else self.reg[a]
        return d

    def write(self,gb,a,d):
        if a==0xff5c: self.np=(self.np&0xff00)|d; return False
        if a==0xff5d: self.np=(self.np&255)|(d<<8); return False
        if a==0xff5e: self.tx[self.np]=d; self.np+=1; return False
        if a==0xff5a:
            if d==1: self.nw_send()
            return False
        if a==0xff58: return False
        if a in self.reg:
            if a==0xbd0a: self.key_writes.append(d)
            if a==0xbd00: self.reg[a]=self.spi(d)
            else: self.reg[a]=d
            return False
        if 0xa000<=a<=0xbfff: self.payload_writes.append((a,d)); return False
        return True

    def spi(self,b):
        if self.reg[0xbd01]&1:
            self.frame.clear(); self.queue=[]; return 255
        if self.queue: return self.queue.pop(0)
        if self.busy_forever: return 0
        if self.write_data is not None:
            if not self.write_data and b==255: return 255
            self.write_data.append(b)
            if len(self.write_data)==515:
                assert self.write_data[0]==254
                data=bytes(self.write_data[1:513])
                assert binascii.crc_hqx(data,0)==int.from_bytes(self.write_data[-2:],'big')
                self.blocks[self.write_lba]=data
                self.write_data=None
                if self.stuck_after_write:
                    self.queue=[5]; self.busy_forever=True
                else: self.queue=[5,0,255]
            return 255
        if not self.frame and b&0xc0!=0x40: return 255
        self.frame.append(b)
        if len(self.frame)==6:
            cmd=self.frame[0]&63; arg=int.from_bytes(self.frame[1:5],'big')
            self.commands.append((cmd,arg)); self.frame.clear()
            if cmd==0:
                self.idle=True
                self.queue=[63 if self.cmd0_failures else 1]
                self.cmd0_failures=max(0,self.cmd0_failures-1)
            elif cmd==8: self.queue=[1,0,0,1,170]
            elif cmd==55: self.queue=[int(self.idle)]
            elif cmd==41: self.idle=False; self.queue=[0]
            elif cmd==58: self.queue=[0,192,255,128,0]
            elif cmd in (9,10,17):
                data=(bytes.fromhex('4000000000000000007f000000000000') if cmd==9 else
                      bytes(range(16)) if cmd==10 else self.blocks.get(arg,bytes(512)))
                crc=binascii.crc_hqx(data,0)
                self.queue=[0,255,254,*data,crc>>8,crc&255]
            elif cmd==24:
                self.write_lba=arg; self.write_data=bytearray(); self.queue=[0]
            else: raise AssertionError(cmd)
        return 255

    def wait(self,limit=4000000):
        for _ in range(limit):
            self.lib.GB_run(self.gb)
            if self.pending is not None: return self.pending
            if self.lib.GB_get_registers(self.gb)[5]==0x100: return None
        raise AssertionError('CPU did not reach an RPC or return')

    def first(self):
        seq,status,n=struct.unpack_from('<HBH',self.pending)
        assert seq==status==0 and n==82
        self.header=self.pending[5:85]

    def rpc(self,op,body=b''):
        self.seq=(self.seq+1)&65535
        self.pending=None
        self.reply(struct.pack('<HBH',self.seq,op,len(body))+body)
        result=self.wait()
        if op==255:
            assert self.exited and result is None
            return b''
        assert result is not None
        seq,status,n=struct.unpack_from('<HBH',result)
        assert seq==self.seq and n==len(result)-5
        if status: raise BridgeError('status '+str(status))
        return result[5:]

    def capture(self):
        self.rpc(1)
        for _ in range(2):
            data=b''.join(self.rpc(2,struct.pack('<H',i)) for i in range(256))
            assert data==self.save

    def close(self):
        self.lib.GB_free(self.gb); self.lib.GB_dealloc(self.gb)


@unittest.skipUnless(LIB,'Set SAMEBOY_LIB to execute the actual SM83 bridge')
class NativeTests(unittest.TestCase):
    def cpu(self,**kw):
        c=CPU(**kw); self.addCleanup(c.close); return c

    def test_identity_and_exit_restore_registers(self):
        c=self.cpu(); c.first(); self.assertEqual(c.rpc(1),b'\4')
        self.assertEqual(c.rpc(2,b'\1\0'),bytes(c.save[512:1024]))
        c.rpc(255)
        self.assertEqual((c.reg[0xbd02],c.reg[0xbd03],c.reg[0xbd06],c.reg[0xbd0a]),(37,0,4,0))
        self.assertEqual(c.payload_writes,[])

    def test_foreign_cartridge_never_unlocked(self):
        c=self.cpu(foreign=True); self.assertIsNone(c.pending); self.assertEqual(c.key_writes,[])

    def test_open_bus_and_premature_commands_rejected(self):
        c=self.cpu(openbus=True)
        with self.assertRaises(BridgeError): c.rpc(1)
        self.assertEqual(c.commands,[])
        c=self.cpu()
        c.rpc(1)
        for op,body in [(3,b''),(5,b'BACKUPDONE1!!'),(4,b'\0'*6),(2,b'\0\1')]:
            with self.assertRaises(BridgeError): c.rpc(op,body)
        self.assertEqual(c.commands,[])

    def test_read_only_spi_and_write_rejection(self):
        c=self.cpu();c.reg[0xbd06]=0x80;c.cmd0_failures=1
        c.capture(); sd=SD(c); sd.backup=bytes(c.save)
        info=sd.initialize(); self.assertEqual(info['sectors'],131072)
        self.assertEqual(c.reg[0xbd06],4)
        self.assertEqual(len([x for x in c.commands if x[0]==0]),2)
        self.assertEqual(sd.read_sector(7),c.blocks[7])
        with self.assertRaises(BridgeError): c.rpc(5,b'BACKUPDONE1!!')
        with self.assertRaises(BridgeError): c.rpc(4,bytes([24])+bytes(519))
        self.assertNotIn(24,[x[0] for x in c.commands])
        c.rpc(255); self.assertEqual(c.payload_writes,[])
        self.assertEqual(c.reg[0xbd06],0x80)

    def test_write_requires_backup_and_verifies_readback(self):
        c=self.cpu(write=True); c.rpc(1)
        with self.assertRaises(BridgeError): c.rpc(5,b'BACKUPDONE1!!')
        # EdOpen can only be performed once; do the two captures directly.
        for _ in range(2):
            for i in range(256): c.rpc(2,struct.pack('<H',i))
        sd=SD(c); sd.backup=bytes(c.save); sd.initialize(); sd.arm_writes()
        data=bytes((i*13)&255 for i in range(512)); sd.write_sector(9,data)
        self.assertEqual(sd.read_sector(9),data)
        self.assertEqual([x for x in c.commands if x[0]==24],[(24,9)])
        self.assertEqual(c.payload_writes,[])
        # Lose the host after a confirmed write: do not auto-boot EverDrive OS,
        # which could flush a cached save while the host journal is incomplete.
        c.pending=None;c.reply(struct.pack('<HBH',c.seq,0,0))
        for _ in range(6000):c.lib.GB_run(c.gb)
        self.assertGreaterEqual(c.lib.GB_get_registers(c.gb)[5],0xc000)
        self.assertFalse(c.exited)

    def test_duplicate_sequence_returns_without_replaying(self):
        c=self.cpu();c.rpc(1)
        c.pending=None;c.reply(struct.pack('<HBH',c.seq,2,2)+b'\0\0')
        self.assertIsNone(c.wait());self.assertEqual(c.commands,[])
        self.assertEqual(c.reg[0xbd0a],0)

    def test_stuck_card_write_refuses_exit_and_never_replays(self):
        c=self.cpu(write=True);c.capture();sd=SD(c);sd.backup=bytes(c.save)
        sd.initialize();sd.arm_writes();c.stuck_after_write=True
        with self.assertRaises(BridgeError):sd.write_sector(8,b'Z'*512)
        self.assertTrue(c.uncertain)
        self.assertEqual([x for x in c.commands if x[0]==24],[(24,8)])
        c.seq+=1;c.pending=None;c.reply(struct.pack('<HBH',c.seq,255,0))
        body=c.wait();self.assertEqual(body[2],1);self.assertFalse(c.exited)


if __name__=='__main__': unittest.main()
