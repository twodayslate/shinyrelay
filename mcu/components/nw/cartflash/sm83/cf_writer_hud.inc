; The Game Boy LCD remains available after the menu closes and the writer takes
; over. Only AirDrop enables this screen. No part of it reads or writes the cart.
DEF HUD_LCDC EQU $FF40
DEF HUD_SCY  EQU $FF42
DEF HUD_SCX  EQU $FF43
DEF HUD_LY   EQU $FF44
DEF HUD_BGP  EQU $FF47
DEF HUD_VBK  EQU $FF4F
DEF HUD_BCPS EQU $FF68
DEF HUD_BCPD EQU $FF69
DEF HUD_MAP  EQU $9800
DEF HUD_ART_MAP EQU $9C00
DEF HUD_ART_SIZE EQU $0C08         ; cf_proto.h: pattern bytes, map, palette
DEF HUD_MODE_BRANDED EQU 2        ; CF_WRITER_HUD_BRANDED
DEF HUD_PHASE   EQU HUD_MAP + 6 * 32 + 2
DEF HUD_BAR     EQU HUD_MAP + 8 * 32 + 5
DEF HUD_PERCENT EQU HUD_MAP + 9 * 32 + 8
DEF HUD_WARNING EQU HUD_MAP + 12 * 32 + 2
DEF HUD_INSERT  EQU HUD_MAP + 14 * 32 + 2
DEF HUD_ART_PHASE   EQU HUD_ART_MAP + 16 * 32 + 2
DEF HUD_ART_BAR     EQU HUD_ART_MAP + 17 * 32 + 3
DEF HUD_ART_PERCENT EQU HUD_ART_MAP + 17 * 32 + 14
DEF HUD_ART_WARNING EQU HUD_ART_MAP + 18 * 32 + 2
DEF HUD_ART_INSERT  EQU HUD_ART_MAP + 19 * 32 + 2
DEF HUD_ART_TILE    EQU 40        ; first tile ID reserved for the bitmap
DEF HUD_CHECK    EQU 1
DEF HUD_WRITE    EQU 2              ; cf_proto.h: plus 0..99 percent
DEF HUD_VERIFY   EQU 102            ; plus 0..99 percent
DEF HUD_COMPLETE EQU 202
DEF HUD_STOPPED  EQU 203
DEF HUD_FINISH   EQU 204
DEF HUD_ERASE    EQU 205
DEF HUD_LINK_LOST EQU 206           ; local status while the host does not answer
DEF HUD_PERCENT_GLYPH EQU 37
DEF HUD_BAR_EMPTY EQU 38
DEF HUD_BAR_FULL  EQU 39

; Draw at most once per change, with every live tile map write in VBlank.
; A malfunctioning LCD must never block the writer.
HudUpdate:
    and a
    ret z
    ld b, a
    ld a, [vHud]
    cp b
    ret z
    and a
    jr nz, .wait
    ld a, [vHudArt]
    and a
    jr nz, .wait
    push bc
    call HudInit
    pop bc
    ret nc
.wait
    push bc
    call HudVBlank
    pop bc
    ret nc

    ld a, b
    ld [vHud], a
    ld de, HudChecking
    cp HUD_WRITE
    jr c, .phase
    ld de, HudWriting
    cp HUD_VERIFY
    jr c, .phase
    ld de, HudVerifying
    cp HUD_COMPLETE
    jr c, .phase
    ld de, HudComplete
    jr z, .phase
    ld de, HudStopped
    cp HUD_STOPPED
    jr z, .phase
    ld de, HudFinishing
    cp HUD_FINISH
    jr z, .phase
    ld de, HudErasing
    cp HUD_ERASE
    jr z, .phase
    ld de, HudLinkLost
.phase
    ld hl, HUD_PHASE
    ld a, [vHudArt]
    and a
    jr z, :+
    ld hl, HUD_ART_PHASE
:   call HudLine

    ld a, [vHud]
    cp HUD_COMPLETE
    jr z, .complete
    sub HUD_WRITE
    jr c, .noProgress
    cp HUD_VERIFY - HUD_WRITE
    jr c, .split
    sub HUD_VERIFY - HUD_WRITE
    cp HUD_COMPLETE - HUD_VERIFY
    jr nc, .noProgress
.split
    ld c, 0
.tens
    sub 10
    jr c, .digits
    inc c
    jr .tens
.digits
    add 11                         ; undo the last subtraction and add tile index of zero
    ld e, a
    call HudPercentCell
    ld a, c
    and a
    jr z, :+
    inc a
:   ld [hli], a
    ld a, e
    ld [hli], a
    ld a, HUD_PERCENT_GLYPH
    ld [hli], a
    ld [hl], 0
.drawBar
    call HudBarCell
    ld b, 10
.bar
    ld a, HUD_BAR_EMPTY
    dec c
    bit 7, c
    jr nz, :+
    ld a, HUD_BAR_FULL
:   ld [hli], a
    dec b
    jr nz, .bar
    ret

.complete
    call HudPercentCell
    ld a, 2                         ; tile index for 1
    ld [hli], a
    dec a                           ; tile index for 0
    ld [hli], a
    ld [hli], a
    ld [hl], HUD_PERCENT_GLYPH
    ld c, 10
    call .drawBar
    jr .clearWarning
.noProgress
    ld b, 10
    call HudBarCell
    call .clear
    call HudPercentCell
    ld b, 4
    call .clear
    ld a, [vHud]
    cp HUD_STOPPED
    ret nz
.clearWarning
    call HudWarningCell
    ld b, 16
    call .clear
    call HudInsertCell
    ld b, 16
.clear
    xor a
:   ld [hli], a
    dec b
    jr nz, :-
    ret

HudBarCell:
    ld hl, HUD_BAR
    ld a, [vHudArt]
    and a
    ret z
    ld hl, HUD_ART_BAR
    ret

HudPercentCell:
    ld hl, HUD_PERCENT
    ld a, [vHudArt]
    and a
    ret z
    ld hl, HUD_ART_PERCENT
    ret

HudWarningCell:
    ld hl, HUD_WARNING
    ld a, [vHudArt]
    and a
    ret z
    ld hl, HUD_ART_WARNING
    ret

HudInsertCell:
    ld hl, HUD_INSERT
    ld a, [vHudArt]
    and a
    ret z
    ld hl, HUD_ART_INSERT
    ret

HudLcdOff:
    ldh a, [HUD_LCDC]
    bit 7, a
    jr z, .off
    call HudVBlank
    ret nc
.off
    xor a
    ldh [HUD_LCDC], a
    ldh [HUD_SCX], a
    ldh [HUD_SCY], a
    ldh [HUD_VBK], a
    scf
    ret

HudInit:
    call HudLcdOff
    ret nc
    ld a, $EC                     ; ink at index 1 in DMG mode
    ldh [HUD_BGP], a
    ld a, $80                      ; palette 0, autoincrement
    ldh [HUD_BCPS], a
    ld hl, HudColors
    ld b, 8
:   ld a, [hli]
    ldh [HUD_BCPD], a
    dec b
    jr nz, :-
    call HudLoadFont
    ld hl, HUD_MAP
    call HudClearMap
    ; Clear tile attributes in CGB mode. In DMG mode VBK reads as $FF.
    ldh a, [HUD_VBK]
    cp $FF
    jr z, .text
    ld a, 1
    ldh [HUD_VBK], a
    ld hl, HUD_MAP
    call HudClearMap
.text
    xor a
    ldh [HUD_VBK], a
    ld hl, HUD_MAP + 3 * 32 + 2
    ld de, HudTitle
    call HudLine
    call HudDrawWarnings
    ld a, $91                      ; LCD on, unsigned tiles, background only
    ldh [HUD_LCDC], a
    scf
    ret

HudDrawWarnings:
    call HudWarningCell
    ld de, HudWarning
    call HudLine
    call HudInsertCell
    ld de, HudInsert
    jp HudLine

; One local read before the writer sends HELLO. A missing or unreadable optional
; asset falls back to the normal HUD. The ordinary command data buffer is idle here.
HudWaitArt:
    xor a
    ldh [HUD_VBK], a
    ldh a, [HUD_VBK]
    cp $FF
    jr z, .fallback
    xor a
    ldh [NW_PTRL], a
    ldh [NW_PTRH], a
    ld c, LOW(NW_DATA)
    ld hl, .request
    ld b, 6
:   ld a, [hli]
    ldh [c], a
    dec b
    jr nz, :-
    ld d, 2
    call TransactTimed
    jr nz, .fallback
    ld a, 4
    ldh [NW_PTRL], a
    ldh a, [c]
    cp LOW(HUD_ART_SIZE)
    jr nz, .fallback
    ldh a, [c]
    cp HIGH(HUD_ART_SIZE)
    jr nz, .fallback
    ld a, 10
    ldh [NW_PTRL], a
    ld hl, BUF
    ld de, HUD_ART_SIZE
:   ldh a, [c]
    ld [hli], a
    dec de
    ld a, d
    or e
    jr nz, :-
    jr HudDrawArt
.fallback
    xor a
    ret
.request
    db 1, $20, 0, 0, 0, $80       ; CF_LOAD, CF_WRITER_HUD_ART_OFFSET

HudDrawArt:
    call HudLcdOff
    ret nc
    ld de, BUF
    ld hl, $8000 + HUD_ART_TILE * 16
    ld bc, 128 * 16
    call .copy
    ld hl, HUD_ART_MAP
    ld bc, 32 * 32
    call .copy
    ld a, $80
    ldh [HUD_BCPS], a
    ld b, 8
:   ld a, [de]
    inc de
    ldh [HUD_BCPD], a
    dec b
    jr nz, :-
    ld a, 1
    ldh [HUD_VBK], a
    ld hl, HUD_ART_MAP
    call HudClearMap             ; palette 0, tile bank 0, no transforms
    xor a
    ldh [HUD_VBK], a
    call HudLoadFont
    ld hl, HUD_ART_MAP + 16 * 32
    ld bc, 4 * 32
    call HudClear
    ld a, 1
    ld [vHudArt], a
    call HudDrawWarnings
    ld hl, HUD_ART_PHASE
    ld de, HudChecking
    call HudLine
    ld a, HUD_CHECK
    ld [vHud], a
    ld a, 16                    ; move the artwork up to leave four footer rows
    ldh [HUD_SCY], a
    ld a, $99                    ; LCD on, unsigned tiles, second background map
    ldh [HUD_LCDC], a
    scf
    ret
.copy
    ld a, [de]
    inc de
    ld [hli], a
    dec bc
    ld a, b
    or c
    jr nz, .copy
    ret

HudLoadFont:
    ld de, HudTiles
    ld hl, $8000
    ld b, HUD_ART_TILE
.tile
    ld c, 8
:   ld a, [de]
    inc de
    ld [hli], a
    xor a
    ld [hli], a                    ; index 1 for ink, index 0 for paper
    dec c
    jr nz, :-
    dec b
    jr nz, .tile
    ret

HudClearMap:
    ld bc, 32 * 32
HudClear:
:   xor a
    ld [hli], a
    dec bc
    ld a, b
    or c
    jr nz, :-
    ret

HudVBlank:
    ld bc, 4096
:   ldh a, [HUD_LY]
    cp 144
    jr z, .ready
    dec bc
    ld a, b
    or c
    jr nz, :-
    ret
.ready
    scf
    ret

HudLine:
    ld b, 16
:   ld a, [de]
    inc de
    ld [hli], a
    dec b
    jr nz, :-
    ret

HudColors:
    dw $7FFF, $1084, $318C, $56B5

PUSHC
NEWCHARMAP CartHud
    CHARMAP " ", 0
    FOR Index, 36
        CHARMAP STRSLICE("0123456789ABCDEFGHIJKLMNOPQRSTUVWXYZ", Index, Index + 1), Index + 1
    ENDR
HudTitle:     db " AIRDROP TO CART"
HudChecking:  db " CHECKING CART  "
HudErasing:   db " CLEARING CART  "
HudWriting:   db "  WRITING GAME  "
HudVerifying: db " VERIFYING GAME "
HudComplete:  db " WRITE COMPLETE "
HudStopped:   db " WRITE STOPPED  "
HudFinishing: db " FINISHING GAME "
HudLinkLost:  db "  LINK STALLED  "
HudWarning:   db "DO NOT TURN OFF "
HudInsert:    db " KEEP CART IN   "
POPC

; 1bpp 8x8 tiles adapted from the menu's Chibit MR glyphs.
HudTiles:
    db $00, $00, $00, $00, $00, $00, $00, $00 ; space
    db $00, $18, $24, $24, $24, $24, $18, $00 ; 0
    db $00, $08, $18, $08, $08, $08, $08, $00 ; 1
    db $00, $18, $24, $04, $08, $10, $3C, $00 ; 2
    db $00, $18, $24, $0C, $04, $24, $18, $00 ; 3
    db $00, $08, $18, $28, $3C, $08, $08, $00 ; 4
    db $00, $3C, $20, $38, $04, $24, $18, $00 ; 5
    db $00, $18, $20, $38, $24, $24, $18, $00 ; 6
    db $00, $3C, $24, $08, $08, $10, $10, $00 ; 7
    db $00, $18, $24, $18, $24, $24, $18, $00 ; 8
    db $00, $18, $24, $24, $1C, $04, $18, $00 ; 9
    db $00, $10, $28, $44, $7C, $44, $44, $00 ; A
    db $00, $78, $44, $78, $44, $44, $78, $00 ; B
    db $00, $38, $44, $40, $40, $44, $38, $00 ; C
    db $00, $70, $48, $44, $44, $48, $70, $00 ; D
    db $00, $7C, $44, $70, $40, $44, $7C, $00 ; E
    db $00, $7C, $44, $40, $78, $40, $40, $00 ; F
    db $00, $38, $44, $40, $5C, $44, $38, $00 ; G
    db $00, $44, $44, $7C, $44, $44, $44, $00 ; H
    db $00, $38, $10, $10, $10, $10, $38, $00 ; I
    db $00, $7C, $08, $08, $48, $48, $30, $00 ; J
    db $00, $44, $44, $78, $48, $44, $44, $00 ; K
    db $00, $40, $40, $40, $40, $44, $7C, $00 ; L
    db $00, $44, $6C, $54, $44, $44, $44, $00 ; M
    db $00, $44, $64, $54, $54, $4C, $44, $00 ; N
    db $00, $38, $44, $44, $44, $44, $38, $00 ; O
    db $00, $78, $44, $44, $78, $40, $40, $00 ; P
    db $00, $38, $44, $44, $5C, $64, $3A, $00 ; Q
    db $00, $78, $44, $44, $78, $48, $44, $00 ; R
    db $00, $38, $44, $78, $04, $44, $38, $00 ; S
    db $00, $7C, $54, $10, $10, $10, $38, $00 ; T
    db $00, $EE, $44, $44, $44, $44, $38, $00 ; U
    db $00, $EE, $44, $44, $28, $28, $10, $00 ; V
    db $00, $44, $44, $44, $54, $6C, $44, $00 ; W
    db $00, $24, $24, $18, $24, $24, $24, $00 ; X
    db $00, $44, $44, $28, $10, $10, $10, $00 ; Y
    db $00, $7C, $04, $08, $10, $24, $7C, $00 ; Z
    db $00, $0C, $0A, $0A, $38, $78, $30, $00 ; %
    db $00, $FF, $00, $00, $00, $00, $FF, $00 ; empty segment
    db $00, $FF, $FF, $FF, $FF, $FF, $FF, $00 ; filled segment
HudTilesEnd:
ASSERT HudTilesEnd - HudTiles == 8 * HUD_ART_TILE, "Hud art tile range overlaps the writer font"
