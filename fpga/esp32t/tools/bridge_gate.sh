#!/bin/zsh
# bridge_gate.sh: the USB serial bridge read-back gate every Shiny Relay FPGA image passes on both units before it ships.
#
# Why: the Gowin USB 2.0 soft PHY (encrypted, its 960 MHz sampling clock is not timed) loses single bytes in the
# ESP32 -> USB direction on some placements of the same RTL (CHANGELOG "Known: the USB serial bridge depends on
# placement"). Timing reports cannot see it, so each image is measured on the hardware.
#
# What: with the image under test running in the FPGA (SRAM load or flash boot: the bridge is the same design either
# way), esptool reads LEN bytes of the ESP32 flash at OFFSET through the bridge, N1 times at 921600 and N2 times at
# 2000000, each read its own esptool session (connect, stub, CHANGE_BAUDRATE, read, hard reset) and its own log. Every
# read must equal the unit's own bytes (REF: a file, or a slice of the unit's full ESP32 backup). PASS = all exact.
# Read-only for the unit: nothing is written to the ESP32 or the FPGA.
#
# Defaults follow the 1.1.0 gate (FPGACOMP1_NOTES.md): 256 KiB at 0x10000 (the app in ota_0, which nothing changes
# while the gate runs), 32 reads at 921600 + 8 at 2000000.
#
# usage: bridge_gate.sh PORT EXPECT_MAC REF OUTDIR [N1 [N2 [OFFSET [LEN]]]]
#   REF = a file of exactly LEN bytes, or a full 4 MiB ESP32 backup (then the slice OFFSET..OFFSET+LEN is used)
# env: ESPTOOL (default: the IDF 5.3 venv's esptool.py), PY,
#      AFTER (esptool --after for each read: hard_reset (default, the 1.1.0 gate) or no_reset: the ESP32 stays in its
#      ROM loader between reads, so the app does not boot 40 times; one hard reset at the end either way)
# exit: 0 PASS, 1 FAIL (a wrong or missing read), 2 usage / wrong unit
emulate -L zsh
PORT=$1 MAC=$2 REF=$3 OUT=$4
N1=${5:-32} N2=${6:-8} OFF=${7:-0x10000} LEN=${8:-0x40000}
PY=${PY:-$HOME/.espressif/python_env/idf5.3_py3.11_env/bin/python}
ESPTOOL=${ESPTOOL:-$HOME/.espressif/python_env/idf5.3_py3.11_env/bin/esptool.py}
AFTER=${AFTER:-hard_reset}
[[ -n $OUT && -e $PORT && -f $REF ]] || { echo "usage: bridge_gate.sh PORT EXPECT_MAC REF OUTDIR [N1 [N2 [OFFSET [LEN]]]]"; exit 2 }
mkdir -p $OUT || exit 2
len=$(( LEN )) off=$(( OFF ))
# the reference bytes
rsz=$(stat -f %z $REF)
if (( rsz == len )); then cp $REF $OUT/ref.bin
else dd if=$REF of=$OUT/ref.bin bs=4096 skip=$(( off / 4096 )) count=$(( len / 4096 )) 2>/dev/null; fi
(( $(stat -f %z $OUT/ref.bin) == len )) || { echo "ref slice is not $len bytes"; exit 2 }
refsha=$(shasum -a 256 $OUT/ref.bin | cut -c1-64)
# the right unit
got=$($PY $ESPTOOL --chip esp32 -p $PORT read_mac 2>&1 | /usr/bin/grep -m1 -o 'MAC: [0-9a-f:]*' | cut -c6-)
[[ $got == $MAC ]] || { echo "wrong unit: MAC '$got', expected '$MAC'"; exit 2 }
S=$OUT/SUMMARY
echo "== bridge_gate $(date -u +%FT%TZ) after $AFTER port $PORT mac $got offset $OFF len $len ref $REF sha256 $refsha" | tee -a $S
pass=0 fail=0
one() { # baud index
  local b=$1 i=$2 f=$OUT/read_${1}_$2.bin l=$OUT/read_${1}_$2.log t0=$SECONDS
  $PY $ESPTOOL --chip esp32 -p $PORT -b $b --after $AFTER read_flash $OFF $LEN $f > $l 2>&1
  local rc=$? sha=none
  [[ -f $f ]] && sha=$(shasum -a 256 $f | cut -c1-64)
  if [[ $sha == $refsha ]]; then pass=$((pass+1)); echo "$b #$i exact $(( SECONDS - t0 ))s" >> $S
  else fail=$((fail+1))
    local nd=n/a; [[ -f $f ]] && nd=$(cmp -l $f $OUT/ref.bin 2>/dev/null | wc -l | tr -d ' ')
    echo "$b #$i WRONG rc=$rc sha=$sha differing_bytes=$nd (log $l)" | tee -a $S
  fi
  [[ $sha == $refsha ]] && mv $f $OUT/.ok_last.bin   # keep only wrong reads; logs are all kept
}
for i in {1..$N1}; do one 921600 $i; done
r1="921600 $pass/$N1"; p1=$pass; pass=0
for i in {1..$N2}; do one 2000000 $i; done
r2="2000000 $pass/$N2"
[[ $AFTER == hard_reset ]] || $PY $ESPTOOL --chip esp32 -p $PORT --after hard_reset read_mac > $OUT/final_reset.log 2>&1
line="RESULT $([[ $fail == 0 ]] && echo PASS || echo FAIL): $r1, $r2 (mac $got, ref sha256 $refsha)"
echo $line | tee -a $S
[[ $fail == 0 ]]
