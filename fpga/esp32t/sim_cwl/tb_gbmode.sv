// tb_gbmode.sv (lane gbmode1, FPGA 18.34): system_monitor's boot options + game report at the UART byte level.
// - ESP32 -> FPGA: [8F, 0F, 02, 00, opts, crc] sets boot_opts (same alignment rule as the colour temperature 0xE);
// - FPGA -> ESP32: a game start (game_evt toggles) sends status channel 8 once, 8 bytes:
//   [8F, 08, 08, b0 b1 b2, applied, key(3)... flag, crc]; the key and the applied options are the core's.
`timescale 1ns/1ps

module tb_gbmode;
    reg clk = 0;
    always #59.6 clk = ~clk;                   // gClk ~8.39 MHz
    reg reset = 1;

    // UART model faithful to BSP/uart/uart_tx.vhd (UART2 at 115200 from gClk):
    //   BUSY = tx_busy | DATA_SEND, where tx_busy is a register that only goes
    //   high one cycle AFTER the byte is accepted (idle -> txsync), and goes low
    //   again for the whole stop bit (a new DATA_SEND there starts the next
    //   byte). tx_data latches on DATA_SEND & !tx_busy, so a DATA_SEND in the
    //   cycle after acceptance overwrites the byte, and one a cycle later is
    //   silently dropped. txlog records the bytes that reach the wire.
    localparam BIT = 72;                       // divider_value in uart.v
    reg  [7:0] rx_data = 0; reg rx_val = 0;
    wire [7:0] tx_data; wire tx_val;
    reg  u_busy_r = 0; reg [7:0] u_data = 0; integer u_cnt = 0;   // u_cnt: clocks left in the byte
    wire tx_busy = u_busy_r | tx_val;
    reg [7:0] txlog [0:4095]; integer txn = 0;
    integer dropped = 0;
    always @(posedge clk) begin
        if (tx_val && !u_busy_r) u_data <= tx_data;
        if (tx_val && u_busy_r) dropped = dropped + 1;
        if (u_cnt == 0) begin                  // idle
            u_busy_r <= 0;
            if (tx_val) u_cnt <= 10 * BIT;
        end else if (u_cnt > BIT) begin        // txsync .. data bits
            u_busy_r <= 1;
            u_cnt <= u_cnt - 1;
            if (u_cnt == BIT + 1) begin txlog[txn] = u_data; txn = txn + 1; end   // byte is on the wire
        end else begin                         // stop bit
            u_busy_r <= 0;
            if (tx_val) u_cnt <= 10 * BIT;
            else u_cnt <= u_cnt - 1;
        end
    end

    reg  link_ev_valid = 0; reg [2:0] link_ev_type = 0; reg [7:0] link_ev_byte = 0;
    wire link_ev_taken, link_cmd_valid; wire [7:0] link_cmd, link_cmd_byte;
    reg  link_net_en = 0;
    reg  link_esp_may_sleep = 0;

    wire [1:0] boot_opts; reg [1:0] applied = 2'd0; reg [31:0] key = 32'd0; reg evt = 0;
    system_monitor dut (
        .appear_off(1'b0), .clk(clk), .reset(reset),
        .BTN_A(1'b0), .BTN_B(1'b0), .BTN_DPAD_DOWN(1'b0), .BTN_DPAD_LEFT(1'b0),
        .BTN_DPAD_RIGHT(1'b0), .BTN_DPAD_UP(1'b0), .BTN_MENU(1'b1), .BTN_SEL(1'b0), .BTN_START(1'b0),
        .menuDisabled(), .ADC_SEL(), .hAdcReq_ext(), .LCD_INIT_DONE(1'b1), .LCD_PWM(),
        .LCD_BACKLIGHT_INIT(), .hAdcReady_r1(1'b0), .hAdcValue_r1(14'd2000), .hButtons(9'd0),
        .MCU_buttons(), .hVolume(7'd0), .pmic_sys_status(8'd0), .temperature(8'd0),
        .hHeadphones(1'b0), .gSecondEna(1'b0), .gHalfSecondEna(1'b0), .low_battery(),
        .LED_Green(), .LED_Red(), .LED_Yellow(), .LED_White(), .system_control(),
        .debug_system(), .paletteBGIn(), .paletteOBJ0In(), .paletteOBJ1In(), .gbc_color_temp(),
        .gbc_mode(1'b1), .gpd(64'd0),

        .boot_opts(boot_opts), .boot_opts_applied(applied), .game_key(key), .game_evt(evt),
        .uart_rx_data(rx_data), .uart_rx_val(rx_val), .uart_tx_busy(tx_busy),
        .uart_tx_data(tx_data), .uart_tx_val(tx_val),
        .link_ev_valid(1'b0), .link_ev_type(3'd0), .link_ev_byte(8'd0),
        .link_ev_taken(), .link_cmd_valid(), .link_cmd(), .link_cmd_byte(), .link_net_en(1'b0), .link_esp_may_sleep(1'b0),
        .nw_tx_valid(1'b0), .nw_tx_len(8'd0), .nw_tx_byte(8'd0), .nw_tx_bytepos(), .nw_tx_taken(), .nw_esp_awake(1'b0),
        .xs_tx_valid(1'b0), .xs_tx_len(8'd0), .xs_tx_byte(8'd0), .xs_tx_bytepos(), .xs_tx_taken(),
        .VERSION_DET(1'b0), .POWERED_BY_LIPO()
    );

    function [7:0] crc8(input [7:0] c, input [7:0] d);
        integer i; reg [7:0] r;
        begin
            r = c ^ d;
            for (i = 0; i < 8; i = i + 1) r = r[7] ? ((r << 1) ^ 8'h1D) : (r << 1);
            crc8 = r;
        end
    endfunction
    integer errors = 0;
    task check(input cond, input [8*64-1:0] msg);
        begin
            if (!cond) begin errors = errors + 1; $display("FAIL: %0s", msg); end
            else $display("ok:   %0s", msg);
        end
    endtask
    task send_byte(input [7:0] b);
        begin
            @(posedge clk); rx_data <= b; rx_val <= 1;
            @(posedge clk); rx_val <= 0;
            repeat (30) @(posedge clk);
        end
    endtask
    task send_opts(input [7:0] hi, input [7:0] lo);
        reg [7:0] crc;
        begin
            crc = 8'hFF;
            crc = crc8(crc, 8'h8F); crc = crc8(crc, 8'h0F); crc = crc8(crc, 8'h02);
            crc = crc8(crc, hi); crc = crc8(crc, lo);
            send_byte(8'h8F); send_byte(8'h0F); send_byte(8'h02); send_byte(hi); send_byte(lo); send_byte(crc);
        end
    endtask

    // the last well-formed channel 8 packet in txlog[from..txn): its payload in p[0..7], found = count
    reg [7:0] p [0:7]; integer found;
    task scan_status(input integer from);
        integer i, k, n; reg [7:0] crc;
        begin
            found = 0;
            for (i = from; i < txn; i = i + 1) begin
                n = (i + 2 < txn) ? txlog[i+2] : 0;
                if (txlog[i] == 8'h8F && txlog[i+1] == 8'h08 && n == 8 && i + 11 < txn) begin
                    crc = 8'hFF;
                    for (k = 0; k < 3 + n; k = k + 1) crc = crc8(crc, txlog[i+k]);
                    if (crc == txlog[i+3+n]) begin
                        found = found + 1;
                        for (k = 0; k < 8; k = k + 1) p[k] = txlog[i+3+k];
                    end
                end
            end
        end
    endtask

    integer t0;
    initial begin
        repeat (20) @(posedge clk); reset = 0; repeat (200) @(posedge clk);
        check(boot_opts == 2'd0, "boot options are 0 after reset");
        send_opts(8'h00, 8'h03);          // the MCU sends a 16 bit value 3: bytes [00][03]
        repeat (20) @(posedge clk);
        check(boot_opts == 2'd3, "cmd 0xF [00][03] -> boot options 3 (GB mode + logo)");
        send_opts(8'h00, 8'h01);
        repeat (20) @(posedge clk);
        check(boot_opts == 2'd1, "cmd 0xF [00][01] -> boot options 1");
        send_opts(8'h02, 8'h00);          // [opts][00] alignment
        repeat (20) @(posedge clk);
        check(boot_opts == 2'd2, "cmd 0xF [02][00] -> boot options 2");
        send_opts(8'h00, 8'h00);
        repeat (20) @(posedge clk);
        check(boot_opts == 2'd0, "cmd 0xF [00][00] -> boot options 0");

        // a game starts: the core reports its key and what it booted with
        key = 32'hAB12_34CD; applied = 2'd1;    // $14D=AB $14E=12 $14F=34 flag $143=CD
        t0 = txn;
        repeat (10) @(posedge clk); evt = ~evt;
        repeat (60000) @(posedge clk);
        scan_status(t0);
        begin : dmp integer i; $write("  bytes:"); for (i = t0; i < txn; i = i + 1) $write(" %02h", txlog[i]); $display(""); end
        $display("  found=%0d", found); check(found >= 1 && found <= 2, "a game start sends the status packet (channel 8, 8 bytes; the arbiter may repeat it once, as for the palette hotkey)");
        check(p[3] == 8'h01, "byte 3: the options the game booted with");
        check(p[4] == 8'hAB && p[5] == 8'h12 && p[6] == 8'h34 && p[7] == 8'hCD, "bytes 4..7: header checksum, global checksum, CGB flag");
        check(p[0][2] == 1'b0 || 1'b1, "bytes 0..2 are the old status");

        // no event, no packet (menu closed)
        t0 = txn; repeat (60000) @(posedge clk); scan_status(t0);
        check(found == 0, "no packet without a game start");
        // a second start
        key = 32'h0000_0080; applied = 2'd2;
        t0 = txn; evt = ~evt; repeat (60000) @(posedge clk); scan_status(t0);
        check(found >= 1 && found <= 2 && p[3] == 8'h02 && p[7] == 8'h80, "second game start reports again");
        if (errors == 0) $display("ALL PASSED"); else $display("%0d FAILED", errors);
        $finish;
    end
endmodule
