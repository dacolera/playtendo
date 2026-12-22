all: rdpreplay.z64
.PHONY: all

BUILD_DIR = build
include $(N64_INST)/include/n64.mk

OBJS = $(BUILD_DIR)/rdpreplay.o

# filesystem/replay.bin vem de mkreplay.py (nao vai para o repositorio).
rdpreplay.z64: N64_ROM_TITLE = "RDP replay"
rdpreplay.z64: $(BUILD_DIR)/rdpreplay.dfs
$(BUILD_DIR)/rdpreplay.dfs: $(wildcard filesystem/*)
$(BUILD_DIR)/rdpreplay.elf: $(OBJS)

clean:
	rm -rf $(BUILD_DIR) *.z64
.PHONY: clean

-include $(wildcard $(BUILD_DIR)/*.d)
