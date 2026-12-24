`timescale 1ns / 1ps
`default_nettype none

// Toggles the Pano's UART output: a square wave on the pin that the main
// design uses for its serial transmit data, VGA connector signal SDA.
// The green LED blinks about once a second to show that the FPGA is running.

module uart_toggle #(
    parameter integer CLK_HZ = 100000000,   // CLK_OSC
    parameter integer TOGGLE_HZ = 1000      // frequency of the square wave
) (
    input  wire CLK_OSC,
    output wire VGA_SDA,        // UART TXD
    output wire LED_RED,        // the LEDs are active low
    output wire LED_GREEN,
    output wire LED_BLUE
);
    localparam integer HALF_PERIOD = CLK_HZ / TOGGLE_HZ / 2;

    reg [31:0] count = 32'd0;
    reg txd = 1'b1;
    always @(posedge CLK_OSC) begin
        if (count == HALF_PERIOD - 1) begin
            count <= 32'd0;
            txd <= !txd;
        end
        else
            count <= count + 32'd1;
    end
    assign VGA_SDA = txd;

    reg [26:0] blink = 27'd0;   // 2^27 clocks = 1.3 s
    always @(posedge CLK_OSC)
        blink <= blink + 27'd1;
    assign LED_GREEN = !blink[26];
    assign LED_RED = 1'b1;
    assign LED_BLUE = 1'b1;
endmodule
