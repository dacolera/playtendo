all: hwsuite.z64
.PHONY: all

BUILD_DIR = build
include $(N64_INST)/include/n64.mk

OBJS = $(BUILD_DIR)/main.o $(BUILD_DIR)/s_rdp.o $(BUILD_DIR)/s_replay.o $(BUILD_DIR)/s_mem.o \
       $(BUILD_DIR)/s_cpu.o $(BUILD_DIR)/s_cpu2.o $(BUILD_DIR)/s_batch8.o $(BUILD_DIR)/s_batch9.o $(BUILD_DIR)/s_batch10.o $(BUILD_DIR)/s_rsp2.o $(BUILD_DIR)/rsp_bench2.o $(BUILD_DIR)/s_rsp.o $(BUILD_DIR)/s_io.o $(BUILD_DIR)/s_sync.o $(BUILD_DIR)/rsp_bench.o $(BUILD_DIR)/rsp_dmem.o $(BUILD_DIR)/rsp_rate.o $(BUILD_DIR)/rsp_xdma.o $(BUILD_DIR)/rsp_ring.o

# filesystem/rp/*.bin e filesystem/rp/index.txt vem de pack.sh (quadros de
# jogos: nao vao para o repositorio).
hwsuite.z64: N64_ROM_TITLE = "playtendo hwsuite"
hwsuite.z64: $(BUILD_DIR)/hwsuite.dfs
$(BUILD_DIR)/hwsuite.dfs: $(wildcard filesystem/rp/*)
$(BUILD_DIR)/hwsuite.elf: $(OBJS)

clean:
	rm -rf $(BUILD_DIR) *.z64
.PHONY: clean

-include $(wildcard $(BUILD_DIR)/*.d)
