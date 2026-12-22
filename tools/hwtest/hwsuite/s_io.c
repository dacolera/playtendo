// VI, AI, PI e SI: tempos em ticks do COUNT (46,875 MHz).
#include <string.h>

#include "common.h"

static void wait_vline(uint32_t line) {
    while ((VI_REG(4) & 0x3FE) != line) {}
}

static void vi_suite(const char *mode) {
    // Quadro: de V_CURRENT 2 a V_CURRENT 2, 30 vezes.
    disable_interrupts();
    wait_vline(2);
    while ((VI_REG(4) & 0x3FE) == 2) {}
    wait_vline(2);
    const uint32_t c0 = C0_COUNT();
    for (int i = 0; i < 30; ++i) {
        while ((VI_REG(4) & 0x3FE) == 2) {}
        wait_vline(2);
    }
    const uint32_t field30 = C0_COUNT() - c0;
    // Linhas: de 100 a 200 (meias linhas; o V_CURRENT anda de 2 em 2).
    wait_vline(100);
    const uint32_t l0 = C0_COUNT();
    wait_vline(200);
    const uint32_t lines = C0_COUNT() - l0;
    // Campo: o bit 0 do V_CURRENT em modo entrelacado, 4 amostras.
    uint32_t fields = 0;
    for (int i = 0; i < 4; ++i) {
        wait_vline(20);
        fields = (fields << 1) | (VI_REG(4) & 1);
        while ((VI_REG(4) & 0x3FE) == 20) {}
    }
    enable_interrupts();
    out_printf("vi,%s,ticks_30_fields,%lu\n", mode, (unsigned long)field30);
    out_printf("vi,%s,ticks_vcur_100_200,%lu\n", mode, (unsigned long)lines);
    out_printf("vi,%s,field_bits,%lX\n", mode, (unsigned long)fields);
    for (int r = 0; r < 14; ++r) out_printf("vi,%s,reg%d,%08lX\n", mode, r, (unsigned long)VI_REG(r));
}

static uint8_t ai_buf[8192] __attribute__((aligned(16)));

static void ai_suite(void) {
    memset(ai_buf, 0, sizeof ai_buf);
    data_cache_hit_writeback(ai_buf, sizeof ai_buf);
    static const uint32_t rates[3] = {1520, 1104, 2208};  // ~32 kHz, ~44,1 kHz, ~22 kHz (clock NTSC 48,68 MHz)
    for (int r = 0; r < 3; ++r) {
        disable_interrupts();
        AI_REG(4) = rates[r];
        AI_REG(5) = 15;
        AI_REG(2) = 1;
        AI_REG(3) = 0;  // limpa a interrupcao do AI
        // Duas DMAs de 4 KB: a segunda espera na fila (AI_STATUS cheio).
        AI_REG(0) = PhysicalAddr(ai_buf);
        const uint32_t c0 = C0_COUNT();
        AI_REG(1) = 4096;
        const uint32_t st1 = AI_REG(3);
        AI_REG(0) = PhysicalAddr(ai_buf) + 4096;
        AI_REG(1) = 4096;
        const uint32_t st2 = AI_REG(3);
        const uint32_t len0 = AI_REG(1);
        // Momentos em que o AI_LEN muda (as 8 primeiras mudancas) e o fim
        // da primeira DMA (interrupcao do AI no MI).
        uint32_t chg_t[8], chg_v[8], nchg = 0, last = AI_REG(1), t_irq = 0, t_end = 0;
        for (;;) {
            const uint32_t v = AI_REG(1), now = C0_COUNT() - c0;
            if (v != last && nchg < 8) chg_t[nchg] = now, chg_v[nchg++] = v;
            last = v;
            if (!t_irq && (HW_MI_INTR & 0x4)) {
                t_irq = now;
                AI_REG(3) = 0;
            }
            if (!(AI_REG(3) & 0x40000000)) {  // nem ocupado
                t_end = now;
                break;
            }
            if (now > 46875000) break;
        }
        enable_interrupts();
        out_printf("ai,%lu,status_after_1,%08lX\n", (unsigned long)rates[r], (unsigned long)st1);
        out_printf("ai,%lu,status_after_2,%08lX\n", (unsigned long)rates[r], (unsigned long)st2);
        out_printf("ai,%lu,len_after_2,%lu\n", (unsigned long)rates[r], (unsigned long)len0);
        out_printf("ai,%lu,ticks_first_irq,%lu\n", (unsigned long)rates[r], (unsigned long)t_irq);
        out_printf("ai,%lu,ticks_not_busy,%lu\n", (unsigned long)rates[r], (unsigned long)t_end);
        for (uint32_t i = 0; i < nchg; ++i)
            out_printf("ai,%lu,len_change_%lu,%lu,%lu\n", (unsigned long)rates[r], (unsigned long)i, (unsigned long)chg_t[i],
                       (unsigned long)chg_v[i]);
    }
    AI_REG(2) = 0;
}

static uint8_t pi_buf[65536 + 16] __attribute__((aligned(16)));

static void pi_suite(void) {
    for (int r = 5; r <= 12; ++r) out_printf("pi,reg%d,%08lX\n", r, (unsigned long)PI_REG(r));
    static const uint32_t sizes[6] = {2, 8, 128, 1024, 8192, 65536};
    for (int s = 0; s < 6; ++s) {
        uint32_t lo = ~0u;
        for (int k = 0; k < 3; ++k) {
            data_cache_hit_writeback_invalidate(pi_buf, sizeof pi_buf);
            disable_interrupts();
            while (PI_REG(4) & 3) {}
            PI_REG(0) = PhysicalAddr(pi_buf);
            PI_REG(1) = 0x10001000;
            const uint32_t c0 = C0_COUNT();
            PI_REG(3) = sizes[s] - 1;
            while (PI_REG(4) & 3) {}
            const uint32_t c = C0_COUNT() - c0;
            PI_REG(4) = 2;
            enable_interrupts();
            if (c < lo) lo = c;
        }
        out_printf("pi,dma_%lu,%lu\n", (unsigned long)sizes[s], (unsigned long)lo);
    }
    // Leitura direta do cartucho (32 bits, sem cache), 64 vezes.
    disable_interrupts();
    volatile uint32_t *cart = (volatile uint32_t *)0xB0001000;
    uint32_t s = 0;
    const uint32_t c0 = C0_COUNT();
    for (int i = 0; i < 64; ++i) s += cart[i];
    const uint32_t c = C0_COUNT() - c0;
    enable_interrupts();
    out_printf("pi,cart_read32_x64,%lu\n", (unsigned long)c + (s & 0));
}

static uint64_t si_buf[8] __attribute__((aligned(16)));

static void si_suite(void) {
    // Bloco do PIF: le os botoes da porta 1 e termina.
    uint8_t blk[64] = {0xFF, 0x01, 0x04, 0x01, 0xFF, 0xFF, 0xFF, 0xFF, 0xFE};
    blk[63] = 0x01;
    for (int k = 0; k < 3; ++k) {
        memcpy(si_buf, blk, 64);
        data_cache_hit_writeback_invalidate(si_buf, 64);
        disable_interrupts();
        while (SI_REG(6) & 3) {}
        SI_REG(0) = PhysicalAddr(si_buf);
        uint32_t c0 = C0_COUNT();
        SI_REG(4) = 0x1FC007C0;  // escrita de 64 bytes na PIF RAM
        while (SI_REG(6) & 3) {}
        const uint32_t tw = C0_COUNT() - c0;
        SI_REG(6) = 0;
        SI_REG(0) = PhysicalAddr(si_buf);
        c0 = C0_COUNT();
        SI_REG(1) = 0x1FC007C0;  // leitura de 64 bytes da PIF RAM
        while (SI_REG(6) & 3) {}
        const uint32_t tr = C0_COUNT() - c0;
        SI_REG(6) = 0;
        enable_interrupts();
        data_cache_hit_invalidate(si_buf, 64);
        const uint8_t *b = (const uint8_t *)si_buf;
        out_printf("si,run%d,write_ticks,%lu,read_ticks,%lu,resp,%02X%02X%02X%02X%02X%02X%02X%02X\n", k, (unsigned long)tw,
                   (unsigned long)tr, b[0], b[1], b[2], b[3], b[4], b[5], b[6], b[7]);
    }
}

void suite_io(void) {
    out_begin("io");
    out_printf("unit,mode,key,value\n");
    vi_suite("320x240");
    display_close();
    display_init(RESOLUTION_640x480, DEPTH_16_BPP, 2, GAMMA_NONE, FILTERS_RESAMPLE);
    display_show(display_get());
    vi_suite("640x480i");
    display_close();
    display_init(RESOLUTION_320x240, DEPTH_16_BPP, 2, GAMMA_NONE, FILTERS_DISABLED);
    ai_suite();
    pi_suite();
    si_suite();
    out_end();
}
