// tb_uart_packet_rx: lane uartfix1: the system monitor's packet receiver (uart_packet_wrapper_rx.sv) under the ESP32's
// real traffic: packets back to back at the UART's byte pace (one byte every 728 gclk = 87 us), every payload length
// 1..10, random addresses of the system monitor and of the sniffers (0x11/0x12/0x13/0x1E), 0x8F bytes inside the payloads
// (the sync byte), and corrupted packets (one bad CRC) in between. Every good packet must come out once, with its address
// and its payload (right-aligned in rx_data), and no corrupted one at all: the generic receive path loses nothing.
// (The bit-level receiver, uart_rx.vhd, is VHDL; it is proved on the units by `uartstress`.)
// Also documented: a payload longer than 10 bytes keeps only its LAST 10 (rx_data is 80 bits): every system monitor
// command today is 1..8 bytes; longer packets go only to the sniffers (cart_xs, net_window, ra_watch), which take the
// byte stream themselves.
`timescale 1ns/1ps
module tb_uart_packet_rx;
    reg clk = 0;
    always #60 clk = ~clk;          // gclk 8.39 MHz
    reg reset = 1;
    reg [7:0] d = 0; reg v = 0;
    wire [6:0] ra; wire [79:0] rd; wire rv;
    uart_packet_wrapper_rx dut(.clk(clk), .reset(reset), .uart_rx_data(d), .uart_rx_val(v), .uartDisabled(1'b0),
                               .rx_address(ra), .rx_data(rd), .rx_data_val(rv));

    function [7:0] crc8; input [7:0] c; input [7:0] x; integer k; reg [7:0] y;
        begin y = c ^ x; for (k=0;k<8;k=k+1) y = y[7] ? ({y[6:0],1'b0}^8'h1D) : {y[6:0],1'b0}; crc8 = y; end endfunction
    task sendbyte; input [7:0] b; begin @(posedge clk); d <= b; v <= 1; @(posedge clk); v <= 0; repeat (726) @(posedge clk); end endtask

    // expected packets (FIFO)
    reg [6:0] ea [0:4095]; reg [79:0] ed [0:4095]; reg [79:0] em [0:4095]; integer eh = 0, et = 0;
    // em: the payload's bytes (the rest of rx_data holds earlier bytes: consumers read the low n)
    integer got = 0, bad = 0, sent = 0, corrupt = 0;
    always @(posedge clk) if (rv) begin
        if (et == eh) begin bad = bad + 1; $display("FAIL: a packet came out that was not expected (addr %0h)", ra); end
        else begin
            if (ra !== ea[et] || (rd & em[et]) !== ed[et]) begin bad = bad + 1; $display("FAIL #%0d: addr %0h data %h, expected %0h %h", et, ra, rd, ea[et], ed[et]); end
            et = et + 1; got = got + 1;
        end
    end

    reg [31:0] x = 32'h2545F491;
    function [31:0] rnd; input dummy; begin x = x ^ (x << 13); x = x ^ (x >> 17); x = x ^ (x << 5); rnd = x; end endfunction
    reg [7:0] pl [0:15]; reg [7:0] c; reg [79:0] exp; integer n, i, p; reg [6:0] adr; reg spoil;
    reg [6:0] addrs [0:11];
    initial begin
        addrs[0]=7'h02; addrs[1]=7'h04; addrs[2]=7'h05; addrs[3]=7'h06; addrs[4]=7'h09; addrs[5]=7'h0B;
        addrs[6]=7'h0C; addrs[7]=7'h0E; addrs[8]=7'h0F; addrs[9]=7'h11; addrs[10]=7'h12; addrs[11]=7'h1E;
        repeat (5) @(posedge clk); reset = 0; repeat (5) @(posedge clk);
        for (p = 0; p < 1200; p = p + 1) begin
            n = 1 + (rnd(0) % 10);
            adr = addrs[rnd(0) % 12];
            spoil = (rnd(0) % 11) == 0;
            exp = 80'd0;
            for (i = 0; i < n; i = i + 1) begin pl[i] = (rnd(0) % 5 == 0) ? 8'h8F : rnd(0); exp = {exp[71:0], pl[i]}; end
            c = crc8(8'hFF, 8'h8F); c = crc8(c, {1'b0, adr}); c = crc8(c, n[7:0]);
            for (i = 0; i < n; i = i + 1) c = crc8(c, pl[i]);
            if (!spoil) begin ea[eh] = adr; ed[eh] = exp; em[eh] = (n == 10) ? {80{1'b1}} : ((80'd1 << (8*n)) - 80'd1); eh = eh + 1; sent = sent + 1; end else corrupt = corrupt + 1;
            sendbyte(8'h8F); sendbyte({1'b0, adr}); sendbyte(n[7:0]);
            for (i = 0; i < n; i = i + 1) sendbyte(pl[i]);
            sendbyte(spoil ? c ^ 8'h01 : c);
        end
        repeat (2000) @(posedge clk);
        $display("sent %0d good packets (+%0d with a bad CRC), received %0d, errors %0d", sent, corrupt, got, bad);
        if (got == sent && bad == 0) $display("TB_UART_PACKET_RX PASS"); else $display("TB_UART_PACKET_RX FAIL");
        $finish;
    end
endmodule
