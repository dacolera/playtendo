// RSP em laco: custo por volta e custo fixo de cada classe de instrucao
// (rsp_bench2.S), e DMA do SP por tamanho. Tempos do proprio RSP pelo
// DPC_CLOCK (ciclos do RCP) e da volta inteira pelo COUNT da CPU.
#include <stdio.h>
#include <string.h>

#include "common.h"

DEFINE_RSP_UCODE(rsp_bench2);

static const char *names[] = {
    "l_nop",
    "l_addu_dep",
    "l_lw_free",
    "l_lw_use",
    "l_lw_nop_use",
    "l_sw",
    "l_sw_lw",
    "l_lqv_free",
    "l_lqv_use",
    "l_lqv_nop_use",
    "l_sqv",
    "l_sqv_lqv",
    "l_vaddc_dep",
    "l_vaddc_dep2",
    "l_vaddc_ind2",
    "l_vaddc_chain2",
    "l_vaddc_nop_chain",
    "l_vaddc_vnop_chain",
    "l_vmudh_dep",
    "l_vmacf_dep",
    "l_vmacf_ind2",
    "l_vand_dep",
    "l_vrcp_use",
    "l_vsar",
    "l_mfc2_free",
    "l_mfc2_use",
    "l_mtc2_free",
    "l_mtc2_use",
    "l_cfc2",
    "l_ctc2",
    "l_dual",
    "l_dual_dep",
    "l_branch_taken",
    "l_branch_not",
    "l_jal",
    "l_mfc0_status",
    "l_mfc0_clock",
    "r_nop_x8",
    "r_nop_x32",
    "r_vaddc_dep_x8",
    "r_vaddc_dep_x32",
    "r_vmacf_dep_x8",
    "r_vmacf_dep_x32",
    "r_lqv_use_x4",
    "r_lqv_use_x16",
    "r_lw_use_x4",
    "r_lw_use_x16",
    "d_rd",
    "d_wr",
};
#define NLOOP 37
#define NREPT 10
#define NT (int)(sizeof names / sizeof names[0])

static uint8_t dram_buf[4096] __attribute__((aligned(16)));

static void run(int t, uint32_t param, uint32_t len, const char *tag) {
    uint32_t lo = ~0u, hi = 0, clo = ~0u, chi = 0;
    for (int r = 0; r < 3; ++r) {
        disable_interrupts();
        // O DMA de 4096 bytes da a volta na DMEM e passa por cima dos
        // parametros: regrava todos a cada medida.
        REG32(0xA4000100) = PhysicalAddr(dram_buf);
        REG32(0xA4000104) = param;
        REG32(0xA4000108) = len;
        REG32(0xA4000000 + 4 * t) = 0;
        HW_SP_PC = (uint32_t)t * 8;
        const uint32_t c0 = C0_COUNT();
        HW_SP_STATUS = 0x1 | 0x4;  // solta, limpa broke
        uint32_t guard = 0;
        while (!(HW_SP_STATUS & 0x1) && ++guard < 2000000) {}
        const uint32_t c = C0_COUNT() - c0;
        HW_SP_STATUS = 0x2;  // para (se o teste nao parou sozinho)
        enable_interrupts();
        const uint32_t v = REG32(0xA4000000 + 4 * t) & 0xFFFFFF;
        if (v < lo) lo = v;
        if (v > hi) hi = v;
        if (c < clo) clo = c;
        if (c > chi) chi = c;
    }
    out_printf("%s,%s,%lu,%lu,%lu,%lu\n", names[t], tag, (unsigned long)lo, (unsigned long)hi, (unsigned long)clo, (unsigned long)chi);
}

void suite_rsp2(void) {
    static const uint32_t voltas[] = {4, 16, 64};
    static const uint32_t lens[] = {8, 16, 32, 64, 128, 256, 512, 1024, 2048, 4096};
    char tag[16];
    rsp_init();
    rsp_load(&rsp_bench2);
    // O DPC_CLOCK le 0 ate o primeiro clear (console e Pandora): zera aqui,
    // porque esta suite pode rodar antes de qualquer lista do RDP.
    DPC[3] = 0x200;
    data_cache_hit_writeback_invalidate(dram_buf, sizeof dram_buf);
    out_begin("rsp2");
    out_printf("test,param,rcp_min,rcp_max,cpu_min,cpu_max\n");
    for (int t = 0; t < NLOOP; ++t)
        for (unsigned k = 0; k < 3; ++k) {
            snprintf(tag, sizeof tag, "n%lu", (unsigned long)voltas[k]);
            run(t, voltas[k], 0, tag);
        }
    out_flush();
    for (int t = NLOOP; t < NLOOP + NREPT; ++t) run(t, 0, 0, "rept");
    for (int t = NLOOP + NREPT; t < NT; ++t)
        for (unsigned k = 0; k < sizeof lens / sizeof lens[0]; ++k) {
            snprintf(tag, sizeof tag, "len%lu", (unsigned long)lens[k]);
            run(t, 0, lens[k] - 1, tag);
        }
    out_end();
}
