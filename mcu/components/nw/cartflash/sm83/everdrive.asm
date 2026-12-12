; EverDrive GB X-series USB bridge. Runs in WRAM via the existing netboot stub.
; Native SM83 bus cycles, no cart_engine prefetch and no flash command engine.
; RPCs are deliberately narrow: register validation, SAVE window reads, approved
; SD commands and (EDX_WRITE build only) single-sector writes after backup arming.
; No game SRAM payload writes, erase commands, mapper launch or OS reboot writes.
DEF NW_ID EQU $FF58
DEF NW_CMD EQU $FF5A
DEF NW_STAT EQU $FF5B
DEF NW_PTRL EQU $FF5C
DEF NW_PTRH EQU $FF5D
DEF NW_DATA EQU $FF5E
DEF REQ EQU $D000
DEF ED_RES EQU $D400
DEF vSeq EQU $CF00
DEF vStatus EQU $CF02
DEF vLength EQU $CF03
DEF vOpen EQU $CF05
DEF vConfig EQU $CF06
DEF vPtr EQU $CF07
DEF vArmed EQU $CF09
DEF vSector EQU $CF0A
DEF vPass EQU $CF0B
DEF vUncertain EQU $CF0C
DEF vCmd EQU $CF0D
DEF vSize EQU $CF0E
DEF vRpc EQU $CF10
DEF vRequestLen EQU $CF11
DEF vSpiStarted EQU $CF13
DEF vModified EQU $CF14
DEF vActiveConfig EQU $CF15

SECTION "EverDriveBridge", ROM0[0]
LOAD "EverDriveWram", WRAM0[$C000]
    db "SGWX"
EdMain:
    di
    ld hl, $CF00
    ld b, $20
    xor a
.clear
    ld [hli], a
    dec b
    jr nz, .clear
    ld hl, EdKey
    ld b, 4
    call EdStartRaw
    ldh a, [NW_ID]
    cp $4E
    jp nz, EdReturn
    ld hl, EdIdent
    ld b, EdIdentEnd - EdIdent
    call EdStart
    call EdSend
    jp nz, EdReturn
    ld hl, EdHello
    ld b, EdHelloEnd - EdHello
    call EdStart
    call EdSend
    jp nz, EdReturn
    ld a, 10
    ldh [NW_PTRL], a
    ld hl, EdMagic
    ld b, EdMagicEnd - EdMagic
.magic
    ldh a, [c]
    cp [hl]
    jp nz, EdReturn
    inc hl
    dec b
    jr nz, .magic
    ; Read-only identity check BEFORE any EverDrive register writes.
    ld hl, $0134
    ld de, EdCartPrefix
    ld b, 3
    call EdCompare
    jp nz, EdReturn
    ld hl, $013F
    ld de, EdCartMaker
    ld b, 4
    call EdCompare
    jp nz, EdReturn
    ld hl, $0100
    ld de, ED_RES
    ld b, 80
.header
    ld a, [hli]
    ld [de], a
    inc de
    dec b
    jr nz, .header
    ld a, 1
    ld [de], a
    inc de
IF DEF(EDX_WRITE)
    ld a, 1
ELSE
    xor a
ENDC
    ld [de], a
    ld a, 82
    ld [vLength], a
EdLoop:
    call EdReply
    jp nz, EdLostHost
    ; Copy one bounded request from NW RX. Header includes its total length.
    ld a, 4
    ldh [NW_PTRL], a
    ldh a, [c]
    ld e, a
    ldh a, [c]
    ld d, a
    ld a, d
    cp 3
    jp nc, EdLostHost
    ld a, d
    or a
    jr nz, .length_ok
    ld a, e
    cp 5
    jp c, EdLostHost
.length_ok
    ld a, e
    ld [vRequestLen], a
    ld a, d
    ld [vRequestLen + 1], a
    ld a, 10
    ldh [NW_PTRL], a
    ld hl, REQ
.copy
    ldh a, [c]
    ld [hli], a
    dec de
    ld a, d
    or e
    jr nz, .copy
    ; Exactly next sequence; a lost response must never replay a write.
    ld hl, vSeq
    inc [hl]
    jr nz, .seq
    inc hl
    inc [hl]
.seq
    ld a, [vSeq]
    ld hl, REQ
    cp [hl]
    jp nz, EdLostHost
    inc hl
    ld a, [vSeq + 1]
    cp [hl]
    jp nz, EdLostHost
    inc hl
    ld a, [hli]
    ld [vRpc], a
    ld a, [hli]
    add 5
    ld e, a
    ld a, [hl]
    adc 0
    ld d, a
    ld a, [vRequestLen]
    cp e
    jp nz, EdLostHost
    ld a, [vRequestLen + 1]
    cp d
    jp nz, EdLostHost
    xor a
    ld [vStatus], a
    ld [vLength], a
    ld [vLength + 1], a
    ld a, [vRpc]
    cp $FF
    jp z, EdExit
    or a
    jp z, EdLoop                   ; heartbeat, no hardware action
    cp 1
    jp z, EdOpen
    ld a, [vOpen]
    cp 2
    jp nz, EdDenied
    ld a, [vRpc]
    cp 2
    jp z, EdSave
    cp 3
    jp z, EdClocks
    cp 4
    jp z, EdCommand
    cp 5
    jp z, EdArm
    jp EdDenied

EdOpen:
    ld a, [vOpen]
    or a
    jp nz, EdDenied
    ld a, $A5
    ld [$BD0A], a
    ld a, 1
    ld [vOpen], a
    ld a, [$BD06]
    ld [vConfig], a
    ld [vActiveConfig], a
    and $51                       ; reject streaming, reboot and unknown bit 6
    jp nz, EdDenied
    ld a, [$BD02]
    ld [vPtr], a
    ld a, [$BD03]
    ld [vPtr + 1], a
    ld a, 1
    ld [$BD02], a
    ld a, [$0104]                 ; prime with CE: open bus cannot pass as 1
    ld a, [$BD02]
    cp 1
    jp nz, EdDenied
    ld a, 2
    ld [$BD02], a
    ld a, [$0104]
    ld a, [$BD02]
    cp 2
    jp nz, EdDenied
    call EdRestorePointer
    ld a, 2
    ld [vOpen], a
    ld a, [vConfig]
    ld [ED_RES], a
    ld a, 1
    ld [vLength], a
    jp EdLoop

EdSave:
    call EdLen2
    jp nz, EdDenied
    ld a, [REQ + 6]
    or a
    jp nz, EdDenied               ; bounded to 128 KiB save RAM, sectors 0..255
    ld a, [vActiveConfig]
    or 2
    ld [$BD06], a
    ld a, [REQ + 5]
    ld [$BD02], a
    xor a
    ld [$BD03], a
    ld hl, $BE00
    ld de, ED_RES
    ld bc, 512
.copy
    ld a, [hli]
    ld [de], a
    inc de
    dec bc
    ld a, b
    or c
    jr nz, .copy
    call EdRestorePointer
    ld a, [vActiveConfig]
    ld [$BD06], a
    ; Arming requires two complete in-order 128 KiB captures this session.
    ld a, [vPass]
    cp 2
    jr nc, .done
    ld a, [vSector]
    ld hl, REQ + 5
    cp [hl]
    jr nz, .done
    inc a
    ld [vSector], a
    jr nz, .done
    ld hl, vPass
    inc [hl]
.done
    ld a, 2
    ld [vLength + 1], a
    jp EdLoop

EdArm:
IF DEF(EDX_WRITE)
    ld a, [vPass]
    cp 2
    jp nz, EdDenied
    ld a, [REQ + 3]
    cp EdBackupMagicEnd - EdBackupMagic
    jp nz, EdDenied
    ld a, [REQ + 4]
    or a
    jp nz, EdDenied
    ld hl, REQ + 5
    ld de, EdBackupMagic
    ld b, EdBackupMagicEnd - EdBackupMagic
    call EdCompare
    jp nz, EdDenied
    ld a, 1
    ld [vArmed], a
    jp EdLoop
ELSE
    jp EdDenied
ENDC

EdClocks:
    ld a, [vPass]
    cp 2
    jp nz, EdDenied
    ; Stock OS startup clocks with CS high, at low speed. No arbitrary SPI bytes.
    ld a, [REQ + 3]
    ld hl, REQ + 4
    or [hl]
    jp nz, EdDenied
    ld a, 1
    ld [vSpiStarted], a
    ; The reset bootloader leaves BD06=$80. The stock v1.06 OS enters $04
    ; before SD_Init; use its normal OS register map while executing in WRAM.
    ; The original boot configuration is restored only by EdCleanup.
    ld a, 4
    ld [vActiveConfig], a
    ld [$BD06], a
    ld a, 3
    ld [$BD01], a
    ld e, 128                      ; stock v1.06 uses 128 bytes, above SD minimum
.loop
    ld a, $FF
    call EdExchange
    jp c, EdSpiError
    dec e
    jr nz, .loop
    jp EdLoop

EdCommand:
    ld a, [vSpiStarted]
    or a
    jp z, EdDenied
    ld a, [vUncertain]
    or a
    jp nz, EdDenied
    ld a, [REQ + 5]
    ld [vCmd], a
    cp 24
    jr z, .write
    ld hl, EdAllowed
    ld b, EdAllowedEnd - EdAllowed
.allow
    cp [hl]
    jr z, .read_allowed
    inc hl
    dec b
    jr nz, .allow
    jp EdDenied
.read_allowed
    ld a, [REQ + 3]
    cp 6
    jp nz, EdDenied
    ld a, [REQ + 4]
    or a
    jp nz, EdDenied
    jr .send
.write
IF DEF(EDX_WRITE)
    ld a, [vArmed]
    or a
    jp z, EdDenied
    ld a, [REQ + 3]
    cp 8                           ; 6 frame + 512 payload + 2 CRC = 520
    jp nz, EdDenied
    ld a, [REQ + 4]
    cp 2
    jp nz, EdDenied
    ld a, 1
    ld [vUncertain], a
    ld [vModified], a               ; never auto-boot the OS after any write
ELSE
    jp EdDenied
ENDC
.send
    call EdRelease
    jp c, EdSpiError
    ld a, 2                        ; CS low, low speed, auto-read off
    ld [$BD01], a
    ld a, $FF
    call EdExchange
    jp c, EdSpiError
    ld a, [vCmd]
    or $40
    call EdExchange
    jp c, EdSpiError
    ld hl, REQ + 6
    ld e, 5
.frame
    ld a, [hli]
    call EdExchange
    jp c, EdSpiError
    dec e
    jr nz, .frame
    ld e, 10
.r1
    ld a, $FF
    call EdExchange
    jp c, EdSpiError
    bit 7, a
    jr z, .r1_ok
    dec e
    jr nz, .r1
    jp EdSpiError
.r1_ok
    ld [ED_RES], a
    ld a, 1
    ld [vLength], a
    ld a, [vCmd]
    cp 24
    jp z, EdWriteBlock
    cp 8
    jr z, .extra
    cp 58
    jr z, .extra
    ld a, [ED_RES]
    or a
    jp nz, EdCommandDone
    ld a, [vCmd]
    cp 9
    jr z, .register
    cp 10
    jr z, .register
    cp 17
    jp nz, EdCommandDone
    ld bc, 514
    jr .token
.register
    ld bc, 18
.token
    push bc
    ld bc, 4096
.wait_token
    ld a, $FF
    call EdExchange
    jr c, .token_error
    cp $FE
    jr z, .token_ok
    cp $FF
    jr nz, .token_error
    dec bc
    ld a, b
    or c
    jr nz, .wait_token
.token_error
    pop bc
    jp EdSpiError
.token_ok
    pop bc
    jr .read
.extra
    ld bc, 4
.read
    ld hl, ED_RES + 1
    ld a, c
    inc a
    ld [vLength], a
    ld a, b
    adc 0
    ld [vLength + 1], a
.read_loop
    ld a, $FF
    call EdExchange
    jp c, EdSpiError
    ld [hli], a
    dec bc
    ld a, b
    or c
    jr nz, .read_loop
    jp EdCommandDone

EdWriteBlock:
IF DEF(EDX_WRITE)
    ld a, [ED_RES]
    or a
    jr z, .data
    xor a                          ; rejected before accepting any data
    ld [vUncertain], a
    jp EdCommandDone
.data
    ld a, $FF
    call EdExchange
    jp c, EdSpiError
    ld a, $FE
    call EdExchange
    jp c, EdSpiError
    ld hl, REQ + 11
    ld bc, 514
.send
    ld a, [hli]
    call EdExchange
    jp c, EdSpiError
    dec bc
    ld a, b
    or c
    jr nz, .send
    ld a, $FF
    call EdExchange
    jp c, EdSpiError
    ld [ED_RES + 1], a
    ld a, 2
    ld [vLength], a
    ld bc, 0                       ; bounded card programming busy wait
.busy
    ld a, $FF
    call EdExchange
    jp c, EdSpiError
    cp $FF
    jr z, .ready
    dec bc
    ld a, b
    or c
    jr nz, .busy
    jp EdSpiError                  ; uncertain: never automatically replay/reset
.ready
    xor a
    ld [vUncertain], a
    jp EdCommandDone
ELSE
    jp EdDenied
ENDC

EdCommandDone:
    call EdRelease
    jp c, EdSpiError
    jp EdLoop
EdDenied:
    ld a, 1
    ld [vStatus], a
    jp EdLoop
EdSpiError:
    ld a, 2
    ld [vStatus], a
    ; Deassert CS without starting another SPI transaction on an unknown result.
    ld a, 3
    ld [$BD01], a
    jp EdLoop

; A byte in/out, carry on a bounded FPGA busy timeout; preserve all other regs.
EdExchange:
    push bc
    ld [$BD00], a
    ld b, 0
.busy
    ld a, [$BD01]
    bit 7, a
    jr z, .ready
    dec b
    jr nz, .busy
    pop bc
    scf
    ret
.ready
    ld a, [$BD00]
    pop bc
    or a
    ret
EdRelease:
    ld a, 3
    ld [$BD01], a
    ld a, $FF
    jp EdExchange
EdRestorePointer:
    ld a, [vPtr]
    ld [$BD02], a
    ld a, [vPtr + 1]
    ld [$BD03], a
    ret
EdLen2:
    ld a, [REQ + 3]
    cp 2
    ret nz
    ld a, [REQ + 4]
    or a
    ret

EdExit:
    ld a, [vUncertain]
    or a
    jp nz, EdDenied                ; unknown write requires deliberate recovery
    call EdCleanup
    ld hl, EdEnd
    ld b, EdEndEnd - EdEnd
    call EdStart
    call EdSend
    jp EdReturn
EdLostHost:
    call EdCleanup
    ld a, [vUncertain]
    ld hl, vModified
    or [hl]
    jr z, EdReturn
.halt
    jr .halt                       ; no reset, power cycle, SD command or write retry
EdReturn:
    ld a, 3                        ; netboot returns normally instead of refetching
    ret
EdCleanup:
    ld a, [vOpen]
    or a
    ret z
    cp 2
    jr nz, .lock
    ld a, [vSpiStarted]
    or a
    jr z, .config
    ld a, 3
    ld [$BD01], a
.config
    call EdRestorePointer
    ld a, [vConfig]
    and $AE                        ; never issue an OS reboot/unknown config write
    ld [$BD06], a
.lock
    xor a
    ld [$BD0A], a
    ld [vOpen], a
    ret

EdReply:
    ld hl, EdRpc
    ld b, EdRpcEnd - EdRpc
    call EdStart
    ld hl, vSeq
    ld b, 5
    call EdOut                     ; seq u16, status, length u16
    ld a, [vLength]
    ld e, a
    ld a, [vLength + 1]
    ld d, a
    or e
    jr z, EdSend
    ld hl, ED_RES
.out
    ld a, [hli]
    ldh [c], a
    dec de
    ld a, d
    or e
    jr nz, .out
EdSend:
    xor a
    ldh [NW_CMD], a
    inc a
    ldh [NW_CMD], a
    ld d, 12
.outer
    ld bc, 0
.wait
    ldh a, [NW_STAT]
    bit 1, a
    jr nz, .ready
    bit 2, a
    jr nz, .error
    dec bc
    ld a, b
    or c
    jr nz, .wait
    dec d
    jr nz, .outer
.error
    ld a, $FF
    or a
    ret
.ready
    xor a
    ldh [NW_PTRL], a
    ldh [NW_PTRH], a
    ld c, LOW(NW_DATA)
    ldh a, [c]
    ldh a, [c]
    or a
    ret
EdStart:
    xor a
    ldh [NW_PTRL], a
    ldh [NW_PTRH], a
    ld c, LOW(NW_DATA)
EdOut:
    ld a, [hli]
    ldh [c], a
    dec b
    jr nz, EdOut
    ret
EdStartRaw:
    ld c, LOW(NW_ID)
    jr EdOut
EdCompare:
    ld a, [de]
    cp [hl]
    ret nz
    inc de
    inc hl
    dec b
    jr nz, EdCompare
    ret

EdKey: db "SGNW"
EdCartPrefix: db "GBX"
EdCartMaker: db "KRKZ"
EdMagic: db "EDXBRIDGE0001"
EdMagicEnd:
EdBackupMagic: db "BACKUPDONE1!!"
EdBackupMagicEnd:
EdAllowed: db 0, 8, 9, 10, 17, 41, 55, 58
EdAllowedEnd:
EdIdent: db 1, 2, 0, 0, "SHGCARTPROBE0001", 1, 0, "EDXBRIDGE", 0
EdIdentEnd:
EdHello: db 1, 3, 0, 0, "ed/hello", 0
EdHelloEnd:
EdRpc: db 1, 4, 0, 0, "ed/x", 0
EdRpcEnd:
EdEnd: db 1, 4, 0, 0, "ed/end", 0
EdEndEnd:
EdEndWram:
ENDL
ASSERT EdEndWram <= $CE00, "EverDrive bridge overlaps variables"
