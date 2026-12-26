// hwsuite: roda todas as baterias em sequencia (ver common.h).
#include <stdarg.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

#include "common.h"

uint64_t *cl;
int cn;
uint32_t bank_base = 0x200000, addr_c = 0x200000, addr_zs = 0x260000, addr_zo = 0x300000, addr_tex = 0x2A0000;

// ---------------------------------------------------------------- saida

static int sd_ok;
int run_no = 1;
static FILE *sd_f;
static char sd_path[64];
#if __has_include("only_batch8.h") || __has_include("only_batch8b.h") || __has_include("only_batch8d.h") || __has_include("only_batch9.h")
#define RAM_CSV_KB 640
#elif __has_include("only_batch10b.h")
#define RAM_CSV_KB 768
#else
#define RAM_CSV_KB 192
#endif
static char ram_csv[RAM_CSV_KB * 1024] __attribute__((aligned(16)));
static size_t ram_len;

static void ram_put(const char *s, size_t n) {
    if (ram_len + n + 1 >= sizeof ram_csv) return;
    memcpy(ram_csv + ram_len, s, n);
    ram_len += n;
    ram_csv[ram_len] = 0;
}

void out_begin(const char *name) {
    char path[64];
    snprintf(path, sizeof path, "@@PTHW %s@@\n", name);
    ram_put(path, strlen(path));
    sd_f = NULL;
    if (sd_ok) {
        snprintf(sd_path, sizeof sd_path, "sd:/pthw%d_%s.csv", run_no, name);
        sd_f = fopen(sd_path, "w");
    }
}

void out_printf(const char *fmt, ...) {
    char line[512];
    va_list ap;
    va_start(ap, fmt);
    const int n = vsnprintf(line, sizeof line, fmt, ap);
    va_end(ap);
    if (n <= 0) return;
    ram_put(line, (size_t)n < sizeof line ? (size_t)n : sizeof line - 1);
    if (sd_f) fputs(line, sd_f);
}

// Fecha e reabre o arquivo: so o fflush nao atualiza o tamanho no diretorio
// (no console, uma bateria que parou depois de varios out_flush deixou o CSV
// com 0 bytes).
void out_flush(void) {
    if (!sd_f) return;
    fclose(sd_f);
    sd_f = fopen(sd_path, "a");
}

void log_step(const char *fmt, ...) {
    if (!sd_ok) return;
    char line[160], path[40];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(line, sizeof line, fmt, ap);
    va_end(ap);
    snprintf(path, sizeof path, "sd:/pthw%d_log.txt", run_no);
    FILE *f = fopen(path, "a");
    if (!f) return;
    fprintf(f, "%s heap=%08lX\n", line, (unsigned long)PhysicalAddr(sbrk(0)));
    fclose(f);
}

void out_end(void) {
    ram_put("@@END@@\n", 8);
    data_cache_hit_writeback(ram_csv, sizeof ram_csv);
    if (sd_f) fclose(sd_f);
    sd_f = NULL;
}

// ---------------------------------------------------------------- tela

static char lines[24][48];
static int nlines;

void status(const char *fmt, ...) {
    if (nlines == 24) {
        memmove(lines, lines[1], sizeof lines[0] * 23);
        nlines = 23;
    }
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(lines[nlines++], sizeof lines[0], fmt, ap);
    va_end(ap);
    surface_t *s = display_get();
    graphics_fill_screen(s, 0);
    graphics_set_color(graphics_make_color(255, 255, 255, 255), 0);
    for (int i = 0; i < nlines; ++i) graphics_draw_text(s, 8, 8 + i * 9, lines[i]);
    display_show(s);
}

// ---------------------------------------------------------------- RDP

static uint32_t t_c0;

void rdp_start(void) {
    put(0x29ull << 56);  // SYNC_FULL
    disable_interrupts();
    HW_MI_MODE = 0x800;
    DPC[3] = 0x1 | 0x4 | 0x10 | 0x40 | 0x80 | 0x100 | 0x200;
    const uint32_t a = PhysicalAddr(cl);
    t_c0 = C0_COUNT();
    DPC[0] = a;
    DPC[1] = a + (uint32_t)cn * 8;
}

meas_t rdp_wait(void) {
    meas_t m = {0};
    uint32_t t = 0;
    while (!(HW_MI_INTR & 0x20))
        if (++t > 40000000) break;
    const uint32_t c1 = C0_COUNT();
    m.clock = DPC[4] & 0xFFFFFF;
    m.cmd = DPC[5] & 0xFFFFFF;
    m.pipe = DPC[6] & 0xFFFFFF;
    m.tmem = DPC[7] & 0xFFFFFF;
    m.cpu = c1 - t_c0;
    m.ok = t <= 40000000;
    HW_MI_MODE = 0x800;
    enable_interrupts();
    cn = 0;
    return m;
}

meas_t rdp_run(void) {
    rdp_start();
    return rdp_wait();
}

// ---------------------------------------------------------------- main

int main(void) {
    debug_init(DEBUG_FEATURE_LOG_EMU);
    display_init(RESOLUTION_320x240, DEPTH_16_BPP, 2, GAMMA_NONE, FILTERS_DISABLED);
    dfs_init(DFS_DEFAULT_LOCATION);
    cl = malloc_uncached_aligned(64, 24576 * 8);
    status("hwsuite v2  ram %d KB", get_memory_size() >> 10);
    sd_ok = debug_init_sdfs("sd:/", -1);
    if (sd_ok) {
        // Cada execucao grava pthw<N>_*: a primeira com o console frio, a
        // segunda depois de uns minutos ligado.
        for (run_no = 1; run_no < 9; ++run_no) {
            char p[40];
            snprintf(p, sizeof p, "sd:/pthw%d_info.csv", run_no);
            FILE *f = fopen(p, "r");
            if (!f) break;
            fclose(f);
        }
    }
    status("cartao SD: %s, execucao %d", sd_ok ? "ok" : "nao (so RAM)", run_no);
    out_begin("info");
    out_printf("key,value\nversion,2\nrun,%d\nram,%d\nheap_end,%08lX\nsd,%d\n", run_no, get_memory_size(),
               (unsigned long)PhysicalAddr(sbrk(0)), sd_ok);
    // Tipo de TV (0 PAL, 1 NTSC, 2 MPAL) e tipo de reset que o boot deixou.
    out_printf("tv_type,%lu\nreset_type,%lu\ncount_at_main,%lu\n", (unsigned long)REG32(0x80000300),
               (unsigned long)REG32(0x8000030C), (unsigned long)C0_COUNT());
    out_end();
#if __has_include("only_batch10a.h")
    // Lote 10, ROM A: cenas de jogos repetidas em trechos (precisa da RAM
    // livre para as cenas, por isso fica numa ROM propria).
    status("lote 10a: cuts");
    suite_cuts();
    status("FIM (execucao %d). pode desligar.", run_no);
    for (;;) {}
#endif
#if __has_include("only_batch10b.h")
    // Lote 10, ROM B: posicao na linha do video nos modos ja rodados no
    // console, triangulo sombreado, sobras do barramento e, por ultimo, os
    // modos de video novos (escalas e 32 bits).
    status("lote 10b: vipos, shade, cpu5, vipos2");
    suite_vipos();
    suite_shade();
    suite_cpu5();
    suite_vipos2();
    status("FIM (execucao %d). pode desligar.", run_no);
    for (;;) {}
#endif
#if __has_include("only_batch9.h")
    // Lote 9: primeiro o que usa codigo ja rodado no console (tempo por volta
    // e fila de escritas), depois o RSP, o codigo sem cache e por ultimo o
    // cpu4, que termina com os operandos de risco da FPU.
    status("lote 9: cop0, trace2, wq, rsp3, ucode, cpu4");
    suite_cop0();
    suite_trace2();
    suite_wq();
    suite_rsp3();
    suite_ucode();
    suite_cpu4();
    status("FIM (execucao %d). pode desligar.", run_no);
    for (;;) {}
#endif
#if __has_include("only_batch8d.h")
    // So o cpu3 sem os acessos de 64 bits a DMEM (no console o primeiro, dld,
    // para a CPU: execucao 31).
    status("lote 8d: cpu3 sem 64 bits na DMEM");
    suite_cpu3();
    status("FIM (execucao %d). pode desligar.", run_no);
    for (;;) {}
#endif
#if __has_include("only_batch8b.h")
    // O que faltou do lote 8: no console o cpu3 parou nos primeiros testes.
    // Agora o cpuvirdp vem antes e os testes de risco do cpu3 no fim.
    status("lote 8b: cpuvirdp, wgap, cpu3");
    rdp_reset();
    suite_cpuvirdp();
    suite_wgap();
    suite_cpu3();
    status("FIM (execucao %d). pode desligar.", run_no);
    for (;;) {}
#endif
#if __has_include("only_batch8.h")
    // A CPU contra o VI primeiro (codigo que ja rodou no console, so com mais
    // modos), depois o tempo acesso a acesso, as sequencias de escrita e por
    // ultimo a CPU com o RDP ocupado.
    status("lote 8: cpuvi2, cpuvit, cpu3, cpuvirdp");
    suite_cpuvi2();
    suite_cpuvit();
    suite_cpu3();
    rdp_reset();
    suite_cpuvirdp();
    status("FIM (execucao %d). pode desligar.", run_no);
    for (;;) {}
#endif
#if __has_include("only_batch7.h")
    // So CPU e RSP primeiro (nao tocam no RDP); depois a CPU com troca de modo
    // de video, e por ultimo as cenas, sem nenhuma alteracao nos comandos.
    status("lote 7: cpu2, dmiss2, rsp2, cpuvi, vireal");
    suite_cpu2();
    suite_dmiss2();
    suite_rsp2();
    suite_cpuvi();
    rdp_reset();
    suite_vireal();
    status("FIM (execucao %d). pode desligar.", run_no);
    for (;;) {}
#endif
#if __has_include("only_batch6.h")
    // A suite do video primeiro: e a que mais importa e o teste equivalente
    // ja rodou inteiro no console. Nenhuma variante de cena com comandos
    // removidos: uma delas travou o RDP no lote 5 e derrubou o resto.
    status("lote 6: vigeo, loaddxt, zrun2, cpuwr, xbusn");
    rdp_reset();
    suite_vi_geo();
    rdp_reset();
    suite_load_dxt();
    rdp_reset();
    suite_zrun2();
    rdp_reset();
    suite_cpuwr();
    rdp_reset();
    suite_xbusn();
    status("FIM (execucao %d). pode desligar.", run_no);
    for (;;) {}
#endif
#if __has_include("only_batch5.h")
    // Sinteticos primeiro; o XBUS e o video, que ja travaram o console em
    // lotes anteriores, por ultimo.
    status("lote 5: loadblk, zrun, narrow");
    rdp_reset();
    suite_load_blk();
    rdp_reset();
    suite_zrun();
    rdp_reset();
    suite_narrow();
    rdp_reset();
    suite_split();
    rdp_reset();
    suite_xbusn();
    rdp_reset();
    suite_vi_geo();
    status("FIM (execucao %d). pode desligar.", run_no);
    for (;;) {}
#endif
#if __has_include("only_batch4.h") || __has_include("only_batch4b.h")
    // Ordem segura: sinteticos primeiro, replicas e video depois. O 4b e o
    // mesmo conjunto sem arquivos, para carregar depois do IPL3 de um jogo.
#if __has_include("only_batch4b.h")
    out_begin("variant");
    out_printf("boot\nretail\n");
    out_end();
#endif
    status("lote 4: zclean, syncn, loadgeo");
    rdp_reset();
    suite_zclean();
    rdp_reset();
    suite_syncn();
    rdp_reset();
    suite_load_geo();
#if __has_include("only_batch4.h")
    rdp_reset();
    suite_replay();
    rdp_reset();
    suite_env2();
#endif
    status("FIM (execucao %d). pode desligar.", run_no);
    for (;;) {}
#endif
#if __has_include("only_batch3.h")
    status("lote 3: ring, env, zclean, syncn");
    suite_ring();
    suite_env();
    suite_zclean();
    suite_syncn();
    status("FIM (execucao %d). pode desligar.", run_no);
    for (;;) {}
#endif
#if __has_include("only_batch2.h")
    status("lote 2: start, texgeo");
    suite_start();
    suite_tex_geo();
    status("FIM (execucao %d). pode desligar.", run_no);
    for (;;) {}
#endif
#if __has_include("only_batch1.h")
    status("lote: spangeo, submit, load3");
    suite_span_geo();
    suite_submit();
    suite_load3();
    status("FIM (execucao %d). pode desligar.", run_no);
    for (;;) {}
#endif
#if __has_include("only_fillgeo.h")
    status("so o custo do fill pela geometria");
    suite_fill_geo();
    status("FIM (execucao %d). pode desligar.", run_no);
    for (;;) {}
#endif
#if __has_include("only_xbusiso.h")
    status("so DMA do SP x escrita da CPU na DMEM x XBUS");
    suite_xbus_isolate();
    status("FIM (execucao %d). pode desligar.", run_no);
    for (;;) {}
#endif
#if __has_include("only_xbusdma.h")
    status("so DMA do SP com o RDP lendo da DMEM");
    suite_xbus_dma();
    status("FIM (execucao %d). pode desligar.", run_no);
    for (;;) {}
#endif
#if __has_include("only_rsprate.h")
    status("so o ritmo do RSP com o RDP desenhando");
    suite_rsp_rate();
    status("FIM (execucao %d). pode desligar.", run_no);
    for (;;) {}
#endif
#if __has_include("only_rspxbus.h")
    status("so XBUS com o RSP rodando");
    suite_rsp_xbus();
    status("FIM (execucao %d). pode desligar.", run_no);
    for (;;) {}
#endif
#if __has_include("only_load.h")
    status("so os replays sob carga");
    suite_load2();
    suite_load();
    status("FIM (execucao %d). pode desligar.", run_no);
    for (;;) {}
#endif
#if __has_include("only_replay.h")
    status("so os replays");
    suite_replay();
    status("FIM (execucao %d). pode desligar.", run_no);
    for (;;) {}
#endif
    status("RDP...");
    suite_rdp();
    status("RDP: lista, TLUT, repeticoes...");
    suite_rdp_extra();
    status("memoria e disputa...");
    suite_mem();
    status("CPU...");
    suite_cpu();
    status("RSP...");
    suite_rsp();
    status("sincronismo CPU x RSP...");
    suite_sync();
    status("VI, AI, PI, SI...");
    suite_io();
    status("replays...");
    suite_replay();
    status("RDP: SYNC_FULL no meio do buffer...");
    suite_rdp_last();
    status("FIM (execucao %d). pode desligar.", run_no);
    for (;;) {}
}
