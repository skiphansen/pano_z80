# make        build the bitstream (needs Xilinx ISE 14.7)
# make sim    run the test bench (needs Icarus Verilog)
# make load   load the bitstream into the FPGA over JTAG; the flash is not
#             touched, so a power cycle brings the installed design back

XC3SPROG_OPTS := -c jtaghs2 -v
PART := xc3s1600e-fg320-5
TOP := uart_toggle
B := build

all: $(B)/$(TOP).bit

$(B)/$(TOP).bit: $(TOP).v $(TOP).ucf Makefile
	mkdir -p $(B)
	echo 'verilog work "../$(TOP).v"' > $(B)/$(TOP).prj
	echo 'run -ifn $(TOP).prj -ifmt mixed -top $(TOP) -ofn $(TOP) -ofmt NGC -p $(PART)' > $(B)/$(TOP).xst
	cd $(B) && xst -ifn $(TOP).xst
	cd $(B) && ngdbuild -p $(PART) -uc ../$(TOP).ucf $(TOP).ngc $(TOP).ngd
	cd $(B) && map -w -p $(PART) -o $(TOP)_map.ncd $(TOP).ngd $(TOP).pcf
	cd $(B) && par -w $(TOP)_map.ncd $(TOP).ncd $(TOP).pcf
	cd $(B) && trce -v 3 $(TOP).ncd $(TOP).pcf -o $(TOP).twr
	cd $(B) && bitgen -w -g StartUpClk:JtagClk $(TOP).ncd $(TOP).bit $(TOP).pcf

sim:
	mkdir -p $(B)
	iverilog -Wall -o $(B)/tb.vvp $(TOP)_tb.v $(TOP).v
	vvp -n $(B)/tb.vvp | tee $(B)/sim.log
	@grep -q PASS $(B)/sim.log

load: $(B)/$(TOP).bit
	xc3sprog $(XC3SPROG_OPTS) $<

clean:
	rm -rf $(B)

.PHONY: all sim load clean
