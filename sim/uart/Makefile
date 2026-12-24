# Simulation of the UART (fpga/simple_uart.v).  Needs Icarus Verilog.
#
#   make test

FPGA := ../../fpga
RTL  := tb.v $(FPGA)/simple_uart.v

test: build/tb.vvp
	@vvp -n build/tb.vvp | tee build/result.txt
	@! grep -q FAIL build/result.txt

build:
	mkdir -p build

build/tb.vvp: $(RTL) | build
	iverilog -g2005 -o $@ $(RTL)

clean:
	rm -rf build

.PHONY: test clean
