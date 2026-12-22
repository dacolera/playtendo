// Sincronismo e instrumento: calibracao do COUNT, CPU x RSP pela RDRAM
// (quanto o RSP enxerga das escritas da CPU e vice-versa) e a linha do tempo
// do DMA do SP vista pela CPU. Depende do microcodigo carregado por suite_rsp.
#include <string.h>

#include "common.h"

static uint32_t word_buf[4] __attribute__((aligned(16)));

static void count_cal(void) {
    uint32_t hist[8] = {0};
    disable_interrupts();
    for (int i = 0; i < 256; ++i) {
        const uint32_t a = C0_COUNT();
        const uint32_t b = C0_COUNT();
        const uint32_t d = b - a;
        ++hist[d < 7 ? d : 7];
    }
    enable_interrupts();
    for (int d = 0; d < 8; ++d) out_printf("count_cal,delta_%d,%lu\n", d, (unsigned long)hist[d]);
}

static void rsp_go(uint32_t entry) {
    HW_SP_PC = entry * 8;
    HW_SP_STATUS = 0x1 | 0x4;
}

static void sync_read(int run) {
    volatile uint32_t *w = UNCACHED(word_buf);
    w[0] = 0;
    REG32(0xA4000100) = PhysicalAddr(word_buf);  // DRAM_ADDR na DMEM (RSP parado)
    disable_interrupts();
    uint32_t writes = 0;
    const uint32_t c0 = C0_COUNT();
    rsp_go(20);
    while (!(HW_SP_STATUS & 0x1)) {
        w[0] = C0_COUNT() - c0;
        ++writes;
    }
    const uint32_t c1 = C0_COUNT() - c0;
    enable_interrupts();
    uint32_t res[128] __attribute__((aligned(16)));
    for (unsigned q_ = 0; q_ < sizeof res / 4; ++q_) res[q_] = REG32(0xA4000000 + (0x200) + 4 * q_);
    uint32_t dbg[36] __attribute__((aligned(16)));
    for (unsigned q_ = 0; q_ < sizeof dbg / 4; ++q_) dbg[q_] = REG32(0xA4000000 + (0x100) + 4 * q_);
    out_printf("sync_read,run%d,cpu_writes,%lu,total_ticks,%lu,dram_addr,%08lX,dmem_addr,%08lX,dmem180,%08lX,%08lX,rdram,%08lX\n",
               run, (unsigned long)writes, (unsigned long)c1, (unsigned long)PhysicalAddr(word_buf), (unsigned long)dbg[0],
               (unsigned long)dbg[32], (unsigned long)dbg[33], (unsigned long)w[0]);
    for (int i = 0; i < 32; ++i)
        out_printf("sync_read,run%d,%d,seen_ticks,%lu,rsp_clock,%lu\n", run, i, (unsigned long)res[i],
                   (unsigned long)(res[64 + i] & 0xFFFFFF));
}

static void sync_write(int run) {
    volatile uint32_t *w = UNCACHED(word_buf);
    w[0] = 0;
    REG32(0xA4000100) = PhysicalAddr(word_buf);  // DRAM_ADDR na DMEM (RSP parado)
    uint32_t t[40], v[40], n = 0, last = 0;
    disable_interrupts();
    const uint32_t c0 = C0_COUNT();
    rsp_go(21);
    for (;;) {
        const uint32_t x = w[0];
        const uint32_t now = C0_COUNT() - c0;
        if (x != last && n < 40) t[n] = now, v[n++] = x, last = x;
        if ((HW_SP_STATUS & 0x1) && x == 128) break;
        if (now > 4687500) break;
    }
    enable_interrupts();
    uint32_t res[128] __attribute__((aligned(16)));
    for (unsigned q_ = 0; q_ < sizeof res / 4; ++q_) res[q_] = REG32(0xA4000000 + (0x200) + 4 * q_);
    for (uint32_t i = 0; i < n; ++i)
        out_printf("sync_write,run%d,cpu_saw,%lu,value,%lu\n", run, (unsigned long)t[i], (unsigned long)v[i]);
    for (int i = 0; i < 32; ++i)
        out_printf("sync_write,run%d,%d,rsp_value,%lu,rsp_clock,%lu\n", run, i, (unsigned long)res[i],
                   (unsigned long)(res[64 + i] & 0xFFFFFF));
}

// DMA do SP visto pela CPU: amostra os registros e grava cada mudanca.
static uint8_t dma_src[8192] __attribute__((aligned(16)));

static void dma_timeline(const char *name, uint32_t mem, uint32_t dram, uint32_t len_reg, int write, int twice) {
    uint32_t t[48], ma[48], da[48], ln[48], st[48], n = 0;
    uint32_t pm = ~0u, pd = ~0u, pl = ~0u, ps = ~0u;
    while (HW_SP_STATUS & 0x1C) {}
    disable_interrupts();
    HW_SP_MEM = mem;
    HW_SP_DRAM = dram;
    const uint32_t c0 = C0_COUNT();
    if (write) HW_SP_WR = len_reg;
    else HW_SP_RD = len_reg;
    if (twice) {
        HW_SP_MEM = mem + 0x800;
        HW_SP_DRAM = dram + 0x800;
        if (write) HW_SP_WR = len_reg;
        else HW_SP_RD = len_reg;
    }
    for (;;) {
        const uint32_t now = C0_COUNT() - c0;
        const uint32_t m = HW_SP_MEM, d = HW_SP_DRAM, l = write ? HW_SP_WR : HW_SP_RD, s = HW_SP_STATUS & 0x1C;
        if ((m != pm || d != pd || l != pl || s != ps) && n < 48) {
            t[n] = now, ma[n] = m, da[n] = d, ln[n] = l, st[n++] = s;
            pm = m, pd = d, pl = l, ps = s;
        }
        if (!(s & 0x1C) || now > 100000) break;
    }
    enable_interrupts();
    for (uint32_t i = 0; i < n; ++i)
        out_printf("dma,%s,%lu,mem,%08lX,dram,%08lX,len,%08lX,status,%02lX\n", name, (unsigned long)t[i], (unsigned long)ma[i],
                   (unsigned long)da[i], (unsigned long)ln[i], (unsigned long)st[i]);
}

void suite_sync(void) {
    out_begin("sync");
    out_printf("kind,a,b,c,d,e,f,g,h,i,j\n");
    count_cal();
    for (int r = 0; r < 3; ++r) sync_read(r);
    for (int r = 0; r < 3; ++r) sync_write(r);
    data_cache_hit_writeback_invalidate(dma_src, sizeof dma_src);
    const uint32_t a = PhysicalAddr(dma_src);
    dma_timeline("rd 8", 0x400, a, 7, 0, 0);
    dma_timeline("rd 64", 0x400, a, 63, 0, 0);
    dma_timeline("rd 4K", 0x000, a, 4095, 0, 0);
    dma_timeline("wr 4K", 0x000, a, 4095, 1, 0);
    dma_timeline("rd 3x64 skip8", 0x400, a, 63 | (2 << 12) | (8 << 20), 0, 0);
    dma_timeline("rd 64 mis4", 0x404, a + 4, 63, 0, 0);
    dma_timeline("rd 1K x2", 0x000, a, 1023, 0, 1);
    out_end();
}
