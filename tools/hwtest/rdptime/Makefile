all: rdptime.z64
.PHONY: all

BUILD_DIR = build
include $(N64_INST)/include/n64.mk

OBJS = $(BUILD_DIR)/rdptime.o

rdptime.z64: N64_ROM_TITLE = "RDP timing"
$(BUILD_DIR)/rdptime.elf: $(OBJS)

clean:
	rm -rf $(BUILD_DIR) *.z64
.PHONY: clean

-include $(wildcard $(BUILD_DIR)/*.d)
