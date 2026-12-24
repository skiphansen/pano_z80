`timescale 1ns / 1ps

// Test bench for simple_uart: receiver, FIFO, bus handshake, transmitter
module tb;
    reg clk = 0; always #20 clk = !clk;     // 25 MHz
    reg rst = 1;
    reg rxd_drv = 1, loop = 0;
    reg wstrb = 0, rstrb = 0;
    reg [7:0] dat = 0;
    wire ready, rready, txd;
    wire [8:0] rdat;
    simple_uart dut(.clk(clk), .rst(rst), .wstrb(wstrb), .ready(ready),
        .dat(dat), .txd(txd), .rstrb(rstrb), .rready(rready), .rdat(rdat),
        .rxd(loop ? txd : rxd_drv));

    integer i, errors = 0;
    real bit_ns = 1085.07;

    task send(input [7:0] c, input stop);
        integer k;
        begin
            rxd_drv = 0; #(bit_ns);
            for (k = 0; k < 8; k = k + 1) begin rxd_drv = c[k]; #(bit_ns); end
            rxd_drv = stop; #(bit_ns);
            rxd_drv = 1;
        end
    endtask

    // as the CPU does it: the strobe is held until ready, then drops
    task read(input [8:0] expected);
        reg [8:0] got;
        begin
            @(posedge clk) #1 rstrb = 1;
            @(posedge clk); while (!rready) @(posedge clk);
            got = rdat;
            #1 rstrb = 0;
            if (got !== expected) begin
                errors = errors + 1;
                $display("FAIL: read %h, expected %h at %0t", got, expected, $time);
            end
            repeat (2) @(posedge clk);
        end
    endtask

    task write(input [7:0] c);
        begin
            @(posedge clk) #1 dat = c; wstrb = 1;
            @(posedge clk); while (!ready) @(posedge clk);
            #1 wstrb = 0;
            repeat (2) @(posedge clk);
        end
    endtask

    initial begin
        repeat (5) @(posedge clk); #1 rst = 0;
        repeat (500) @(posedge clk);
        read(9'h000);                               // nothing received
        if (txd !== 1) begin errors = errors + 1; $display("FAIL: a read transmits"); end
        send(8'h55, 1); send(8'hA3, 1); send(8'h00, 1); send(8'hFF, 1);
        read(9'h155); read(9'h1A3); read(9'h100); read(9'h1FF); read(9'h000);
        $display("receive done");
        bit_ns = 1085.07 * 1.03; send(8'h96, 1); send(8'h69, 1); #20000;
        bit_ns = 1085.07 * 0.97; send(8'hC5, 1); send(8'h3A, 1); #20000;
        bit_ns = 1085.07;
        read(9'h196); read(9'h169); read(9'h1C5); read(9'h13A);
        $display("+-3%% baud rate done");
        rxd_drv = 0; #200 rxd_drv = 1; #100000;     // glitch
        send(8'h12, 0); #20000;                     // no stop bit
        read(9'h000);
        send(8'h34, 1); read(9'h134);
        $display("glitch and framing error done");
        for (i = 0; i < 18; i = i + 1) send(8'h40 + i, 1);
        for (i = 0; i < 16; i = i + 1) read(9'h140 + i);
        read(9'h000);
        $display("FIFO overflow done");
        loop = 1;
        write(8'h5A); write(8'hC3); #20000;
        read(9'h15A); read(9'h1C3); read(9'h000);
        $display("transmit loopback done");
        if (errors == 0) $display("PASS");
        $finish;
    end
    initial #20000000 begin $display("FAIL: timeout"); $finish; end
endmodule
