# You may need to change this to match your JTAG adapter
XC3SPROG_OPTS := -c jtaghs2 -v

.PHONY: help clean fw fpga prog_fpga prog_fw prog_all reload update

ifeq ($(TOPDIR),)
TOPDIR := $(CURDIR)
endif

FW_DIR := $(TOPDIR)/fw/firmware
FPGA_WORK_DIR := $(TOPDIR)/xilinx/work

XC3SPROG := xc3sprog
XC3SPROG_BIT_FILE := $(TOPDIR)/fpga/xc3sprog/pano_g1.bit
BIT_FILE := $(FPGA_WORK_DIR)/pano_top.bit
FW_BIN := $(FW_DIR)/firmware.bin
MCS_FILE := $(TOPDIR)/xilinx/pano_z80.mcs

help:
	@echo "usage:"
	@echo "  make clean"
	@echo "  make fw"
	@echo "  make fpga"
	@echo "  make all"
	@echo "  make prog_all"
	@echo "  make prog_fpga"
	@echo "  make prog_fw"
	@echo "  make reload"

clean:
	make -C $(FW_DIR) clean
	rm -rf $(FPGA_WORK_DIR)/*

$(BIT_FILE):
	(cd xilinx; xtclsh build.tcl)

$(FW_BIN):
	make -C $(FW_DIR)

fpga: $(BIT_FILE)

fw: $(FW_BIN)

all: $(FW_BIN) $(BIT_FILE)

prog_fpga: $(BIT_FILE)
	$(XC3SPROG) $(XC3SPROG_OPTS) -I$(XC3SPROG_BIT_FILE) $(BIT_FILE):W:0:BIT

prog_fw: $(FW_BIN)
	$(XC3SPROG) $(XC3SPROG_OPTS) -I$(XC3SPROG_BIT_FILE) $(FW_BIN):W:786432:BIN

prog_all:
	make prog_fpga
	make prog_fw

reload:
	$(XC3SPROG) $(XC3SPROG_OPTS) $(BIT_FILE)

# Combined bitstream + firmware image for the USB updater: copy PANOUPD.BIN to
# the root of the USB drive and choose "Update" in the setup menu (F12).
UPDATE_IMG := $(TOPDIR)/PANOUPD.BIN

update: $(FW_BIN) $(BIT_FILE)
	python3 $(TOPDIR)/tools/mkupdate.py -o $(UPDATE_IMG) --bit $(BIT_FILE) --fw $(FW_BIN)


