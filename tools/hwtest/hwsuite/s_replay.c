// Replays: listas do RDP de quadros de jogos capturados no Pandora
// (tools/hwtest/rdpreplay/mkreplay.py), com texturas, cor e Z no lugar. Mede
// 3 vezes com o VI ligado, calcula o CRC da cor e do Z e grava as duas imagens
// no cartao (pthw_img_<nome>_c.bin e _z.bin) para comparar pixel a pixel.
#include <stdio.h>
#include <string.h>
#include <unistd.h>

#include "common.h"

#define REPS 3

static uint32_t nseg, nlists, total, cmd_at, ci_addr, ci_size, ci_width, zi_addr, nsync;
// Fim (em palavras) de cada trecho terminado por SYNC_FULL.
static uint32_t cut[64];

static uint32_t rd32(FILE *f) {
    uint8_t b[4];
    if (fread(b, 1, 4, f) != 4) return 0;
    return (uint32_t)b[0] << 24 | (uint32_t)b[1] << 16 | (uint32_t)b[2] << 8 | b[3];
}

static const char *load(const char *name) {
    char path[96];
    snprintf(path, sizeof path, "rom:/rp/%s.bin", name);
    FILE *f = fopen(path, "rb");
    if (!f) return "nao achei";
    char magic[4];
    if (fread(magic, 1, 4, f) != 4 || memcmp(magic, "RPLY", 4) || rd32(f) != 1) {
        fclose(f);
        return "formato";
    }
    nseg = rd32(f);
    nlists = rd32(f);
    total = rd32(f);
    cmd_at = rd32(f);
    const uint32_t heap = PhysicalAddr(sbrk(0)) + 0x10000;
    static uint8_t tmp[16384];
    for (uint32_t s = 0; s < nseg; ++s) {
        const uint32_t a = rd32(f), len = rd32(f);
        if (a < heap || a + len > (uint32_t)get_memory_size() - 0x20000) {
            fclose(f);
            static char msg[80];
            snprintf(msg, sizeof msg, "trecho %06lX+%lX fora da RAM livre (heap %06lX)", (unsigned long)a, (unsigned long)len,
                     (unsigned long)heap);
            return msg;
        }
        for (uint32_t o = 0; o < len; o += sizeof tmp) {
            const uint32_t n = len - o < sizeof tmp ? len - o : sizeof tmp;
            fread(tmp, 1, n, f);
            memcpy(UNCACHED(a + o), tmp, n);
        }
    }
    if (cmd_at < heap || cmd_at + total * 8 > (uint32_t)get_memory_size() - 0x20000) {
        fclose(f);
        return "comandos fora da RAM livre";
    }
    fseek(f, (long)nlists * 4, SEEK_CUR);
    uint8_t *dst = UNCACHED(cmd_at);
    for (uint32_t o = 0; o < total * 8; o += sizeof tmp) {
        const uint32_t n = total * 8 - o < sizeof tmp ? total * 8 - o : sizeof tmp;
        fread(tmp, 1, n, f);
        memcpy(dst + o, tmp, n);
    }
    fclose(f);
    volatile uint64_t *w = (volatile uint64_t *)dst;
    nsync = 0;
    for (uint32_t i = 0; i < total;) {
        const uint32_t op = (uint32_t)(w[i] >> 56) & 0x3F;
        if (op == 0x29 && nsync < 64) cut[nsync++] = i + 1;
        if (op == 0x3F) {
            ci_addr = (uint32_t)w[i] & 0xFFFFFF;
            ci_size = (uint32_t)(w[i] >> 51) & 3;
            ci_width = ((uint32_t)(w[i] >> 32) & 0x3FF) + 1;
        }
        if (op == 0x3E) zi_addr = (uint32_t)w[i] & 0xFFFFFF;
        if (op >= 0x08 && op <= 0x0F) i += 4 + ((op & 4) ? 8 : 0) + ((op & 2) ? 8 : 0) + ((op & 1) ? 2 : 0);
        else i += (op == 0x24 || op == 0x25) ? 2 : 1;
    }
    return NULL;
}

// Zera a TMEM antes de cada replay: o quadro pode usar texturas que o jogo
// carregou num quadro anterior, e o que sobra na TMEM tem de ser o mesmo no
// console e no emulador.
static uint64_t zero4k[512] __attribute__((aligned(16)));

static void tmem_clear(void) {
    memset(UNCACHED(zero4k), 0, sizeof zero4k);
    cn = 0;
    put(0x3Dull << 56 | 2ull << 51 | PhysicalAddr(zero4k));  // RGBA16, largura 1
    put(0x35ull << 56 | 2ull << 51 | 7ull << 24);            // tile 7, TMEM 0
    put(0x33ull << 56 | 7ull << 24 | 2047ull << 12);         // LOAD_BLOCK 2048 texels = 4 KB
    put(0x27ull << 56);
    rdp_run();
}

// Carga paralela durante o replay (suite_load): o que o jogo faz na RDRAM
// enquanto o RDP desenha.
static int load_kind;
static uint32_t load_pos;
// Suite load2: tamanho da DMA do SP, pausa entre operacoes (ciclos do COUNT)
// e quantas operacoes a carga fez.
static uint32_t load_len = 0xFFF, load_gap, load_ops, load_next;
static uint32_t load_buf[8192] __attribute__((aligned(16)));
#define SPR(n) REG32(0xA4040000 + 4 * (n))
static inline void load_step(void) {
    if (load_kind >= 10) {  // load2: uma operacao, depois a pausa
        const uint32_t now = C0_COUNT();
        if ((int32_t)(now - load_next) < 0) return;
        switch (load_kind) {
        case 10:  // DMA do SP de load_len + 1 bytes
            if (SPR(4) & 0xC) return;
            SPR(0) = 0;
            SPR(1) = (ci_addr & 0x3FF000) + ((load_ops * 0x1000) & 0x3000);
            SPR(2) = load_len;
            break;
        case 11: {  // CPU: falta de leitura (linha limpa)
            const volatile uint32_t *b = load_buf;
            (void)b[(load_ops * 4) & 8191];
            break;
        }
        case 12: {  // CPU: escrita numa linha nova (falta + write-back da suja)
            volatile uint32_t *b = load_buf;
            b[(load_ops * 4) & 8191] = load_ops;
            break;
        }
        case 14:  // AI tocando silencio: repoe o buffer quando ha vaga
            if (REG32(0xA450000C) & 0x80000000u) return;
            REG32(0xA4500000) = PhysicalAddr(load_buf);
            REG32(0xA4500004) = 4096;
            break;
        case 15:  // SI: leitura de 64 bytes da PIF para a RDRAM
            if (REG32(0xA4800018) & 3) return;
            REG32(0xA4800018) = 0;
            REG32(0xA4800000) = PhysicalAddr(load_buf) + 8192;
            REG32(0xA4800004) = 0x1FC007C0;
            break;
        case 13: {  // CPU sem cache
            const volatile uint32_t *u = UNCACHED(ci_addr & 0x3FF000);
            (void)u[(load_ops * 2) & 0x3FF];
            break;
        }
        }
        ++load_ops;
        load_next = C0_COUNT() + load_gap;
        return;
    }
    switch (load_kind) {
    case 1:  // DMA do SP (RDRAM -> DMEM, 4 KB) no banco da imagem de cor
    case 2:  // ... num outro banco
    case 6:
        if (!(SPR(4) & 0xC)) {
            const uint32_t a = load_kind == 2 ? ((ci_addr + 0x100000) & 0x3FF000) : (ci_addr & 0x3FF000);
            SPR(0) = 0;
            SPR(1) = a + (load_pos & 0x3000);
            SPR(2) = 0xFFF;
            load_pos += 0x1000;
        }
        if (load_kind != 6) break;
        /* fallthrough */
    case 3: {  // CPU com cache: le e escreve uma linha nova (falta e write-back)
        volatile uint32_t *b = load_buf;
        const uint32_t i = (load_pos * 4) & 8191;  // 32 KB: 4x o cache de dados
        b[i] = b[i] + 1;
        load_pos += 1;
        break;
    }
    case 4: {  // CPU sem cache no banco da imagem de cor
        const volatile uint32_t *u = UNCACHED(ci_addr & 0x3FF000);
        (void)u[load_pos & 0x3FF];
        load_pos += 8;
        break;
    }
    default:
        break;
    }
}

static meas_t run(void) {
    tmem_clear();
    meas_t m = {0};
    disable_interrupts();
    HW_MI_MODE = 0x800;
    DPC[3] = 0x1 | 0x4 | 0x10 | 0x40 | 0x80 | 0x100 | 0x200;
    const uint32_t c0 = C0_COUNT();
    // Como o jogo: cada trecho terminado por SYNC_FULL e uma submissao
    // propria. No console o RDP nao segue no mesmo buffer depois de um
    // SYNC_FULL (fica ocupado esperando uma escrita nova em DP_END).
    uint32_t t = 0, from = 0;
    for (uint32_t k = 0; k < nsync && !t; ++k) {
        const uint32_t to = cut[k];
        DPC[0] = cmd_at + from * 8;
        DPC[1] = cmd_at + to * 8;
        while (!(HW_MI_INTR & 0x20))
            if (load_step(), C0_COUNT() - c0 > 46875000) {  // 1 s
                t = ~0u;
                break;
            }
        HW_MI_MODE = 0x800;
        from = to;
    }
    m.cpu = C0_COUNT() - c0;
    m.clock = DPC[4] & 0xFFFFFF;
    m.cmd = DPC[5] & 0xFFFFFF;
    m.pipe = DPC[6] & 0xFFFFFF;
    m.tmem = DPC[7] & 0xFFFFFF;
    m.ok = t == 0;
    HW_MI_MODE = 0x800;
    enable_interrupts();
    return m;
}

static uint32_t words_of(uint64_t w) {
    const uint32_t op = (uint32_t)(w >> 56) & 0x3F;
    if (op >= 0x08 && op <= 0x0F) return 4 + ((op & 4) ? 8 : 0) + ((op & 2) ? 8 : 0) + ((op & 1) ? 2 : 0);
    return (op == 0x24 || op == 0x25) ? 2 : 1;
}

// A mesma lista lida pelo RDP da DMEM (XBUS), como nos jogos em que o RSP
// entrega os comandos por um buffer na DMEM (Fox Sports College Hoops '99).
// A CPU copia trechos de comandos inteiros para as duas metades da DMEM e
// encadeia: antes de reescrever uma metade espera o START pendente sair (o
// RDP ja passou para a outra). Cada SYNC_FULL fecha uma submissao.
static uint32_t XHALF = 0x800u;
static meas_t run_xbus(void) {
    tmem_clear();
    meas_t m = {0};
    const volatile uint64_t *w = UNCACHED(cmd_at);
    volatile uint32_t *dmem = (volatile uint32_t *)0xA4000000;
    disable_interrupts();
    HW_MI_MODE = 0x800;
    DPC[3] = 0x2 | 0x4 | 0x10 | 0x40 | 0x80 | 0x100 | 0x200;  // XBUS e contadores zerados
    const uint32_t c0 = C0_COUNT();
    uint32_t t = 0, from = 0, half = 0;
    for (uint32_t k = 0; k < nsync && !t; ++k) {
        const uint32_t to = cut[k];
        uint32_t i = from;
        while (i < to && !t) {
            uint32_t n = 0;
            while (i + n < to && n + words_of(w[i + n]) <= XHALF / 8) n += words_of(w[i + n]);
            while (DPC[3] & 0x400)
                if (C0_COUNT() - c0 > 46875000) { t = ~0u; break; }
            const uint32_t base = half * XHALF;
            for (uint32_t q = 0; q < n; ++q) {
                const uint64_t v = w[i + q];
                dmem[(base >> 2) + q * 2] = (uint32_t)(v >> 32);
                dmem[(base >> 2) + q * 2 + 1] = (uint32_t)v;
            }
            DPC[0] = base;
            DPC[1] = base + n * 8;
            i += n;
            half ^= 1;
        }
        while (!(HW_MI_INTR & 0x20))
            if (C0_COUNT() - c0 > 46875000) {
                t = ~0u;
                break;
            }
        HW_MI_MODE = 0x800;
        from = to;
    }
    m.cpu = C0_COUNT() - c0;
    m.clock = DPC[4] & 0xFFFFFF;
    m.cmd = DPC[5] & 0xFFFFFF;
    m.pipe = DPC[6] & 0xFFFFFF;
    m.tmem = DPC[7] & 0xFFFFFF;
    m.ok = t == 0;
    DPC[3] = 0x1;  // XBUS desligado
    HW_MI_MODE = 0x800;
    enable_interrupts();
    return m;
}

static uint32_t crc32_of(uint32_t addr, uint32_t len) {
    uint32_t c = 0xFFFFFFFF;
    const volatile uint8_t *p = UNCACHED(addr);
    for (uint32_t i = 0; i < len; ++i) {
        c ^= p[i];
        for (int k = 0; k < 8; ++k) c = (c >> 1) ^ (0xEDB88320u & (0u - (c & 1)));
    }
    return ~c;
}

static void save_img(const char *name, const char *suffix, uint32_t addr, uint32_t len) {
    char path[96];
    snprintf(path, sizeof path, "sd:/pthw_img_%s_%s.bin", name, suffix);
    FILE *f = fopen(path, "wb");
    if (!f) return;
    static uint8_t tmp[8192];
    for (uint32_t o = 0; o < len; o += sizeof tmp) {
        const uint32_t n = len - o < sizeof tmp ? len - o : sizeof tmp;
        memcpy(tmp, UNCACHED(addr + o), n);
        fwrite(tmp, 1, n, f);
    }
    fclose(f);
}

extern char __text_start[], __text_end[];

static uint32_t text_sum(void) {
    uint32_t h = 0;
    for (const uint32_t *p = (const uint32_t *)__text_start; p < (const uint32_t *)__text_end; ++p) h = h * 31 + *p;
    return h;
}

// Espera o RDP parar (ate 2 s). Carregar um quadro com o RDP ainda lendo a
// lista anterior faria ele executar lixo e escrever em qualquer lugar.
static int rdp_idle(void) {
    const uint32_t c0 = C0_COUNT();
    // Pipe ocupado (0x20) pode ficar ligado ate um SYNC_FULL (o menu do
    // EverDrive deixa assim): so conta busca de comandos e DMA.
    while (DPC[3] & (0x40 | 0x100 | 0x200 | 0x400))
        if (C0_COUNT() - c0 > 2 * 46875000) return 0;
    return 1;
}

void suite_replay(void) {
    out_begin("replay");
    out_printf("name,lists,words,syncs,ci,ci_size,ci_width,zi,rep,pipe,cmd,tmem,clock,cpu,ok,crc_c,crc_z,err\n");
    // SYNC_FULL de partida: limpa o estado que o menu do EverDrive deixou.
    cn = 0;
    rdp_run();
    log_step("partida: status %08lX", (unsigned long)DPC[3]);
    FILE *idx = fopen("rom:/rp/index.txt", "r");
    char name[64];
    while (idx && fgets(name, sizeof name, idx)) {
        name[strcspn(name, "\r\n")] = 0;
        if (!name[0]) continue;
        status("replay %s", name);
        meas_t m[REPS] = {0};
        const char *err = NULL;
        const uint32_t sum0 = text_sum();
        int stop = 0;
        for (int r = 0; r < REPS && !err; ++r) {
            if (!rdp_idle()) {
                log_step("%s rep %d: RDP nao parou (status %08lX); fim dos replays", name, r, (unsigned long)DPC[3]);
                err = "RDP nao parou";
                stop = 1;
                break;
            }
            log_step("%s rep %d: carga", name, r);
            err = load(name);
            if (err) break;
            log_step("%s rep %d: execucao", name, r);
            m[r] = run();
            log_step("%s rep %d: ok=%d pipe=%lu cpu=%lu status=%08lX", name, r, m[r].ok, (unsigned long)m[r].pipe,
                     (unsigned long)m[r].cpu, (unsigned long)DPC[3]);
            if (!m[r].ok) {
                // Onde o RDP parou: registros e os comandos em volta.
                const uint32_t cur = DPC[2] & 0xFFFFFF;
                log_step("%s: start %06lX end %06lX current %06lX (palavra %ld de %lu) clock %06lX", name,
                         (unsigned long)(DPC[0] & 0xFFFFFF), (unsigned long)(DPC[1] & 0xFFFFFF), (unsigned long)cur,
                         (long)((cur - cmd_at) / 8), (unsigned long)total, (unsigned long)(DPC[4] & 0xFFFFFF));
                const volatile uint64_t *cw = UNCACHED(cmd_at);
                const long at = (long)((cur - cmd_at) / 8);
                for (long q = at - 24; q < at + 8; ++q)
                    if (q >= 0 && q < (long)total)
                        log_step("  %ld %08lX%08lX", q, (unsigned long)(cw[q] >> 32), (unsigned long)(uint32_t)cw[q]);
                err = "sem SYNC_FULL em 1 s";
                stop = 1;
                break;
            }
            if (text_sum() != sum0) {
                log_step("%s rep %d: CODIGO DA ROM MUDOU; fim dos replays", name, r);
                err = "codigo da ROM mudou";
                stop = 1;
                break;
            }
        }
        const uint32_t bpp = ci_size == 3 ? 4 : ci_size == 2 ? 2 : 1;
        const uint32_t clen = ci_width * 240 * bpp, zlen = ci_width * 240 * 2;
        uint32_t crc_c = 0, crc_z = 0;
        if (!err) {
            crc_c = crc32_of(ci_addr, clen);
            crc_z = crc32_of(zi_addr, zlen);
            log_step("%s: imagens", name);
            char ip[96];
            snprintf(ip, sizeof ip, "sd:/pthw_img_%s_c.bin", name);
            FILE *ex = fopen(ip, "rb");
            if (ex) fclose(ex);
            if (!ex) {  // as imagens so na primeira execucao que chegar aqui
                save_img(name, "c", ci_addr, clen);
                save_img(name, "z", zi_addr, zlen);
            }
        }
        for (int r = 0; r < REPS; ++r)
            out_printf("%s,%lu,%lu,%lu,%06lX,%lu,%lu,%06lX,%d,%lu,%lu,%lu,%lu,%lu,%d,%08lX,%08lX,%s\n", name, (unsigned long)nlists,
                       (unsigned long)total, (unsigned long)nsync, (unsigned long)ci_addr, (unsigned long)ci_size, (unsigned long)ci_width,
                       (unsigned long)zi_addr, r, (unsigned long)m[r].pipe, (unsigned long)m[r].cmd, (unsigned long)m[r].tmem,
                       (unsigned long)m[r].clock, (unsigned long)m[r].cpu, m[r].ok, (unsigned long)crc_c, (unsigned long)crc_z,
                       err ? err : "");
        // A mesma lista pela DMEM (XBUS): mesmo formato, nome com @xbus.
        if (!err) {
            meas_t mx[REPS] = {0};
            const char *xerr = NULL;
            for (int r = 0; r < REPS && !xerr; ++r) {
                if (!rdp_idle()) { xerr = "RDP nao parou"; break; }
                xerr = load(name);
                if (xerr) break;
                log_step("%s rep %d: xbus", name, r);
                mx[r] = run_xbus();
                log_step("%s rep %d: xbus ok=%d cpu=%lu status=%08lX", name, r, mx[r].ok, (unsigned long)mx[r].cpu, (unsigned long)DPC[3]);
                if (!mx[r].ok) xerr = "xbus sem SYNC_FULL em 1 s";
            }
            const uint32_t xc = xerr ? 0 : crc32_of(ci_addr, clen), xz = xerr ? 0 : crc32_of(zi_addr, zlen);
            for (int r = 0; r < REPS; ++r)
                out_printf("%s@xbus,%lu,%lu,%lu,%06lX,%lu,%lu,%06lX,%d,%lu,%lu,%lu,%lu,%lu,%d,%08lX,%08lX,%s\n", name, (unsigned long)nlists,
                           (unsigned long)total, (unsigned long)nsync, (unsigned long)ci_addr, (unsigned long)ci_size, (unsigned long)ci_width,
                           (unsigned long)zi_addr, r, (unsigned long)mx[r].pipe, (unsigned long)mx[r].cmd, (unsigned long)mx[r].tmem,
                           (unsigned long)mx[r].clock, (unsigned long)mx[r].cpu, mx[r].ok, (unsigned long)xc, (unsigned long)xz, xerr ? xerr : "");
        }
        out_flush();
        log_step("%s: fim %s", name, err ? err : "ok");
        if (stop) break;
    }
    if (idx) fclose(idx);
    out_end();
}

// Replays sob carga: alguns quadros com DMA do SP, CPU com e sem cache e o VI
// lendo 640 pixels por linha (como o Fox Sports College Hoops '99), cada um
// sozinho e juntos. Mede o tempo e o pipe do RDP.
void suite_load(void) {
    static const char *frames[] = {"FoxSportsCollegeHoops99", "007GoldenEyeUSAzip", "StarWarsRogueSquadronUSA", "DonkeyKong64USAzip"};
    static const char *kinds[] = {"none", "spdma_same", "spdma_other", "cpu_cached", "cpu_uncached", "vi640", "all"};
    out_begin("load");
    out_printf("name,load,rep,pipe,cpu,ok,err\n");
    for (unsigned f = 0; f < sizeof frames / sizeof frames[0]; ++f) {
        for (int k = 0; k < 7; ++k) {
            status("carga %s %s", frames[f], kinds[k]);
            for (int r = 0; r < 2; ++r) {
                const char *err = rdp_idle() ? load(frames[f]) : "RDP nao parou";
                meas_t m = {0};
                if (!err) {
                    uint32_t vw = 0, vx = 0, vo = 0;
                    if (k == 5 || k == 6) {  // VI: 640 pixels de 16 bits por linha da imagem de cor
                        vw = VI_REG(2); vx = VI_REG(12); vo = VI_REG(1);
                        VI_REG(1) = ci_addr;
                        VI_REG(2) = 640;
                        VI_REG(12) = 0x400;
                    }
                    load_kind = k == 5 ? 0 : k;
                    load_pos = 0;
                    m = run();
                    load_kind = 0;
                    while (SPR(4) & 0xC) {}
                    if (k == 5 || k == 6) { VI_REG(1) = vo; VI_REG(2) = vw; VI_REG(12) = vx; }
                    if (!m.ok) err = "sem SYNC_FULL em 1 s";
                }
                out_printf("%s,%s,%d,%lu,%lu,%d,%s\n", frames[f], kinds[k], r, (unsigned long)m.pipe, (unsigned long)m.cpu, m.ok, err ? err : "");
                log_step("carga %s %s %d: %s", frames[f], kinds[k], r, err ? err : "ok");
                if (err) break;
            }
            out_flush();
        }
    }
    out_end();
}

// Lei da disputa: o quadro do Fox Sports sob cada carga em ritmos diferentes.
// Conta as operacoes para tirar o custo de cada uma no RDP.
void suite_load2(void) {
    static const struct { int kind; uint32_t len; const char *name; } K[] = {
        {10, 0xFF, "spdma256"}, {10, 0x3FF, "spdma1k"}, {10, 0xFFF, "spdma4k"},
        {11, 0, "cpu_rdmiss"}, {12, 0, "cpu_wrmiss"}, {13, 0, "cpu_uncached"}};
    static const uint32_t gaps[] = {0, 500, 2000, 8000};  // ticks do COUNT (2 ciclos da CPU)
    const char *frame = "FoxSportsCollegeHoops99";
    out_begin("load2");
    out_printf("load,gap,rep,pipe,cpu,ops,ok,err\n");
    for (int r = 0; r < 2; ++r) {
        const char *err = rdp_idle() ? load(frame) : "RDP nao parou";
        meas_t m = err ? (meas_t){0} : run();
        out_printf("none,0,%d,%lu,%lu,0,%d,%s\n", r, (unsigned long)m.pipe, (unsigned long)m.cpu, m.ok, err ? err : "");
    }
    for (unsigned k = 0; k < sizeof K / sizeof K[0]; ++k) {
        for (unsigned g = 0; g < sizeof gaps / sizeof gaps[0]; ++g) {
            status("carga2 %s pausa %lu", K[k].name, (unsigned long)gaps[g]);
            for (int r = 0; r < 2; ++r) {
                const char *err = rdp_idle() ? load(frame) : "RDP nao parou";
                meas_t m = {0};
                if (!err) {
                    load_kind = K[k].kind;
                    load_len = K[k].len;
                    load_gap = gaps[g];
                    load_ops = 0;
                    load_next = C0_COUNT();
                    m = run();
                    load_kind = 0;
                    while (SPR(4) & 0xC) {}
                    if (!m.ok) err = "sem SYNC_FULL em 1 s";
                }
                out_printf("%s,%lu,%d,%lu,%lu,%lu,%d,%s\n", K[k].name, (unsigned long)gaps[g], r, (unsigned long)m.pipe, (unsigned long)m.cpu,
                           (unsigned long)load_ops, m.ok, err ? err : "");
                if (err) break;
            }
            out_flush();
        }
    }
    out_end();
}

// XBUS com o RSP rodando: o RDP le os comandos da DMEM enquanto o RSP gira
// sem tocar nela, le palavras, escreve palavras ou le vetores (rsp_dmem.S,
// DMEM de 0x800 em diante). Os comandos ficam em duas metades de 1 KB. A
// mesma carga com os comandos na RDRAM serve de controle.
DEFINE_RSP_UCODE(rsp_dmem);
void suite_rsp_xbus(void) {
    static const char *frames[] = {"FoxSportsCollegeHoops99", "DonkeyKong64USAzip"};
    static const char *modes[] = {"none", "spin", "lw", "sw", "lqv"};
    rsp_init();
    out_begin("rspxbus");
    out_printf("name,src,rsp,rep,pipe,cpu,ok,err\n");
    for (unsigned f = 0; f < sizeof frames / sizeof frames[0]; ++f) {
        for (int src = 0; src < 2; ++src) {
            for (int md = 0; md < 5; ++md) {
                status("rspxbus %s %s %s", frames[f], src ? "xbus" : "rdram", modes[md]);
                for (int r = 0; r < 2; ++r) {
                    const char *err = rdp_idle() ? load(frames[f]) : "RDP nao parou";
                    meas_t m = {0};
                    if (!err) {
                        if (md) {
                            HW_SP_STATUS = 0x2;  // para e carrega
                            while (!(HW_SP_STATUS & 0x1)) {}
                            rsp_load(&rsp_dmem);
                            HW_SP_PC = (uint32_t)(md - 1) * 8;
                            HW_SP_STATUS = 0x1 | 0x4;
                        }
                        XHALF = 0x400u;
                        m = src ? run_xbus() : run();
                        XHALF = 0x800u;
                        if (md) {
                            HW_SP_STATUS = 0x2;
                            while (!(HW_SP_STATUS & 0x1)) {}
                        }
                        if (!m.ok) err = "sem SYNC_FULL em 1 s";
                    }
                    out_printf("%s,%s,%s,%d,%lu,%lu,%d,%s\n", frames[f], src ? "xbus" : "rdram", modes[md], r, (unsigned long)m.pipe,
                               (unsigned long)m.cpu, m.ok, err ? err : "");
                    if (err) break;
                }
                out_flush();
            }
        }
    }
    out_end();
}

// O RSP perde ritmo com o RDP desenhando? Conta as voltas de cada modo de
// rsp_rate.S (so registradores, lqv da DMEM, DMA de 1 KB lendo ou escrevendo
// a RDRAM) com o RDP parado por 1 s, desenhando da RDRAM ou da DMEM (XBUS).
DEFINE_RSP_UCODE(rsp_rate);
static uint8_t rate_buf[1024] __attribute__((aligned(16)));
void suite_rsp_rate(void) {
    static const char *frames[] = {"FoxSportsCollegeHoops99", "DonkeyKong64USAzip"};
    static const char *modes[] = {"alu", "lqv", "dmard", "dmawr"};
    static const char *rdps[] = {"idle", "rdram", "xbus"};
    rsp_init();
    data_cache_hit_writeback_invalidate(rate_buf, sizeof rate_buf);
    out_begin("rsprate");
    out_printf("name,rsp,rdp,rep,count,cpu,pipe,ok,err\n");
    for (unsigned f = 0; f < sizeof frames / sizeof frames[0]; ++f) {
        for (int md = 0; md < 4; ++md) {
            for (int rd = 0; rd < 3; ++rd) {
                status("rsprate %s %s %s", frames[f], modes[md], rdps[rd]);
                for (int r = 0; r < 2; ++r) {
                    const char *err = rdp_idle() ? load(frames[f]) : "RDP nao parou";
                    meas_t m = {0};
                    uint32_t cnt = 0;
                    if (!err) {
                        HW_SP_STATUS = 0x2;
                        while (!(HW_SP_STATUS & 0x1)) {}
                        rsp_load(&rsp_rate);
                        REG32(0xA4000FF0) = 0;
                        REG32(0xA4000FF8) = PhysicalAddr(rate_buf);
                        HW_SP_PC = (uint32_t)md * 8;
                        XHALF = 0x400u;
                        if (rd == 0) {
                            disable_interrupts();
                            HW_SP_STATUS = 0x1 | 0x4;
                            const uint32_t c0 = C0_COUNT();
                            while (C0_COUNT() - c0 < 1000000) {}
                            HW_SP_STATUS = 0x2;
                            m.cpu = C0_COUNT() - c0;
                            m.ok = 1;
                            enable_interrupts();
                        } else {
                            HW_SP_STATUS = 0x1 | 0x4;
                            m = rd == 1 ? run() : run_xbus();
                            HW_SP_STATUS = 0x2;
                        }
                        XHALF = 0x800u;
                        while (!(HW_SP_STATUS & 0x1)) {}
                        while (HW_SP_STATUS & 0xC) {}
                        cnt = REG32(0xA4000FF0);
                        if (!m.ok) err = "sem SYNC_FULL em 1 s";
                    }
                    out_printf("%s,%s,%s,%d,%lu,%lu,%lu,%d,%s\n", frames[f], modes[md], rdps[rd], r, (unsigned long)cnt,
                               (unsigned long)m.cpu, (unsigned long)m.pipe, m.ok, err ? err : "");
                    if (err) break;
                }
                out_flush();
            }
        }
    }
    out_end();
}

// DMA do SP na DMEM com o RDP lendo comandos dela (XBUS). No hwrate, DMAs
// de 1 KB seguidas da RDRAM para a DMEM deixaram o RDP do Fox Sports sem
// terminar em 1 s, e ele seguiu travado. Aqui: tamanho, sentido e pausa
// (voltas do RSP entre as DMAs), da carga mais leve para a mais pesada,
// com a mesma carga e os comandos na RDRAM como controle antes de cada uma.
DEFINE_RSP_UCODE(rsp_xdma);
static uint8_t xdma_buf[2048] __attribute__((aligned(16)));
static meas_t xdma_one(const char *frame, int dir, uint32_t len, uint32_t gap, int xbus, uint32_t *cnt, const char **err) {
    meas_t m = {0};
    *cnt = 0;
    *err = rdp_idle() ? load(frame) : "RDP nao parou";
    if (*err) return m;
    HW_SP_STATUS = 0x2;
    while (!(HW_SP_STATUS & 0x1)) {}
    rsp_load(&rsp_xdma);
    REG32(0xA4000FF0) = 0;
    REG32(0xA4000FF4) = gap;
    REG32(0xA4000FEC) = len - 1;
    REG32(0xA4000FF8) = PhysicalAddr(xdma_buf);
    HW_SP_PC = (uint32_t)dir * 8;
    XHALF = 0x400u;
    HW_SP_STATUS = 0x1 | 0x4;
    m = xbus ? run_xbus() : run();
    HW_SP_STATUS = 0x2;
    XHALF = 0x800u;
    while (!(HW_SP_STATUS & 0x1)) {}
    while (HW_SP_STATUS & 0xC) {}
    *cnt = REG32(0xA4000FF0);
    if (!m.ok) *err = "sem SYNC_FULL em 1 s";
    return m;
}
void suite_xbus_dma(void) {
    static const uint32_t gaps[] = {4000, 1000, 250, 60, 0};  // voltas (2 ciclos do RSP cada)
    static const uint32_t lens[] = {64, 256, 1024};
    const char *frame = "FoxSportsCollegeHoops99";
    rsp_init();
    data_cache_hit_writeback_invalidate(xdma_buf, sizeof xdma_buf);
    out_begin("xbusdma");
    out_printf("dir,len,gap,src,rep,count,cpu,pipe,ok,err\n");
    for (int r = 0; r < 2; ++r) {
        const char *err = rdp_idle() ? load(frame) : "RDP nao parou";
        meas_t m = err ? (meas_t){0} : run_xbus();
        out_printf("none,0,0,xbus,%d,0,%lu,%lu,%d,%s\n", r, (unsigned long)m.cpu, (unsigned long)m.pipe, m.ok, err ? err : "");
    }
    out_flush();
    for (unsigned g = 0; g < sizeof gaps / sizeof gaps[0]; ++g) {
        for (int dir = 1; dir >= 0; --dir) {  // escrita (DMEM -> RDRAM) primeiro
            for (unsigned l = 0; l < sizeof lens / sizeof lens[0]; ++l) {
                for (int src = 0; src < 2; ++src) {
                    status("xbusdma %s %lu pausa %lu %s", dir ? "wr" : "rd", (unsigned long)lens[l], (unsigned long)gaps[g], src ? "xbus" : "rdram");
                    for (int r = 0; r < 2; ++r) {
                        uint32_t cnt;
                        const char *err;
                        meas_t m = xdma_one(frame, dir, lens[l], gaps[g], src, &cnt, &err);
                        out_printf("%s,%lu,%lu,%s,%d,%lu,%lu,%lu,%d,%s\n", dir ? "wr" : "rd", (unsigned long)lens[l], (unsigned long)gaps[g],
                                   src ? "xbus" : "rdram", r, (unsigned long)cnt, (unsigned long)m.cpu, (unsigned long)m.pipe, m.ok, err ? err : "");
                        out_flush();
                        if (err) {  // RDP travado: o resto nao mede nada
                            out_end();
                            return;
                        }
                    }
                }
            }
        }
    }
    out_end();
}

// Separa as duas causas possiveis do travamento do xbusdma no console (o RDP
// terminou cedo ou nao terminou com DMAs do SP raras, uma a cada ~8000
// ciclos do RSP): (1) a CPU escreve os comandos na DMEM durante a DMA e a
// escrita se perde; (2) a busca do XBUS le errado durante a DMA.
// dmemcpu: a CPU escreve e le de volta 512 palavras da DMEM 0x000 a 0x7FF
// com o RSP parado ou fazendo DMAs seguidas na DMEM 0x800; conta as
// palavras erradas. xbusfill: uma lista fixa de retangulos na DMEM, escrita
// uma vez com o RSP parado; depois o RDP a le 4 vezes (so registradores do
// DP) com o RSP fazendo DMAs; confere a cor no framebuffer.
static uint16_t xfb[64 * 64] __attribute__((aligned(64)));
static uint32_t xfill_words;
static void xfill_build(uint32_t color) {
    volatile uint32_t *dmem = (volatile uint32_t *)0xA4000000;
    uint32_t n = 0;
#define XPUT(hi, lo) (dmem[n++] = (hi), dmem[n++] = (lo))
    XPUT(0xE7000000u, 0);                                    // SYNC_PIPE
    XPUT(0xFF10003Fu, PhysicalAddr(xfb));                    // SET_COLOR_IMAGE 16 bits, 64 de largura
    XPUT(0xED000000u, 0x00100100u);                          // SET_SCISSOR 64x64
    XPUT(0xEF300000u, 0);                                    // SET_OTHER_MODES: fill
    XPUT(0xF7000000u, color);                                // SET_FILL_COLOR
    for (int r = 0; r < 200; ++r) XPUT(0xF60FC0FCu, 0);      // FILL_RECTANGLE 0..63
    XPUT(0xE9000000u, 0);                                    // SYNC_FULL
#undef XPUT
    xfill_words = n;
}
static void rsp_dma_go(int dir, uint32_t len, uint32_t gap) {
    HW_SP_STATUS = 0x2;
    while (!(HW_SP_STATUS & 0x1)) {}
    while (HW_SP_STATUS & 0xC) {}
    rsp_load(&rsp_xdma);
    REG32(0xA4000FF0) = 0;
    REG32(0xA4000FF4) = gap;
    REG32(0xA4000FEC) = len - 1;
    REG32(0xA4000FF8) = PhysicalAddr(xdma_buf);
    HW_SP_PC = (uint32_t)dir * 8;
    HW_SP_STATUS = 0x1 | 0x4;
}
static uint32_t rsp_dma_stop(void) {
    HW_SP_STATUS = 0x2;
    while (!(HW_SP_STATUS & 0x1)) {}
    while (HW_SP_STATUS & 0xC) {}
    return REG32(0xA4000FF0);
}
void suite_xbus_isolate(void) {
    static const struct { int dir; uint32_t len, gap; const char *name; } L[] = {
        {-1, 0, 0, "none"}, {1, 64, 4000, "wr64_g4000"}, {0, 64, 4000, "rd64_g4000"}, {1, 1024, 4000, "wr1k_g4000"},
        {0, 1024, 4000, "rd1k_g4000"}, {1, 1024, 250, "wr1k_g250"}, {0, 1024, 250, "rd1k_g250"}, {1, 1024, 0, "wr1k_g0"},
        {0, 1024, 0, "rd1k_g0"}};
    const int NL = sizeof L / sizeof L[0];
    rsp_init();
    data_cache_hit_writeback_invalidate(xdma_buf, sizeof xdma_buf);
    volatile uint32_t *dmem = (volatile uint32_t *)0xA4000000;
    out_begin("dmemcpu");
    out_printf("load,words,bad,first_bad,count\n");
    for (int l = 0; l < NL; ++l) {
        status("dmemcpu %s", L[l].name);
        if (L[l].dir >= 0) rsp_dma_go(L[l].dir, L[l].len, L[l].gap);
        uint32_t bad = 0, first = ~0u;
        for (int pass = 0; pass < 8; ++pass) {
            for (uint32_t i = 0; i < 512; ++i) dmem[i] = 0x5A000000u ^ (i * 0x01010101u) ^ (uint32_t)pass;
            for (uint32_t i = 0; i < 512; ++i)
                if (dmem[i] != (0x5A000000u ^ (i * 0x01010101u) ^ (uint32_t)pass)) {
                    if (first == ~0u) first = pass * 512 + i;
                    ++bad;
                }
        }
        const uint32_t cnt = L[l].dir >= 0 ? rsp_dma_stop() : 0;
        out_printf("%s,4096,%lu,%ld,%lu\n", L[l].name, (unsigned long)bad, first == ~0u ? -1L : (long)first, (unsigned long)cnt);
        out_flush();
    }
    out_end();
    out_begin("xbusfill");
    out_printf("load,rep,cpu,pipe,count,pix_ok,ok,err\n");
    volatile uint16_t *fb = UNCACHED(xfb);
    for (int l = 0; l < NL; ++l) {
        for (int r = 0; r < 2; ++r) {
            status("xbusfill %s %d", L[l].name, r);
            const char *err = rdp_idle() ? 0 : "RDP nao parou";
            meas_t m = {0};
            uint32_t cnt = 0, pix = 0;
            if (!err) {
                // FILL_COLOR de 32 bits: as duas metades iguais (pixels pares e impares).
                const uint32_t c16 = 0x0421u * (uint32_t)(l * 2 + r + 1);
                const uint32_t color = c16 << 16 | c16;
                for (int i = 0; i < 64 * 64; ++i) fb[i] = 0;
                HW_SP_STATUS = 0x2;
                while (!(HW_SP_STATUS & 0x1)) {}
                xfill_build(color);
                if (L[l].dir >= 0) rsp_dma_go(L[l].dir, L[l].len, L[l].gap);
                disable_interrupts();
                HW_MI_MODE = 0x800;
                DPC[3] = 0x2 | 0x4 | 0x10 | 0x40 | 0x80 | 0x100 | 0x200;
                const uint32_t c0 = C0_COUNT();
                for (int pass = 0; pass < 4 && !err; ++pass) {
                    DPC[0] = 0;
                    DPC[1] = xfill_words * 4;
                    while (!(HW_MI_INTR & 0x20))
                        if (C0_COUNT() - c0 > 46875000) { err = "sem SYNC_FULL em 1 s"; break; }
                    HW_MI_MODE = 0x800;
                }
                m.cpu = C0_COUNT() - c0;
                m.pipe = DPC[6] & 0xFFFFFF;
                m.ok = !err;
                DPC[3] = 0x1;
                HW_MI_MODE = 0x800;
                enable_interrupts();
                cnt = L[l].dir >= 0 ? rsp_dma_stop() : 0;
                const uint16_t want = (uint16_t)color;
                pix = fb[0] == want && fb[63] == want && fb[64 * 63] == want && fb[64 * 64 - 1] == want && fb[64 * 32 + 32] == want;
            }
            out_printf("%s,%d,%lu,%lu,%lu,%lu,%d,%s\n", L[l].name, r, (unsigned long)m.cpu, (unsigned long)m.pipe, (unsigned long)cnt,
                       (unsigned long)pix, m.ok, err ? err : "");
            out_flush();
            if (err) {
                out_end();
                return;
            }
        }
    }
    out_end();
}

// Custo do fill pela geometria. No xbusiso o console desenhou retangulos de
// 64x64 em 16 bits com largura de imagem 64 a 38 ciclos por linha; o
// modelo (13,3 + 0,2823 por byte, medido em imagens largas) da 49. Suspeita:
// a parte fixa e a troca de pagina da RDRAM (2 KB), que linhas de 128 bytes
// quase nao fazem. Mede largura do retangulo W, largura da imagem S (o passo
// entre linhas), altura H e cor de 16 ou 32 bits, lista na RDRAM.
static uint8_t gfb[128 * 1024] __attribute__((aligned(64)));
static uint64_t glist[4200] __attribute__((aligned(16)));
void suite_fill_geo(void) {
    static const uint32_t Ws[] = {8, 16, 32, 64, 128, 320};
    static const uint32_t Ss[] = {64, 320, 1024};
    static const uint32_t Hs[] = {1, 32};
    out_begin("fillgeo");
    out_printf("bpp,w,s,h,n,pipe,clock,cpu,ok\n");
    volatile uint64_t *L = UNCACHED(glist);
    for (int b = 0; b < 2; ++b) {
        const uint32_t bytes = b ? 4 : 2;
        for (unsigned si = 0; si < 3; ++si) {
            const uint32_t S = Ss[si];
            for (unsigned wi = 0; wi < 6; ++wi) {
                const uint32_t W = Ws[wi];
                if (W > S) continue;
                for (unsigned hi = 0; hi < 2; ++hi) {
                    const uint32_t H = Hs[hi];
                    if (S * bytes * H > sizeof gfb) continue;
                    uint32_t n = (H == 1 ? 262144u : 1048576u) / (W * bytes * H);
                    if (n > 4000) n = 4000;
                    if (n < 4) n = 4;
                    status("fillgeo %lu bpp w %lu s %lu h %lu", (unsigned long)bytes * 8, (unsigned long)W, (unsigned long)S, (unsigned long)H);
                    uint32_t k = 0;
                    L[k++] = 0xE700000000000000ull;
                    L[k++] = ((uint64_t)(0xFF000000u | (b ? 3u : 2u) << 19 | (S - 1)) << 32) | PhysicalAddr(gfb);
                    L[k++] = ((uint64_t)0xED000000u << 32) | ((W << 2) << 12) | (H << 2);  // tesoura no retangulo (12 bits)
                    L[k++] = (uint64_t)0xEF300000u << 32;
                    L[k++] = ((uint64_t)0xF7000000u << 32) | 0x12345678u;
                    const uint32_t xl = (W - 1) << 2, yl = (H - 1) << 2;
                    for (uint32_t r = 0; r < n; ++r) L[k++] = ((uint64_t)(0xF6000000u | xl << 12 | yl) << 32);
                    L[k++] = 0xE900000000000000ull;
                    meas_t m = {0};
                    if (rdp_idle()) {
                        disable_interrupts();
                        HW_MI_MODE = 0x800;
                        DPC[3] = 0x1 | 0x4 | 0x10 | 0x40 | 0x80 | 0x100 | 0x200;
                        const uint32_t c0 = C0_COUNT();
                        DPC[0] = PhysicalAddr(glist);
                        DPC[1] = PhysicalAddr(glist) + k * 8;
                        m.ok = 1;
                        while (!(HW_MI_INTR & 0x20))
                            if (C0_COUNT() - c0 > 46875000) { m.ok = 0; break; }
                        m.cpu = C0_COUNT() - c0;
                        m.clock = DPC[4] & 0xFFFFFF;
                        m.pipe = DPC[6] & 0xFFFFFF;
                        HW_MI_MODE = 0x800;
                        enable_interrupts();
                    }
                    out_printf("%lu,%lu,%lu,%lu,%lu,%lu,%lu,%lu,%d\n", (unsigned long)bytes * 8, (unsigned long)W, (unsigned long)S,
                               (unsigned long)H, (unsigned long)n, (unsigned long)m.pipe, (unsigned long)m.clock, (unsigned long)m.cpu, m.ok);
                    out_flush();
                    if (!m.ok) { out_end(); return; }
                }
            }
        }
    }
    out_end();
}

// Lote de 23/12 (uma ROM, tres suites, da mais segura para a menos).

// spangeo: como o fillgeo, para retangulos em 1 ciclo (simples, com leitura
// da imagem, com Z) e 2 ciclos, 16 bits: largura W, largura da imagem S
// (passo entre linhas) e altura H. A linha de 1 ciclo tem parte fixa de 14 a
// 34 no modelo; o fill mostrou que a parte fixa media era troca de pagina.
static uint8_t gzb[64 * 1024] __attribute__((aligned(64)));
void suite_span_geo(void) {
    static const struct { const char *name; uint32_t hi, lo; } M[] = {
        {"1c", 0xEF000000u, 0x00000000u},
        {"1c_imrd", 0xEF000000u, 0x00504040u},   // force_blend + leitura da imagem
        {"1c_z", 0xEF000000u, 0x00000034u},      // z_compare + z_update, Z do primitivo
        {"1c_z_imrd", 0xEF000000u, 0x00504074u},
        {"2c", 0xEF100000u, 0x00000000u}};
    static const uint32_t Ws[] = {8, 32, 128, 320};
    static const uint32_t Ss[] = {64, 320, 1024};
    static const uint32_t Hs[] = {1, 32};
    out_begin("spangeo");
    out_printf("mode,w,s,h,n,pipe,clock,cpu,ok,ci,zi\n");
    volatile uint64_t *L = UNCACHED(glist);
    for (unsigned mi = 0; mi < sizeof M / sizeof M[0]; ++mi) {
        for (unsigned si = 0; si < 3; ++si) {
            const uint32_t S = Ss[si];
            for (unsigned wi = 0; wi < 4; ++wi) {
                const uint32_t W = Ws[wi];
                if (W > S) continue;
                for (unsigned hi = 0; hi < 2; ++hi) {
                    const uint32_t H = Hs[hi];
                    uint32_t n = (H == 1 ? 65536u : 262144u) / (W * H);
                    if (n > 2000) n = 2000;
                    if (n < 4) n = 4;
                    status("spangeo %s w %lu s %lu h %lu", M[mi].name, (unsigned long)W, (unsigned long)S, (unsigned long)H);
                    uint32_t k = 0;
                    L[k++] = 0xE700000000000000ull;
                    L[k++] = ((uint64_t)(0xFF000000u | 2u << 19 | (S - 1)) << 32) | PhysicalAddr(gfb);
                    L[k++] = ((uint64_t)0xFE000000u << 32) | PhysicalAddr(gzb);
                    L[k++] = ((uint64_t)0xED000000u << 32) | ((W << 2) << 12) | (H << 2);
                    L[k++] = ((uint64_t)M[mi].hi << 32) | M[mi].lo;
                    L[k++] = 0xFCFFFFFFFFFDF6FBull;                     // combinador: cor do primitivo
                    L[k++] = ((uint64_t)0xFA000000u << 32) | 0x80808080u;  // SET_PRIM_COLOR
                    L[k++] = ((uint64_t)0xEE000000u << 32) | 0x10000000u;  // SET_PRIM_DEPTH
                    const uint32_t xl = W << 2, yl = H << 2;  // 1 e 2 ciclos: borda de fora
                    for (uint32_t r = 0; r < n; ++r) L[k++] = ((uint64_t)(0xF6000000u | xl << 12 | yl) << 32);
                    L[k++] = 0xE900000000000000ull;
                    // Z no maximo: toda escrita passa na comparacao.
                    volatile uint16_t *z = UNCACHED(gzb);
                    for (uint32_t i = 0; i < sizeof gzb / 2; ++i) z[i] = 0xFFFC;
                    meas_t m = {0};
                    if (rdp_idle()) {
                        disable_interrupts();
                        HW_MI_MODE = 0x800;
                        DPC[3] = 0x1 | 0x4 | 0x10 | 0x40 | 0x80 | 0x100 | 0x200;
                        const uint32_t c0 = C0_COUNT();
                        DPC[0] = PhysicalAddr(glist);
                        DPC[1] = PhysicalAddr(glist) + k * 8;
                        m.ok = 1;
                        while (!(HW_MI_INTR & 0x20))
                            if (C0_COUNT() - c0 > 46875000) { m.ok = 0; break; }
                        m.cpu = C0_COUNT() - c0;
                        m.clock = DPC[4] & 0xFFFFFF;
                        m.pipe = DPC[6] & 0xFFFFFF;
                        HW_MI_MODE = 0x800;
                        enable_interrupts();
                    }
                    out_printf("%s,%lu,%lu,%lu,%lu,%lu,%lu,%lu,%d,%08lX,%08lX\n", M[mi].name, (unsigned long)W, (unsigned long)S, (unsigned long)H,
                               (unsigned long)n, (unsigned long)m.pipe, (unsigned long)m.clock, (unsigned long)m.cpu, m.ok,
                               (unsigned long)PhysicalAddr(gfb), (unsigned long)PhysicalAddr(gzb));
                    out_flush();
                    if (!m.ok) { out_end(); return; }
                }
            }
        }
    }
    out_end();
}

// submit: custo de retomar o RDP. No Fox Sports o RSP entrega os comandos
// aos poucos pelo XBUS e o RDP para e volta muitas vezes por quadro. 256
// retangulos de fill 64x8 entregues em pedacos de K comandos: so DPC_END
// (continua a lista) ou DPC_START + DPC_END (lista nova), esperando o RDP
// parar e mais D ticks antes do pedaco seguinte; lista na RDRAM ou na DMEM
// (escrita uma vez, com o RSP parado). busy = soma dos tempos entre a
// entrega e o RDP parar; os contadores do DP mostram o que ele conta parado.
void suite_submit(void) {
    static const uint32_t Ks[] = {256, 64, 16, 4, 1};
    static const uint32_t Ds[] = {0, 200, 2000};
    out_begin("submit");
    out_printf("src,style,k,d,rep,busy,cpu,clock,buf,pipe,ok\n");
    volatile uint64_t *L = UNCACHED(glist);
    volatile uint32_t *dmem = (volatile uint32_t *)0xA4000000;
    HW_SP_STATUS = 0x2;
    while (!(HW_SP_STATUS & 0x1)) {}
    for (int src = 0; src < 2; ++src) {
        // Preparo (modo e imagem) numa lista propria com SYNC_FULL.
        uint32_t k = 0;
        L[k++] = 0xE700000000000000ull;
        L[k++] = ((uint64_t)(0xFF000000u | 2u << 19 | 63u) << 32) | PhysicalAddr(gfb);
        L[k++] = ((uint64_t)0xED000000u << 32) | ((64u << 2) << 12) | (64u << 2);
        L[k++] = (uint64_t)0xEF300000u << 32;
        L[k++] = ((uint64_t)0xF7000000u << 32) | 0x12341234u;
        L[k++] = 0xE900000000000000ull;
        const uint32_t prep = k;
        const uint32_t rect_hi = 0xF6000000u | (63u << 2) << 12 | (7u << 2);
        for (uint32_t r = 0; r < 256; ++r) L[k++] = (uint64_t)rect_hi << 32;
        if (src)
            for (uint32_t r = 0; r < 256; ++r) dmem[r * 2] = rect_hi, dmem[r * 2 + 1] = 0;
        const uint32_t base = src ? 0 : PhysicalAddr(glist) + prep * 8;
        for (int style = 0; style < 2; ++style) {
            for (unsigned ki = 0; ki < 5; ++ki) {
                for (unsigned di = 0; di < 3; ++di) {
                    const uint32_t K = Ks[ki], D = Ds[di];
                    if (K == 256 && D) continue;
                    status("submit %s %s k %lu d %lu", src ? "xbus" : "rdram", style ? "start" : "end", (unsigned long)K, (unsigned long)D);
                    for (int r = 0; r < 2; ++r) {
                        int ok = rdp_idle();
                        uint32_t busy = 0, cpu = 0, clock = 0, buf = 0, pipe = 0;
                        if (ok) {
                            disable_interrupts();
                            HW_MI_MODE = 0x800;
                            DPC[3] = 0x1;
                            DPC[0] = PhysicalAddr(glist);
                            DPC[1] = PhysicalAddr(glist) + prep * 8;
                            uint32_t c0 = C0_COUNT();
                            while (!(HW_MI_INTR & 0x20))
                                if (C0_COUNT() - c0 > 46875000) { ok = 0; break; }
                            HW_MI_MODE = 0x800;
                            DPC[3] = (src ? 0x2 : 0x1) | 0x40 | 0x80 | 0x100 | 0x200;
                            c0 = C0_COUNT();
                            for (uint32_t i = 0; i < 256 && ok; i += K) {
                                const uint32_t t0 = C0_COUNT();
                                if (style || i == 0) DPC[0] = base + i * 8;
                                DPC[1] = base + (i + K) * 8;
                                while ((DPC[3] & (0x40 | 0x100 | 0x200 | 0x400)) || (DPC[2] & 0xFFFFFF) != ((base + (i + K) * 8) & 0xFFFFFF))
                                    if (C0_COUNT() - t0 > 46875000) { ok = 0; break; }
                                const uint32_t t1 = C0_COUNT();
                                busy += t1 - t0;
                                while (C0_COUNT() - t1 < D) {}
                            }
                            cpu = C0_COUNT() - c0;
                            clock = DPC[4] & 0xFFFFFF;
                            buf = DPC[5] & 0xFFFFFF;
                            pipe = DPC[6] & 0xFFFFFF;
                            // SYNC_FULL de fecho: solta o pipe.
                            DPC[3] = 0x1;
                            DPC[0] = PhysicalAddr(glist) + (prep - 1) * 8;
                            DPC[1] = PhysicalAddr(glist) + prep * 8;
                            const uint32_t c1 = C0_COUNT();
                            while (!(HW_MI_INTR & 0x20))
                                if (C0_COUNT() - c1 > 46875000) { ok = 0; break; }
                            HW_MI_MODE = 0x800;
                            enable_interrupts();
                        }
                        out_printf("%s,%s,%lu,%lu,%d,%lu,%lu,%lu,%lu,%lu,%d\n", src ? "xbus" : "rdram", style ? "start" : "end", (unsigned long)K,
                                   (unsigned long)D, r, (unsigned long)busy, (unsigned long)cpu, (unsigned long)clock, (unsigned long)buf,
                                   (unsigned long)pipe, ok);
                        out_flush();
                        if (!ok) { out_end(); return; }
                    }
                }
            }
        }
    }
    out_end();
}

// load3: o que o Fox Sports tem ligado alem de CPU e RSP: o AI tocando (uma
// interrupcao por campo no jogo) e a leitura da PIF pelo SI (uma por quadro).
void suite_load3(void) {
    static const struct { int kind; uint32_t gap; const char *name; } K[] = {
        {0, 0, "none"}, {14, 0, "ai_32k"}, {15, 2000, "si_g2000"}, {15, 0, "si_g0"}, {0, 0, "none_after"}};
    const char *frame = "FoxSportsCollegeHoops99";
    out_begin("load3");
    out_printf("load,rep,pipe,cpu,ops,ok,err\n");
    for (unsigned k = 0; k < sizeof K / sizeof K[0]; ++k) {
        status("carga3 %s", K[k].name);
        for (int r = 0; r < 2; ++r) {
            const char *err = rdp_idle() ? load(frame) : "RDP nao parou";
            meas_t m = {0};
            if (!err) {
                if (K[k].kind == 14) {
                    memset(load_buf, 0, 4096);
                    data_cache_hit_writeback_invalidate(load_buf, 4096);
                    REG32(0xA4500010) = 48681812 / 32000 - 1;
                    REG32(0xA4500014) = 15;
                    REG32(0xA4500008) = 1;
                }
                // SI fora da mascara do MI: a leitura da PIF feita aqui nao
                // pode cair no tratador de joybus da libdragon.
                const uint32_t si_mask = REG32(0xA430000C) & 0x2;
                if (K[k].kind == 15) REG32(0xA430000C) = 0x4;
                load_kind = K[k].kind;
                load_gap = K[k].gap;
                load_ops = 0;
                load_next = C0_COUNT();
                m = run();
                load_kind = 0;
                if (K[k].kind == 14) {
                    REG32(0xA4500008) = 0;
                    REG32(0xA450000C) = 0;
                }
                if (K[k].kind == 15) {
                    const uint32_t w0 = C0_COUNT();
                    while ((REG32(0xA4800018) & 3) && C0_COUNT() - w0 < 46875000) {}
                    REG32(0xA4800018) = 0;
                    if (si_mask) REG32(0xA430000C) = 0x8;
                }
                if (!m.ok) err = "sem SYNC_FULL em 1 s";
            }
            out_printf("%s,%d,%lu,%lu,%lu,%d,%s\n", K[k].name, r, (unsigned long)m.pipe, (unsigned long)m.cpu, (unsigned long)load_ops, m.ok,
                       err ? err : "");
            out_flush();
            if (err) break;
        }
    }
    out_end();
}

// Lote 2 (24/12): uma ROM, duas suites.

// start: latencia de partida do RDP. Tempo do DPC_END ate a interrupcao do
// SYNC_FULL para: so o SYNC_FULL depois de outro SYNC_FULL (RDP de todo
// parado); um retangulo de fill 8x1 e o SYNC_FULL na mesma lista; e o
// retangulo numa lista, espera o estado limpar e mais D ticks, e o SYNC_FULL
// em continuacao (so DPC_END). O submit mostrou retomada quase de graca no
// meio da lista; o modelo cobra 54 ciclos em toda partida.
void suite_start(void) {
    static const uint32_t Ds[] = {0, 100, 1000, 10000, 100000};
    out_begin("start");
    out_printf("case,d,rep,ticks,clock,buf,pipe,ok\n");
    volatile uint64_t *L = UNCACHED(glist);
    uint32_t k = 0;
    L[k++] = 0xE700000000000000ull;
    L[k++] = ((uint64_t)(0xFF000000u | 2u << 19 | 63u) << 32) | PhysicalAddr(gfb);
    L[k++] = ((uint64_t)0xED000000u << 32) | ((64u << 2) << 12) | (64u << 2);
    L[k++] = (uint64_t)0xEF300000u << 32;
    L[k++] = ((uint64_t)0xF7000000u << 32) | 0x12341234u;
    L[k++] = 0xE900000000000000ull;
    const uint32_t prep = k;
    L[k++] = (uint64_t)(0xF6000000u | (7u << 2) << 12) << 32;  // retangulo 8x1
    L[k++] = 0xE900000000000000ull;
    const uint32_t base = PhysicalAddr(glist);
    for (int c = 0; c < 3; ++c) {
        for (unsigned di = 0; di < (c == 2 ? 5u : 1u); ++di) {
            for (int r = 0; r < 8; ++r) {
                int ok = rdp_idle();
                uint32_t ticks = 0, clock = 0, buf = 0, pipe = 0;
                if (ok) {
                    disable_interrupts();
                    HW_MI_MODE = 0x800;
                    DPC[3] = 0x1;
                    DPC[0] = base;
                    DPC[1] = base + prep * 8;
                    uint32_t c0 = C0_COUNT();
                    while (!(HW_MI_INTR & 0x20))
                        if (C0_COUNT() - c0 > 46875000) { ok = 0; break; }
                    HW_MI_MODE = 0x800;
                    c0 = C0_COUNT();
                    while (C0_COUNT() - c0 < 20000) {}  // tudo parado
                    DPC[3] = 0x40 | 0x80 | 0x100 | 0x200;
                    uint32_t t0;
                    if (c == 0) {  // so o SYNC_FULL
                        t0 = C0_COUNT();
                        DPC[0] = base + (prep + 1) * 8;
                        DPC[1] = base + (prep + 2) * 8;
                    } else if (c == 1) {  // retangulo + SYNC_FULL
                        t0 = C0_COUNT();
                        DPC[0] = base + prep * 8;
                        DPC[1] = base + (prep + 2) * 8;
                    } else {  // retangulo; espera; SYNC_FULL em continuacao
                        DPC[0] = base + prep * 8;
                        DPC[1] = base + (prep + 1) * 8;
                        const uint32_t w0 = C0_COUNT();
                        while ((DPC[3] & (0x40 | 0x100 | 0x200 | 0x400)) && C0_COUNT() - w0 < 46875000) {}
                        const uint32_t w1 = C0_COUNT();
                        while (C0_COUNT() - w1 < Ds[di]) {}
                        t0 = C0_COUNT();
                        DPC[1] = base + (prep + 2) * 8;
                    }
                    while (!(HW_MI_INTR & 0x20))
                        if (C0_COUNT() - t0 > 46875000) { ok = 0; break; }
                    ticks = C0_COUNT() - t0;
                    clock = DPC[4] & 0xFFFFFF;
                    buf = DPC[5] & 0xFFFFFF;
                    pipe = DPC[6] & 0xFFFFFF;
                    HW_MI_MODE = 0x800;
                    enable_interrupts();
                }
                out_printf("%s,%lu,%d,%lu,%lu,%lu,%lu,%d\n", c == 0 ? "sync" : c == 1 ? "rect_sync" : "rect_wait_sync", (unsigned long)(c == 2 ? Ds[di] : 0),
                           r, (unsigned long)ticks, (unsigned long)clock, (unsigned long)buf, (unsigned long)pipe, ok);
                if (!ok) { out_end(); return; }
            }
            out_flush();
        }
    }
    out_end();
}

// texgeo: retangulos e triangulos por modo, textura e geometria, com os
// pixels conferidos. A telemetria do Fox Sports mostrou um retangulo
// texturizado de 552x168 em 1 ciclo com leitura da imagem (imagem de 640)
// a 3,72 ciclos por pixel; o modelo da 2,10 e o retangulo liso no mesmo
// modo mede 2,15 em 320. Varre: modo (1 e 2 ciclos, copia; leitura da
// imagem; Z passando e falhando), textura (RGBA16 1:1, I4 1:1, I4 parada
// como no jogo), largura 8 a 640, imagem de 320 e 640, altura 1 e 32. Os
// triangulos sao retangulos pelo caminho do triangulo (lados verticais).
// Cada linha traz todos os contadores, quantos pixels de cor e de Z mudaram
// e a soma dos dois buffers; n = 0 e so o preparo.
static uint8_t tfb[640 * 2 * 34] __attribute__((aligned(64)));
static uint8_t tzb[640 * 2 * 34] __attribute__((aligned(64)));
static uint8_t ttex[2 * 2048] __attribute__((aligned(64)));  // RGBA16 32x32, I4 64x64
typedef struct { const char *name; uint32_t hi, lo; int z; } tmode_t;  // z: 0 sem, 1 passa, 2 falha
static int tex_once, tex_half;  // um desenho so; Z inicial alternado (pixels impares falham)
// Padrao do Z inicial reprovado (lote 5): 0 nenhum, 1 pixels impares, 2 metade
// esquerda, 3 a 6 blocos alternados de 8, 16, 32 e 64 pixels, 7 linhas
// impares, 8 tres quartos da direita, 9 tres de cada quatro pixels.
static int tex_zpat;
static uint32_t tex_coff, tex_zoff;  // deslocamento em bytes da imagem de cor e do Z (lote 6)
static uint32_t tex_zw, tex_zs;
static int zfails(uint32_t i) {
    const uint32_t x = i % tex_zs, y = i / tex_zs;
    switch (tex_half ? 1 : tex_zpat) {
    case 1: return x & 1;
    case 2: return x < tex_zw / 2;
    case 3: return (x >> 3) & 1;
    case 4: return (x >> 4) & 1;
    case 5: return (x >> 5) & 1;
    case 6: return (x >> 6) & 1;
    case 7: return y & 1;
    case 8: return x >= tex_zw / 4;
    case 9: return (x & 3) != 0;
    case 10: return ((x + 8) >> 4) & 1;
    case 11: return ((x + 16) >> 5) & 1;
    default: return 0;
    }
}
static int tex_row(int tri, const tmode_t *M, int tex, uint32_t W, uint32_t S, uint32_t H, int setup_only) {
    static const char *tn[] = {"-", "rgba16", "i4", "i4const"};
    volatile uint64_t *L = UNCACHED(glist);
    uint8_t *const tfbp = tfb + tex_coff, *const tzbp = tzb + tex_zoff;
    const uint32_t cyc = (M->hi >> 20) & 3;
    uint32_t n = setup_only ? 0 : (H == 1 ? 32768u : 131072u) / (W * H);
    if (!setup_only && n > 1500) n = 1500;
    if (!setup_only && n < 2) n = 2;
    if (!setup_only && tex_once) n = 1;
    status("texgeo %s %s %s w %lu s %lu h %lu", tri ? "tri" : "rect", M->name, tn[tex], (unsigned long)W, (unsigned long)S, (unsigned long)H);
    // Buffers: cor 0x5555; Z no maximo (passa) ou zero (falha).
    const uint32_t bytes = S * 2 * H;
    const uint16_t zinit = M->z == 2 ? 0x0000 : 0xFFFC;
    uint16_t *cf = (uint16_t *)tfbp, *zf = (uint16_t *)tzbp;
    tex_zw = W, tex_zs = S;
    for (uint32_t i = 0; i < bytes / 2; ++i) cf[i] = 0x5555, zf[i] = zfails(i) ? 0 : zinit;
    data_cache_hit_writeback_invalidate(tfbp, bytes);
    data_cache_hit_writeback_invalidate(tzbp, bytes);
    uint32_t k = 0;
    L[k++] = 0xE700000000000000ull;
    L[k++] = ((uint64_t)(0xFF000000u | 2u << 19 | (S - 1)) << 32) | PhysicalAddr(tfbp);
    L[k++] = ((uint64_t)0xFE000000u << 32) | PhysicalAddr(tzbp);
    L[k++] = ((uint64_t)0xED000000u << 32) | ((W << 2) << 12) | (H << 2);
    L[k++] = ((uint64_t)M->hi << 32) | M->lo;
    L[k++] = tex ? 0xFC119623FF2FFFFFull : 0xFCFFFFFFFFFDF6FBull;
    L[k++] = ((uint64_t)0xFA000000u << 32) | 0x80808080u;  // SET_PRIM_COLOR
    L[k++] = ((uint64_t)0xFB000000u << 32) | 0x80808080u;  // SET_ENV_COLOR
    L[k++] = ((uint64_t)0xEE000000u << 32) | 0x10000000u;  // SET_PRIM_DEPTH
    if (tex == 1) {  // RGBA16 32x32
        L[k++] = ((uint64_t)(0xFD100000u | 31u) << 32) | PhysicalAddr(ttex);
        L[k++] = ((uint64_t)0xF5100000u << 32) | 0x07000000u;
        L[k++] = 0xE600000000000000ull;
        L[k++] = ((uint64_t)0xF3000000u << 32) | 0x073FF100u;
        L[k++] = 0xE700000000000000ull;
        L[k++] = ((uint64_t)0xF5101000u << 32) | 0x00014050u;
        L[k++] = ((uint64_t)0xF2000000u << 32) | 0x0007C07Cu;
    } else if (tex) {  // I4 64x64, carregada como 16 bits
        L[k++] = ((uint64_t)(0xFD900000u) << 32) | (PhysicalAddr(ttex) + 2048);
        L[k++] = ((uint64_t)0xF5900000u << 32) | 0x07000000u;
        L[k++] = 0xE600000000000000ull;
        L[k++] = ((uint64_t)0xF3000000u << 32) | 0x073FF200u;
        L[k++] = 0xE700000000000000ull;
        L[k++] = ((uint64_t)0xF5800800u << 32) | 0x00018060u;
        L[k++] = ((uint64_t)0xF2000000u << 32) | 0x000FC0FCu;
    }
    const uint32_t ds = tex == 3 ? 1 : cyc == 2 ? 0x1000 : 0x400, dt = tex == 3 ? 1 : 0x400;
    for (uint32_t r = 0; r < n; ++r) {
        if (tri) {
            // Lados verticais: XH = 0 (lado maior, a esquerda), XM = XL = W.
            const uint32_t op = 0x08u | (tex ? 2u : 0u) | (M->z ? 1u : 0u);
            L[k++] = ((uint64_t)(op << 24 | 0x00800000u | (H << 2)) << 32) | ((uint64_t)(H << 2) << 16) | 0;
            L[k++] = (uint64_t)(W << 16) << 32;
            L[k++] = 0;
            L[k++] = (uint64_t)(W << 16) << 32;
            if (tex) {
                const uint64_t st = tex == 3 ? 1 : 32;  // texel por pixel em s10.5
                L[k++] = tex == 3 ? (uint64_t)0x0080 << 48 : 0;
                L[k++] = st << 48;
                L[k++] = 0;
                L[k++] = 0;
                L[k++] = st << 32;   // DtDe
                L[k++] = st << 32;   // DtDy
                L[k++] = 0;
                L[k++] = 0;
            }
            if (M->z) {
                L[k++] = (uint64_t)0x10000000u << 32;
                L[k++] = 0;
            }
        } else if (tex) {
            const uint32_t xl = (cyc == 2 ? W - 1 : W) << 2, yl = (cyc == 2 ? H - 1 : H) << 2;
            L[k++] = ((uint64_t)(0xE4000000u | xl << 12 | yl) << 32);
            L[k++] = ((uint64_t)(tex == 3 ? 0x0080u : 0u) << 48) | ((uint64_t)ds << 16) | dt;
        } else {
            L[k++] = ((uint64_t)(0xF6000000u | (W << 2) << 12 | (H << 2)) << 32);
        }
    }
    L[k++] = 0xE900000000000000ull;
    meas_t m = {0};
    if (rdp_idle()) {
        disable_interrupts();
        HW_MI_MODE = 0x800;
        DPC[3] = 0x1 | 0x4 | 0x10 | 0x40 | 0x80 | 0x100 | 0x200;
        const uint32_t c0 = C0_COUNT();
        DPC[0] = PhysicalAddr(glist);
        DPC[1] = PhysicalAddr(glist) + k * 8;
        m.ok = 1;
        while (!(HW_MI_INTR & 0x20))
            if (C0_COUNT() - c0 > 2 * 46875000u) { m.ok = 0; break; }
        m.cpu = C0_COUNT() - c0;
        m.clock = DPC[4] & 0xFFFFFF;
        m.cmd = DPC[5] & 0xFFFFFF;
        m.pipe = DPC[6] & 0xFFFFFF;
        m.tmem = DPC[7] & 0xFFFFFF;
        HW_MI_MODE = 0x800;
        enable_interrupts();
    }
    // Pixels: quantos mudaram e a soma de cada buffer (linhas 0..H-1).
    const volatile uint16_t *uc = UNCACHED(tfbp), *uz = UNCACHED(tzbp);
    uint32_t wr = 0, zwr = 0, sc = 0, sz = 0;
    for (uint32_t i = 0; i < bytes / 2; ++i) {
        const uint16_t a = uc[i], b = uz[i];
        wr += a != 0x5555;
        zwr += b != (zfails(i) ? 0 : zinit);
        sc = (sc << 1 | sc >> 31) ^ a;
        sz = (sz << 1 | sz >> 31) ^ b;
    }
    out_printf("%s,%s,%s,%lu,%lu,%lu,%lu,%lu,%lu,%lu,%lu,%lu,%d,%lu,%lu,%08lX,%08lX\n", tri ? "tri" : "rect", M->name, tn[tex], (unsigned long)W,
               (unsigned long)S, (unsigned long)H, (unsigned long)n, (unsigned long)m.pipe, (unsigned long)m.clock, (unsigned long)m.cmd,
               (unsigned long)m.tmem, (unsigned long)m.cpu, m.ok, (unsigned long)wr, (unsigned long)zwr, (unsigned long)sc, (unsigned long)sz);
    out_flush();
    return m.ok;
}
void suite_tex_geo(void) {
    static const tmode_t PL[] = {  // sem textura
        {"1c", 0xEF000C3Fu, 0x00000000u, 0},
        {"1c_imrd", 0xEF000C3Fu, 0x00504344u, 0},
        {"1c_z", 0xEF000C3Fu, 0x00000034u, 1},
        {"1c_zfail", 0xEF000C3Fu, 0x00000034u, 2},
        {"1c_z_imrd", 0xEF000C3Fu, 0x00504374u, 1},
        {"2c", 0xEF100C3Fu, 0x00000000u, 0},
        {"2c_imrd", 0xEF100C3Fu, 0x00504344u, 0}};
    static const tmode_t TX[] = {  // com textura
        {"1c", 0xEF000C3Fu, 0x00000000u, 0},
        {"1c_imrd", 0xEF000C3Fu, 0x00504344u, 0},  // o modo do Fox Sports
        {"1c_z", 0xEF000C3Fu, 0x00000034u, 1},
        {"1c_zfail", 0xEF000C3Fu, 0x00000034u, 2},
        {"1c_z_imrd", 0xEF000C3Fu, 0x00504374u, 1},
        {"2c", 0xEF100C3Fu, 0x00000000u, 0},
        {"2c_imrd", 0xEF100C3Fu, 0x00504344u, 0}};
    static const tmode_t CP = {"copy", 0xEF200C3Fu, 0x00000000u, 0};
    static const struct { uint32_t w, s; } G[] = {{8, 320}, {32, 320}, {128, 320}, {320, 320}, {8, 640}, {32, 640}, {128, 640}, {320, 640}, {552, 640}, {640, 640}};
    static const struct { uint32_t w, s; } GT[] = {{32, 320}, {320, 320}, {32, 640}, {320, 640}, {640, 640}};
    // Texturas: RGBA16 com alfa ligado; I4 em degraus.
    uint16_t *t16 = (uint16_t *)ttex;
    for (uint32_t i = 0; i < 1024; ++i) t16[i] = (uint16_t)(((i * 2654435761u) >> 16) | 1);
    for (uint32_t i = 0; i < 2048; ++i) ttex[2048 + i] = (uint8_t)(i * 37 + (i >> 5));
    data_cache_hit_writeback_invalidate(ttex, sizeof ttex);
    out_begin("texgeo");
    out_printf("kind,mode,tex,w,s,h,n,pipe,clock,buf,tmem,cpu,ok,wr,zwr,sum_c,sum_z\n");
    // Retangulos lisos.
    for (unsigned mi = 0; mi < sizeof PL / sizeof PL[0]; ++mi) {
        if (!tex_row(0, &PL[mi], 0, 8, 320, 1, 1)) goto done;
        for (unsigned g = 0; g < sizeof G / sizeof G[0]; ++g)
            for (uint32_t H = 1; H <= 32; H += 31)
                if (!tex_row(0, &PL[mi], 0, G[g].w, G[g].s, H, 0)) goto done;
    }
    // Retangulos com textura.
    for (int tex = 1; tex <= 3; ++tex) {
        for (unsigned mi = 0; mi < sizeof TX / sizeof TX[0]; ++mi) {
            if (!tex_row(0, &TX[mi], tex, 8, 320, 1, 1)) goto done;
            for (unsigned g = 0; g < sizeof G / sizeof G[0]; ++g)
                for (uint32_t H = 1; H <= 32; H += 31)
                    if (!tex_row(0, &TX[mi], tex, G[g].w, G[g].s, H, 0)) goto done;
        }
    }
    if (!tex_row(0, &CP, 1, 8, 320, 1, 1)) goto done;
    for (unsigned g = 0; g < sizeof G / sizeof G[0]; ++g)
        for (uint32_t H = 1; H <= 32; H += 31)
            if (!tex_row(0, &CP, 1, G[g].w, G[g].s, H, 0)) goto done;
    // Triangulos (por ultimo: caminho novo no teste).
    for (unsigned mi = 0; mi < sizeof PL / sizeof PL[0]; ++mi)
        for (unsigned g = 0; g < sizeof GT / sizeof GT[0]; ++g)
            if (!tex_row(1, &PL[mi], 0, GT[g].w, GT[g].s, 32, 0)) goto done;
    for (int tex = 1; tex <= 3; tex += 2)
        for (unsigned mi = 0; mi < sizeof TX / sizeof TX[0]; ++mi)
            for (unsigned g = 0; g < sizeof GT / sizeof GT[0]; ++g)
                if (!tex_row(1, &TX[mi], tex, GT[g].w, GT[g].s, 32, 0)) goto done;
done:
    out_end();
}

// Lote 3 (24/12): ring, zclean, narrow, syncn, env.

// ring: a lista de um quadro entregue ao RDP pelo RSP por um anel na DMEM
// (rsp_ring.S), como no Fox Sports. No jogo o quadro leva 1,6 vez o tempo da
// lista isolada, e a mesma lista pelo XBUS copiada pela CPU so 13% a mais.
// Varia: esperar o RDP parar a cada volta ou escrever adiantado com o RDP
// ocupado (START e END pendentes), consulta sem parar ou rara, DPC_END por
// comando ou por passada, anel de 1080 bytes (o do jogo) ou 2048. Linhas
// rdram: a lista da RDRAM com o RSP parado, consultando DPC_STATUS ou
// DPC_CURRENT sem parar.
DEFINE_RSP_UCODE(rsp_ring);
static uint8_t recbuf[184 * 1024] __attribute__((aligned(16)));
static void rsp_halt(void) {
    HW_SP_STATUS = 0x2;
    while (!(HW_SP_STATUS & 0x1)) {}
}
void suite_ring(void) {
    static const char *frames[] = {"FoxSportsCollegeHoops99", "007GoldenEyeUSAzip", "LegendofZeldaTheOcarinao", "Pilotwings64USAzip"};
    static const uint32_t modes[] = {0, 4, 2, 1, 3};
    static const uint32_t rings[] = {1080, 2048};
    volatile uint32_t *dmem = (volatile uint32_t *)0xA4000000;
    rsp_init();
    out_begin("ring");
    out_printf("name,src,mode,ring,rep,cpu,clock,buf,pipe,tmem,wrapw,roomw,sp,ok,crc_c,err\n");
    for (unsigned f = 0; f < sizeof frames / sizeof frames[0]; ++f) {
        // Linhas de referencia: RDRAM com o RSP parado e consultando.
        for (int pm = 0; pm < 3; ++pm) {
            for (int r = 0; r < 2; ++r) {
                status("ring %s rdram %d", frames[f], pm);
                const char *err = rdp_idle() ? load(frames[f]) : "RDP nao parou";
                if (!err && nsync != 1) err = "mais de um SYNC_FULL";
                meas_t m = {0};
                uint32_t crc = 0;
                if (!err) {
                    rsp_halt();
                    if (pm) {
                        rsp_load(&rsp_ring);
                        HW_SP_PC = (uint32_t)pm * 8;
                        HW_SP_STATUS = 0x1 | 0x4;
                    }
                    m = run();
                    rsp_halt();
                    if (!m.ok) err = "sem SYNC_FULL em 1 s";
                    crc = crc32_of(ci_addr, ci_width * 240 * (ci_size == 3 ? 4 : 2));
                }
                out_printf("%s,rdram,%s,0,%d,%lu,%lu,%lu,%lu,%lu,0,0,0,%d,%08lX,%s\n", frames[f], pm == 0 ? "none" : pm == 1 ? "pollst" : "pollcur", r,
                           (unsigned long)m.cpu, (unsigned long)m.clock, (unsigned long)m.cmd, (unsigned long)m.pipe, (unsigned long)m.tmem, m.ok,
                           (unsigned long)crc, err ? err : "");
                if (err) break;
            }
            out_flush();
        }
        for (unsigned ri = 0; ri < 2; ++ri) {
            for (unsigned mi = 0; mi < sizeof modes / sizeof modes[0]; ++mi) {
                for (int r = 0; r < 2; ++r) {
                    status("ring %s modo %lu anel %lu", frames[f], (unsigned long)modes[mi], (unsigned long)rings[ri]);
                    const char *err = rdp_idle() ? load(frames[f]) : "RDP nao parou";
                    if (!err && nsync != 1) err = "mais de um SYNC_FULL";
                    meas_t m = {0};
                    uint32_t crc = 0, ww = 0, rw = 0, sp = 0;
                    if (!err) {
                        // Registros: tamanho em bytes (8 bytes) e o comando.
                        const volatile uint64_t *w = UNCACHED(cmd_at);
                        volatile uint64_t *rec = UNCACHED(recbuf);
                        uint32_t k = 0, ncmd = 0;
                        for (uint32_t i = 0; i < cut[0];) {
                            const uint32_t n = words_of(w[i]);
                            if ((k + n + 1 + 24) * 8 > sizeof recbuf) { err = "lista grande demais"; break; }
                            rec[k++] = (uint64_t)(n * 8) << 32;
                            for (uint32_t q = 0; q < n; ++q) rec[k++] = w[i + q];
                            i += n;
                            ++ncmd;
                        }
                        if (!err) {
                            tmem_clear();
                            rsp_halt();
                            rsp_load(&rsp_ring);
                            dmem[0xFC0 / 4] = PhysicalAddr(recbuf);
                            dmem[0xFC4 / 4] = ncmd;
                            dmem[0xFC8 / 4] = modes[mi];
                            dmem[0xFCC / 4] = 0x400;
                            dmem[0xFD0 / 4] = 0x400 + rings[ri];
                            dmem[0xFE0 / 4] = dmem[0xFE4 / 4] = 0;
                            disable_interrupts();
                            HW_MI_MODE = 0x800;
                            DPC[3] = 0x2 | 0x4 | 0x10 | 0x40 | 0x80 | 0x100 | 0x200;
                            HW_SP_PC = 0;
                            const uint32_t c0 = C0_COUNT();
                            HW_SP_STATUS = 0x1 | 0x4;
                            m.ok = 1;
                            while (!(HW_MI_INTR & 0x20))
                                if (C0_COUNT() - c0 > 3 * 46875000u) { m.ok = 0; break; }
                            m.cpu = C0_COUNT() - c0;
                            m.clock = DPC[4] & 0xFFFFFF;
                            m.cmd = DPC[5] & 0xFFFFFF;
                            m.pipe = DPC[6] & 0xFFFFFF;
                            m.tmem = DPC[7] & 0xFFFFFF;
                            sp = HW_SP_STATUS;
                            HW_SP_STATUS = 0x2;
                            while (!(HW_SP_STATUS & 0x1)) {}
                            ww = dmem[0xFE0 / 4];
                            rw = dmem[0xFE4 / 4];
                            DPC[3] = 0x1;
                            HW_MI_MODE = 0x800;
                            enable_interrupts();
                            if (!m.ok) err = "sem SYNC_FULL em 3 s";
                            crc = crc32_of(ci_addr, ci_width * 240 * (ci_size == 3 ? 4 : 2));
                        }
                    }
                    out_printf("%s,xbus,%lu,%lu,%d,%lu,%lu,%lu,%lu,%lu,%lu,%lu,%lX,%d,%08lX,%s\n", frames[f], (unsigned long)modes[mi], (unsigned long)rings[ri], r,
                               (unsigned long)m.cpu, (unsigned long)m.clock, (unsigned long)m.cmd, (unsigned long)m.pipe, (unsigned long)m.tmem,
                               (unsigned long)ww, (unsigned long)rw, (unsigned long)sp, m.ok, (unsigned long)crc, err ? err : "");
                    out_flush();
                    if (err) break;
                }
            }
        }
    }
    out_end();
}

// env: a lista da RDRAM com o video apagado e com uma DMA do PI (cartucho
// para a RDRAM) correndo durante o desenho.
void suite_env(void) {
    static const char *frames[] = {"FoxSportsCollegeHoops99", "007GoldenEyeUSAzip"};
    static const char *kn[] = {"none", "vi_off", "pi_dma"};
    volatile uint32_t *VI = (volatile uint32_t *)0xA4400000, *PI = (volatile uint32_t *)0xA4600000;
    out_begin("env");
    out_printf("name,env,rep,cpu,clock,buf,pipe,ok,err\n");
    for (unsigned f = 0; f < 2; ++f)
        for (int k = 0; k < 3; ++k)
            for (int r = 0; r < 3; ++r) {
                status("env %s %s", frames[f], kn[k]);
                const char *err = rdp_idle() ? load(frames[f]) : "RDP nao parou";
                meas_t m = {0};
                if (!err) {
                    const uint32_t vc = VI[0];
                    disable_interrupts();
                    if (k == 1) VI[0] = vc & ~3u;  // tipo 0: sem imagem
                    if (k == 2) {
                        while (PI[4] & 3) {}
                        PI[0] = PhysicalAddr(recbuf);
                        PI[1] = 0x10001000;
                        PI[3] = 128 * 1024 - 1;
                    }
                    m = run();
                    while (PI[4] & 3) {}
                    PI[4] = 2;
                    VI[0] = vc;
                    enable_interrupts();
                    if (!m.ok) err = "sem SYNC_FULL em 1 s";
                }
                out_printf("%s,%s,%d,%lu,%lu,%lu,%lu,%d,%s\n", frames[f], kn[k], r, (unsigned long)m.cpu, (unsigned long)m.clock, (unsigned long)m.cmd,
                           (unsigned long)m.pipe, m.ok, err ? err : "");
                out_flush();
            }
    out_end();
}

// zclean: Z com um desenho so por linha (o texgeo repetia o retangulo e so o
// primeiro passava): todos os pixels passam, todos falham, metade (pixels
// impares falham). narrow: linhas de 1, 2 e 4 pixels sem Z.
void suite_zclean(void) {
    static const tmode_t ZP[] = {{"1c_z_pass", 0xEF000C3Fu, 0x00000034u, 1}, {"1c_zcmp_pass", 0xEF000C3Fu, 0x00000014u, 1},
                                 {"1c_z_imrd_pass", 0xEF000C3Fu, 0x00504374u, 1}, {"2c_z_pass", 0xEF100C3Fu, 0x00000034u, 1}};
    static const tmode_t ZF[] = {{"1c_z_fail", 0xEF000C3Fu, 0x00000034u, 2}, {"1c_zcmp_fail", 0xEF000C3Fu, 0x00000014u, 2},
                                 {"1c_z_imrd_fail", 0xEF000C3Fu, 0x00504374u, 2}, {"2c_z_fail", 0xEF100C3Fu, 0x00000034u, 2}};
    static const tmode_t ZH[] = {{"1c_z_half", 0xEF000C3Fu, 0x00000034u, 1}, {"1c_zcmp_half", 0xEF000C3Fu, 0x00000014u, 1},
                                 {"1c_z_imrd_half", 0xEF000C3Fu, 0x00504374u, 1}, {"2c_z_half", 0xEF100C3Fu, 0x00000034u, 1}};
    static const tmode_t NW[] = {{"1c", 0xEF000C3Fu, 0, 0}, {"1c_imrd", 0xEF000C3Fu, 0x00504344u, 0}, {"2c", 0xEF100C3Fu, 0, 0}};
    static const struct { uint32_t w, s; } G[] = {{8, 320}, {32, 320}, {128, 320}, {320, 320}, {320, 640}, {640, 640}};
    out_begin("zclean");
    out_printf("kind,mode,tex,w,s,h,n,pipe,clock,buf,tmem,cpu,ok,wr,zwr,sum_c,sum_z\n");
    tex_once = 1;
    for (int v = 0; v < 3; ++v) {
        const tmode_t *T = v == 0 ? ZP : v == 1 ? ZF : ZH;
        tex_half = v == 2;
        for (unsigned mi = 0; mi < 4; ++mi) {
            for (int rep = 0; rep < 2; ++rep)
                if (!tex_row(0, &T[mi], 0, 8, 320, 1, 1)) goto done;
            for (unsigned g = 0; g < sizeof G / sizeof G[0]; ++g)
                for (int rep = 0; rep < 2; ++rep)
                    if (!tex_row(rep, &T[mi], 0, G[g].w, G[g].s, 32, 0)) goto done;
        }
    }
    tex_once = tex_half = 0;
    for (unsigned mi = 0; mi < 3; ++mi) {
        if (!tex_row(0, &NW[mi], 0, 8, 320, 1, 1)) goto done;
        for (uint32_t W = 1; W <= 16; W *= 2)
            for (uint32_t H = 1; H <= 32; H += 31)
                if (!tex_row(0, &NW[mi], 0, W, 320, H, 0)) goto done;
    }
done:
    tex_once = tex_half = 0;
    out_end();
}

// syncn: N retangulos de fill 8x1 e o SYNC_FULL numa lista so, com o RDP
// parado antes; separa a latencia de partida do custo do SYNC_FULL e mostra
// se ele se sobrepoe ao desenho anterior.
void suite_syncn(void) {
    static const uint32_t Ns[] = {0, 1, 2, 4, 16, 64, 256};
    out_begin("syncn");
    out_printf("n,rep,ticks,clock,buf,pipe,ok\n");
    volatile uint64_t *L = UNCACHED(glist);
    uint32_t k = 0;
    L[k++] = 0xE700000000000000ull;
    L[k++] = ((uint64_t)(0xFF000000u | 2u << 19 | 63u) << 32) | PhysicalAddr(gfb);
    L[k++] = ((uint64_t)0xED000000u << 32) | ((64u << 2) << 12) | (64u << 2);
    L[k++] = (uint64_t)0xEF300000u << 32;
    L[k++] = ((uint64_t)0xF7000000u << 32) | 0x12341234u;
    L[k++] = 0xE900000000000000ull;
    const uint32_t prep = k, base = PhysicalAddr(glist);
    for (unsigned ni = 0; ni < sizeof Ns / sizeof Ns[0]; ++ni) {
        k = prep;
        for (uint32_t i = 0; i < Ns[ni]; ++i) L[k++] = (uint64_t)(0xF6000000u | (7u << 2) << 12) << 32;
        L[k++] = 0xE900000000000000ull;
        for (int r = 0; r < 6; ++r) {
            int ok = rdp_idle();
            uint32_t ticks = 0, clock = 0, buf = 0, pipe = 0;
            if (ok) {
                disable_interrupts();
                HW_MI_MODE = 0x800;
                DPC[3] = 0x1;
                DPC[0] = base;
                DPC[1] = base + prep * 8;
                uint32_t c0 = C0_COUNT();
                while (!(HW_MI_INTR & 0x20))
                    if (C0_COUNT() - c0 > 46875000) { ok = 0; break; }
                HW_MI_MODE = 0x800;
                c0 = C0_COUNT();
                while (C0_COUNT() - c0 < 20000) {}
                DPC[3] = 0x40 | 0x80 | 0x100 | 0x200;
                const uint32_t t0 = C0_COUNT();
                DPC[0] = base + prep * 8;
                DPC[1] = base + k * 8;
                while (!(HW_MI_INTR & 0x20))
                    if (C0_COUNT() - t0 > 46875000) { ok = 0; break; }
                ticks = C0_COUNT() - t0;
                clock = DPC[4] & 0xFFFFFF;
                buf = DPC[5] & 0xFFFFFF;
                pipe = DPC[6] & 0xFFFFFF;
                HW_MI_MODE = 0x800;
                enable_interrupts();
            }
            out_printf("%lu,%d,%lu,%lu,%lu,%lu,%d\n", (unsigned long)Ns[ni], r, (unsigned long)ticks, (unsigned long)clock, (unsigned long)buf, (unsigned long)pipe, ok);
            if (!ok) { out_end(); return; }
        }
        out_flush();
    }
    out_end();
}

// Lote 4 (24/12): loadgeo e env2; ordem segura no main.

// Estado limpo do DP entre suites (XBUS, freeze e flush desligados).
void rdp_reset(void) {
    DPC[3] = 0x1 | 0x4 | 0x10;
}

// loadgeo: carga de textura pela posicao na memoria. A telemetria mostrou o
// contador de TMEM por carga 1,9 vez acima do esperado na tela parada do
// World Driver (LOAD_TILE 32x20 de imagem de 160 de largura, textura no
// quarto megabyte) e 1,5 vez no Batman, com o Fox dentro do esperado. Varre:
// LOAD_BLOCK e LOAD_TILE de 1280 bytes, imagem de origem de 32, 160 e 640
// de largura, origem em cada megabyte, imagem de cor no terceiro ou no
// quarto megabyte, so cargas ou carga + retangulo 32x40 (amostra simples ou
// o modo do World Driver: filtrado, com alpha compare). 40 cargas por linha.
static int load_row(int op, uint32_t iw, uint32_t src, uint32_t fb, int pat, int setup_only) {
    volatile uint64_t *L = UNCACHED(glist);
    const uint32_t n = setup_only ? 0 : 40;
    status("loadgeo %s iw %lu src %06lX fb %06lX pat %d", op ? "tile" : "block", (unsigned long)iw, (unsigned long)src, (unsigned long)fb, pat);
    uint32_t k = 0;
    L[k++] = 0xE700000000000000ull;
    L[k++] = ((uint64_t)(0xFF000000u | 2u << 19 | 319u) << 32) | fb;
    L[k++] = ((uint64_t)0xED000000u << 32) | ((320u << 2) << 12) | (64u << 2);
    L[k++] = pat == 2 ? (((uint64_t)0xEF080C40u << 32) | 0x0F0A4005u) : ((uint64_t)0xEF000C3Fu << 32);
    L[k++] = 0xFC119623FF2FFFFFull;
    L[k++] = ((uint64_t)0xFA000000u << 32) | 0x80808080u;
    L[k++] = ((uint64_t)0xF9000000u << 32) | 0x00000010u;  // SET_BLEND_COLOR (limiar do alpha compare)
    for (uint32_t r = 0; r < n; ++r) {
        L[k++] = ((uint64_t)(0xFD100000u | (iw - 1)) << 32) | (src + (r % 8) * 4096);
        L[k++] = ((uint64_t)0xF5101000u << 32) | 0x07000000u;
        L[k++] = 0xE600000000000000ull;
        if (op) L[k++] = ((uint64_t)0xF4000000u << 32) | 0x07000000u | ((31u << 2) << 12) | (19u << 2);
        else L[k++] = ((uint64_t)0xF3000000u << 32) | 0x07000000u | (639u << 12) | 0x100u;
        L[k++] = 0xE700000000000000ull;
        L[k++] = ((uint64_t)0xF5101000u << 32) | 0x00014050u;
        L[k++] = ((uint64_t)0xF2000000u << 32) | ((31u << 2) << 12) | (19u << 2);
        if (pat) {
            const uint32_t x = (r % 8) * 32;
            L[k++] = (uint64_t)(0xE4000000u | ((x + 32) << 2) << 12 | (40u << 2)) << 32 | ((uint64_t)(x << 2) << 12);
            L[k++] = ((uint64_t)0x0200u << 16) | 0x0200u;
        }
    }
    L[k++] = 0xE900000000000000ull;
    meas_t m = {0};
    if (rdp_idle()) {
        disable_interrupts();
        HW_MI_MODE = 0x800;
        DPC[3] = 0x1 | 0x4 | 0x10 | 0x40 | 0x80 | 0x100 | 0x200;
        const uint32_t c0 = C0_COUNT();
        DPC[0] = PhysicalAddr(glist);
        DPC[1] = PhysicalAddr(glist) + k * 8;
        m.ok = 1;
        while (!(HW_MI_INTR & 0x20))
            if (C0_COUNT() - c0 > 2 * 46875000u) { m.ok = 0; break; }
        m.cpu = C0_COUNT() - c0;
        m.clock = DPC[4] & 0xFFFFFF;
        m.cmd = DPC[5] & 0xFFFFFF;
        m.pipe = DPC[6] & 0xFFFFFF;
        m.tmem = DPC[7] & 0xFFFFFF;
        HW_MI_MODE = 0x800;
        enable_interrupts();
    }
    out_printf("%s,%lu,%06lX,%06lX,%d,%lu,%lu,%lu,%lu,%lu,%lu,%d\n", op ? "tile" : "block", (unsigned long)iw, (unsigned long)src, (unsigned long)fb, pat,
               (unsigned long)n, (unsigned long)m.pipe, (unsigned long)m.clock, (unsigned long)m.cmd, (unsigned long)m.tmem, (unsigned long)m.cpu, m.ok);
    out_flush();
    return m.ok;
}
void suite_load_geo(void) {
    const uint32_t srcs[] = {PhysicalAddr(recbuf), 0x1C0000, 0x2A0000, 0x3A0000};
    static const uint32_t fbs[] = {0x200000, 0x300000};
    static const uint32_t iws[] = {32, 160, 640};
    // Dados nas origens (60 KB cada) e imagens de cor limpas.
    for (int s = 0; s < 4; ++s) {
        volatile uint16_t *t = (volatile uint16_t *)(0xA0000000u | srcs[s]);
        for (uint32_t i = 0; i < 30000; ++i) t[i] = (uint16_t)((i * 2654435761u) >> 15 | 1);
    }
    for (int f = 0; f < 2; ++f) {
        volatile uint32_t *c = (volatile uint32_t *)(0xA0000000u | fbs[f]);
        for (uint32_t i = 0; i < 320 * 64 / 2; ++i) c[i] = 0;
    }
    out_begin("loadgeo");
    out_printf("op,iw,src,fb,pat,n,pipe,clock,buf,tmem,cpu,ok\n");
    for (int pat = 0; pat <= 2; ++pat) {
        for (int f = 0; f < 2; ++f) {
            for (int rep = 0; rep < 2; ++rep)
                if (!load_row(1, 32, srcs[2], fbs[f], pat, 1)) goto done;
            for (int s = 0; s < 4; ++s) {
                if (!load_row(0, 32, srcs[s], fbs[f], pat, 0)) goto done;
                for (int w = 0; w < 3; ++w)
                    for (int rep = 0; rep < (pat == 0 ? 2 : 1); ++rep)
                        if (!load_row(1, iws[w], srcs[s], fbs[f], pat, 0)) goto done;
            }
        }
    }
done:
    out_end();
}

// env2: a lista da RDRAM com o video em outros modos (apagado, 640x480
// entrelacado com e sem filtro, 320 com filtro) e com uma DMA do PI. O
// Batman (640x480) e o World Driver (480 linhas) sao os mais lentos no
// console em relacao ao modelo.
void suite_env2(void) {
    static const char *frames[] = {"telFox", "telWorldDriver", "telBatman"};
    static const char *kn[] = {"none", "vi_off", "vi640", "vi640aa", "vi320aa", "pi_dma"};
    volatile uint32_t *VI = (volatile uint32_t *)0xA4400000, *PI = (volatile uint32_t *)0xA4600000;
    out_begin("env2");
    out_printf("name,env,rep,cpu,clock,buf,pipe,tmem,ok,err\n");
    for (unsigned f = 0; f < 3; ++f)
        for (int k = 0; k < 6; ++k)
            for (int r = 0; r < 3; ++r) {
                status("env2 %s %s", frames[f], kn[k]);
                const char *err = rdp_idle() ? load(frames[f]) : "RDP nao parou";
                meas_t m = {0};
                if (!err) {
                    const uint32_t vc = VI[0], vw = VI[2], vx = VI[12], vy = VI[13];
                    disable_interrupts();
                    if (k == 1) VI[0] = vc & ~3u;
                    if (k == 2 || k == 3) {
                        VI[2] = 640;
                        VI[12] = 0x400;
                        VI[13] = 0x800;
                        VI[0] = (vc & ~0x300u) | 0x40u | (k == 2 ? 0x300u : 0u);
                    }
                    if (k == 4) VI[0] = vc & ~0x300u;
                    if (k == 5) {
                        while (PI[4] & 3) {}
                        PI[0] = PhysicalAddr(recbuf);
                        PI[1] = 0x10001000;
                        PI[3] = 128 * 1024 - 1;
                    }
                    // Um campo inteiro no modo novo antes de medir.
                    const uint32_t w0 = C0_COUNT();
                    while (k >= 1 && k <= 4 && C0_COUNT() - w0 < 1600000) {}
                    m = run();
                    while (PI[4] & 3) {}
                    PI[4] = 2;
                    VI[2] = vw;
                    VI[12] = vx;
                    VI[13] = vy;
                    VI[0] = vc;
                    enable_interrupts();
                    if (!m.ok) err = "sem SYNC_FULL em 1 s";
                }
                out_printf("%s,%s,%d,%lu,%lu,%lu,%lu,%lu,%d,%s\n", frames[f], kn[k], r, (unsigned long)m.cpu, (unsigned long)m.clock, (unsigned long)m.cmd,
                           (unsigned long)m.pipe, (unsigned long)m.tmem, m.ok, err ? err : "");
                out_flush();
            }
    out_end();
}

// Lote 5 (24/12): vigeo, loadblk, zrun, narrow, split, xbusn.

// vigeo: o lote 4 mostrou que o filtro do VI atrasa o RDP (640 entrelacado
// com filtro 1,29 vez, 320 com filtro 1,10). Varre o modo do filtro, a
// largura, a escala, o entrelacado, divot, gamma, a janela visivel e a
// origem, sempre trocando os registradores no intervalo vertical. Cada
// medicao comeca na mesma linha e grava a linha do VI no comeco e no fim.
int vig_wait_vblank(void) {
    volatile uint32_t *VI = (volatile uint32_t *)0xA4400000;
    const uint32_t c0 = C0_COUNT();
    for (;;) {
        const uint32_t l = VI[4] & 0x3FF;
        if (l >= 4 && l <= 0x18) return 1;
        if (C0_COUNT() - c0 > 3000000) return 0;
    }
}
int vig_wait_line(uint32_t line) {
    volatile uint32_t *VI = (volatile uint32_t *)0xA4400000;
    const uint32_t c0 = C0_COUNT();
    for (;;) {
        const uint32_t l = VI[4] & 0x3FE;
        if (l >= line && l <= line + 6) return 1;
        if (C0_COUNT() - c0 > 3000000) return 0;
    }
}
void suite_vi_geo(void) {
    static const char *frames[] = {"telBatman", "telWorldDriver"};
    static const vicfg_t C[] = {
        {"aa3_320", 0x300, 320, 0x200, 0x400, 0, 0, 0},
        {"aa2_320", 0x200, 320, 0x200, 0x400, 0, 0, 0},
        {"aa1_320", 0x100, 320, 0x200, 0x400, 0, 0, 0},
        {"aa0_320", 0x000, 320, 0x200, 0x400, 0, 0, 0},
        {"aa3_640", 0x300, 640, 0x400, 0x400, 0, 0, 0},
        {"aa2_640", 0x200, 640, 0x400, 0x400, 0, 0, 0},
        {"aa1_640", 0x100, 640, 0x400, 0x400, 0, 0, 0},
        {"aa0_640", 0x000, 640, 0x400, 0x400, 0, 0, 0},
        {"aa3_640i", 0x340, 640, 0x400, 0x02000800, 0, 0, 0},
        {"aa2_640i", 0x240, 640, 0x400, 0x02000800, 0, 0, 0},
        {"aa1_640i", 0x140, 640, 0x400, 0x02000800, 0, 0, 0},
        {"aa0_640i", 0x040, 640, 0x400, 0x02000800, 0, 0, 0},
        {"aa0_320i", 0x040, 320, 0x200, 0x02000800, 0, 0, 0},
        {"aa0_320_divot", 0x010, 320, 0x200, 0x400, 0, 0, 0},
        {"aa0_320_gamma", 0x008, 320, 0x200, 0x400, 0, 0, 0},
        {"aa0_320_gdither", 0x00C, 320, 0x200, 0x400, 0, 0, 0},
        {"aa0_320_dfilter", 0x10000, 320, 0x200, 0x400, 0, 0, 0},
        {"aa0_440", 0x000, 440, 0x2C0, 0x580, 0, 0, 0},
        {"aa0_320_xhalf", 0x000, 320, 0x100, 0x400, 0, 0, 0},
        {"aa0_320_yhalf", 0x000, 320, 0x200, 0x200, 0, 0, 0},
        {"aa0_320_hwin", 0x000, 320, 0x200, 0x400, 0x006C01AC, 0, 0},
        {"aa0_320_vwin", 0x000, 320, 0x200, 0x400, 0, 0x00250112, 0},
        {"aa0_320_orgci", 0x000, 320, 0x200, 0x400, 0, 0, 1},
        {"aa0_640i_orgci", 0x040, 640, 0x400, 0x02000800, 0, 0, 1},
        {"aa0_640i_divot", 0x050, 640, 0x400, 0x02000800, 0, 0, 0},
        {"aa3_320_end", 0x300, 320, 0x200, 0x400, 0, 0, 0}};
    volatile uint32_t *VI = (volatile uint32_t *)0xA4400000;
    out_begin("vigeo");
    out_printf("name,cfg,rep,cpu,clock,buf,pipe,tmem,ok,line0,line1,ctrl,err\n");
    for (unsigned f = 0; f < 2; ++f)
        for (unsigned k = 0; k < sizeof C / sizeof C[0]; ++k)
            for (int r = 0; r < 2; ++r) {
                status("vigeo %s %s", frames[f], C[k].name);
                const char *err = rdp_idle() ? load(frames[f]) : "RDP nao parou";
                meas_t m = {0};
                uint32_t l0 = 0, l1 = 0, ctl = 0;
                if (!err) {
                    disable_interrupts();
                    const uint32_t vc = VI[0], vo = VI[1], vw = VI[2], vh = VI[9], vv = VI[10], vx = VI[12], vy = VI[13];
                    int alive = vig_wait_vblank();
                    ctl = (vc & ~0x1035Cu) | C[k].ctrl;
                    VI[2] = C[k].width;
                    VI[12] = C[k].xs;
                    VI[13] = C[k].ys;
                    if (C[k].hv) VI[9] = C[k].hv;
                    if (C[k].vv) VI[10] = C[k].vv;
                    if (C[k].org) VI[1] = ci_addr;
                    VI[0] = ctl;
                    // Um campo inteiro no modo novo; depois comeca sempre na
                    // mesma linha, logo abaixo do comeco da area visivel.
                    const uint32_t w0 = C0_COUNT();
                    while (C0_COUNT() - w0 < 1600000) {}
                    alive &= vig_wait_line(0x30);
                    l0 = VI[4] & 0x3FF;
                    m = run();
                    l1 = VI[4] & 0x3FF;
                    alive &= vig_wait_vblank();
                    VI[2] = vw;
                    VI[12] = vx;
                    VI[13] = vy;
                    VI[9] = vh;
                    VI[10] = vv;
                    VI[1] = vo;
                    VI[0] = vc;
                    enable_interrupts();
                    if (!m.ok) err = "sem SYNC_FULL em 1 s";
                    else if (!alive) err = "VI nao andou";
                }
                out_printf("%s,%s,%d,%lu,%lu,%lu,%lu,%lu,%d,%lu,%lu,%08lX,%s\n", frames[f], C[k].name, r, (unsigned long)m.cpu, (unsigned long)m.clock,
                           (unsigned long)m.cmd, (unsigned long)m.pipe, (unsigned long)m.tmem, m.ok, (unsigned long)l0, (unsigned long)l1, (unsigned long)ctl, err ? err : "");
                out_flush();
            }
    out_end();
}

// loadblk: tamanho do bloco da RDRAM nas cargas. O lote 4 mediu 18,3 ciclos
// a mais por linha de LOAD_TILE quando a origem comeca 0x10 ou 0x30 dentro
// de um bloco de 64 bytes; isso tambem caberia em blocos de 32. Varre o
// deslocamento da origem de 8 em 8 bytes ate 64 e mais 72, 96 e 120, com
// linhas de 32, 64, 96 e 128 bytes, e o LOAD_BLOCK de 1280 bytes.
static int loadblk_row(int op, uint32_t tw, uint32_t off) {
    volatile uint64_t *L = UNCACHED(glist);
    const uint32_t n = 40, src = 0x2A0000 + off;
    status("loadblk %s tw %lu off %lu", op ? "tile" : "block", (unsigned long)tw, (unsigned long)off);
    uint32_t k = 0;
    L[k++] = 0xE700000000000000ull;
    L[k++] = ((uint64_t)(0xFF000000u | 2u << 19 | 319u) << 32) | 0x200000u;
    L[k++] = ((uint64_t)0xED000000u << 32) | ((320u << 2) << 12) | (64u << 2);
    L[k++] = (uint64_t)0xEF000C3Fu << 32;
    for (uint32_t r = 0; r < n; ++r) {
        L[k++] = ((uint64_t)(0xFD100000u | (tw - 1)) << 32) | (src + (r % 8) * 4096);
        L[k++] = ((uint64_t)(0xF5100000u | (tw / 4) << 9) << 32) | 0x07000000u;
        L[k++] = 0xE600000000000000ull;
        if (op) L[k++] = ((uint64_t)0xF4000000u << 32) | 0x07000000u | (((tw - 1) << 2) << 12) | (19u << 2);
        else L[k++] = ((uint64_t)0xF3000000u << 32) | 0x07000000u | (639u << 12) | 0x100u;
        L[k++] = 0xE700000000000000ull;
    }
    L[k++] = 0xE900000000000000ull;
    meas_t m = {0};
    if (rdp_idle()) {
        disable_interrupts();
        HW_MI_MODE = 0x800;
        DPC[3] = 0x1 | 0x4 | 0x10 | 0x40 | 0x80 | 0x100 | 0x200;
        const uint32_t c0 = C0_COUNT();
        DPC[0] = PhysicalAddr(glist);
        DPC[1] = PhysicalAddr(glist) + k * 8;
        m.ok = 1;
        while (!(HW_MI_INTR & 0x20))
            if (C0_COUNT() - c0 > 2 * 46875000u) { m.ok = 0; break; }
        m.cpu = C0_COUNT() - c0;
        m.clock = DPC[4] & 0xFFFFFF;
        m.cmd = DPC[5] & 0xFFFFFF;
        m.pipe = DPC[6] & 0xFFFFFF;
        m.tmem = DPC[7] & 0xFFFFFF;
        HW_MI_MODE = 0x800;
        enable_interrupts();
    }
    out_printf("%s,%lu,%lu,%lu,%lu,%lu,%lu,%lu,%lu,%d\n", op ? "tile" : "block", (unsigned long)tw, (unsigned long)off, (unsigned long)n, (unsigned long)m.pipe,
               (unsigned long)m.clock, (unsigned long)m.cmd, (unsigned long)m.tmem, (unsigned long)m.cpu, m.ok);
    out_flush();
    return m.ok;
}
void suite_load_blk(void) {
    static const uint32_t offs[] = {0, 8, 16, 24, 32, 40, 48, 56, 64, 72, 96, 120};
    static const uint32_t tws[] = {16, 32, 48, 64};
    volatile uint16_t *t = (volatile uint16_t *)(0xA0000000u | 0x2A0000);
    for (uint32_t i = 0; i < 32000; ++i) t[i] = (uint16_t)((i * 2654435761u) >> 15 | 1);
    out_begin("loadblk");
    out_printf("op,tw,off,n,pipe,clock,buf,tmem,cpu,ok\n");
    for (unsigned o = 0; o < sizeof offs / sizeof offs[0]; ++o) {
        for (int rep = 0; rep < 2; ++rep)
            if (!loadblk_row(0, 32, offs[o])) goto done;
        for (unsigned w = 0; w < 4; ++w)
            for (int rep = 0; rep < 2; ++rep)
                if (!loadblk_row(1, tws[w], offs[o])) goto done;
    }
done:
    out_end();
}

// zrun: o lote 4 mediu a linha com todos os pixels reprovados no Z a 445
// ciclos (320 pixels) contra 1171 com todos passando, e o mesmo preco cheio
// com pixels alternados reprovados. Varre o tamanho do trecho reprovado.
void suite_zrun(void) {
    static const struct { const char *n; uint32_t hi, lo; } M[] = {
        {"1c_z", 0xEF000C3Fu, 0x00000034u}, {"1c_zcmp", 0xEF000C3Fu, 0x00000014u}, {"1c_z_imrd", 0xEF000C3Fu, 0x00504374u}, {"2c_z", 0xEF100C3Fu, 0x00000034u}};
    static const uint32_t Ws[] = {320, 128};
    static char name[10][4][24];
    out_begin("zrun");
    out_printf("kind,mode,tex,w,s,h,n,pipe,clock,buf,tmem,cpu,ok,wr,zwr,sum_c,sum_z\n");
    tex_once = 1;
    for (int pat = 0; pat <= 9; ++pat)
        for (unsigned mi = 0; mi < 4; ++mi) {
            snprintf(name[pat][mi], sizeof name[pat][mi], "%s_p%d", M[mi].n, pat);
            const tmode_t T = {name[pat][mi], M[mi].hi, M[mi].lo, 1};
            tex_zpat = pat;
            if (!tex_row(0, &T, 0, 8, 320, 1, 1)) goto done;
            for (unsigned w = 0; w < 2; ++w)
                for (int rep = 0; rep < 2; ++rep)
                    if (!tex_row(mi == 0 && rep, &T, 0, Ws[w], 320, 32, 0)) goto done;
        }
done:
    tex_once = tex_zpat = 0;
    out_end();
}

// narrow: linhas de 1 a 16 pixels nos modos que o lote 4 nao mediu (2
// ciclos com leitura da imagem, copy, e os modos com Z, que sao os dos
// triangulos pequenos dos jogos 3D), retangulo e triangulo.
void suite_narrow(void) {
    static const tmode_t PL[] = {{"2c_imrd", 0xEF100C3Fu, 0x00504344u, 0}, {"1c_z", 0xEF000C3Fu, 0x00000034u, 1}, {"1c_zcmp", 0xEF000C3Fu, 0x00000014u, 1},
                                 {"1c_z_imrd", 0xEF000C3Fu, 0x00504374u, 1}, {"2c_z", 0xEF100C3Fu, 0x00000034u, 1}, {"2c_z_imrd", 0xEF100C3Fu, 0x00504374u, 1},
                                 {"1c_zfail", 0xEF000C3Fu, 0x00000034u, 2}, {"1c", 0xEF000C3Fu, 0, 0}};
    static const tmode_t TX[] = {{"copy", 0xEF200C3Fu, 0x00000000u, 0}, {"1c_tex", 0xEF000C3Fu, 0x00000000u, 0}, {"2c_tex", 0xEF100C3Fu, 0x00000000u, 0},
                                 {"1c_tex_z", 0xEF000C3Fu, 0x00000034u, 1}};
    out_begin("narrow");
    out_printf("kind,mode,tex,w,s,h,n,pipe,clock,buf,tmem,cpu,ok,wr,zwr,sum_c,sum_z\n");
    for (int t = 0; t < 2; ++t)
        for (unsigned mi = 0; mi < (t ? 4u : 8u); ++mi) {
            const tmode_t *T = t ? &TX[mi] : &PL[mi];
            const int copy = t && mi == 0;
            if (!tex_row(0, T, t, 8, 320, 1, 1)) goto done;
            for (uint32_t W = copy ? 4 : 1; W <= 16; W *= 2)
                for (uint32_t H = copy ? 2 : 1; H <= 32; H += copy ? 30 : 31) {
                    if (!tex_row(0, T, t, W, 320, H, 0)) goto done;
                    if (!copy && H > 1 && !tex_row(1, T, t, W, 320, H, 0)) goto done;
                }
        }
done:
    out_end();
}

// split: as cenas cuja replica isolada ainda erra (GoldenEye 15% abaixo do
// console, Mischief Makers 13% acima, Fox 5% acima) com uma classe de
// comandos trocada por NOPs de cada vez. A diferenca para a cena inteira e
// o custo daquela classe.
static void nop_class(int cls) {
    volatile uint64_t *w = UNCACHED(cmd_at);
    for (uint32_t i = 0; i < total;) {
        const uint32_t op = (uint32_t)(w[i] >> 56) & 0x3F, n = words_of(w[i]);
        int kill = 0;
        if (op >= 0x08 && op <= 0x0F) kill = cls == 1 || (cls == 2 && (op & 2)) || (cls == 3 && (op & 1)) || (cls == 4 && !(op & 3));
        if (op == 0x24 || op == 0x25) kill = cls == 5;
        if (op == 0x36) kill = cls == 6;
        if (op == 0x30 || op == 0x33 || op == 0x34) kill = cls == 7;
        if (op == 0x26 || op == 0x27 || op == 0x28) kill = cls == 8;
        if (op == 0x2F || op == 0x3C || (op >= 0x37 && op <= 0x3B) || op == 0x2D || op == 0x2E || op == 0x32 || op == 0x35 || op == 0x3D) kill = cls == 9;
        if (kill)
            for (uint32_t q = 0; q < n; ++q) w[i + q] = 0;
        i += n;
    }
}
void suite_split(void) {
    static const char *frames[] = {"telGoldenEye", "telMischief", "telFox", "telISS2000"};
    static const char *cn[] = {"all", "no_tri", "no_tri_tex", "no_tri_z", "no_tri_plain", "no_texrect", "no_fill", "no_load", "no_sync", "no_state"};
    out_begin("split");
    out_printf("name,cls,rep,cpu,clock,buf,pipe,tmem,ok,err\n");
    for (unsigned f = 0; f < 4; ++f)
        for (int c = 0; c < 10; ++c)
            for (int r = 0; r < 2; ++r) {
                status("split %s %s", frames[f], cn[c]);
                const char *err = rdp_idle() ? load(frames[f]) : "RDP nao parou";
                meas_t m = {0};
                if (!err) {
                    nop_class(c);
                    m = run();
                    if (!m.ok) err = "sem SYNC_FULL em 1 s";
                }
                out_printf("%s,%s,%d,%lu,%lu,%lu,%lu,%lu,%d,%s\n", frames[f], cn[c], r, (unsigned long)m.cpu, (unsigned long)m.clock, (unsigned long)m.cmd,
                           (unsigned long)m.pipe, (unsigned long)m.tmem, m.ok, err ? err : "");
                out_flush();
            }
    out_end();
}

// xbusn: nas replicas pelo XBUS o console fica ate 33% acima do Pandora nas
// cenas com mais comandos. Mede (a) quanto a CPU leva para copiar palavras
// para a DMEM e para a RDRAM sem o RDP, e (b) listas sinteticas de N
// comandos curtos pela RDRAM e pelo XBUS, com metades de 256, 1024 e 2048
// bytes.
void suite_xbusn(void) {
    static const struct { const char *n; uint64_t w; } K[] = {
        {"nop", 0}, {"sync_pipe", 0xE700000000000000ull}, {"set_env", 0xFB00000012345678ull}, {"fill8x1", (uint64_t)(0xF6000000u | (7u << 2) << 12) << 32}};
    static const uint32_t Ns[] = {64, 512, 2048};
    static const uint32_t Hs[] = {0x100, 0x400, 0x800};
    out_begin("xbusn");
    out_printf("kind,n,path,half,rep,cpu,clock,buf,pipe,ok\n");
    // (a) copia pela CPU, sem RDP: 256 palavras de 64 bits.
    for (int r = 0; r < 4; ++r)
        for (int d = 0; d < 2; ++d) {
            volatile uint32_t *dst = d ? (volatile uint32_t *)UNCACHED(gfb) : (volatile uint32_t *)0xA4000000;
            volatile uint64_t *src = UNCACHED(glist);
            disable_interrupts();
            const uint32_t c0 = C0_COUNT();
            for (uint32_t q = 0; q < 256; ++q) {
                const uint64_t v = src[q];
                dst[q * 2] = (uint32_t)(v >> 32);
                dst[q * 2 + 1] = (uint32_t)v;
            }
            const uint32_t c = C0_COUNT() - c0;
            enable_interrupts();
            out_printf("copy,256,%s,0,%d,%lu,0,0,0,1\n", d ? "rdram" : "dmem", r, (unsigned long)c);
        }
    out_flush();
    volatile uint64_t *L = UNCACHED(glist);
    const uint32_t keep = XHALF;
    for (unsigned ki = 0; ki < 4; ++ki)
        for (unsigned ni = 0; ni < 3; ++ni) {
            uint32_t k = 0;
            L[k++] = 0xE700000000000000ull;
            L[k++] = ((uint64_t)(0xFF000000u | 2u << 19 | 63u) << 32) | PhysicalAddr(gfb);
            L[k++] = ((uint64_t)0xED000000u << 32) | ((64u << 2) << 12) | (64u << 2);
            L[k++] = (uint64_t)0xEF300000u << 32;
            L[k++] = ((uint64_t)0xF7000000u << 32) | 0x12341234u;
            for (uint32_t i = 0; i < Ns[ni]; ++i) L[k++] = K[ki].w;
            L[k++] = 0xE900000000000000ull;
            cmd_at = PhysicalAddr(glist);
            total = k;
            nsync = 1;
            cut[0] = k;
            for (int path = 0; path < 4; ++path)
                for (int r = 0; r < 2; ++r) {
                    status("xbusn %s n %lu caminho %d", K[ki].n, (unsigned long)Ns[ni], path);
                    meas_t m = {0};
                    if (rdp_idle()) {
                        if (path) XHALF = Hs[path - 1];
                        m = path ? run_xbus() : run();
                        XHALF = keep;
                    }
                    out_printf("%s,%lu,%s,%lu,%d,%lu,%lu,%lu,%lu,%d\n", K[ki].n, (unsigned long)Ns[ni], path ? "xbus" : "rdram", (unsigned long)(path ? Hs[path - 1] : 0), r,
                               (unsigned long)m.cpu, (unsigned long)m.clock, (unsigned long)m.cmd, (unsigned long)m.pipe, m.ok);
                    out_flush();
                    if (!m.ok) goto done;
                }
        }
done:
    XHALF = keep;
    rdp_reset();
    out_end();
}

// Lote 6 (25/12): loaddxt, zrun2, cpuwr. O vigeo e o xbusn do lote 5 nao
// rodaram no console (uma variante da suite split travou o RDP antes).

// loaddxt: LOAD_BLOCK pelo tamanho da linha na TMEM (dxt) e LOAD_TLUT. Na
// suite split o LOAD_BLOCK de duas cenas custou cerca de 3 vezes o modelo,
// e os testes anteriores so usaram dxt 0x100 (linhas de 64 bytes).
static int loaddxt_row(int op, uint32_t texels, uint32_t dxt, uint32_t line, uint32_t off) {
    volatile uint64_t *L = UNCACHED(glist);
    const uint32_t n = 40, src = 0x2A0000 + off;
    status("loaddxt %s n %lu dxt %03lX off %lu", op ? "tlut" : "block", (unsigned long)texels, (unsigned long)dxt, (unsigned long)off);
    uint32_t k = 0;
    L[k++] = 0xE700000000000000ull;
    L[k++] = ((uint64_t)(0xFF000000u | 2u << 19 | 319u) << 32) | 0x200000u;
    L[k++] = ((uint64_t)0xED000000u << 32) | ((320u << 2) << 12) | (64u << 2);
    L[k++] = (uint64_t)0xEF000C3Fu << 32;
    for (uint32_t r = 0; r < n; ++r) {
        L[k++] = ((uint64_t)0xFD100000u << 32) | (src + (r % 8) * 4096);
        if (op) {
            L[k++] = ((uint64_t)0xF5000100u << 32) | 0x07000000u;
            L[k++] = 0xE600000000000000ull;
            L[k++] = ((uint64_t)0xF0000000u << 32) | 0x07000000u | (((texels - 1) << 2) << 12);
        } else {
            L[k++] = ((uint64_t)(0xF5100000u | line << 9) << 32) | 0x07000000u;
            L[k++] = 0xE600000000000000ull;
            L[k++] = ((uint64_t)0xF3000000u << 32) | 0x07000000u | ((texels - 1) << 12) | dxt;
        }
        L[k++] = 0xE700000000000000ull;
    }
    L[k++] = 0xE900000000000000ull;
    meas_t m = {0};
    if (rdp_idle()) {
        disable_interrupts();
        HW_MI_MODE = 0x800;
        DPC[3] = 0x1 | 0x4 | 0x10 | 0x40 | 0x80 | 0x100 | 0x200;
        const uint32_t c0 = C0_COUNT();
        DPC[0] = PhysicalAddr(glist);
        DPC[1] = PhysicalAddr(glist) + k * 8;
        m.ok = 1;
        while (!(HW_MI_INTR & 0x20))
            if (C0_COUNT() - c0 > 2 * 46875000u) { m.ok = 0; break; }
        m.cpu = C0_COUNT() - c0;
        m.clock = DPC[4] & 0xFFFFFF;
        m.cmd = DPC[5] & 0xFFFFFF;
        m.pipe = DPC[6] & 0xFFFFFF;
        m.tmem = DPC[7] & 0xFFFFFF;
        HW_MI_MODE = 0x800;
        enable_interrupts();
    }
    out_printf("%s,%lu,%03lX,%lu,%lu,%lu,%lu,%lu,%lu,%lu,%lu,%d\n", op ? "tlut" : "block", (unsigned long)texels, (unsigned long)dxt, (unsigned long)line, (unsigned long)off,
               (unsigned long)n, (unsigned long)m.pipe, (unsigned long)m.clock, (unsigned long)m.cmd, (unsigned long)m.tmem, (unsigned long)m.cpu, m.ok);
    out_flush();
    return m.ok;
}
void suite_load_dxt(void) {
    static const uint32_t dxts[] = {0x000, 0x020, 0x040, 0x080, 0x100, 0x200, 0x400, 0x800};
    static const uint32_t tex[] = {256, 704, 1024};
    static const uint32_t offs[] = {0, 8};
    static const uint32_t tl[] = {16, 64, 256};
    static const uint32_t toffs[] = {0, 8, 16, 32};
    volatile uint16_t *t = (volatile uint16_t *)(0xA0000000u | 0x2A0000);
    for (uint32_t i = 0; i < 32000; ++i) t[i] = (uint16_t)((i * 2654435761u) >> 15 | 1);
    out_begin("loaddxt");
    out_printf("op,texels,dxt,line,off,n,pipe,clock,buf,tmem,cpu,ok\n");
    for (unsigned c = 0; c < 3; ++c)
        for (unsigned o = 0; o < 4; ++o)
            for (int rep = 0; rep < 2; ++rep)
                if (!loaddxt_row(1, tl[c], 0, 0, toffs[o])) goto done;
    for (unsigned x = 0; x < 3; ++x)
        for (unsigned d = 0; d < 8; ++d)
            for (unsigned o = 0; o < 2; ++o)
                for (int rep = 0; rep < 2; ++rep) {
                    const uint32_t line = dxts[d] ? 2048 / dxts[d] : 8;
                    if (!loaddxt_row(0, tex[x], dxts[d], line, offs[o])) goto done;
                }
    // A linha do tile separada do dxt: linha fixa de 8 palavras.
    for (unsigned d = 5; d < 8; ++d)
        for (int rep = 0; rep < 2; ++rep)
            if (!loaddxt_row(0, 1024, dxts[d], 8, 0)) goto done;
done:
    out_end();
}

// zrun2: o desconto do Z reprovado vale em trechos de 16 pixels (lote 5).
// O trecho segue o endereco na memoria ou a posicao na tela? Blocos de 16
// reprovados, alinhados e deslocados de 8 pixels, com a imagem de cor e a
// do Z comecando no limite de 64 bytes ou 16 bytes depois.
void suite_zrun2(void) {
    static const struct { const char *n; uint32_t hi, lo; } M[] = {
        {"1c_z", 0xEF000C3Fu, 0x00000034u}, {"1c_zcmp", 0xEF000C3Fu, 0x00000014u}, {"1c_z_imrd", 0xEF000C3Fu, 0x00504374u}, {"2c_z", 0xEF100C3Fu, 0x00000034u}};
    static const int pats[] = {4, 10, 5, 11, 0};
    static const uint32_t offs[][2] = {{0, 0}, {16, 16}, {0, 16}, {16, 0}, {32, 32}};
    static char name[5][5][4][28];
    out_begin("zrun2");
    out_printf("kind,mode,tex,w,s,h,n,pipe,clock,buf,tmem,cpu,ok,wr,zwr,sum_c,sum_z\n");
    tex_once = 1;
    for (unsigned pi = 0; pi < 5; ++pi)
        for (unsigned oi = 0; oi < 5; ++oi)
            for (unsigned mi = 0; mi < 4; ++mi) {
                snprintf(name[pi][oi][mi], sizeof name[pi][oi][mi], "%s_p%d_c%lu_z%lu", M[mi].n, pats[pi], (unsigned long)offs[oi][0], (unsigned long)offs[oi][1]);
                const tmode_t T = {name[pi][oi][mi], M[mi].hi, M[mi].lo, 1};
                tex_zpat = pats[pi];
                tex_coff = offs[oi][0];
                tex_zoff = offs[oi][1];
                if (mi == 0 && !tex_row(0, &T, 0, 8, 320, 1, 1)) goto done;
                for (int rep = 0; rep < 2; ++rep)
                    if (!tex_row(0, &T, 0, 320, 320, 32, 0)) goto done;
            }
done:
    tex_once = tex_zpat = 0;
    tex_coff = tex_zoff = 0;
    out_end();
}

// cpuwr: quanto a CPU leva em 256 leituras ou escritas em cada regiao. No
// lote 5 a copia de 256 palavras levou 7100 ticks para a DMEM e 11200 para
// a RDRAM no console, contra 5000 e 8800 no Pandora.
static uint32_t cpuwr_stack;
static uint32_t __attribute__((noinline)) cpuwr_loop(volatile uint32_t *p, uint32_t mask, int wr) {
    uint32_t acc = 0;
    const uint32_t c0 = C0_COUNT();
    if (wr)
        for (uint32_t i = 0; i < 256; ++i) p[i & mask] = i;
    else
        for (uint32_t i = 0; i < 256; ++i) acc += p[i & mask];
    const uint32_t c = C0_COUNT() - c0;
    cpuwr_stack = acc;
    return c;
}
void suite_cpuwr(void) {
    static uint32_t cached[256] __attribute__((aligned(32)));
    static uint32_t uncached[256] __attribute__((aligned(32)));
    static const struct { const char *n; uint32_t addr, mask; int wr; } K[] = {
        {"rdram_c_rd", 1, 255, 0}, {"rdram_c_wr", 1, 255, 1}, {"rdram_c_rd_same", 1, 0, 0},
        {"rdram_u_rd", 2, 255, 0}, {"rdram_u_wr", 2, 255, 1}, {"rdram_u_rd_same", 2, 0, 0}, {"rdram_u_wr_same", 2, 0, 1},
        {"dmem_rd", 0xA4000000, 255, 0}, {"dmem_wr", 0xA4000000, 255, 1}, {"dmem_wr_same", 0xA4000000, 0, 1},
        {"imem_rd", 0xA4001000, 255, 0}, {"imem_wr", 0xA4001000, 255, 1},
        {"sp_status_rd", 0xA4040010, 0, 0}, {"dpc_status_rd", 0xA410000C, 0, 0}, {"dpc_clock_rd", 0xA4100010, 0, 0}, {"mi_intr_rd", 0xA4300008, 0, 0},
        {"vi_current_rd", 0xA4400010, 0, 0}, {"ai_status_rd", 0xA450000C, 0, 0}, {"pi_status_rd", 0xA4600010, 0, 0}, {"si_status_rd", 0xA4800018, 0, 0},
        {"ri_select_rd", 0xA470000C, 0, 0}, {"rom_rd", 0xB0000040, 255, 0}, {"rom_rd_same", 0xB0000040, 0, 0}};
    out_begin("cpuwr");
    out_printf("region,rep,ticks\n");
    for (unsigned k = 0; k < sizeof K / sizeof K[0]; ++k) {
        status("cpuwr %s", K[k].n);
        volatile uint32_t *p = K[k].addr == 1 ? (volatile uint32_t *)cached : K[k].addr == 2 ? (volatile uint32_t *)UNCACHED(uncached) : (volatile uint32_t *)K[k].addr;
        for (int r = 0; r < 5; ++r) {
            disable_interrupts();
            const uint32_t c = cpuwr_loop(p, K[k].mask, K[k].wr);
            enable_interrupts();
            out_printf("%s,%d,%lu\n", K[k].n, r, (unsigned long)c);
        }
        out_flush();
    }
    out_end();
}

// ---------------------------------------------------------------- lote 7

// Um trabalho medido num modo de video: troca os registradores no intervalo
// vertical, espera um campo no modo novo, comeca na linha pedida (0: logo
// depois da troca, ainda no intervalo vertical) e volta ao modo de antes.
const char *vig_with(const vicfg_t *c, uint32_t start_line, void (*work)(void *), void *arg, uint32_t *l0, uint32_t *l1, uint32_t *ctl, uint32_t *org) {
    volatile uint32_t *VI = (volatile uint32_t *)0xA4400000;
    disable_interrupts();
    const uint32_t vc = VI[0], vo = VI[1], vw = VI[2], vh = VI[9], vv = VI[10], vx = VI[12], vy = VI[13];
    int alive = vig_wait_vblank();
    *ctl = (vc & ~0x1035Cu) | c->ctrl;
    VI[2] = c->width;
    VI[12] = c->xs;
    VI[13] = c->ys;
    if (c->hv) VI[9] = c->hv;
    if (c->vv) VI[10] = c->vv;
    if (c->org) VI[1] = ci_addr;
    VI[0] = *ctl;
    *org = c->org ? ci_addr : vo;
    const uint32_t w0 = C0_COUNT();
    while (C0_COUNT() - w0 < 1600000) {}
    alive &= start_line ? vig_wait_line(start_line) : vig_wait_vblank();
    *l0 = VI[4] & 0x3FF;
    work(arg);
    *l1 = VI[4] & 0x3FF;
    alive &= vig_wait_vblank();
    VI[2] = vw;
    VI[12] = vx;
    VI[13] = vy;
    VI[9] = vh;
    VI[10] = vv;
    VI[1] = vo;
    VI[0] = vc;
    enable_interrupts();
    return alive ? NULL : "VI nao andou";
}

// vireal: cada cena no modo de video que o jogo usa (registradores lidos do
// jogo), com a origem do VI no banco de sempre e no banco da imagem de cor,
// e no modo sem filtro como base. As cenas e as trocas de modo ja rodaram
// no console (replay do lote 4, vigeo do lote 6); nenhuma cena e alterada.
static void vr_work(void *arg) { *(meas_t *)arg = run(); }
void suite_vireal(void) {
    static const struct { const char *frame; vicfg_t c; } G[] = {
        {"telBatman", {"real", 0x10050, 640, 0x400, 0x02000800, 0, 0x002301FD, 0}},
        {"telWorldDriver", {"real", 0x10044, 320, 0x200, 0x02000800, 0, 0, 0}},
        {"telPaperMario", {"real", 0x10010, 320, 0x200, 0x400, 0, 0, 0}},
        {"telFox", {"real", 0x10010, 640, 0x400, 0x400, 0, 0, 0}},
        {"telGoldenEye", {"real", 0x10014, 440, 0x2C0, 0x580, 0, 0, 0}},
        {"telISS2000", {"real", 0x10010, 320, 0x200, 0x400, 0, 0, 0}},
        {"telFZero", {"real", 0x00100, 320, 0x200, 0x400, 0, 0, 0}},
        {"telMischief", {"real", 0x00110, 320, 0x200, 0x400, 0x007602F6, 0x002D0207, 0}}};
    static const vicfg_t base = {"aa3_320", 0x300, 320, 0x200, 0x400, 0, 0, 0};
    out_begin("vireal");
    out_printf("name,cfg,rep,cpu,clock,buf,pipe,tmem,ok,line0,line1,ctrl,vi_origin,ci_addr,err\n");
    for (unsigned g = 0; g < sizeof G / sizeof G[0]; ++g)
        for (int k = 0; k < 3; ++k)
            for (int r = 0; r < 2; ++r) {
                vicfg_t c = k == 2 ? base : G[g].c;
                if (k == 1) { c.org = 1; c.name = "real_orgci"; }
                status("vireal %s %s", G[g].frame, c.name);
                const char *err = rdp_idle() ? load(G[g].frame) : "RDP nao parou";
                meas_t m = {0};
                uint32_t l0 = 0, l1 = 0, ctl = 0, org = 0;
                if (!err) {
                    err = vig_with(&c, 0x30, vr_work, &m, &l0, &l1, &ctl, &org);
                    if (!m.ok) err = "sem SYNC_FULL em 1 s";
                }
                out_printf("%s,%s,%d,%lu,%lu,%lu,%lu,%lu,%d,%lu,%lu,%08lX,%06lX,%06lX,%s\n", G[g].frame, c.name, r, (unsigned long)m.cpu, (unsigned long)m.clock,
                           (unsigned long)m.cmd, (unsigned long)m.pipe, (unsigned long)m.tmem, m.ok, (unsigned long)l0, (unsigned long)l1, (unsigned long)ctl,
                           (unsigned long)org, (unsigned long)ci_addr, err ? err : "");
                out_flush();
            }
    out_end();
}

// cpuvi: o filtro do video atrasa tambem a CPU? Lacos de CPU (so contas,
// RDRAM sem cache, faltas do cache de dados) em tres modos de video, longos
// (mais de um campo) e curtos (comecando na area visivel e no intervalo
// vertical). O RDP fica parado.
void cv_work(void *arg) {
    cvjob_t *j = (cvjob_t *)arg;
    uint32_t c0, c1, n = j->n;
    void *p = j->kind == 3 ? (void *)0x80380000 : UNCACHED(0x80380000);
    switch (j->kind) {
    case 0:  // so contas: 3 instrucoes por volta
        asm volatile(".set push\n.set noreorder\nmfc0 %0, $9\n1:\naddiu %2, %2, -1\nbnez %2, 1b\nnop\nmfc0 %1, $9\n.set pop\n" : "=&r"(c0), "=&r"(c1), "+r"(n));
        break;
    case 1:  // leitura sem cache
        asm volatile(".set push\n.set noreorder\nmfc0 %0, $9\n1:\nlw $t0, 0(%3)\naddiu %2, %2, -1\nbnez %2, 1b\nnop\nmfc0 %1, $9\n.set pop\n"
                     : "=&r"(c0), "=&r"(c1), "+r"(n) : "r"(p) : "t0", "memory");
        break;
    case 2:  // escrita sem cache
        asm volatile(".set push\n.set noreorder\nmfc0 %0, $9\n1:\nsw $zero, 0(%3)\naddiu %2, %2, -1\nbnez %2, 1b\nnop\nmfc0 %1, $9\n.set pop\n"
                     : "=&r"(c0), "=&r"(c1), "+r"(n) : "r"(p) : "memory");
        break;
    default:  // faltas do cache de dados: uma linha nova por volta, 64 KB em roda
        asm volatile(".set push\n.set noreorder\nmfc0 %0, $9\n1:\nlw $t0, 0(%3)\naddiu %2, %2, -1\naddiu %3, %3, 16\nandi $t1, %2, 0xFFF\nbnez $t1, 2f\nnop\naddiu %3, %3, -0x8000\naddiu %3, %3, -0x8000\n2:\nbnez %2, 1b\nnop\nmfc0 %1, $9\n.set pop\n"
                     : "=&r"(c0), "=&r"(c1), "+r"(n), "+r"(p) : : "t0", "t1", "memory");
        break;
    }
    j->ticks = c1 - c0;
}
void suite_cpuvi(void) {
    static const vicfg_t C[] = {{"aa3_320", 0x300, 320, 0x200, 0x400, 0, 0, 0},
                                {"aa0_320", 0x000, 320, 0x200, 0x400, 0, 0, 0},
                                {"aa0_640i", 0x040, 640, 0x400, 0x02000800, 0, 0, 0}};
    static const char *kinds[] = {"alu", "urd", "uwr", "dmiss"};
    static const uint32_t nlong[] = {600000, 50000, 100000, 49152}, nshort[] = {3000, 256, 512, 256};
    out_begin("cpuvi");
    out_printf("cfg,work,phase,rep,n,ticks,line0,line1,ctrl,err\n");
    for (unsigned k = 0; k < sizeof C / sizeof C[0]; ++k)
        for (int w = 0; w < 4; ++w)
            for (int ph = 0; ph < 3; ++ph)
                for (int r = 0; r < 2; ++r) {
                    status("cpuvi %s %s %d", C[k].name, kinds[w], ph);
                    cvjob_t j = {w, ph == 0 ? nlong[w] : nshort[w], 0};
                    uint32_t l0 = 0, l1 = 0, ctl = 0, org = 0;
                    const char *err = vig_with(&C[k], ph == 0 ? 0x30 : ph == 1 ? 0x80 : 0, cv_work, &j, &l0, &l1, &ctl, &org);
                    out_printf("%s,%s,%s,%d,%lu,%lu,%lu,%lu,%08lX,%s\n", C[k].name, kinds[w], ph == 0 ? "long" : ph == 1 ? "visible" : "vblank", r,
                               (unsigned long)j.n, (unsigned long)j.ticks, (unsigned long)l0, (unsigned long)l1, (unsigned long)ctl, err ? err : "");
                }
    out_end();
}

// ---------------------------------------------------------------- cuts

// Lote 10: cada cena dividida em ate 96 trechos de comandos inteiros. Cada
// trecho e uma submissao propria que acaba em SYNC_FULL (o da cena, ou um
// posto no lugar do primeiro comando do trecho seguinte e desfeito depois),
// com os contadores do DPC zerados antes. O estado do RDP e as imagens seguem
// de um trecho para o outro, entao basta uma carga por passada. Depois a cena
// inteira, como no replay, no modo de video da ROM e em mais tres.
#define CUT_MAX 128
static uint32_t cseg_w[CUT_MAX + 1], ncseg;
static struct {
    uint32_t clock, cmd, pipe, tmem, cpu;
} cseg[CUT_MAX];

static void cuts_plan(uint32_t want) {
    const volatile uint64_t *w = UNCACHED(cmd_at);
    const uint32_t end = nsync ? cut[nsync - 1] : 0;
    const uint32_t step = end / want ? end / want : 1;
    uint32_t next = step;
    ncseg = 0;
    cseg_w[0] = 0;
    for (uint32_t i = 0; i < end;) {
        const int sync = ((uint32_t)(w[i] >> 56) & 0x3F) == 0x29;
        i += words_of(w[i]);
        if (i >= end) break;
        if ((sync || i >= next) && ncseg < CUT_MAX - 2) {
            cseg_w[++ncseg] = i | (sync ? 0x80000000u : 0);
            while (next <= i) next += step;
        }
    }
    cseg_w[++ncseg] = end | 0x80000000u;
}

static int run_cuts(void) {
    tmem_clear();
    volatile uint32_t *w = UNCACHED(cmd_at);
    int ok = 1;
    disable_interrupts();
    HW_MI_MODE = 0x800;
    DPC[3] = 0x1 | 0x4 | 0x10 | 0x40 | 0x80 | 0x100 | 0x200;
    for (uint32_t k = 0; k < ncseg && ok; ++k) {
        const uint32_t from = cseg_w[k] & 0x7FFFFFFF, to = cseg_w[k + 1] & 0x7FFFFFFF;
        const int orig = (int)(cseg_w[k + 1] >> 31);
        uint32_t keep0 = 0, keep1 = 0;
        if (!orig) {
            keep0 = w[to * 2];
            keep1 = w[to * 2 + 1];
            w[to * 2] = 0x29000000;
            w[to * 2 + 1] = 0;
        }
        DPC[3] = 0x40 | 0x80 | 0x100 | 0x200;
        const uint32_t c0 = C0_COUNT();
        DPC[0] = cmd_at + from * 8;
        DPC[1] = cmd_at + (to + (orig ? 0 : 1)) * 8;
        while (!(HW_MI_INTR & 0x20))
            if (C0_COUNT() - c0 > 46875000) {
                ok = 0;
                break;
            }
        cseg[k].cpu = C0_COUNT() - c0;
        cseg[k].clock = DPC[4] & 0xFFFFFF;
        cseg[k].cmd = DPC[5] & 0xFFFFFF;
        cseg[k].pipe = DPC[6] & 0xFFFFFF;
        cseg[k].tmem = DPC[7] & 0xFFFFFF;
        HW_MI_MODE = 0x800;
        if (!orig) {
            w[to * 2] = keep0;
            w[to * 2 + 1] = keep1;
        }
    }
    enable_interrupts();
    return ok;
}

void suite_cuts(void) {
    static const vicfg_t M[] = {{"f3_320", 0x300, 320, 0x200, 0x400, 0, 0, 0},
                                {"f0_640", 0x000, 640, 0x400, 0x400, 0, 0, 0},
                                {"f1_640", 0x100, 640, 0x400, 0x400, 0, 0, 0},
                                {"f0_640i", 0x040, 640, 0x400, 0x02000800, 0, 0, 0}};
    out_begin("cuts");
    out_printf("name,kind,a,b,c,d,e,f,g,h\n");
    cn = 0;
    rdp_run();
    FILE *idx = fopen("rom:/rp/index.txt", "r");
    char name[64];
    while (idx && fgets(name, sizeof name, idx)) {
        name[strcspn(name, "\r\n")] = 0;
        if (!name[0]) continue;
        status("cuts %s", name);
        log_step("cuts %s", name);
        const char *err = NULL;
        int stop = 0;
        // A cena inteira no modo de video da ROM (caminho ja rodado no console).
        for (int k = -1; k < 0 && !err; ++k) {
            if (!rdp_idle()) { err = "RDP nao parou"; stop = 1; break; }
            err = load(name);
            if (err) break;
            meas_t m = {0};
            uint32_t l0 = 0, l1 = 0, ctl = 0, org = 0;
            if (k < 0) m = run();
            else err = vig_with(&M[k], 0x30, vr_work, &m, &l0, &l1, &ctl, &org);
            const uint32_t bpp = ci_size == 3 ? 4 : ci_size == 2 ? 2 : 1;
            out_printf("%s,W,%s,%lu,%lu,%lu,%lu,%lu,%d,%08lX\n", name, k < 0 ? "rom" : M[k].name, (unsigned long)m.clock, (unsigned long)m.cmd,
                       (unsigned long)m.pipe, (unsigned long)m.tmem, (unsigned long)m.cpu, m.ok, (unsigned long)crc32_of(ci_addr, ci_width * 240 * bpp));
            if (!m.ok) { err = "sem SYNC_FULL em 1 s"; stop = 1; }
        }
        // Duas passadas por trechos.
        for (int r = 0; r < 2 && !err; ++r) {
            if (!rdp_idle()) { err = "RDP nao parou"; stop = 1; break; }
            err = load(name);
            if (err) break;
            cuts_plan(96);
            const int ok = run_cuts();
            const uint32_t bpp = ci_size == 3 ? 4 : ci_size == 2 ? 2 : 1;
            out_printf("%s,H,%d,%lu,%lu,%lu,%lu,%d,%08lX,%08lX\n", name, r, (unsigned long)total, (unsigned long)ncseg, (unsigned long)ci_size,
                       (unsigned long)ci_width, ok, (unsigned long)crc32_of(ci_addr, ci_width * 240 * bpp),
                       (unsigned long)crc32_of(zi_addr, ci_width * 240 * 2));
            for (uint32_t k = 0; k < ncseg; k += 8) {
                out_printf("%s,D,%d,%lu,", name, r, (unsigned long)k);
                for (uint32_t s = k; s < k + 8 && s < ncseg; ++s)
                    out_printf("%04lX%06lX%06lX%06lX%05lX%06lX", (unsigned long)(cseg_w[s + 1] & 0xFFFF), (unsigned long)cseg[s].clock,
                               (unsigned long)cseg[s].cmd, (unsigned long)cseg[s].pipe, (unsigned long)(cseg[s].tmem & 0xFFFFF),
                               (unsigned long)cseg[s].cpu);
                out_printf("\n");
            }
            if (!ok) { err = "trecho sem SYNC_FULL em 1 s"; stop = 1; }
        }
        // A cena inteira em quatro modos de video.
        for (int k = 0; k < (int)(sizeof M / sizeof M[0]) && !err; ++k) {
            if (!rdp_idle()) { err = "RDP nao parou"; stop = 1; break; }
            err = load(name);
            if (err) break;
            meas_t m = {0};
            uint32_t l0 = 0, l1 = 0, ctl = 0, org = 0;
            if (k < 0) m = run();
            else err = vig_with(&M[k], 0x30, vr_work, &m, &l0, &l1, &ctl, &org);
            const uint32_t bpp = ci_size == 3 ? 4 : ci_size == 2 ? 2 : 1;
            out_printf("%s,W,%s,%lu,%lu,%lu,%lu,%lu,%d,%08lX\n", name, k < 0 ? "rom" : M[k].name, (unsigned long)m.clock, (unsigned long)m.cmd,
                       (unsigned long)m.pipe, (unsigned long)m.tmem, (unsigned long)m.cpu, m.ok, (unsigned long)crc32_of(ci_addr, ci_width * 240 * bpp));
            if (!m.ok) { err = "sem SYNC_FULL em 1 s"; stop = 1; }
        }
        if (err) out_printf("%s,E,%s\n", name, err);
        out_flush();
        log_step("cuts %s: %s", name, err ? err : "ok");
        if (stop) break;
    }
    if (idx) fclose(idx);
    out_end();
}
