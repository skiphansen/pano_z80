# uart_toggle

A minimal design for the first generation Pano. It puts a 1 kHz, 3.3 V square
wave on the pin that the main design uses as its UART output (FPGA pin G3, the
VGA connector's SDA signal, normally pin 12). The green LED blinks about once
a second to show that the FPGA is running.

    make sim     # simulate (Icarus Verilog)
    make         # build build/uart_toggle.bit (Xilinx ISE 14.7)
    make load    # load it into the FPGA over JTAG

`make load` does not touch the flash: power cycle the Pano to return to the
installed design. Set `XC3SPROG_OPTS` in the Makefile to match your JTAG cable.

To change the frequency, change `TOGGLE_HZ` in `uart_toggle.v`; the test bench
checks for the default of 1 kHz. This is a plain square wave, not serial data,
so look at it with an oscilloscope or logic analyzer, not a terminal program.
