#!/usr/bin/env python3
"""Opt-in physical check: reference OS read, new scratch file, unchanged save.

Never runs from unittest discovery. --apply enables creation of one new text file.
Requires an independently obtained local copy of the installed GBCOS.BIN.
An optional card-reader-prepared fixture qualifies long USB writes to identical
fixture-data sectors before the filesystem-creation test touches any metadata.
"""
import argparse
import datetime
import json
import os
from pathlib import Path
from everdrive_bridge import Console, SD, Journal, BridgeError, digest, durable, state_file
from everdrive_fat import Fat32, Overlay

FIXTURE_PATH='Games/Chromatic USB transport fixture.bin'
FIXTURE_MAGIC=b'SHINYRELAY X7 USB TRANSPORT FIXTURE v1\n'


def check_latest_save(sd,reference):
    if len(reference)!=32768:raise BridgeError('Latest-save reference must be 32 KiB')
    # Read-only guard: this reference is never sent to the cartridge as payload.
    if sd.backup[:32768]!=reference:
        raise BridgeError('Current SRAM differs from the latest save reference; captures retained, stopping before SD access')
    return digest(reference)


def check_transport(sd,fat,directory,reference,apply):
    if len(reference)!=1536 or not reference.startswith(FIXTURE_MAGIC):
        raise BridgeError('Invalid independently prepared transport fixture')
    fat.check_write()
    if fat.read_file(FIXTURE_PATH)!=reference:
        raise BridgeError('Installed transport fixture differs from its independent reference')
    entry=fat.resolve(FIXTURE_PATH)
    sectors=[s for c in fat.chain(entry.cluster) for s in fat.sectors_for(c)][:3]
    if len(sectors)!=3:raise BridgeError('Short transport fixture chain')
    directory.mkdir(mode=0o700)
    changes=[]
    for i,lba in enumerate(sectors):
        data=reference[i*512:(i+1)*512]
        if sd.read_sector(lba)!=data:raise BridgeError('Transport fixture sector changed')
        changes.append((lba,data,data,Fat32.DATA))
    # Deliberately submit identical bytes: only this dedicated fixture's data is
    # addressed; its directory, FAT and FSInfo are never part of this diagnostic.
    journal=Journal(directory)
    journal.prepare(sd,changes,[{'path':FIXTURE_PATH,'size':len(reference),'sha256':digest(reference)}])
    if apply:
        journal.commit(sd)
        if Fat32(Overlay(sd)).read_file(FIXTURE_PATH)!=reference:
            raise BridgeError('Transport fixture differs after same-data writes')
    return {'path':FIXTURE_PATH,'sector_writes':3 if apply else 0,
            'verified':bool(apply),'metadata_sectors_written':0,'sha256':digest(reference)}


def main():
    p=argparse.ArgumentParser(description=__doc__)
    p.add_argument('--port',required=True)
    p.add_argument('--output',required=True,type=Path)
    p.add_argument('--os-reference',required=True,type=Path)
    p.add_argument('--transport-fixture',type=Path,help='Independent reference for the dedicated card-reader-prepared fixture')
    p.add_argument('--latest-save-reference',type=Path,help='Stop before SD access unless the current 32 KiB save matches this backup; never restores it')
    p.add_argument('--apply',action='store_true')
    a=p.parse_args()
    reference=a.os_reference.read_bytes()
    fixture=a.transport_fixture.read_bytes() if a.transport_fixture else None
    latest=a.latest_save_reference.read_bytes() if a.latest_save_reference else None
    if latest is not None and len(latest)!=32768:raise ValueError('Latest-save reference must be 32 KiB')
    if not reference or len(reference)>8*1024*1024:raise ValueError('Invalid OS reference size')
    a.output.mkdir(parents=True,mode=0o700,exist_ok=False)
    report={'sd_payload_writes_requested':a.apply,'status':'starting'}
    state_file(a.output/'report.json',report)
    bridge=None
    trace=(a.output/'console.log').open('xb')
    def record(b):trace.write(b);trace.flush()
    try:
        bridge=Console(a.port,write=a.apply,trace=record)
        sd=SD(bridge)
        report.update(sd.backup_save(a.output,progress=lambda n,s:print(f'SRAM {n}/2: {s}/256',flush=True)))
        if latest is not None:
            report['latest_save_reference_sha256']=check_latest_save(sd,latest)
        state_file(a.output/'report.json',report)
        report['card']=sd.initialize()
        print('SD initialized; reading FAT32 and independent OS reference.',flush=True)
        overlay=Overlay(sd);fat=Fat32(overlay)
        report['games']=[{'name':e.name,'size':e.size} for e in fat.entries(fat.resolve('Games').cluster)]
        osdata=fat.read_file('GBCSYS/GBCOS.BIN')
        if osdata!=reference:raise BridgeError('Installed OS differs from independently obtained reference')
        report['os_reference_sha256']=digest(osdata)
        print('Installed OS matches the independent reference:',digest(osdata),flush=True)
        active=fat.read_file('GBCSYS/SAVE/Pokemon Yellow Legacy.srm')
        durable(a.output/'active-sd-save-before.srm',active)
        report['active_sd_save_sha256']=digest(active)
        if fixture is not None:
            print('Checking long USB commands using only the dedicated fixture data.',flush=True)
            report['transport_fixture']=check_transport(sd,fat,a.output/'transport',fixture,a.apply)
            state_file(a.output/'report.json',report)
            print('Transport fixture:',report['transport_fixture'],flush=True)
        name='Games/Chromatic USB bridge check '+datetime.datetime.now().strftime('%Y%m%d-%H%M%S')+'.txt'
        data=b'Shiny Relay EverDrive GB X7 USB bridge verified file transfer.\r\nOriginal game and save files retained.\r\n'
        fat.create(name,data);fat.finish_plan()
        report['volume_audit']=fat.audit_report
        print('Reachable filesystem and FAT mirrors checked:',fat.audit_report,flush=True)
        journal=Journal(a.output)
        plan=journal.prepare(sd,overlay.changes(),[{'path':name,'size':len(data),'sha256':digest(data)}])
        report['scratch_file']=name;report['planned_sector_writes']=len(plan['blocks'])
        state_file(a.output/'report.json',report)
        print('Planned scratch file:',name,'sectors:',len(plan['blocks']),flush=True)
        if a.apply:
            journal.commit(sd,progress=lambda stage,n,total:print(f'{stage}: {n}/{total}',flush=True))
            verify=Fat32(Overlay(sd))
            if verify.read_file(name)!=data:raise BridgeError('Scratch file differs after upload')
            if verify.read_file('GBCSYS/SAVE/Pokemon Yellow Legacy.srm')!=active:raise BridgeError('Active SD save changed')
            report['scratch_file_verified']=True
            report['active_sd_save_unchanged']=True
            print('New file verified; original SD save unchanged.',flush=True)
        report['save_memory_after_sha256']=sd.verify_save()
        report['status']='success'
        state_file(a.output/'report.json',report)
    except BaseException as e:
        report['status']='failed';report['error']=str(e)
        report['uncertain_write']=bool(bridge and bridge.uncertain)
        state_file(a.output/'report.json',report)
        raise
    finally:
        if bridge:
            try:bridge.close();report['exit_confirmed']=True
            except Exception as e:
                report['exit_error']=str(e)
                if report['status']=='success':report['status']='exit-unconfirmed'
                print('Exit not confirmed:',e,flush=True)
        trace.flush();os.fsync(trace.fileno());trace.close()
        state_file(a.output/'report.json',report)
    if report.get('exit_error'):raise BridgeError('Bridge exit was not confirmed; see report')
    print('Complete:',a.output/'report.json',flush=True)


if __name__=='__main__':main()
