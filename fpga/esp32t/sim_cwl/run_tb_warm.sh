#!/bin/sh
# run_tb_warm.sh [old-video.v]: build tb_warm.v around the color temperature stage of this tree's video.v and of the
# 18.32 video.v (git show HEAD:... of the commit before the warm whites change), run it with iverilog
set -e
cd "$(dirname "$0")"
V=../src/rtl/EMU/CORE/video.v
OLDREF=${1:-8cb9966}
T=${TMPDIR:-/tmp}/tb_warm_$$; mkdir -p $T
ext() { # file -> the stage (functions + wires up to lcd_rgb_temp)
  sed -n '/^function \[4:0\] sat_add5/,/^wire \[14:0\] lcd_rgb_temp/p' "$1"
}
mk() { # name file
  { echo "module $1(input [14:0] lcd_rgb_raw, input [2:0] gbc_color_temp, input isGBC_mode, output [14:0] out_px);"; ext "$2"; echo "assign out_px = lcd_rgb_temp;"; echo endmodule; } > $T/$1.v
}
mk warm_new $V
git show "$OLDREF:esp32t/src/rtl/EMU/CORE/video.v" > $T/old_video.v
mk warm_old $T/old_video.v
iverilog -g2012 -o $T/tb_warm.vvp tb_warm.v $T/warm_new.v $T/warm_old.v
vvp $T/tb_warm.vvp
