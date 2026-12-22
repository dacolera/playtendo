// rdpreplay: executa no console as listas do RDP de um quadro capturado no
// Pandora (pandora_run --rdp-capture + mkreplay.py) e mede o tempo pelos
// contadores do DPC. Os trechos da RDRAM que o quadro usa voltam para o lugar
// antes de cada repeticao. Mede com o VI ligado e desligado e confere o
// resultado (CRC da imagem de cor e do Z) para comparar com o emulador.

#include <libdragon.h>
#include <stdio.h>
#include <string.h>

#define DPC ((volatile uint32_t *)0xA4100000)
#define VI ((volatile uint32_t *)0xA4400000)
#define MI_MODE_REG (*(volatile uint32_t *)0xA4300000)
#define MI_INTR_REG (*(volatile uint32_t *)0xA4300008)

#define REPS 3

typedef struct {
    uint32_t pipe, cmd, tmem, clock, cpu;
    int ok;
} meas_t;

static uint32_t nseg, nlists, total, cmd_at;
static uint32_t seg_addr[64], seg_len[64];
static uint32_t ci_addr, zi_addr;  // ultimos SET_COLOR_IMAGE e SET_Z_IMAGE da lista
static char msg[128];

static uint32_t rd32(FILE *f) {
    uint8_t b[4];
    fread(b, 1, 4, f);
    return (uint32_t)b[0] << 24 | (uint32_t)b[1] << 16 | (uint32_t)b[2] << 8 | b[3];
}

// Le (ou rele) os trechos da RDRAM e as listas para o lugar.
static int load(void) {
    FILE *f = fopen("rom:/replay.bin", "rb");
    if (!f) return 0;
    char magic[4];
    fread(magic, 1, 4, f);
    if (memcmp(magic, "RPLY", 4) || rd32(f) != 1) {
        fclose(f);
        return 0;
    }
    nseg = rd32(f);
    nlists = rd32(f);
    total = rd32(f);
    cmd_at = rd32(f);
    if (cmd_at + total * 8 > (uint32_t)get_memory_size() - 0x40000) {
        fclose(f);
        snprintf(msg, sizeof msg, "pacote para mais RAM: gere com --ram 4");
        return 0;
    }
    static uint8_t tmp[16384];
    for (uint32_t s = 0; s < nseg && s < 64; ++s) {
        seg_addr[s] = rd32(f);
        seg_len[s] = rd32(f);
        for (uint32_t o = 0; o < seg_len[s]; o += sizeof tmp) {
            const uint32_t n = seg_len[s] - o < sizeof tmp ? seg_len[s] - o : sizeof tmp;
            fread(tmp, 1, n, f);
            memcpy((void *)(0xA0000000 | (seg_addr[s] + o)), tmp, n);
        }
    }
    fseek(f, (long)nlists * 4, SEEK_CUR);  // tamanhos das listas: a ROM usa a sequencia inteira
    uint8_t *dst = (uint8_t *)(0xA0000000 | cmd_at);
    for (uint32_t o = 0; o < total * 8; o += sizeof tmp) {
        const uint32_t n = total * 8 - o < sizeof tmp ? total * 8 - o : sizeof tmp;
        fread(tmp, 1, n, f);
        memcpy(dst + o, tmp, n);
    }
    fclose(f);
    // Enderecos finais de cor e Z (para o CRC).
    volatile uint64_t *w = (volatile uint64_t *)dst;
    for (uint32_t i = 0; i < total;) {
        const uint32_t op = (uint32_t)(w[i] >> 56) & 0x3F;
        if (op == 0x3F) ci_addr = (uint32_t)w[i] & 0xFFFFFF;
        if (op == 0x3E) zi_addr = (uint32_t)w[i] & 0xFFFFFF;
        if (op >= 0x08 && op <= 0x0F) i += 4 + ((op & 4) ? 8 : 0) + ((op & 2) ? 8 : 0) + ((op & 1) ? 2 : 0);
        else i += (op == 0x24 || op == 0x25) ? 2 : 1;
    }
    return 1;
}

static meas_t run(void) {
    meas_t m = {0};
    disable_interrupts();
    MI_MODE_REG = 0x800;
    DPC[3] = 0x1 | 0x4 | 0x10 | 0x40 | 0x80 | 0x100 | 0x200;
    const uint32_t c0 = C0_COUNT();
    DPC[0] = cmd_at;
    DPC[1] = cmd_at + total * 8;
    uint32_t t = 0;
    while (!(MI_INTR_REG & 0x20))
        if (++t > 40000000) break;
    const uint32_t c1 = C0_COUNT();
    m.clock = DPC[4] & 0xFFFFFF;
    m.cmd = DPC[5] & 0xFFFFFF;
    m.pipe = DPC[6] & 0xFFFFFF;
    m.tmem = DPC[7] & 0xFFFFFF;
    m.cpu = c1 - c0;
    m.ok = t <= 40000000;
    MI_MODE_REG = 0x800;
    enable_interrupts();
    return m;
}

static uint32_t crc32_of(uint32_t addr, uint32_t len) {
    uint32_t c = 0xFFFFFFFF;
    const volatile uint8_t *p = (const volatile uint8_t *)(0xA0000000 | addr);
    for (uint32_t i = 0; i < len; ++i) {
        c ^= p[i];
        for (int k = 0; k < 8; ++k) c = (c >> 1) ^ (0xEDB88320u & (0u - (c & 1)));
    }
    return ~c;
}

static meas_t res[2][REPS];
static uint32_t crc_c, crc_z;
static int sd_ok;
static char csv_mem[4096] __attribute__((aligned(16)));

static void emit(FILE *f) {
    fprintf(f, "# rdpreplay v1; ram=%d; lists=%lu; words=%lu; ci=%06lX zi=%06lX crc_c=%08lX crc_z=%08lX\n",
            get_memory_size(), (unsigned long)nlists, (unsigned long)total, (unsigned long)ci_addr, (unsigned long)zi_addr,
            (unsigned long)crc_c, (unsigned long)crc_z);
    fprintf(f, "vi,rep,pipe,cmd,tmem,clock,cpu,ok\n");
    for (int v = 0; v < 2; ++v)
        for (int r = 0; r < REPS; ++r) {
            const meas_t *m = &res[v][r];
            fprintf(f, "%s,%d,%lu,%lu,%lu,%lu,%lu,%d\n", v ? "off" : "on", r, (unsigned long)m->pipe, (unsigned long)m->cmd,
                    (unsigned long)m->tmem, (unsigned long)m->clock, (unsigned long)m->cpu, m->ok);
        }
}

static void measure(int v) {
    for (int r = 0; r < REPS; ++r) {
        if (!load()) {
            if (!msg[0]) snprintf(msg, sizeof msg, "replay.bin nao encontrado");
            return;
        }
        res[v][r] = run();
    }
}

int main(void) {
    debug_init(DEBUG_FEATURE_LOG_EMU);
    dfs_init(DFS_DEFAULT_LOCATION);
    surface_t *s;
    // VI desligado (como o IPL3 deixa) e depois ligado, como no jogo.
    measure(1);
    display_init(RESOLUTION_320x240, DEPTH_16_BPP, 2, GAMMA_NONE, FILTERS_DISABLED);
    if (!msg[0]) {
        // Uma tela no ar antes, para o VI estar lendo memoria durante a medida.
        s = display_get();
        graphics_fill_screen(s, 0);
        graphics_draw_text(s, 16, 16, "rdpreplay: medindo...");
        display_show(s);
        wait_ms(100);
        measure(0);
        crc_c = crc32_of(ci_addr, 320 * 240 * 2);
        crc_z = crc32_of(zi_addr, 320 * 240 * 2);
        FILE *f = fmemopen(csv_mem, sizeof csv_mem - 1, "w");
        if (f) {
            fprintf(f, "@@RDPREPLAY-CSV@@\n");
            emit(f);
            fprintf(f, "@@END@@\n");
            fclose(f);
            data_cache_hit_writeback(csv_mem, sizeof csv_mem);
        }
        sd_ok = debug_init_sdfs("sd:/", -1);
        if (sd_ok && (f = fopen("sd:/rdpreplay.csv", "w"))) {
            emit(f);
            fclose(f);
        } else {
            sd_ok = 0;
        }
    }
    for (;;) {
        s = display_get();
        graphics_fill_screen(s, 0);
        char line[80];
        snprintf(line, sizeof line, "rdpreplay v1  sd:%s", sd_ok ? "rdpreplay.csv OK" : "no");
        graphics_draw_text(s, 8, 8, line);
        if (msg[0]) graphics_draw_text(s, 8, 24, msg);
        snprintf(line, sizeof line, "%lu listas %lu palavras", (unsigned long)nlists, (unsigned long)total);
        graphics_draw_text(s, 8, 40, line);
        snprintf(line, sizeof line, "crc cor %08lX z %08lX", (unsigned long)crc_c, (unsigned long)crc_z);
        graphics_draw_text(s, 8, 52, line);
        graphics_draw_text(s, 8, 68, "vi  pipe     cmd      tmem   ok");
        for (int v = 0; v < 2; ++v)
            for (int r = 0; r < REPS; ++r) {
                const meas_t *m = &res[v][r];
                snprintf(line, sizeof line, "%-3s %-8lu %-8lu %-6lu %d", v ? "off" : "on", (unsigned long)m->pipe,
                         (unsigned long)m->cmd, (unsigned long)m->tmem, m->ok);
                graphics_draw_text(s, 8, 80 + (v * REPS + r) * 10, line);
            }
        display_show(s);
    }
}
