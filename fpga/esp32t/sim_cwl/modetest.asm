; modetest.asm: a tiny bench ROM for GAME MODE (lane gbmode1). Own code, no logo bitmap (the header's logo area is zero).
; Four colour stripes (colour index 0..3), a top strip that shows the mode the game found itself in:
;   checkerboard = Game Boy Color mode (the WRAM bank register FF70 reads back), vertical lines = Game Boy mode.
; CGB palettes are written in any case (red, green, blue, yellow): in Game Boy mode the write is ignored.
; Build: rgbasm -DFLAG=$80 -DNAME=\"MODETEST\" modetest.asm  (FLAG = $143)
DEF rLCDC EQU $FF40
DEF rLY   EQU $FF44
DEF rBGP  EQU $FF47
DEF rBCPS EQU $FF68
DEF rBCPD EQU $FF69
DEF rSVBK EQU $FF70

SECTION "entry", ROM0[$100]
    nop
    jp Start
    ds $134 - @, 0
    db NAME
    ds $143 - @, 0
    db FLAG
    ds $150 - @, 0

SECTION "main", ROM0[$150]
Start:
    di
    ld sp, $FFFE
.vb ldh a, [rLY]
    cp 144
    jr c, .vb
    xor a
    ldh [rLCDC], a
    ; are we in Game Boy Color mode? the WRAM bank register only exists there
    ld a, 2
    ldh [rSVBK], a
    ldh a, [rSVBK]
    cp $FA
    ld b, 4            ; checkerboard
    jr z, .cgb
    ld b, 5            ; lines
.cgb
    ; tiles 0..3: solid colour 0..3; 4: checkerboard (colours 1 / 2); 5: vertical lines (colours 3 / 0)
    ld hl, $8000
    ld de, Tiles
    ld c, 6 * 16
.t  ld a, [de]
    inc de
    ldi [hl], a
    dec c
    jr nz, .t
    ; map: 20 x 18 visible, stripes of 5 tiles; rows 0..1 are the mode strip
    ld hl, $9800
    ld d, 0
.row
    ld e, 0
.col
    ld a, d
    cp 2
    jr nc, .stripe
    ld a, b
    jr .put
.stripe
    ld a, e
    ld c, 0
.q  cp 5
    jr c, .qd
    sub 5
    inc c
    jr .q
.qd ld a, c
.put
    ldi [hl], a
    inc e
    ld a, e
    cp 20
    jr nz, .col
    ld a, l
    add 12
    ld l, a
    jr nc, .nc
    inc h
.nc inc d
    ld a, d
    cp 18
    jr nz, .row
    ; DMG palette
    ld a, $E4
    ldh [rBGP], a
    ; CGB palettes (ignored in Game Boy mode)
    ld a, $80
    ldh [rBCPS], a
    ld hl, Colors
    ld c, 8
.p  ld a, [hli]
    ldh [rBCPD], a
    dec c
    jr nz, .p
    ld a, $91
    ldh [rLCDC], a
.forever
    halt
    nop
    jr .forever

Colors:
    dw $001F, $03E0, $7C00, $03FF   ; red, green, blue, yellow  (BGR555)

Tiles:
    ; colour 0
    ds 16, 0
    ; colour 1: plane 0 set
    REPT 8
    db $FF, $00
    ENDR
    ; colour 2: plane 1 set
    REPT 8
    db $00, $FF
    ENDR
    ; colour 3
    REPT 8
    db $FF, $FF
    ENDR
    ; checkerboard colours 1 / 2
    REPT 4
    db $AA, $55
    db $55, $AA
    ENDR
    ; vertical lines colours 3 / 0
    REPT 8
    db $CC, $CC
    ENDR
