// RSP: microbenchmarks (rsp_bench.S). Cada teste mede no proprio RSP pelo
// DPC_CLOCK (ciclos do RCP) e a CPU mede a volta inteira pelo COUNT.
#include <string.h>

#include "common.h"

DEFINE_RSP_UCODE(rsp_bench);

static const char *names[] = {
    "empty", "nop x32", "addu dep x32", "addu ind x32", "lw use x16", "lw free x16", "vaddc dep x32",
    "vaddc ind x32", "vmudh dep x32", "lqv use x16", "addu+vaddc x16", "branch taken x16", "mfc2 use x16",
    "vrcp+vaddc dep x16", "dma rd 4K", "dma wr 4K", "dma rd 8B x16", "sqv lqv x16", "vmacf dep x32", "vmudh+vsar x16",
};
#define NT (int)(sizeof names / sizeof names[0])

static uint8_t dram_buf[4096] __attribute__((aligned(16)));

void suite_rsp(void) {
    rsp_init();
    rsp_load(&rsp_bench);
    const uint32_t a = PhysicalAddr(dram_buf);
    data_cache_hit_writeback_invalidate(dram_buf, sizeof dram_buf);
    // DRAM_ADDR fica logo depois de RESULTS (0x100 bytes).
    REG32(0xA4000100) = a;  // DRAM_ADDR na DMEM (RSP parado)
    out_begin("rsp");
    out_printf("test,rcp_min,rcp_max,cpu_min,cpu_max\n");
    for (int t = 0; t < NT; ++t) {
        uint32_t lo = ~0u, hi = 0, clo = ~0u, chi = 0;
        for (int r = 0; r < 3; ++r) {
            disable_interrupts();
            HW_SP_PC = (uint32_t)t * 8;
            const uint32_t c0 = C0_COUNT();
            HW_SP_STATUS = 0x1 | 0x4;  // solta, limpa broke
            while (!(HW_SP_STATUS & 0x1)) {}
            const uint32_t c = C0_COUNT() - c0;
            enable_interrupts();
            uint32_t res[64] __attribute__((aligned(16)));
            for (unsigned q_ = 0; q_ < sizeof res / 4; ++q_) res[q_] = REG32(0xA4000000 + (0) + 4 * q_);
            const uint32_t v = res[t] & 0xFFFFFF;
            if (v < lo) lo = v;
            if (v > hi) hi = v;
            if (c < clo) clo = c;
            if (c > chi) chi = c;
        }
        out_printf("%s,%lu,%lu,%lu,%lu\n", names[t], (unsigned long)lo, (unsigned long)hi, (unsigned long)clo,
                   (unsigned long)chi);
    }
    out_end();
}
