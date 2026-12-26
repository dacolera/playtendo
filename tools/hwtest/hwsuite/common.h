// hwsuite: bateria de testes de tempo e comportamento no console. Cada
// bateria grava pthw_<nome>.csv na raiz do cartao SD e tambem deixa o CSV na
// RAM entre "@@PTHW <nome>@@" e "@@END@@" (emuladores: pandora_run
// --rdram-dump). Tempos em ticks do COUNT (metade do clock da CPU, 46,875 MHz)
// ou em ciclos do RCP (62,5 MHz), como cada coluna diz.
#pragma once
#include <libdragon.h>
#include <stdint.h>

#define REG32(a) (*(volatile uint32_t *)(a))
#define DPC ((volatile uint32_t *)0xA4100000)
#define HW_SP_MEM REG32(0xA4040000)
#define HW_SP_DRAM REG32(0xA4040004)
#define HW_SP_RD REG32(0xA4040008)
#define HW_SP_WR REG32(0xA404000C)
#define HW_SP_STATUS REG32(0xA4040010)
#define HW_SP_PC REG32(0xA4080000)
#define HW_MI_MODE REG32(0xA4300000)
#define HW_MI_INTR REG32(0xA4300008)
#define VI_REG(n) REG32(0xA4400000 + 4 * (n))
#define AI_REG(n) REG32(0xA4500000 + 4 * (n))
#define PI_REG(n) REG32(0xA4600000 + 4 * (n))
#define SI_REG(n) REG32(0xA4800000 + 4 * (n))

#define UNCACHED(a) ((void *)(0xA0000000u | (uint32_t)(a)))

// Saida: abre a bateria, escreve linhas (no SD e na RAM) e fecha.
void out_begin(const char *name);
void out_printf(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
void out_end(void);
// Grava no cartao o que ja saiu (sem fechar).
void out_flush(void);
// Diario de passos: cada linha vai para sd:/pthw<N>_log.txt e o arquivo e
// fechado na hora (sobrevive a um travamento).
void log_step(const char *fmt, ...) __attribute__((format(printf, 1, 2)));

// Tela de progresso.
void status(const char *fmt, ...) __attribute__((format(printf, 1, 2)));

// RDP: executa a lista montada com put() e mede pelos contadores do DPC.
typedef struct {
    uint32_t pipe, cmd, tmem, clock, cpu;
    int ok;
} meas_t;
extern uint64_t *cl;
extern int cn;
static inline void put(uint64_t w) { cl[cn++] = w; }
meas_t rdp_run(void);
// Comeca a lista sem esperar (o fim vem por rdp_wait).
void rdp_start(void);
meas_t rdp_wait(void);

// Memoria de trabalho do RDP: um banco de 1 MB livre (cor, Z, textura) e o
// "outro banco" para o Z.
extern uint32_t bank_base, addr_c, addr_zs, addr_zo, addr_tex;

void suite_rdp(void);
void suite_replay(void);
void suite_load(void);
void suite_load2(void);
void suite_rsp_xbus(void);
void suite_rsp_rate(void);
void suite_xbus_dma(void);
void suite_xbus_isolate(void);
void suite_fill_geo(void);
void suite_span_geo(void);
void suite_submit(void);
void suite_load3(void);
void suite_start(void);
void suite_tex_geo(void);
void suite_ring(void);
void suite_env(void);
void suite_zclean(void);
void suite_syncn(void);
void suite_load_geo(void);
void suite_vi_geo(void);
void suite_load_blk(void);
void suite_zrun(void);
void suite_narrow(void);
void suite_split(void);
void suite_xbusn(void);
void suite_load_dxt(void);
void suite_zrun2(void);
void suite_cpuwr(void);
void suite_cpu2(void);
void suite_dmiss2(void);
void suite_rsp2(void);
void suite_cpuvi(void);
void suite_vireal(void);
// Modo de video de um trabalho medido (vig_with): bits de VI_CTRL trocados
// (filtro, serrate, divot, gamma, dither), largura, escalas e, se nao zero,
// H_VIDEO e V_VIDEO; org: origem do VI no banco da imagem de cor.
typedef struct { const char *name; uint32_t ctrl, width, xs, ys, hv, vv; int org; } vicfg_t;
int vig_wait_vblank(void);
int vig_wait_line(uint32_t line);
const char *vig_with(const vicfg_t *c, uint32_t start_line, void (*work)(void *), void *arg, uint32_t *l0, uint32_t *l1, uint32_t *ctl, uint32_t *org);
// Lacos do cpuvi: 0 contas, 1 leitura sem cache, 2 escrita sem cache, 3 faltas de dados.
typedef struct { int kind; uint32_t n, ticks; } cvjob_t;
void cv_work(void *arg);
void suite_cpuvi2(void);
void suite_cpuvit(void);
void suite_cpuvirdp(void);
void suite_cpu3(void);
void suite_wgap(void);
void suite_trace2(void);
void suite_wq(void);
void suite_rsp3(void);
void suite_ucode(void);
void suite_cop0(void);
void suite_cpu4(void);
void suite_cuts(void);
void suite_vipos(void);
void suite_vipos2(void);
void suite_shade(void);
void suite_cpu5(void);
void suite_env2(void);
void rdp_reset(void);
void suite_mem(void);
void suite_cpu(void);
void suite_rsp(void);
void suite_sync(void);
void suite_rdp_extra(void);
void suite_rdp_last(void);
extern int run_no;
void suite_io(void);
