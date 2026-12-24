`timescale 1ns / 1ps
`default_nettype none

// Checks that VGA_SDA toggles every 0.5 ms (1 kHz) at the default settings.
module uart_toggle_tb;
    reg clk = 1'b0;
    always #5 clk = !clk;       // 100 MHz
    wire txd;
    uart_toggle dut(.CLK_OSC(clk), .VGA_SDA(txd),
                    .LED_RED(), .LED_GREEN(), .LED_BLUE());

    integer i;
    realtime last;
    initial begin
        @(txd) last = $realtime;
        for (i = 0; i < 6; i = i + 1) begin
            @(txd);
            if ($realtime - last != 500000.0) begin
                $display("FAIL: %0t ns between edges, expected 500000", $realtime - last);
                $finish;
            end
            last = $realtime;
        end
        $display("PASS: output toggles every 0.5 ms");
        $finish;
    end
    initial #10000000 begin
        $display("FAIL: timeout");
        $finish;
    end
endmodule
