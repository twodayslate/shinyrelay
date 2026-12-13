"""Host protocol and recoverable, create-only SD transactions for the X7 bridge."""
from __future__ import annotations
import base64
import binascii
import hashlib
import json
import os
from pathlib import Path
import re
import struct
import time


class BridgeError(RuntimeError): pass
class UnknownWrite(BridgeError): pass


def digest(data): return hashlib.sha256(data).hexdigest()


def durable(path, data):
    path = Path(path)
    with path.open('xb') as f:
        f.write(data)
        f.flush()
        os.fsync(f.fileno())
    fd = os.open(path.parent, os.O_RDONLY)
    try: os.fsync(fd)
    finally: os.close(fd)


def state_file(path, data):
    p = Path(path)
    tmp = p.with_suffix('.tmp')
    with tmp.open('w') as f:
        json.dump(data, f, indent=2)
        f.write('\n')
        f.flush()
        os.fsync(f.fileno())
    os.replace(tmp,p)
    fd = os.open(p.parent, os.O_RDONLY)
    try: os.fsync(fd)
    finally: os.close(fd)


class Console:
    def __init__(self, port, *, write=False, timeout=30, trace=None):
        import serial
        from serial.tools.list_ports import comports
        matches = [p for p in comports() if p.device == port and p.vid == 0x374E
                   and p.pid in range(0x101,0x109)]
        if len(matches) != 1:
            raise BridgeError('Port is not an identified Chromatic')
        self.uart = serial.Serial(port=None, baudrate=115200, timeout=0.05, exclusive=True)
        self.trace=trace
        self.uart.dtr = self.uart.rts = False
        self.uart.port = port
        self.uart.open()
        self.timeout, self.buf, self.pending, self.seq = timeout, b'', None, 0
        self.uncertain = False
        self.write_capable = False
        self.uart.write(b'\r\n')
        time.sleep(0.2)
        try:
            self.wait_ready()
            self.send('cart probe ' + ('everdrive-write' if write else 'everdrive'))
            cid, path, body = self.message()
            if path != 'ed/hello':
                raise BridgeError('Unexpected bridge handshake: '+path)
            self.answer(cid,b'EDXBRIDGE0001')
            _, result = self.response(0)
            if len(result) != 82 or result[80] != 1:
                raise BridgeError('Invalid bridge identity')
            self.header, self.write_capable = result[:80], bool(result[81])
            if self.header[52:55] != b'GBX' or self.header[63:67] != b'KRKZ':
                raise BridgeError('Unexpected cartridge identity')
            if write != self.write_capable:
                raise BridgeError('Firmware returned the wrong bridge capability')
        except BaseException:
            self.uart.close()
            raise

    def wait_ready(self):
        """Only repeat a read-only version query; never replay a cartridge command."""
        until=time.monotonic()+self.timeout
        query_at=0
        while time.monotonic()<until:
            if time.monotonic()>=query_at:
                self.send('fwversion')
                query_at=time.monotonic()+1
            if b'\n' not in self.buf:
                self.buf+=self.uart.read(4096)
                if len(self.buf)>16384: raise BridgeError('Malformed console startup stream')
                continue
            line,self.buf=self.buf.split(b'\n',1)
            if self.trace:self.trace(b'RX '+line+b'\n')
            if b'CPX ' in line or b'probe armed' in line:
                raise BridgeError('A previous bridge may still be active; no new cartridge command sent')
            m=re.search(rb'\{[^\r\n]*"fpga"[^\r\n]*\}',line)
            if m:
                version=json.loads(m[0])
                if not re.fullmatch(r'18\.(?:3[0-9]|[4-9][0-9]|[1-9][0-9]{2,})',str(version.get('fpga',''))):
                    raise BridgeError('A compatible Shiny Relay FPGA is required')
                self.firmware=version
                return
        raise BridgeError('Console did not become ready; no cartridge command sent')

    def send(self, line):
        raw = line.encode('ascii')+b'\r\n'
        if len(raw) > 1000: raise BridgeError('Console command exceeds its bounded line size')
        if self.trace: self.trace(b'TX '+raw)
        if len(raw)>128:
            # The interactive ESP console can lose input while echoing a long
            # burst. Pace it and require the complete literal echo BEFORE the
            # line terminator submits a write command. Never retry a dropped
            # chunk or submit a partial line.
            command=raw[:-2]
            received=bytearray()
            for offset in range(0,len(command),32):
                chunk=command[offset:offset+32]
                if self.uart.write(chunk)!=len(chunk):
                    raise BridgeError('Short console write; command terminator withheld')
                self.uart.flush()
                time.sleep(.01)
                n=self.uart.in_waiting
                if n:
                    incoming=self.uart.read(n)
                    received+=incoming;self.buf+=incoming
                    if len(self.buf)>16384:raise BridgeError('Oversized console echo; terminator withheld')
            until=time.monotonic()+2
            while command not in received:
                if time.monotonic()>=until:
                    raise BridgeError('Incomplete console echo; command terminator withheld, no retry')
                incoming=self.uart.read(4096)
                received+=incoming;self.buf+=incoming
                if len(self.buf)>16384:raise BridgeError('Oversized console echo; terminator withheld')
            raw=b'\r\n'
        if self.uart.write(raw)!=len(raw):
            raise BridgeError('Short console write; command is not replayed')
        self.uart.flush()

    def answer(self, cid, body):
        self.send(f'cart px {cid} 0 '+base64.b64encode(body).decode())

    def message(self):
        until = time.monotonic()+self.timeout
        while time.monotonic() < until:
            if b'\n' not in self.buf:
                self.buf += self.uart.read(4096)
                if len(self.buf)>16384: raise BridgeError('Malformed console stream')
                continue
            line,self.buf = self.buf.split(b'\n',1)
            if getattr(self,'trace',None): self.trace(b'RX '+line+b'\n')
            # Console echoes and logging may precede CPX on the same line.
            m = re.search(rb'CPX ([0-9]+) [GP] (ed/[^ ]+) ?([A-Za-z0-9+/=]*)\r?$',line)
            if m:
                return int(m[1]),m[2].decode(),base64.b64decode(m[3],validate=True)
            if b'unknown probe mode' in line:
                raise BridgeError('Install an MCU build containing the EverDrive bridge first')
            if b'cart: proxy answer refused' in line:
                raise BridgeError('Firmware refused the proxy response; command is not replayed')
            if b'cart: refused' in line or b'probe refused' in line:
                raise BridgeError(line.decode(errors='replace'))
        raise BridgeError('USB bridge timeout; command is not replayed')

    def response(self, seq):
        cid,path,body = self.message()
        if path != 'ed/x' or len(body)<5:
            raise BridgeError('Unexpected bridge response')
        got,status,n = struct.unpack_from('<HBH',body)
        if got!=seq or n!=len(body)-5:
            raise BridgeError('Bridge response sequence or length mismatch')
        self.pending = cid
        if status:
            raise BridgeError(f'Cartridge bridge refused/failed operation (status {status})')
        return status,body[5:]

    def rpc(self, op, body=b''):
        if self.uncertain: raise UnknownWrite('Previous sector write has an unknown outcome')
        if self.pending is None: raise BridgeError('No pending bridge request')
        self.seq = (self.seq+1)&65535
        cid,self.pending = self.pending,None
        self.answer(cid,struct.pack('<HBH',self.seq,op,len(body))+body)
        return self.response(self.seq)[1]

    def close(self):
        try:
            if self.uncertain:
                raise UnknownWrite('Bridge deliberately left stopped after an uncertain write; no reset issued')
            if self.pending is None:
                raise BridgeError('No pending request; bridge exit could not be confirmed')
            if not self.uncertain and self.pending is not None:
                cid,self.pending = self.pending,None
                self.seq=(self.seq+1)&65535
                self.answer(cid,struct.pack('<HBH',self.seq,255,0))
                end,path,body=self.message()
                if path!='ed/end': raise BridgeError('Bridge exit was not acknowledged')
                self.answer(end,b'OK')
        finally:
            self.uart.close()


class SD:
    ALLOWED = frozenset((0,8,9,10,17,41,55,58))

    def __init__(self, bridge):
        self.bridge = bridge
        self.sectors, self.cid = 0, ''
        self.backup = None
        self.armed = False

    @staticmethod
    def crc7(packet):
        crc=0
        for byte in packet:
            for _ in range(8):
                crc <<= 1
                if (byte^crc)&128: crc ^= 9
                byte=(byte<<1)&255
                crc &= 127
        return (crc<<1)|1

    def command(self, cmd, arg=0, payload=None):
        if cmd not in self.ALLOWED and not (cmd==24 and self.armed and payload is not None):
            raise BridgeError('SD write/erase/configuration command is not permitted')
        if not 0<=arg<=0xFFFFFFFF: raise ValueError('Invalid SD argument')
        frame=bytes([cmd])+arg.to_bytes(4,'big')
        frame+=bytes([self.crc7(bytes([0x40|cmd])+frame[1:])])
        if payload is not None:
            if cmd!=24 or len(payload)!=512: raise ValueError('Invalid write block')
            frame+=payload+binascii.crc_hqx(payload,0).to_bytes(2,'big')
        try:
            result=self.bridge.rpc(4,frame)
            if not result: raise BridgeError('Empty SD result')
        except BaseException as e:
            if cmd==24:
                self.bridge.uncertain=True
                raise UnknownWrite('Sector write outcome unknown; no retry or automatic restart') from e
            raise
        return result

    def backup_save(self, directory, *, pokemon=True, progress=None):
        p=Path(directory)
        if self.bridge.rpc(1).__len__()!=1: raise BridgeError('Invalid register readback')
        passes=[]
        for attempt in (1,2):
            capture=[]
            for s in range(256):
                block=self.bridge.rpc(2,struct.pack('<H',s))
                if len(block)!=512: raise BridgeError('Short save-memory sector')
                capture.append(block)
                if progress and (s+1)%64==0: progress(attempt,s+1)
            data=b''.join(capture)
            if len(data)!=131072: raise BridgeError('Short save-memory capture')
            durable(p/f'everdrive-save-memory-{attempt}.bin',data)
            passes.append(data)
        if passes[0]!=passes[1]: raise BridgeError('Save captures disagree; no SD commands will be sent')
        save=passes[0][:32768]
        valid=(sum(save[0x2598:0x3524])%256==255 and save[0x2598] not in (0,80,255)
               and 0x50 in save[0x2598:0x25A3] and 1<=save[0x2F2C]<=6
               and save[0x2F2D+save[0x2F2C]]==255)
        if pokemon and not valid: raise BridgeError('No valid Pokémon adventure captured; stopping before SD access')
        if valid: durable(p/'Pokemon_Yellow_Legacy_EverDrive_Backup.sav',save)
        self.backup=passes[0]
        return {'save_memory_sha256':digest(self.backup),'pokemon_save_valid':valid,'pokemon_save_sha256':digest(save) if valid else None}

    def initialize(self):
        if self.backup is None: raise BridgeError('A verified SRAM backup is required first')
        self.bridge.rpc(3)
        # Match the stock X7 OS's bounded CMD0 initialization loop. These are
        # completed protocol reset responses, never a replay of a data write.
        for _ in range(8):
            r=self.command(0)
            if r==b'\1':break
        else:raise BridgeError('CMD0 did not enter idle; last R1 '+r.hex())
        if self.command(8,0x1AA)!=b'\1\0\0\1\xaa': raise BridgeError('Only SD v2 cards are supported')
        until=time.monotonic()+8
        while True:
            if self.command(55) not in (b'\0',b'\1'): raise BridgeError('CMD55 rejected')
            r=self.command(41,1<<30)
            if r==b'\0': break
            if r!=b'\1' or time.monotonic()>until: raise BridgeError('SD initialization timeout')
        r=self.command(58)
        if len(r)!=5 or r[0] or int.from_bytes(r[1:],'big')&0xC0000000!=0xC0000000:
            raise BridgeError('Only ready block-addressed SDHC/SDXC cards are supported')
        csd=self.data(9,0,16)
        if csd[0]>>6!=1: raise BridgeError('Unsupported CSD version')
        self.sectors=((((csd[7]&63)<<16)|(csd[8]<<8)|csd[9])+1)*1024
        self.cid=self.data(10,0,16).hex()
        return {'cid':self.cid,'sectors':self.sectors,'bytes':self.sectors*512,'csd':csd.hex()}

    def data(self,cmd,arg,n):
        r=self.command(cmd,arg)
        if len(r)!=n+3 or r[0] or binascii.crc_hqx(r[1:-2],0)!=int.from_bytes(r[-2:],'big'):
            raise BridgeError('SD read failed or CRC16 mismatch')
        return r[1:-2]

    def read_sector(self,lba):
        if not isinstance(lba,int) or not 0<=lba<self.sectors: raise ValueError('Sector outside card')
        return self.data(17,lba,512)

    def arm_writes(self):
        if not self.bridge.write_capable or self.backup is None or not self.sectors:
            raise BridgeError('Write capability, save backup and SD identity are required')
        self.bridge.rpc(5,b'BACKUPDONE1!!')
        self.armed=True

    def write_sector(self,lba,data):
        if not self.armed: raise BridgeError('Sector writes have not been armed')
        if not 0<=lba<self.sectors or len(data)!=512: raise ValueError('Invalid write sector')
        r=self.command(24,lba,data)
        if len(r)!=2 or r[0] or r[1]&31!=5:
            self.bridge.uncertain=True
            raise UnknownWrite('SD did not confirm the sector write; no automatic retry')
        try:
            if self.read_sector(lba)!=data: raise BridgeError('SD write readback differs')
        except BaseException as e:
            self.bridge.uncertain=True
            raise UnknownWrite('Sector was submitted but readback failed; no retry') from e

    def verify_save(self):
        if self.bridge.uncertain: raise UnknownWrite('Leave the bridge stopped after the uncertain write')
        again=b''.join(self.bridge.rpc(2,struct.pack('<H',s)) for s in range(256))
        if again!=self.backup: raise BridgeError('Save memory changed; preserve the backups and do not restart')
        return digest(again)


class Journal:
    def __init__(self,path):
        self.path=Path(path)

    def prepare(self,sd,changes,files):
        if (self.path/'plan.json').exists(): raise BridgeError('Journal already exists')
        plan={'version':1,'cid':sd.cid,'sectors':sd.sectors,'files':files,'blocks':[]}
        before,after=bytearray(),bytearray()
        for lba,a,b,phase in changes:
            plan['blocks'].append({'lba':lba,'phase':phase,'before':digest(a),'after':digest(b)})
            before+=a;after+=b
        durable(self.path/'sectors-before.bin',before)
        durable(self.path/'sectors-after.bin',after)
        durable(self.path/'plan.json',json.dumps(plan,indent=2).encode()+b'\n')
        self.state({'status':'prepared','completed':0,'inflight':None})
        return plan

    def state(self,record): state_file(self.path/'write-state.json',record)

    def load(self,sd):
        p=json.loads((self.path/'plan.json').read_text())
        before=(self.path/'sectors-before.bin').read_bytes()
        after=(self.path/'sectors-after.bin').read_bytes()
        if p['version']!=1 or p['cid']!=sd.cid or p['sectors']!=sd.sectors:
            raise BridgeError('Journal belongs to a different SD card')
        if len(before)!=len(p['blocks'])*512 or len(after)!=len(before): raise BridgeError('Journal size mismatch')
        seen=set()
        for i,b in enumerate(p['blocks']):
            if b['lba'] in seen or not 0<=b['lba']<sd.sectors: raise BridgeError('Invalid journal LBA')
            seen.add(b['lba'])
            if digest(before[i*512:(i+1)*512])!=b['before'] or digest(after[i*512:(i+1)*512])!=b['after']:
                raise BridgeError('Journal payload checksum mismatch')
        return p,before,after

    def commit(self,sd,progress=None):
        p,before,after=self.load(sd)
        s=json.loads((self.path/'write-state.json').read_text())
        if s['status']!='prepared': raise BridgeError('A started transaction is never replayed automatically; use recover')
        # Validate EVERY source sector before issuing the first write.
        for i,b in enumerate(p['blocks']):
            if sd.read_sector(b['lba'])!=before[i*512:(i+1)*512]: raise BridgeError('Card changed since planning')
            if progress and (i+1)%64==0: progress('checking',i+1,len(p['blocks']))
        sd.arm_writes()
        for i,b in enumerate(p['blocks']):
            self.state({'status':'writing','completed':i,'inflight':i})
            sd.write_sector(b['lba'],after[i*512:(i+1)*512])
            self.state({'status':'writing','completed':i+1,'inflight':None})
            if progress and (i+1)%64==0: progress('writing',i+1,len(p['blocks']))
        self.state({'status':'committed','completed':len(p['blocks']),'inflight':None})
        return p

    def recover(self,sd):
        p,before,after=self.load(sd)
        s=json.loads((self.path/'write-state.json').read_text())
        if s['status'] not in ('writing','recovering'): raise BridgeError('Only interrupted transactions can be rolled back')
        # Retain every potentially torn index across interrupted rollback steps.
        # A second interruption must not make the first torn sector unrecognizable.
        uncertain=set(s.get('uncertain_indices',[]))
        if s.get('inflight') is not None: uncertain.add(s['inflight'])
        todo=[]
        for i,b in enumerate(p['blocks']):
            current=sd.read_sector(b['lba'])
            a,c=before[i*512:(i+1)*512],after[i*512:(i+1)*512]
            if current!=a and current!=c and i not in uncertain:
                raise BridgeError('Card has unrelated changes; refusing rollback')
            if current!=a: todo.append(i)
        sd.arm_writes()
        # Remove newly published directory entries before releasing their clusters.
        for i in reversed(todo):
            uncertain.add(i)
            self.state({'status':'recovering','completed':s['completed'],'inflight':i,
                        'uncertain_indices':sorted(uncertain)})
            sd.write_sector(p['blocks'][i]['lba'],before[i*512:(i+1)*512])
            uncertain.discard(i)
            self.state({'status':'recovering','completed':s['completed'],'inflight':None,
                        'uncertain_indices':sorted(uncertain)})
        self.state({'status':'rolled-back','completed':0,'inflight':None})
