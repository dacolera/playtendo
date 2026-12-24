#pragma once
// Pandora: console N64 atras do contrato ICore. CPU (VR4300), RSP, barramento,
// RDRAM e as interfaces do RCP (MI, VI, AI, PI, RI, SI, SP e os registros do
// DP), RDP de referencia em software e o PIF com joybus.
#include <condition_variable>
#include <cstdio>
#include <memory>
#include <mutex>
#include <thread>
#include <type_traits>
#include <vector>

#include "core_interface/icore.hpp"
#include "cpu.hpp"
#include "rdp.hpp"
#include "rsp.hpp"
#include "save_db.hpp"

namespace playtendo::pandora {

enum class Cic : uint8_t { Unknown, C6101, C6102, C6103, C6105, C6106 };

struct MiRegs { uint32_t mode = 0, intr = 0, mask = 0, pad_ = 0; };
struct ViRegs {
    uint32_t ctrl = 0, origin = 0, width = 0, v_intr = 0x3FF, v_current = 0, burst = 0;
    uint32_t v_sync = 0, h_sync = 0, leap = 0, h_video = 0, v_video = 0, v_burst = 0;
    uint32_t x_scale = 0, y_scale = 0, test_addr = 0, staged = 0;
    uint32_t line = 0, field = 0;
};
struct AiRegs {
    uint32_t dram_addr = 0, len = 0, control = 0, dacrate = 0, bitrate = 0;
    uint32_t fifo_addr[2] = {}, fifo_len[2] = {};
    uint32_t fifo_count = 0;
    uint32_t cur_addr = 0, cur_left = 0;  // buffer tocando
    int16_t last_l = 0, last_r = 0;
    int16_t hist_l[3] = {}, hist_r[3] = {};  // amostras anteriores do DAC, da mais antiga para a mais nova
};
struct PiRegs {
    uint32_t dram_addr = 0, cart_addr = 0, rd_len = 0x7F, wr_len = 0x7F, status = 0;
    uint32_t dom[2][4] = {};  // LAT, PWD, PGS, RLS
    uint32_t latch = 0;       // ultima escrita da CPU no cartucho (vale enquanto o IO esta ocupado)
};
struct SiRegs { uint32_t dram_addr = 0, status = 0, pending = 0, to_pif = 0; };
struct SpRegs {
    // mem_addr e dram_addr sao os valores escritos pela CPU (vao para o DMA
    // pendente); a leitura mostra os do DMA em curso (cur_*), que andam a cada
    // linha copiada. len e o contador visivel: comprimento, linhas que faltam e salto.
    uint32_t mem_addr = 0, dram_addr = 0, len = 0, cur_mem = 0, cur_dram = 0, status = 1, semaphore = 0;
    uint32_t dir = 0;                                     // DMA em curso: 1 RDRAM->SP, 2 SP->RDRAM
    uint32_t p_mem = 0, p_dram = 0, p_len = 0, p_dir = 0;  // DMA pendente (bit 3 do status)
};
struct DpRegs {
    uint32_t start = 0, end = 0, current = 0, status = 0x80;
    uint64_t clock_at = ~0ull;  // hora (meios ciclos da CPU) do ultimo clear do DPC_CLOCK; ~0: nunca
};
struct RiRegs { uint32_t r[8] = {}; };

struct SysState {
    uint64_t now = 0;             // ciclos da CPU
    uint64_t next_line = 0;       // proxima linha do VI
    uint64_t pi_done = ~0ull, si_done = ~0ull, ai_done = ~0ull;
    uint64_t sp_dma_at = ~0ull;   // fim da linha em curso do DMA do SP, no relogio do RSP (meios ciclos da CPU)
    uint64_t pi_io_until = 0;     // fim do IO ocupado da escrita da CPU no cartucho
    uint64_t audio_accum = 0;     // fracao para reamostrar o AI em 48 kHz
    uint32_t frame_done = 0;
    int32_t rsp_debt = 0;  // ciclos da CPU x2 ainda nao gastos pelo RSP (negativo: ele passou na frente)
    uint32_t ai_pend = 0, ai_wait = 0;      // ciclos ainda nao entregues ao AI e ate o proximo evento dele
    // Tempo do RDP (RdpTiming), em meios ciclos da CPU (3 por ciclo do RDP):
    // ocupado de dp_from a dp_until; dp_acc soma os trechos ocupados
    // anteriores. As bases dos contadores PIPEBUSY e BUFBUSY sao a soma no
    // ultimo clear (~0: nunca zerado, le 0 como o DPC_CLOCK). dp_irq: fins de SYNC_FULL ainda por vir (ciclos da CPU).
    uint64_t dp_from = 0, dp_until = 0, dp_acc = 0, dp_pipe_base = ~0ull, dp_buf_base = ~0ull;
    uint64_t dp_list_begin = 0;  // quando o RDP carrega o ultimo DPC_START (ate la START_VALID continua)
    uint64_t dp_run_until = 0;
    uint64_t line_start = 0;  // comeco da linha de video atual (ciclo da CPU)
    uint64_t dp_irq[4] = {~0ull, ~0ull, ~0ull, ~0ull};
    // Trafego do RDP na RDRAM pela frente (Rdp::TrafficSeg), em meios ciclos
    // da CPU, para a disputa com a CPU: [from, to), tipo e bancos.
    static constexpr uint32_t kDpSegs = 32;
    uint64_t dp_seg_from[kDpSegs] = {}, dp_seg_to[kDpSegs] = {};
    uint8_t dp_seg_kind[kDpSegs] = {}, dp_seg_banks[kDpSegs] = {};
    uint32_t dp_seg_n = 0, pad_ = 0;
};

static_assert(std::has_unique_object_representations_v<ViRegs>);
static_assert(std::has_unique_object_representations_v<AiRegs>);
static_assert(std::has_unique_object_representations_v<SysState>);

class PandoraCore final : public ICore, private CpuBus, private RspBus {
public:
    PandoraCore();
    ~PandoraCore() override;

    void set_firmware(Firmware id, std::span<const uint8_t> data) override;
    void set_region(Region region) override { region_hint_ = region == Region::PAL ? Region::PAL : Region::NTSC; }
    bool load_rom(std::span<const uint8_t> rom_data) override;
    void reset(bool hard_reset) override;
    AvInfo av_info() const override;
    void run_frame(const InputFrame& input, bool render_video) override;

    size_t state_size() const override;
    bool serialize(std::span<uint8_t> buffer) const override;
    bool unserialize(std::span<const uint8_t> buffer) override;

    std::span<uint8_t> battery_ram() override;
    const uint32_t* get_framebuffer(uint32_t& width, uint32_t& height) const override;
    std::span<const int16_t> get_audio_samples() const override { return audio_; }

    // Ferramentas e testes.
    void set_trace(std::FILE* out, uint64_t from, uint64_t count) { cpu_.set_trace(out, from, count); }
    void set_rsp_trace(std::FILE* out) { rsp_.set_trace(out); }
    void set_rdp_trace(std::FILE* out) { rdp_.set_trace(out); }
    void set_rdp_cmd_hook(Rdp::CmdHook fn, void* ctx) { rdp_.set_cmd_hook(fn, ctx); }
    void set_rsp_jit(bool on) { rsp_.set_jit_enabled(on); }
    void set_cpu_jit(bool on) { cpu_.set_jit_enabled(on); }
    void set_debug_log(Cpu::DebugLog fn, void* ctx) { cpu_.set_debug_log(fn, ctx); }
    // Threads auxiliares do RDP (0: so serial); o resultado nao muda.
    void set_rdp_threads(unsigned helpers) { rdp_.set_threads(helpers); rdp_async(); }
    // VI em outra thread: o campo e copiado no vblank e montado enquanto a
    // emulacao segue; run_frame termina meio campo depois do vblank
    // e get_framebuffer espera a montagem. A imagem e a mesma do modo normal.
    void set_vi_async(bool on);
    const RspState& rsp_state() const { return rsp_.s; }
    void set_rdram_size(uint32_t bytes) { rdram_size_ = bytes; }
    // RDP em Vulkan compute; false (motivo em info) sem GPU adequada.
    bool set_rdp_gpu(bool on, std::string* info = nullptr, bool background = false) { return rdp_.set_gpu(on, info, background); }
    const std::string& rdp_gpu_error() const { return rdp_.gpu_error(); }
    const RdpGpu* rdp_gpu() const { return rdp_.gpu(); }
    // EEPROM do cartucho: 0 (nenhuma), 4 ou 16 Kbit. Sem chamar, vem da tabela
    // de jogos (save_db) ao carregar a ROM.
    void set_eeprom_kbit(int kbit) { eeprom_forced_ = kbit; eeprom_kbit_ = kbit; }
    int eeprom_kbit() const { return eeprom_kbit_; }
    // Controller Pak (32 KiB de SRAM no controle): desligado por padrao. Ao
    // ligar, o pak vem formatado; o conteudo pode ser lido e gravado pelo
    // span (para guardar em arquivo).
    void set_controller_pak(int port, bool on);
    bool controller_pak_on(int port) const { return pak_on_[port & 3]; }
    std::span<uint8_t> controller_pak(int port) { return {mempak_[port & 3], sizeof mempak_[0]}; }
    static void format_controller_pak(std::span<uint8_t> pak);
    struct EepromStats { uint32_t ident = 0, reads = 0, writes = 0; };
    const EepromStats& eeprom_stats() const { return eep_stats_; }
    // Memoria de save no barramento do PI (0x08000000): SRAM ou FlashRAM. O
    // que vai para o disco (battery_ram) vem da tabela de jogos; sem chamar,
    // a tabela decide ao carregar a ROM.
    void set_cart_save(CartSave kind) { cart_forced_ = int(kind); cart_kind_ = kind; }
    CartSave cart_save() const { return cart_kind_; }
    struct CartStats { uint32_t sram_reads = 0, sram_writes = 0, flash_cmds = 0; };
    const CartStats& cart_stats() const { return cart_stats_; }
    const CpuState& cpu_state() const { return cpu_.s; }
    uint64_t instructions() const { return cpu_.instructions(); }
    Cic cic() const { return cic_; }
    const ViRegs& vi() const { return vi_; }
    const MiRegs& mi() const { return mi_; }
    // Le a RDRAM (endereco fisico) sem efeito colateral.
    uint32_t rdram_word(uint32_t addr) const;
    bool sp_running() const { return !(sp_.status & 1); }

private:
    // CpuBus
    uint64_t phys_read(uint32_t paddr, int size) override;
    void phys_write(uint32_t paddr, uint64_t value, int size) override;
    bool rcp_irq() const override { return (mi_.intr & mi_.mask) != 0; }
    void rdram_window(uint64_t at) override;
    void vi_window(uint64_t at) override;
    void rdp_loss_apply();                      // entrega a perda do RDP acumulada pela CPU
    uint64_t loss_h_ = 0;                       // comeco do trecho da janela atual (meios ciclos)
    void dp_delay(uint64_t from, uint64_t d);   // o RDP perde d meios ciclos a partir de from
    void dp_shift(uint64_t from, uint64_t d);   // o mesmo, sem entregar antes a perda da CPU
    void cpu_rdp_window(bool invalidate);       // CpuState::rdp_busy_until (e a janela de disputa)
    int64_t cpu_off_ = 0;                       // sys_.now - ciclos da CPU no lote
    uint32_t seg_hint_ = 0;                     // trecho da ultima consulta de disputa

    // RspBus
    uint8_t* sp_mem() override { return spmem_; }
    uint32_t rsp_cop0_read(int reg) override;
    // A rodada para antes de cada evento do DMA e a CPU nao anda durante ela.
    const uint32_t* rsp_sp_status() override { return &sp_.status; }
    void rsp_cop0_write(int reg, uint32_t value) override;
    void rsp_break() override;
    void rsp_catch_up();
    uint32_t cycles_to_event(uint64_t limit) const;
    void sync_cpu();
    void rdp_async();
    void rdp_touch(uint32_t a, uint32_t len, bool write);
    // Janela maxima (ciclos da CPU) que o RSP pode ficar atras da CPU.
    static constexpr uint32_t kRspWindow = 128;

    uint32_t read_word(uint32_t paddr);
    void write_word(uint32_t paddr, uint32_t value, uint32_t mask);
    uint32_t cart_word(uint32_t paddr) const;
    void cart_save_write(uint32_t paddr, uint32_t v);
    void cart_save_dma_write(uint32_t cart, uint32_t dram, uint32_t len);

    void raise(uint32_t bit) { mi_.intr |= bit; }
    void clear(uint32_t bit) { mi_.intr &= ~bit; }

    void power_on();
    void simulated_boot();
    void vi_line();
    double vi_fetch_fraction() const;           // fracao do tempo em que o VI busca pixels numa linha visivel
    double vi_steal_fraction() const;           // fracao do barramento que o VI tira do RDP numa linha visivel
    void vi_steal(uint64_t from, uint64_t to);  // atrasa o RDP pela busca do VI na linha [from, to), em meios ciclos
    void render_field();
    struct ViJob;
    void vi_render(const ViJob& j, std::vector<uint32_t>& frame, uint32_t& frame_w, uint32_t& frame_h, bool parallel);
    void vi_submit();
    void vi_collect();
    void vi_loop();
    uint32_t vi_prev_origin_ = 0, vi_prev_yoff_ = 0, vi_prev_vstart_ = 0;  // leitura e inicio do campo anterior (so para montar o quadro mostrado)
    uint32_t vi_prev_par_ = 2;  // paridade do campo entrelacado anterior (2: nenhum)
    void pi_dma(bool to_rdram);
    void si_dma(bool to_pif);
    void sp_dma(bool to_sp, uint32_t reg);
    void sp_dma_start(uint64_t t);
    void sp_dma_row();
    void sp_dma_advance(uint64_t t);
    uint64_t rsp_time() const { return uint64_t(int64_t(2 * sys_.now) - sys_.rsp_debt); }
    uint64_t io_time() const { return io_time_ != ~0ull ? io_time_ : 2 * sys_.now; }
    void dp_submit(uint64_t at, bool new_list);  // comandos lidos agora (meios ciclos): tempo do hardware
    uint64_t dp_busy_total(uint64_t at) const;  // meios ciclos ocupados ate at
    std::vector<uint64_t> dp_syncs_;
    std::vector<Rdp::TrafficSeg> dp_segs_;
    void ai_push();
    void ai_start_next();
    void ai_tick(uint32_t cycles);
    void ai_run(uint64_t cycles);
    void ai_step(uint64_t cycles);
    void ai_flush();
    void joybus();       // escrita no PIF: comandos de boot e interpretacao do quadro joybus
    void joybus_run();   // leitura por DMA: executa o quadro interpretado
    void cic_challenge();
    uint32_t vi_line_cycles() const;
    uint32_t vi_lines() const;

    Cpu cpu_;
    Rsp rsp_;
    // Lote de CPU em andamento (run_frame): ciclos no inicio e ja entregues.
    uint64_t batch_base_ = 0;
    uint32_t batch_synced_ = 0;
    bool in_batch_ = false;
    uint64_t io_time_ = ~0ull;  // hora do acesso do RSP a um registro (o da CPU e 2 * now)
    // A thread do RDP escreve no objeto dele o tempo todo: linhas de cache
    // proprias, longe do estado que a thread principal mexe a cada lote.
    alignas(64) Rdp rdp_;
    alignas(64) std::vector<uint8_t> rom_;
    std::vector<uint8_t, PageAlloc<uint8_t>> rdram_;  // alinhada: a GPU pode importar (RDP em Vulkan)
    std::vector<uint8_t> pif_rom_;
    uint8_t spmem_[0x2000] = {};
    uint8_t pif_ram_[64] = {};
    bool joy_frame_ = false;  // ha quadro joybus interpretado para executar nas leituras
    // EEPROM do cartucho no canal 4 do joybus. O cabecalho das ROMs comerciais
    // nao diz o tamanho; a de 16 Kbit tambem atende quem le so os 64 blocos
    // da de 4 Kbit. Celulas apagadas leem 1.
    uint8_t eeprom_[2048];
    uint8_t mempak_[4][32768];
    // Save do cartucho no PI. Responde como SRAM ate o jogo mandar um comando
    // da FlashRAM (escrita da CPU em 0x08010000); dai em diante e FlashRAM.
    // A SRAM de 256 Kbit ocupa 0x08000000..0x08007FFF; a de 768 Kbit (tres
    // bancos) troca o banco nos bits 18 e 19 do endereco. A FlashRAM tem
    // 1 Mbit em paginas de 128 bytes.
    struct FlashState {
        uint8_t mode = 0;      // FlashMode
        uint8_t is_flash = 0;  // ja recebeu um comando
        uint8_t pad[2] = {};
        uint32_t offset = 0;   // pagina em bytes (comandos 0x4B e 0xA5)
        uint64_t status = 0;
        uint8_t page[128] = {};  // buffer da pagina a gravar
    };
    uint8_t cart_save_[0x20000];
    FlashState flash_;
    bool pak_on_[4] = {};
    uint32_t rdram_regs_[256] = {};
    MiRegs mi_;
    ViRegs vi_;
    AiRegs ai_;
    PiRegs pi_;
    SiRegs si_;
    SpRegs sp_;
    DpRegs dp_;
    RiRegs ri_;
    SysState sys_;
    InputFrame input_{};
    Cic cic_ = Cic::Unknown;
    uint8_t cic_seed_ = 0x3F;
    Region region_ = Region::NTSC;
    Region region_hint_ = Region::NTSC;  // da plataforma, para codigo de pais desconhecido
    uint32_t rdram_size_ = 8u << 20;
    int eeprom_kbit_ = 4, eeprom_forced_ = -1;
    CartSave cart_kind_ = CartSave::None;
    int cart_forced_ = -1;
    CartStats cart_stats_;
    EepromStats eep_stats_;
    bool render_ = true;
    std::vector<uint32_t> frame_;
    uint32_t frame_w_ = 640, frame_h_ = 480;
    // VI em outra thread (set_vi_async): um pedido por vez, montado em
    // vi_back_ e trocado com frame_ quando o quadro e pedido ou no proximo vblank.
    enum class ViState { Idle, Queued, Done };
    std::unique_ptr<ViJob> vi_job_;
    bool vi_async_ = false, vi_quit_ = false;
    uint32_t vi_end_line_ = 0;  // linha em que o quadro termina (0: no vblank)
    ViState vi_state_ = ViState::Idle;
    std::vector<uint32_t> vi_back_;
    uint32_t vi_back_w_ = 640, vi_back_h_ = 480;
    std::mutex vi_mu_;
    std::condition_variable vi_cv_;
    std::thread vi_thread_;
    std::vector<int16_t> audio_;
};

} // namespace playtendo::pandora
