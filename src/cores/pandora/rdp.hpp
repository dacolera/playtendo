#pragma once
// RDP (Reality Display Processor) do Pandora: rasterizador de referencia em
// software. Le a lista de comandos (RDRAM ou DMEM via XBUS) e desenha na RDRAM
// pixel a pixel: caminhante de arestas com 4 subscanlines, coeficientes de
// shade/textura/Z, TMEM de 4 KB, combiner, blender, Z-buffer e dither.
#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <cstdio>
#include <functional>
#include <mutex>
#include <thread>
#include <memory>
#include <type_traits>
#include <cstring>
#include <string>
#include <vector>

#include "cores/pandora/rdp_timing.hpp"
#include "cores/pandora/page_alloc.hpp"
#include "cores/pandora/rdp_gpu.hpp"
#include "cores/pandora/worker_pool.hpp"

namespace playtendo::pandora {

struct RdpTile {
    uint32_t format = 0, size = 0, line = 0, tmem = 0, palette = 0;
    uint32_t ct = 0, mt = 0, mask_t = 0, shift_t = 0;
    uint32_t cs = 0, ms = 0, mask_s = 0, shift_s = 0;
    uint32_t sl = 0, tl = 0, sh = 0, th = 0;
    uint32_t pad_ = 0;
};

struct RdpState {
    uint64_t other_modes = 0, combine = 0;
    uint32_t fill_color = 0, fog_color = 0, blend_color = 0, prim_color = 0, env_color = 0;
    uint32_t prim_lod_frac = 0, prim_z = 0, prim_dz = 0;
    uint32_t key_r = 0, key_g = 0, key_b = 0;
    uint32_t k[6] = {};
    uint32_t ci_format = 0, ci_size = 0, ci_width = 0, ci_addr = 0;
    uint32_t ti_format = 0, ti_size = 0, ti_width = 0, ti_addr = 0;
    uint32_t zi_addr = 0;
    uint32_t sc_xh = 0, sc_yh = 0, sc_xl = 0, sc_yl = 0, sc_field = 0, sc_odd = 0;
    uint32_t noise = 1;
    uint32_t min_level = 0;  // nivel minimo de LOD (SET_PRIM_COLOR)
    int32_t comb[4] = {};  // saida do combiner do pixel anterior (entrada COMBINED no modo 1 ciclo)
    RdpTile tile[8];
    uint8_t tmem[4096] = {};
    // Montagem dos comandos, feita pela thread principal: longe (uma linha de
    // cache) do que a thread do RDP assincrono escreve.
    uint8_t sep_[64] = {};
    uint64_t cmd[44] = {};          // comando em montagem (pode cruzar DP_END)
    uint32_t cmd_len = 0, start_pending = 0;
};
static_assert(std::has_unique_object_representations_v<RdpState>);

struct DpRegs;

class Rdp {
public:
    // Imagem de cor pelos comandos ja lidos: vale na thread principal mesmo
    // com o desenho em outra thread (s.ci_addr muda la).
    uint32_t timing_ci_addr() const { return timing_.ci_addr(); }
    // rdram_bytes: memoria realmente reservada (alinhada por PageAlloc), para a GPU.
    void bind(uint8_t* rdram, uint32_t rdram_size, const uint8_t* dmem, size_t rdram_bytes = 0) {
        sync();
        rdram_ = rdram;
        rdram_size_ = rdram_size;
        rdram_bytes_ = rdram_bytes;
        dmem_ = dmem;
        hidden_.assign(rdram_size / 2, 3);
        bind_gpu();
    }
    // RDP em Vulkan compute (docs/pandora_rdp_gpu.md). false, com o motivo em
    // info, se nao ha GPU adequada; com true, info traz o nome da GPU.
    // background: o dispositivo (uns 0,2 s) e criado numa thread e o RDP segue
    // no software ate ele ficar pronto; o resultado e o mesmo nos dois, entao
    // a troca no meio da lista nao muda nada. Devolve true e o motivo de uma
    // falha fica em gpu_error().
    bool set_gpu(bool on, std::string* info = nullptr, bool background = false);
    const std::string& gpu_error() const { return gpu_err_; }
    bool gpu_on() const { return gpu_ != nullptr; }
    const RdpGpu* gpu() const { return gpu_.get(); }
    RdpGpu* gpu() { return gpu_.get(); }
    // Bits ocultos da RDRAM (o 9o bit de cada byte): 2 por pixel de 16 bits,
    // os bits baixos da cobertura. So o RDP le e grava; a CPU nao os enxerga.
    // Comecam em 3 (cobertura cheia com o bit do pixel ligado).
    const uint8_t* hidden() const { return hidden_.data(); }
    // Bits ocultos no save state, 4 pixels por byte.
    size_t hidden_packed_size() const { return (hidden_.size() + 3) / 4; }
    void save_hidden(uint8_t* dst) const {
        std::memset(dst, 0, hidden_packed_size());
        for (size_t i = 0; i < hidden_.size(); ++i) dst[i >> 2] |= uint8_t((hidden_[i] & 3) << ((i & 3) * 2));
    }
    void load_hidden(const uint8_t* src) {
        for (size_t i = 0; i < hidden_.size(); ++i) hidden_[i] = (src[i >> 2] >> ((i & 3) * 2)) & 3;
    }
    void power_on() { sync(); s = RdpState{}; refresh_pre(); timing_.reset(); t_cost_ = 0; t_syncs_.clear(); t_segs_.clear(); }
    // Escrita de DP_START/DP_END; devolve true se um SYNC_FULL pediu interrupcao.
    void write_start(DpRegs& r, uint32_t v);
    bool write_end(DpRegs& r, uint32_t v);
    void set_trace(std::FILE* f) { trace_ = f; }
    // Observador de depuracao (comparar com outro RDP, por exemplo): fase 0
    // antes de cada lista, com cmd nulo; fase 1 depois de cada comando, com
    // as palavras dele. Com observador o RDP roda sem a thread assincrona.
    using CmdHook = void (*)(void* ctx, int phase, const uint64_t* cmd, unsigned words, const uint8_t* rdram, const uint8_t* hidden, uint32_t size);
    void set_cmd_hook(CmdHook fn, void* ctx) { sync(); if (gpu_) gpu_->finish(); hook_ = fn; hook_ctx_ = ctx; }
    // Threads auxiliares para os pixels de triangulos grandes (0: so serial).
    // O resultado e o mesmo com qualquer numero de threads.
    void set_threads(unsigned helpers);
    unsigned threads() const { return threads_; }
    // Modo assincrono: os comandos completos vao para uma fila que uma thread
    // propria executa, em ordem, enquanto a CPU e o RSP seguem. A thread
    // principal marca as paginas da RDRAM que o trabalho pendente le
    // (st_marks: a CPU nao pode escrever nelas) ou escreve (ld_marks e
    // st_marks: a CPU nao pode nem ler); quem esbarrar numa marca chama
    // sync(), que espera a fila acabar e limpa as marcas. O resultado e o
    // mesmo do modo sincrono.
    static constexpr uint32_t kMarkShift = 6;  // marcas por bloco de 64 bytes (Cpu::kRdpMarkShift)
    void set_async(bool on, uint8_t* ld_marks, uint8_t* st_marks, uint32_t pages);
    void sync() {
        if (marked_ || done_.load(std::memory_order_acquire) != submitted_) sync_slow();
    }
    // A CPU vai ler o bloco de 64 bytes `block` (marcado em ld_marks): espera
    // so o ultimo comando pendente que escreve nele, nao a fila inteira.
    void sync_load(uint32_t block);
    // A CPU vai escrever no bloco `block` (marcado em st_marks): se o RDP so
    // le ali (cargas da TMEM), espera so o ultimo comando pendente que le o
    // bloco terminar na thread do RDP, sem esperar a GPU nem o resto da fila;
    // se tambem escreve, espera ainda o ultimo que escreve.
    void sync_store(uint32_t block);
    // Depois de trocar s por fora (savestate): o acompanhamento recomeca dele.
    void state_changed() { sync(); refresh_pre(); timing_.sync_from(s); }
    // Tempo do hardware dos comandos lidos desde a ultima chamada (RdpTiming):
    // devolve os ciclos do RDP de todos e passa o fim de cada SYNC_FULL, em
    // ciclos desde o comeco do lote. O vetor e trocado (sem copia).
    // segs: trechos com o mesmo trafego na RDRAM (RdpTiming::traffic), pelo
    // fim de cada um nos mesmos ciclos; trechos curtos se juntam ao anterior.
    struct TrafficSeg {
        uint64_t end;
        uint8_t kind, banks;
    };
    uint64_t take_timing(std::vector<uint64_t>& syncs, std::vector<TrafficSeg>& segs) {
        const uint64_t c = t_cost_;
        t_cost_ = 0;
        syncs.clear();
        syncs.swap(t_syncs_);
        segs.clear();
        segs.swap(t_segs_);
        return c;
    }
    ~Rdp();
    // Roda fn(y) para y de 0 a rows - 1 nas threads do RDP (linhas
    // independentes entre si; a ordem nao pode importar). Nao espera o RDP
    // assincrono: quem chama confere antes o que vai ler.
    void for_rows(int rows, const std::function<void(int)>& fn);

    RdpState s;

private:
    struct Color { int32_t r, g, b, a; };
    struct Pixel {
        Color shade;
        int32_t s, t, w;   // coordenadas de textura em s10.5 (ja divididas por w)
        uint32_t z;        // 18 bits
        int32_t dzpix;
        uint32_t tile0, tile1;  // tile de cada ciclo
        int32_t lod_frac;  // -1: o pixel nao calcula LOD
    };

    // Pipeline de pixel pre-decodificado por primitiva (os registros nao mudam
    // no meio dela): entradas do combiner viram indices num vetor de slots.
    enum Slot : uint8_t {
        kComb = 0, kTex0 = 4, kTex1 = 8, kPrim = 12, kShade = 16, kEnv = 20, kOne = 24, kZero = 28,
        kNoise = 32, kKeyC = 36, kK4 = 40, kKeyS = 44, kK5 = 48, kLod = 52, kPrimLod = 53, kSlots = 56
    };
    struct Plan {
        uint8_t a[2][4], b[2][4], c[2][4], d[2][4];  // [ciclo][canal r,g,b,a]
        int32_t slot[kSlots];
    };
    void prepare_plan();
    Plan plan_{};
    // Modos do pixel ja decodificados de other_modes e das cores fixas: valem
    // a primitiva inteira (prepare_plan monta junto com o plano).
    struct PixMode {
        uint8_t ia[2][4], ib[2][4], ic[2][4], id[2][4];  // copia dos indices do plano
        Color blend, fog;
        uint32_t ci_addr, ci_width, zi_addr, prim_z, prim_dz;
        uint8_t m1a[2], m1b[2], m2a[2], m2b[2];  // entradas do blender por ciclo
        bool tex_conv;  // filtro de textura com o conversor (sample_conv)
        bool aa, cvg_x_alpha, alpha_cvg_sel, alpha_cmp, alpha_rand, z_prim, zcmp, zupd, image_read, color_on_cvg, force;
        uint8_t zmode, cvg_dest, dither, alpha_dither;
        uint8_t ci_size;  // tamanho do pixel da imagem de cor (0 a 3: 4, 8, 16 e 32 bits)
    };
    PixMode mode_{};

    bool execute(const uint64_t* w, uint32_t op);
    void triangle(const uint64_t* w, bool shade, bool tex, bool zbuf);
    void rectangle(int xh, int yh, int xl, int yl, bool textured, const uint64_t* w, bool flip);
    // Estado que muda de pixel em pixel: vetor de entradas do combiner,
    // gerador de ruido e saida do combiner do pixel anterior. No caminho
    // serial aponta para o estado do RDP; cada thread do caminho paralelo
    // tem o seu.
    struct PixCtx {
        int32_t* sl;
        uint32_t* noise;
        int32_t* comb;
    };
    void span_pixel(int x, int y, const Pixel& p, uint32_t cvg, uint32_t tile);
    void span_pixel(PixCtx& cx, int x, int y, const Pixel& p, uint32_t cvg, uint32_t tile);
    struct ZTest {
        bool pass;
        uint32_t pcvg;
        bool overflow, farther;
        uint32_t shift_a, shift_b;
    };
    ZTest z_test(uint32_t za, uint32_t z, int32_t dz, uint32_t dzc, uint32_t pcvg, uint32_t mem_cvg) const;
    template <bool Two, bool Bpp32, bool Tex>
    void span_pixel_t(PixCtx& cx, int x, int y, const Pixel& p, uint32_t cvg, uint32_t tile);

    // Linha de um triangulo ja preparada (bordas das 4 sublinhas, faixa de x e
    // atributos no primeiro x).
    struct TriRow {
        int y, x0, x1;
        int32_t left[4], right[4];
        bool valid[4];
        int64_t in_lo, in_hi;
        uint32_t full;
        int64_t v0[8];
        int32_t sp[3], nsp[3];  // s, t, w no inicio da span (aresta maior) desta linha e da seguinte
        int unscrx;             // x do inicio da span
        bool nvalid;            // a linha seguinte tem span
        uint32_t count;      // pixels com cobertura (chamadas de span_pixel)
        uint32_t noise_at;   // passos do gerador antes desta linha
        uint32_t draws;      // passos do gerador nesta linha (z_draws_only)
        int32_t comb_out[4];
    };
    struct TriSetup {
        int32_t ddx[8], ddy[8];  // derivadas em x e em y (DxDy do comando)
        int32_t dzpix;
        uint32_t cycle, tile;
        bool tex, persp;
        // LOD: calculado quando o modo pede (tex_lod) ou o combiner usa LOD_FRAC.
        bool dolod, lod_en, sharpen, detail, lft;
        uint32_t max_level;
        int32_t dsdy[3];  // derivadas em y de s, t e w sem os 15 bits baixos
    };
    uint32_t tri_row(const TriSetup& t, TriRow& r, PixCtx& cx);  // devolve as chamadas de span_pixel
    template <bool Count>
    uint32_t tri_row_t(const TriSetup& t, TriRow& r, PixCtx& cx);
    uint32_t tri_row_draws(const TriSetup& t, TriRow& r);
    static uint32_t tri_z(const TriSetup& t, const int64_t* v, bool corr, int offx, int offy);
    bool pixel_survives(int x, int y, uint32_t pz, int32_t dzpix, uint32_t cvg) const;
    bool z_draws_only() const;
    uint32_t tri_row_count(const TriRow& r) const;
    bool parallel_ok(int y0, int y1) const;
    bool parallel_rows_ok(int y0, int y1) const;
    bool plan_uses_noise() const;
    uint32_t noise_steps() const;
    std::vector<TriRow> rows_;
    std::vector<uint32_t> rect_at_;  // passos do gerador antes de cada linha de um retangulo

    // Modo assincrono.
    RdpTiming timing_;  // na thread principal, na ordem dos comandos lidos
    uint64_t t_cost_ = 0;
    std::vector<uint64_t> t_syncs_;
    std::vector<TrafficSeg> t_segs_;
    void traffic_add(uint8_t kind, uint8_t banks);
    struct Pre {  // estado que a thread principal acompanha para as marcas
        uint32_t ti_size = 0, ti_width = 1, ti_addr = 0;
        uint32_t ci_size = 0, ci_width = 1, ci_addr = 0, zi_addr = 0;
        uint32_t sc_yh = 0, sc_yl = 0;
        uint64_t other_modes = 0;
        uint64_t ci_range[2] = {~0ull, 0}, zi_range[2] = {~0ull, 0};  // faixas ja marcadas desde o ultimo sync
    };
    void pre_command(const uint64_t* w, uint32_t op);
    void mark(uint64_t lo, uint64_t hi, bool written);
    bool mark_blocks(uint64_t lo, uint64_t hi, uint32_t& p0, uint32_t& p1) const;
    void mark_writer(uint32_t p0, uint32_t p1) { std::fill(wseq_.begin() + p0, wseq_.begin() + p1, cmd_seq_); }
    void mark_access(uint32_t p0, uint32_t p1) { std::fill(aseq_.begin() + p0, aseq_.begin() + p1, cmd_seq_); }
    bool marked_range(uint32_t lo, uint32_t hi) const;
    void sync_slow();
    void refresh_pre();
    void async_loop();
    Pre pre_;
    bool async_ = false, marked_ = false;
    uint8_t* ld_marks_ = nullptr;
    uint8_t* st_marks_ = nullptr;
    uint32_t mark_pages_ = 0;
    std::vector<uint64_t> batch_, queue_, work_;
    std::vector<std::pair<uint32_t, uint32_t>> marked_list_;  // faixas marcadas, para limpar so elas
    std::thread async_thread_;
    std::mutex qm_;
    std::condition_variable qcv_, done_cv_;
    uint64_t submitted_ = 0;           // palavras enviadas (so a thread principal)
    // Comandos numerados na ordem da fila (com volta em 32 bits): o ultimo que
    // escreve em cada bloco marcado e quantos a thread do RDP ja terminou.
    std::vector<uint32_t> wseq_;
    std::vector<uint32_t> aseq_;  // o ultimo que le ou escreve em cada bloco
    uint32_t cmd_seq_ = 0;
    // Escritos pela thread do RDP a cada comando: linha propria.
    alignas(64) std::atomic<uint64_t> done_{0};  // palavras executadas
    std::atomic<uint32_t> done_seq_{0};
    // Comandos que a thread do RDP ja executou (as cargas da TMEM ja leram a
    // RDRAM, mesmo com o desenho ainda na GPU).
    std::atomic<uint32_t> exec_pub_{0};
    uint32_t exec_seq_ = 0;
    alignas(64) std::atomic<bool> waiting_{false};
    // Quem espera precisa do fim do desenho (done_seq_ ou done_), nao so da
    // execucao dos comandos (exec_pub_): a thread do RDP nao adia a GPU.
    std::atomic<bool> waiting_done_{false};
    bool stop_ = false;
    std::unique_ptr<WorkerPool> pool_;
    unsigned threads_ = 0;
    void fill_pixel(int x, int y);
    void copy_pixel(int x, int y, int32_t s, int32_t t, uint32_t tile, int texel = 0);

    void load_tile(const uint64_t w);
    void load_block(const uint64_t w);
    void load_tlut(const uint64_t w);

    Color texel(uint32_t tile, int32_t s, int32_t t, bool* alpha_bit = nullptr);
    Color sample(uint32_t tile, int32_t s105, int32_t t105);
    Color sample_conv(uint32_t tile, int32_t s105, int32_t t105, int cycle, const Color& prev);
    // Amostra especializada pelo formato do tile: Size = tamanho do texel,
    // F = variante do formato, Tl = TLUT (0 nao, 1 RGBA16, 2 IA16).
    template <uint32_t Size, uint32_t F, uint32_t Tl>
    Color sample_t(const RdpTile& tl, int32_t s105, int32_t t105);
    using SampleFn = Color (Rdp::*)(const RdpTile&, int32_t, int32_t);
    uint32_t raw_texel(const RdpTile& tl, int32_t s, int32_t t);
    int32_t tex_coord(const RdpTile& tl, int32_t c, bool is_t, int32_t* frac, bool copy = false);
    int32_t wrap(const RdpTile& tl, int32_t c, bool is_t);

    uint32_t rand9();

    uint8_t rd8(uint32_t a) const { a &= 0xFFFFFF; return a < rdram_size_ ? rdram_[a] : 0; }
    // Caminho direto quando os bytes cabem na RDRAM sem dar a volta nos 24 bits.
    uint16_t rd16(uint32_t a) const {
        const uint32_t m = a & 0xFFFFFF;
        if (m + 2 <= rdram_size_ && m <= 0xFFFFFE) return uint16_t((rdram_[m] << 8) | rdram_[m + 1]);
        return uint16_t((rd8(a) << 8) | rd8(a + 1));
    }
    uint32_t rd32(uint32_t a) const {
        const uint32_t m = a & 0xFFFFFF;
        if (m + 4 <= rdram_size_ && m <= 0xFFFFFC)
            return (uint32_t(rdram_[m]) << 24) | (uint32_t(rdram_[m + 1]) << 16) | (uint32_t(rdram_[m + 2]) << 8) | rdram_[m + 3];
        return (uint32_t(rd16(a)) << 16) | rd16(a + 2);
    }
    uint64_t rd64(uint32_t a) const { return (uint64_t(rd32(a)) << 32) | rd32(a + 4); }
    void wr8(uint32_t a, uint8_t v) { a &= 0xFFFFFF; if (a < rdram_size_) rdram_[a] = v; }
    void wr16(uint32_t a, uint16_t v) {
        const uint32_t m = a & 0xFFFFFF;
        if (m + 2 <= rdram_size_ && m <= 0xFFFFFE) {
            rdram_[m] = uint8_t(v >> 8);
            rdram_[m + 1] = uint8_t(v);
            return;
        }
        wr8(a, uint8_t(v >> 8));
        wr8(a + 1, uint8_t(v));
    }
    void wr32(uint32_t a, uint32_t v) {
        const uint32_t m = a & 0xFFFFFF;
        if (m + 4 <= rdram_size_ && m <= 0xFFFFFC) {
            rdram_[m] = uint8_t(v >> 24);
            rdram_[m + 1] = uint8_t(v >> 16);
            rdram_[m + 2] = uint8_t(v >> 8);
            rdram_[m + 3] = uint8_t(v);
            return;
        }
        wr16(a, uint16_t(v >> 16));
        wr16(a + 2, uint16_t(v));
    }

    std::vector<uint8_t, PageAlloc<uint8_t>> hidden_;
    size_t rdram_bytes_ = 0;
    std::unique_ptr<RdpGpu> gpu_;
    // Criacao em segundo plano (set_gpu com background): a thread deixa o
    // dispositivo em gpu_next_ e liga gpu_ready_; quem executa comandos adota.
    std::thread gpu_init_;
    std::unique_ptr<RdpGpu> gpu_next_;
    std::atomic<bool> gpu_ready_{false};
    std::string gpu_err_, gpu_next_err_;
    void adopt_gpu();
    void stop_gpu_init();
    size_t deferred_done_ = 0;  // palavras executadas cujo trabalho na GPU ainda nao acabou (async_loop)
    bool use_gpu() const { return gpu_ && !hook_; }
    bool gpu_takes(const uint64_t* w, uint32_t op) const;  // o comando pode seguir com trabalho na GPU
    void bind_gpu();
    GpuState gpu_state(uint32_t cycle, uint32_t tile) const;
    // Primitiva de 1 ou 2 ciclos na GPU: nas condicoes do caminho paralelo,
    // conferidas ate o fim do scissor.
    bool gpu_pixel_ok() const;
    uint64_t load_lo(uint64_t w, uint32_t op) const;
    uint64_t load_hi(uint64_t w, uint32_t op) const;
    void gpu_pixel_state(GpuState& g) const;
    void gpu_wait() {
        if (gpu_ && gpu_->pending()) gpu_->finish();
    }
    bool s0_only_ = false;
    // Primeira amostra da linha (primeira sublinha, deslocamento 0) coberta.
    static void persp_div(int32_t ss, int32_t st, int32_t sw, int32_t& out_s, int32_t& out_t);
    static void persp_raw(int32_t ss, int32_t st, int32_t sw, int32_t& out_s, int32_t& out_t);
    // Divisoes de perspectiva (persp_raw, sem saturar) ja feitas na linha:
    // a do pixel atual, a do ultimo pixel desenhado e a do vizinho seguinte.
    struct LodReuse {
        bool own_ok = false;
        int32_t own_s = 0, own_t = 0;
        int prev_x = INT32_MIN, next_x = INT32_MIN;
        int32_t prev_s = 0, prev_t = 0, next_s = 0, next_t = 0;
    };
    void pixel_lod(const TriSetup& t, const TriRow& r, int x, const int64_t* v, Pixel& px, LodReuse& lr) const;
    template <class Row> static bool sample0(const Row& r, int x) {
        const int64_t sx = int64_t(x) << 16;
        return r.valid[0] && sx >= r.left[0] && sx < r.right[0];
    }
    uint8_t hid_rd(uint32_t a) const { a = (a & 0xFFFFFF) >> 1; return a < hidden_.size() ? hidden_[a] : 3; }
    void hid_wr(uint32_t a, uint32_t v) { a = (a & 0xFFFFFF) >> 1; if (a < hidden_.size()) hidden_[a] = uint8_t(v & 3); }
    uint8_t* rdram_ = nullptr;
    uint32_t rdram_size_ = 0;
    const uint8_t* dmem_ = nullptr;
    std::FILE* trace_ = nullptr;
    CmdHook hook_ = nullptr;
    void* hook_ctx_ = nullptr;
};

} // namespace playtendo::pandora
