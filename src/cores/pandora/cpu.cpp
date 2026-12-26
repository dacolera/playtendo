#include "cpu.hpp"

#include <algorithm>
#include <cfenv>
#include <cmath>
#include <limits>
#include <cstring>

#if defined(__x86_64__)
#include <xmmintrin.h>
#endif

#pragma STDC FENV_ACCESS ON

namespace playtendo::pandora {
namespace {

inline uint64_t sext32(uint32_t v) { return uint64_t(int64_t(int32_t(v))); }
inline uint64_t sext16(uint16_t v) { return uint64_t(int64_t(int16_t(v))); }
inline uint64_t sext8(uint8_t v) { return uint64_t(int64_t(int8_t(v))); }

inline int rs_of(uint32_t op) { return (op >> 21) & 31; }
inline int rt_of(uint32_t op) { return (op >> 16) & 31; }
inline int rd_of(uint32_t op) { return (op >> 11) & 31; }
inline int sa_of(uint32_t op) { return (op >> 6) & 31; }
inline uint64_t simm(uint32_t op) { return sext16(uint16_t(op)); }

// Causas da FPU (bits 12-17 do FCR31, na mesma ordem dos flags e enables).
constexpr uint32_t kFpI = 1, kFpU = 2, kFpO = 4, kFpZ = 8, kFpV = 16, kFpE = 32;

// NaN no formato antigo do MIPS: bit mais alto da fracao em 1 = sinalizador.
constexpr uint32_t kNanS = 0x7FBFFFFF;
constexpr uint64_t kNanD = 0x7FF7FFFFFFFFFFFFull;

inline bool nan_s(uint32_t b) { return (b & 0x7F800000) == 0x7F800000 && (b & 0x007FFFFF); }
inline bool den_s(uint32_t b) { return (b & 0x7F800000) == 0 && (b & 0x007FFFFF); }
inline bool inf_s(uint32_t b) { return (b & 0x7FFFFFFF) == 0x7F800000; }
// Operando da FPU: 0 normal, 1 NaN com o bit alto da mantissa ligado (a FPU
// trata como sinalizador: operacao invalida com o NaN padrao), 2 denormal
// ou NaN com o bit alto desligado (a FPU nao implementa: excecao E).
inline int in_class_s(uint32_t b) {
    if (den_s(b)) return 2;
    if (nan_s(b)) return (b & 0x00400000) ? 1 : 2;
    return 0;
}
inline bool nan_d(uint64_t b) { return (b & 0x7FF0000000000000ull) == 0x7FF0000000000000ull && (b & 0x000FFFFFFFFFFFFFull); }
inline bool den_d(uint64_t b) { return (b & 0x7FF0000000000000ull) == 0 && (b & 0x000FFFFFFFFFFFFFull); }
inline bool inf_d(uint64_t b) { return (b & 0x7FFFFFFFFFFFFFFFull) == 0x7FF0000000000000ull; }
inline int in_class_d(uint64_t b) {
    if (den_d(b)) return 2;
    if (nan_d(b)) return (b & 0x0008000000000000ull) ? 1 : 2;
    return 0;
}

inline float as_f(uint32_t b) { float f; std::memcpy(&f, &b, 4); return f; }
inline double as_d(uint64_t b) { double d; std::memcpy(&d, &b, 8); return d; }
inline uint32_t bits_f(float f) { uint32_t b; std::memcpy(&b, &f, 4); return b; }
inline uint64_t bits_d(double d) { uint64_t b; std::memcpy(&b, &d, 8); return b; }

// Chama f fora de linha: a conta fica entre a troca do modo de arredondamento
// e a leitura das flags. Sem isso o otimizador pode mover a conta para fora da
// janela, porque ela nao depende do MXCSR para ele (o GCC ignora
// FENV_ACCESS).
template <class F>
[[gnu::noinline]] void fp_call(F& f) {
    f();
}

// Executa f no modo de arredondamento do FCR31 e devolve as causas do host.
#if defined(__x86_64__) && defined(__SSE2__)
// No x86-64 as contas de float e double sao SSE: basta o MXCSR (campo RC nos
// bits 13-14, flags nos bits 0-5), sem passar pela libm a cada operacao.
constexpr uint32_t kMxcsrRound[4] = {0x0000, 0x6000, 0x4000, 0x2000};

template <class F>
uint32_t host_fp(uint32_t fcr31, F&& f) {
    const uint32_t saved = _mm_getcsr();
    _mm_setcsr((saved & ~0x603Fu) | kMxcsrRound[fcr31 & 3]);
    fp_call(f);
    const uint32_t e = _mm_getcsr();
    _mm_setcsr(saved & ~0x603Fu);
    uint32_t c = 0;
    if (e & 0x20) c |= kFpI;
    if (e & 0x10) c |= kFpU;
    if (e & 0x08) c |= kFpO;
    if (e & 0x04) c |= kFpZ;
    if (e & 0x01) c |= kFpV;
    return c;
}
#else
constexpr int kHostRound[4] = {FE_TONEAREST, FE_TOWARDZERO, FE_UPWARD, FE_DOWNWARD};

template <class F>
uint32_t host_fp(uint32_t fcr31, F&& f) {
    std::feclearexcept(FE_ALL_EXCEPT);
    std::fesetround(kHostRound[fcr31 & 3]);
    fp_call(f);
    const int e = std::fetestexcept(FE_ALL_EXCEPT);
    std::fesetround(FE_TONEAREST);
    uint32_t c = 0;
    if (e & FE_INEXACT) c |= kFpI;
    if (e & FE_UNDERFLOW) c |= kFpU;
    if (e & FE_OVERFLOW) c |= kFpO;
    if (e & FE_DIVBYZERO) c |= kFpZ;
    if (e & FE_INVALID) c |= kFpV;
    return c;
}
#endif

// Conta da FPU com a deteccao de underflow do VR4300, feita antes do
// arredondamento: resultado arredondado igual ao menor normal e inexato pode
// vir de um valor exato abaixo dele. A conta truncada (para o zero) decide:
// abaixo do menor normal la, o exato ja era pequeno demais.
template <class T, class F>
uint32_t fp_op(uint32_t fcr31, T& out, F&& f) {
    uint32_t cause = host_fp(fcr31, [&] { out = f(); });
    if ((cause & kFpI) && std::fabs(out) == std::numeric_limits<T>::min()) {
        T rz{};
        host_fp((fcr31 & ~3u) | 1u, [&] { rz = f(); });
        if (std::fabs(rz) < std::numeric_limits<T>::min()) cause |= kFpU;
    }
    return cause;
}

} // namespace

Cpu::Cpu(CpuBus& bus) : bus_(bus) {
    jit_ = std::make_unique<CpuJit>(*this);
    if (!jit_->available()) jit_.reset();
    else code_lines_ = jit_->code_lines();
}

Cpu::~Cpu() = default;

void Cpu::set_jit_enabled(bool on) { jit_on_ = on; }

void Cpu::new_frame() {
    if (jit_) jit_->new_frame();
}

void Cpu::jit_flush() {
    if (jit_) jit_->flush();
    vtlb_rebuild();
}

// Do indice 31 para o 0: com mais de uma entrada casando vale a de menor
// indice, como em tlb_lookup (inclusive uma invalida, que manda para o
// interpretador).
void Cpu::vtlb_rebuild() {
    for (uint32_t pg : vtlb_used_) vtlb_[pg] = 0;
    vtlb_used_.clear();
    vtlb_fill(0, kVtlbPages);
}

void Cpu::vtlb_range(int i, uint32_t& p0, uint32_t& p1) const {
    const TlbEntry& e = s.tlb[i];
    p0 = p1 = 0;
    if (!e.global && uint8_t(e.entry_hi) != uint8_t(s.entry_hi)) return;
    const uint64_t mask = uint64_t(e.page_mask) | 0x1FFF;
    const uint64_t base = e.entry_hi & 0xC00000FFFFFFE000ull & ~mask;
    if (base >= 0x80000000ull) return;
    p0 = uint32_t(base >> 12);
    p1 = uint32_t(std::min<uint64_t>(base + mask + 1, 0x80000000ull) >> 12);
}

void Cpu::vtlb_fill(uint32_t p0, uint32_t p1) {
    if (p0 >= p1) return;
    if (p1 - p0 < kVtlbPages)
        for (uint32_t pg = p0; pg < p1; ++pg) vtlb_[pg] = 0;
    for (int i = 31; i >= 0; --i) {
        uint32_t e0, e1;
        vtlb_range(i, e0, e1);
        if (std::max(e0, p0) >= std::min(e1, p1)) continue;
        const TlbEntry& e = s.tlb[i];
        const uint64_t mask = uint64_t(e.page_mask) | 0x1FFF;
        const uint64_t base = uint64_t(e0) << 12;
        const uint64_t half = (mask + 1) >> 1;
        for (uint32_t h = 0; h < 2; ++h) {
            const uint64_t va = base + h * half;
            if (va >= 0x80000000ull) break;
            const uint32_t lo = h ? e.lo1 : e.lo0;
            const uint64_t frame = (uint64_t((lo >> 6) & 0xFFFFF) << 12) & ~(half - 1);
            const bool ok = (lo & 2) && ((lo >> 3) & 7) != 2 && frame + half <= 0x20000000ull;
            const uint32_t flags = ok ? 1u | ((lo & 4) ? 2u : 0u) : 0u;
            const uint32_t h0 = std::max(uint32_t(va >> 12), p0), h1 = std::min(uint32_t((va + half) >> 12), p1);
            for (uint32_t pg = h0; pg < h1; ++pg) {
                const uint32_t v = flags ? uint32_t(frame + (uint64_t(pg) << 12) - va) | flags : 0;
                if (v && !vtlb_[pg]) vtlb_used_.push_back(pg);
                vtlb_[pg] = v;
            }
        }
    }
}

void Cpu::power_on() {
    jit_flush();
    jctx_ = CpuJitCtx{};
    s = CpuState{};
    s.random = 31;
    s.status = 0x00400004;  // reset frio: ERL e BEV
    s.config = 0x7006E463;
    // Registros que o reset nao define. Valores lidos num console depois do
    // boot (testes de excecao do PeterLemon): o IPL nao mexe neles.
    s.epc = s.error_epc = s.bad_vaddr = ~0ull;
    s.context = 0x7FFFF0;
    s.cause = 0xB000007C;
    // A TLB liga com lixo; aqui cada entrada aponta para o ckseg0, que nunca
    // passa pela TLB, e nenhum endereco mapeado casa antes do jogo escrever.
    for (int i = 0; i < 32; ++i) s.tlb[i].entry_hi = 0xFFFFFFFF80000000ull | (uint64_t(i) << 13);
    s.pc = 0xFFFFFFFFBFC00000ull;
    s.npc = s.pc + 4;
    instr_ = 0;
    vtlb_rebuild();
}

bool Cpu::kernel_mode() const { return (s.status & 6) || ((s.status >> 3) & 3) == 0; }

// ---------------------------------------------------------------- excecoes

void Cpu::exception(uint32_t code, uint32_t ce, bool tlb_refill, bool xtlb) {
    s.lu = 0;
    const bool exl = s.status & 2;
    if (!exl) {
        s.epc = s.delay ? s.pc_cur - 4 : s.pc_cur;
        s.cause = s.delay ? (s.cause | 0x80000000u) : (s.cause & ~0x80000000u);
    }
    s.cause = (s.cause & ~(0x3000007Cu)) | (code << 2) | (ce << 28);
    s.status |= 2;
    uint64_t base = (s.status & 0x400000) ? 0xFFFFFFFFBFC00200ull : 0xFFFFFFFF80000000ull;
    uint64_t off = 0x180;
    if (tlb_refill && !exl) off = xtlb ? 0x080 : 0x000;
    s.pc = base + off;
    s.npc = s.pc + 4;
    s.branch = 0;
    exc_taken_ = true;
}

// Erro de endereco e excecao de TLB gravam o mesmo: BadVAddr, o BadVPN2 em
// Context e XContext, e a regiao com o VPN2 em EntryHi (o ASID fica).
void Cpu::fault_regs(uint64_t vaddr) {
    s.bad_vaddr = vaddr;
    s.context = (s.context & ~0x7FFFF0ull) | ((vaddr >> 9) & 0x7FFFF0ull);
    s.xcontext = (s.xcontext & ~0x1FFFFFFF0ull) | ((vaddr >> 9) & 0x7FFFFFF0ull) | ((vaddr >> 31) & 0x180000000ull);
    s.entry_hi = (vaddr & 0xC00000FFFFFFE000ull) | (s.entry_hi & 0xFF);
}

void Cpu::address_error(uint64_t vaddr, Access acc) {
    fault_regs(vaddr);
    exception(acc == Access::Store ? kAdes : kAdel);
}

void Cpu::tlb_exception(uint64_t vaddr, Access acc, bool miss, bool modified, bool xtlb) {
    fault_regs(vaddr);
    if (modified) exception(kMod);
    else exception(acc == Access::Store ? kTlbs : kTlbl, 0, miss, xtlb);
}

// ---------------------------------------------------------------- traducao

bool Cpu::tlb_lookup(uint64_t vaddr, Access acc, uint32_t& paddr, bool raise) {
    const uint8_t asid = uint8_t(s.entry_hi);
    const bool xtlb = mode64_kernel();  // vetor de refill de 64 bits
    for (const TlbEntry& e : s.tlb) {
        const uint64_t mask = uint64_t(e.page_mask) | 0x1FFF;
        const uint64_t cmp = 0xC00000FFFFFFE000ull & ~mask;
        if ((e.entry_hi & cmp) != (vaddr & cmp)) continue;
        if (!e.global && uint8_t(e.entry_hi) != asid) continue;
        const uint64_t half = (mask + 1) >> 1;
        const uint32_t lo = (vaddr & half) ? e.lo1 : e.lo0;
        if (!(lo & 2)) {
            if (raise) tlb_exception(vaddr, acc, false, false, xtlb);
            return false;
        }
        if (acc == Access::Store && !(lo & 4)) {
            if (raise) tlb_exception(vaddr, acc, false, true, xtlb);
            return false;
        }
        const uint64_t frame = (uint64_t((lo >> 6) & 0xFFFFF) << 12) & ~(half - 1);
        paddr = uint32_t(frame | (vaddr & (half - 1)));
        cached_ = ((lo >> 3) & 7) != 2;
        return true;
    }
    if (raise) tlb_exception(vaddr, acc, true, false, xtlb);
    return false;
}

bool Cpu::translate(uint64_t vaddr, Access acc, uint32_t& paddr) {
    const bool exl_erl = s.status & 6;
    const uint32_t ksu = (s.status >> 3) & 3;
    const bool kernel = exl_erl || ksu == 0;
    const bool super = !kernel && ksu == 1;
    const bool wide = kernel ? (s.status & 0x80) : super ? (s.status & 0x40) : (s.status & 0x20);
    if (!wide) {
        if (vaddr != sext32(uint32_t(vaddr))) { address_error(vaddr, acc); return false; }
        const uint32_t a = uint32_t(vaddr);
        if (a < 0x80000000u) {
            // A vtlb ja tem a resposta da TLB para pagina valida e com cache
            // (e gravavel, para store); o resto, incluindo as excecoes, pela busca.
            const uint32_t v = vtlb_[a >> 12];
            if ((v & 1) && (acc != Access::Store || (v & 2))) {
                paddr = (v & ~0xFFFu) | (a & 0xFFF);
                cached_ = true;
                return true;
            }
            return tlb_lookup(vaddr, acc, paddr, true);
        }
        if (!kernel) {
            if (super && a >= 0xC0000000u && a < 0xE0000000u) return tlb_lookup(vaddr, acc, paddr, true);
            address_error(vaddr, acc);
            return false;
        }
        if (a < 0xC0000000u) { paddr = a & 0x1FFFFFFF; cached_ = a < 0xA0000000u; return true; }
        return tlb_lookup(vaddr, acc, paddr, true);
    }
    switch (vaddr >> 62) {
    case 0:  // xkuseg
        if (vaddr < (1ull << 40)) return tlb_lookup(vaddr, acc, paddr, true);
        break;
    case 1:  // xksseg
        if ((kernel || super) && (vaddr & 0x3FFFFFFFFFFFFFFFull) < (1ull << 40)) return tlb_lookup(vaddr, acc, paddr, true);
        break;
    case 2:  // xkphys
        if (kernel && !(vaddr & 0x07FFFFFF00000000ull)) { paddr = uint32_t(vaddr); cached_ = ((vaddr >> 59) & 7) != 2; return true; }
        break;
    case 3:
        if (!kernel) {
            if (super && vaddr >= 0xFFFFFFFFC0000000ull && vaddr < 0xFFFFFFFFE0000000ull)
                return tlb_lookup(vaddr, acc, paddr, true);
            break;
        }
        if (vaddr >= 0xFFFFFFFF80000000ull) {
            const uint32_t a = uint32_t(vaddr);
            if (a < 0xC0000000u) { paddr = a & 0x1FFFFFFF; cached_ = a < 0xA0000000u; return true; }
            return tlb_lookup(vaddr, acc, paddr, true);
        }
        if (vaddr < 0xC00000FF80000000ull) return tlb_lookup(vaddr, acc, paddr, true);
        break;
    }
    address_error(vaddr, acc);
    return false;
}

bool Cpu::debug_translate(uint64_t vaddr, uint32_t& paddr) {
    // xkphys (64 bits): o endereco fisico sao os 32 bits de baixo.
    if ((vaddr >> 62) == 2 && !(vaddr & 0x07FFFFFF00000000ull)) { paddr = uint32_t(vaddr); return true; }
    const uint32_t a = uint32_t(vaddr);
    if (a >= 0x80000000u && a < 0xC0000000u) { paddr = a & 0x1FFFFFFF; return true; }
    return tlb_lookup(vaddr, Access::Load, paddr, false);
}

bool Cpu::tlb_cached(uint64_t vaddr) const {
    const uint8_t asid = uint8_t(s.entry_hi);
    for (const TlbEntry& e : s.tlb) {
        const uint64_t mask = uint64_t(e.page_mask) | 0x1FFF;
        const uint64_t cmp = 0xC00000FFFFFFE000ull & ~mask;
        if ((e.entry_hi & cmp) != (vaddr & cmp)) continue;
        if (!e.global && uint8_t(e.entry_hi) != asid) continue;
        const uint32_t lo = (vaddr & ((mask + 1) >> 1)) ? e.lo1 : e.lo0;
        return ((lo >> 3) & 7) != 2;
    }
    return true;
}

static uint64_t rd_be(const uint8_t* p, int size) {
    uint64_t v = 0;
    for (int k = 0; k < size; ++k) v = (v << 8) | p[k];
    return v;
}
static void wr_be(uint8_t* p, uint64_t v, int size) {
    for (int k = size - 1; k >= 0; --k, v >>= 8) p[k] = uint8_t(v);
}

// Linha de dados suja volta para a RDRAM: o endereco vem da etiqueta (bits
// 12 e acima) e do indice (bits 4 a 11).
void Cpu::dline_writeback(uint32_t idx) {
    const uint32_t pa = (s.dtag[idx] & ~0xFFFu) | ((idx << 4) & 0xFF0);
    const uint8_t* d = s.ddata + idx * 16;
    // Caminho curto na RDRAM (as mesmas guardas do JIT): copia e descarta
    // os blocos compilados da linha.
    if (fast_ram_ && !slow_mem_ && pa + 16 <= fast_ram_size_ && !rdp_st_[pa >> kRdpMarkShift] && !rdp_ld_[pa >> kRdpMarkShift]) {
        std::memcpy(const_cast<uint8_t*>(fast_ram_) + pa, d, 16);  // como as escritas do JIT
        invalidate_ram(pa, 16);
        return;
    }
    bus_.phys_write(pa, rd_be(d, 8), 8);
    bus_.phys_write(pa + 8, rd_be(d + 8, 8), 8);
}
void Cpu::dline_fill(uint32_t idx, uint32_t paddr) {
    paddr &= ~15u;
    if (fast_ram_ && paddr + 16 <= fast_ram_size_ && !rdp_ld_[paddr >> kRdpMarkShift]) {
        std::memcpy(s.ddata + idx * 16, fast_ram_ + paddr, 16);
        return;
    }
    wr_be(s.ddata + idx * 16, bus_.phys_read(paddr, 8), 8);
    wr_be(s.ddata + idx * 16 + 8, bus_.phys_read(paddr + 8, 8), 8);
}
void Cpu::iline_fill(uint32_t idx, uint32_t paddr) {
    paddr &= ~31u;
    if (fast_ram_ && paddr + 32 <= fast_ram_size_ && !rdp_ld_[paddr >> kRdpMarkShift]) {
        std::memcpy(s.idata + idx * 32, fast_ram_ + paddr, 32);
        return;
    }
    for (uint32_t k = 0; k < 32; k += 8) wr_be(s.idata + idx * 32 + k, bus_.phys_read(paddr + k, 8), 8);
}

// Acesso de dados: com cache conta acerto ou falha, enche a linha (a suja que
// sai volta antes para a RDRAM) e devolve onde o dado esta no cache; sem
// cache, o custo do barramento e nullptr (o acesso vai a RDRAM).
uint8_t* Cpu::dcache_access(uint64_t vaddr, uint32_t paddr, bool write, bool wide) {
    if (!cached_) {
        extra_ += bus_access(write, paddr, s.cycles + time_base_ + extra_, wide);
        return nullptr;
    }
    const uint32_t idx = (uint32_t(vaddr) >> 4) & 0x1FF, tag = (paddr & ~0xFFFu) | 1;
    if (s.dtag[idx] != tag) {
        // Console (dmiss2): a falta na escrita custa 5 a mais que na leitura.
        // A linha suja que sai nao segura a CPU (wgap, execucao 31): com 16
        // instrucoes ou mais ate o acesso seguinte a RDRAM a falta custa o
        // mesmo que com a linha limpa. A volta dela ocupa o barramento depois
        // da falta (36 ciclos no mesmo megabyte da linha que entra, 20 em
        // outro) e o acesso seguinte espera, como com a escrita sem cache.
        wb_wait();
        uint32_t post = 0;
        if ((s.dtag[idx] & 1) && s.ddirty[idx]) {
            post = contention(dline_paddr(idx), kDlineWriteback);
            post += ((dline_paddr(idx) ^ paddr) >> 20) ? kDcacheWriteback : kDcacheWritebackSame;
            dline_writeback(idx);
        }
        extra_ += contention(paddr, kDlineFill);
        dline_fill(idx, paddr);
        s.dtag[idx] = tag;
        s.ddirty[idx] = 0;
        extra_ += kDcacheMiss;
        if (post) s.wb_free = s.cycles + time_base_ + extra_ + post;
        if (write) extra_ += kDcacheWriteMiss;
    }
    if (write) s.ddirty[idx] = 1;
    return s.ddata + idx * 16 + (paddr & 15);
}

// Acesso sem cache a RDRAM: espera o buffer de escrita esvaziar; a escrita
// entra nele, a leitura paga o barramento inteiro.
// Acesso sem cache no ciclo now (inicio da instrucao): devolve os ciclos
// que a CPU espera alem do da instrucao. Ver BusDev em cpu.hpp.
uint32_t Cpu::bus_access(bool write, uint32_t paddr, uint64_t now, bool wide) {
    const BusDev* d = bus_dev(paddr);
    if (!d) {
        // Cartucho (hwsuite cpu5, execucao 35): a leitura espera a escrita
        // pendente e a linha suja como as outras, comeca num multiplo de 3
        // meios ciclos e ocupa o barramento ate o dado chegar.
        if (write) return 0;
        const uint64_t st = (std::max({2 * now, s.bus_fr, 2 * s.wb_free}) + 2) / 3 * 3;
        const uint64_t end = st + kBusCartRead;
        s.bus_fr = end + kBusCartGap;
        s.bus_fw = end;
        return uint32_t((end + kBusReadBack + 1) / 2 - now - 1);
    }
    const bool rdram = d == &kBusRdram;
    const uint32_t w = wide ? kBusWide : 0;  // 64 bits: dois acessos de 32
    const auto align = [](uint64_t x) { return (x + 2) / 3 * 3; };
    const uint64_t post = 2 * s.wb_free;  // linha suja do cache ainda no barramento
    uint64_t t = 2 * now;
    if (write) {
        if (!d->ww) return 0;
        if (s.bus_qs > t) t = (s.bus_qs + 1) & ~uint64_t(1);  // a vaga esta ocupada
        const uint64_t st = align(std::max({t + kBusWriteLead, s.bus_fw, post}));
        // A disputa com o RDP e com o VI conta quando a escrita chega ao barramento.
        const uint64_t c = rdram ? 2 * uint64_t(contention_at(paddr, kUncachedWrite, st / 2)) : 0;
        s.bus_qs = st;
        s.bus_fw = st + d->ww + w + c;
        s.bus_fr = st + d->wr + w + c;
        s.wb_free = std::max(s.wb_free, (s.bus_fr + 1) / 2);  // as faltas do cache tambem esperam
        return uint32_t(t / 2 - now);
    }
    if (rdram) t += 2 * uint64_t(contention_at(paddr, kUncachedRead, now));
    // A leitura da RDRAM comeca num multiplo de 2 ciclos do RCP (6 meios
    // ciclos): no console o par de leituras sobe em degraus de 3 ciclos.
    uint64_t st = std::max({t, s.bus_fr, post});
    st = rdram ? (st + 5) / 6 * 6 : align(st);
    const uint64_t end = st + d->rd + w;
    s.bus_fr = end + kBusReadGap;
    s.bus_fw = end;
    return uint32_t((end + kBusReadBack + 1) / 2 - now - 1);
}

// Busca de instrucao: falha no cache enche a linha; sem cache, o barramento
// e nullptr.
const uint8_t* Cpu::icache_fetch(uint64_t vaddr, uint32_t paddr) {
    if (!cached_) {
        // Console (ucode, lote 9): cada instrucao sem cache e uma leitura
        // do barramento (33,6 ciclos por instrucao na RDRAM).
        extra_ += bus_access(false, paddr, s.cycles + time_base_ + extra_);
        return nullptr;
    }
    const uint32_t idx = (uint32_t(vaddr) >> 5) & 0x1FF, tag = (paddr & ~0xFFFu) | 1;
    if (s.itag[idx] != tag) {
        wb_wait();
        extra_ += contention(paddr, kIlineFill);
        iline_fill(idx, paddr);
        s.itag[idx] = tag;
        extra_ += kIcacheMiss;
    }
    return s.idata + idx * 32 + (paddr & 31);
}

// Leitura de depuracao (XLOG) de kseg0/kseg1: em kseg0, uma linha valida do
// cache de dados que contem o endereco vale mais que a RDRAM.
uint8_t Cpu::debug_peek(uint64_t vaddr) {
    const uint32_t pa = uint32_t(vaddr) & 0x1FFFFFFF, idx = (uint32_t(vaddr) >> 4) & 0x1FF;
    if (uint32_t(vaddr) < 0xA0000000u && s.dtag[idx] == ((pa & ~0xFFFu) | 1)) return s.ddata[idx * 16 + (pa & 15)];
    return uint8_t(bus_.phys_read(pa, 1));
}

// CACHE: operacoes sobre as etiquetas (indice pelo endereco virtual, acerto
// pelo fisico). TagLo: PTagLo nos bits 8 a 27, estado nos bits 6 e 7.
// Invalidar limpa so o bit de validade: o PFN continua na etiqueta.
void Cpu::cache_op(uint32_t op) {
    const uint64_t vaddr = s.gpr[(op >> 21) & 31] + uint64_t(int64_t(int16_t(op & 0xFFFF)));
    uint32_t paddr;
    if (!translate(vaddr, Access::Load, paddr)) return;
    const uint32_t ii = (uint32_t(vaddr) >> 5) & 0x1FF, di = (uint32_t(vaddr) >> 4) & 0x1FF;
    const uint32_t tag = (paddr & ~0xFFFu) | 1;
    auto tag_lo = [](uint32_t t, uint32_t state) { return ((t >> 12) << 8) | (state << 6); };
    auto from_tag_lo = [&](uint32_t valid) { return (((s.tag_lo >> 8) & 0xFFFFF) << 12) | (valid ? 1u : 0u); };
    // Linha de instrucoes: o JIT compila da RDRAM so quando o cache concorda
    // com ela (ver CpuJit::compile); mudar a linha descarta os blocos dela.
    const uint32_t iold = (s.itag[ii] & ~0xFFFu) | ((ii << 5) & 0xFE0);
    auto ijit = [&] {
        invalidate_ram(iold, 32);
        invalidate_ram((s.itag[ii] & ~0xFFFu) | ((ii << 5) & 0xFE0), 32);
    };
    if (((op >> 16) & 3) == 1) extra_ += kCacheOpD;  // console: CACHE de dados, 5 ciclos
    switch ((op >> 16) & 0x1F) {
    case 0x00: s.itag[ii] &= ~1u; ijit(); break;                                  // I: Index_Invalidate
    case 0x04: s.tag_lo = tag_lo(s.itag[ii], (s.itag[ii] & 1) ? 2 : 0); break;    // I: Index_Load_Tag
    case 0x08: s.itag[ii] = from_tag_lo(s.tag_lo & 0x80); ijit(); break;         // I: Index_Store_Tag
    case 0x10: if (s.itag[ii] == tag) { s.itag[ii] &= ~1u; ijit(); } break;      // I: Hit_Invalidate
    case 0x14:                                                                    // I: Fill
        extra_ += contention(paddr, kIlineFill);
        iline_fill(ii, paddr);
        s.itag[ii] = tag;
        extra_ += kIcacheMiss;
        ijit();
        break;
    case 0x18:                                                                    // I: Hit_Write_Back
        if (s.itag[ii] == tag) {
            extra_ += kIcacheMiss;
            for (uint32_t k = 0; k < 32; k += 8) bus_.phys_write((paddr & ~31u) + k, rd_be(s.idata + ii * 32 + k, 8), 8);
        }
        break;
    case 0x01:                                                                    // D: Index_Write_Back_Invalidate
        if ((s.dtag[di] & 1) && s.ddirty[di]) {
            extra_ += contention(dline_paddr(di), kDlineWriteback);
            extra_ += kCacheOpWriteback;
            dline_writeback(di);
        }
        s.dtag[di] &= ~1u;
        s.ddirty[di] = 0;
        break;
    case 0x05: s.tag_lo = tag_lo(s.dtag[di], ((s.dtag[di] & 1) ? 2 : 0) | (s.ddirty[di] ? 1 : 0)); break;  // D: Index_Load_Tag
    case 0x09:                                                                    // D: Index_Store_Tag
        s.dtag[di] = from_tag_lo(s.tag_lo & 0x80);
        s.ddirty[di] = (s.tag_lo >> 6) & 1;
        break;
    case 0x0D:                                                                    // D: Create_Dirty_Exclusive
        if (s.dtag[di] != tag && (s.dtag[di] & 1) && s.ddirty[di]) {
            extra_ += contention(dline_paddr(di), kDlineWriteback);
            extra_ += kCacheOpWriteback;
            dline_writeback(di);
        }
        s.dtag[di] = tag;
        s.ddirty[di] = 1;
        break;
    case 0x11: if (s.dtag[di] == tag) { s.dtag[di] &= ~1u; s.ddirty[di] = 0; } break;  // D: Hit_Invalidate
    case 0x15:                                                                    // D: Hit_Write_Back_Invalidate
        if (s.dtag[di] == tag) {
            if (s.ddirty[di]) {
                extra_ += contention(dline_paddr(di), kDlineWriteback);
                extra_ += kCacheOpWriteback;
                dline_writeback(di);
            }
            s.dtag[di] &= ~1u;
            s.ddirty[di] = 0;
        }
        break;
    case 0x19:                                                                    // D: Hit_Write_Back
        if (s.dtag[di] == tag && s.ddirty[di]) {
            extra_ += contention(dline_paddr(di), kDlineWriteback);
            extra_ += kCacheOpWriteback;
            dline_writeback(di);
            s.ddirty[di] = 0;
        }
        break;
    default: break;
    }
}

// Status.RE em modo usuario inverte a ordem dos bytes: o endereco fisico
// troca de lado dentro da palavra dupla (byte ^ 7, meia ^ 6, palavra ^ 4).
// BadVAddr continua com o endereco da instrucao.
bool Cpu::reverse_endian() const { return (s.status & 0x02000016) == 0x02000010; }
static uint32_t re_xor(int size) { return size == 1 ? 7 : size == 2 ? 6 : size == 4 ? 4 : 0; }

bool Cpu::load(uint64_t vaddr, int size, uint64_t& out) {
    if (vaddr & uint64_t(size - 1)) { address_error(vaddr, Access::Load); return false; }
    uint32_t paddr;
    if (!translate(vaddr, Access::Load, paddr)) return false;
    if (reverse_endian()) paddr ^= re_xor(size);
    const uint8_t* c = dcache_access(vaddr, paddr, false, size == 8);
    out = c ? rd_be(c, size) : bus_.phys_read(paddr, size);
    return true;
}

bool Cpu::store(uint64_t vaddr, int size, uint64_t value) {
    if (vaddr & uint64_t(size - 1)) { address_error(vaddr, Access::Store); return false; }
    uint32_t paddr;
    if (!translate(vaddr, Access::Store, paddr)) return false;
    if (reverse_endian()) paddr ^= re_xor(size);
    if (uint8_t* c = dcache_access(vaddr, paddr, true, size == 8)) wr_be(c, value, size);
    else bus_.phys_write(paddr, value, size);
    return true;
}

// ---------------------------------------------------------------- COP0

uint64_t Cpu::cop0_read(int reg) const {
    switch (reg) {
    case 0: return s.index;
    case 1: return s.random;
    case 2: return s.entry_lo0;
    case 3: return s.entry_lo1;
    case 4: return s.context;
    case 5: return s.page_mask;
    case 6: return s.wired;
    case 8: return s.bad_vaddr;
    case 9: return s.count;
    case 10: return s.entry_hi;
    case 11: return s.compare;
    case 12: return s.status;
    case 13: return s.cause;
    case 14: return s.epc;
    case 15: return 0x00000B22;
    case 16: return s.config;
    case 17: return s.ll_addr;
    case 18: return s.watch_lo;
    case 19: return s.watch_hi;
    case 20: return s.xcontext;
    case 26: return s.parity;
    case 27: return 0;
    case 28: return s.tag_lo;
    case 29: return 0;
    case 30: return s.error_epc;
    default: return s.latch;  // registros sem uso devolvem o ultimo valor escrito
    }
}

void Cpu::cop0_write(int reg, uint64_t v) {
    s.latch = v;
    switch (reg) {
    case 0: s.index = uint32_t(v) & 0x8000003Fu; break;  // indice e o bit de falha do TLBP
    case 2: s.entry_lo0 = v & 0x3FFFFFFF; break;
    case 3: s.entry_lo1 = v & 0x3FFFFFFF; break;
    case 4: s.context = (s.context & 0x7FFFF0ull) | (v & ~0x7FFFFFull); break;
    case 5: s.page_mask = uint32_t(v) & 0x01FFE000; break;
    case 6: s.wired = uint32_t(v) & 0x3F; s.random = 31; break;
    case 8: break;
    case 9: s.count = uint32_t(v); s.count_half = 0; break;
    case 10: {
        const uint8_t asid = uint8_t(s.entry_hi);
        s.entry_hi = v & 0xC00000FFFFFFE0FFull;
        if (uint8_t(s.entry_hi) != asid) vtlb_rebuild();
        break;
    }
    case 11: s.compare = uint32_t(v); s.cause &= ~0x8000u; break;
    case 12: s.status = uint32_t(v) & 0xFF57FFFF; break;
    case 13: s.cause = (s.cause & ~0x300u) | (uint32_t(v) & 0x300); break;
    case 14: s.epc = v; break;
    case 16: s.config = (s.config & ~0x0F00800Fu) | (uint32_t(v) & 0x0F00800F); break;
    case 17: s.ll_addr = uint32_t(v); break;
    case 18: s.watch_lo = uint32_t(v) & 0xFFFFFFFB; break;
    case 19: s.watch_hi = uint32_t(v) & 0x0F; break;
    case 20: s.xcontext = (s.xcontext & 0x1FFFFFFF0ull) | (v & ~0x1FFFFFFFFull); break;
    case 26: s.parity = uint32_t(v) & 0xFF; break;
    case 28: s.tag_lo = uint32_t(v) & 0x0FFFFFC0; break;
    case 30: s.error_epc = v; break;
    default: break;
    }
}

void Cpu::tick_count(uint32_t cycles) {
    // Em 32 bits: uma instrucao pode passar de 255 ciclos (leitura do cartucho).
    const uint32_t total = s.count_half + cycles, inc = total / 2;
    s.count_half = uint8_t(total & 1);
    if (inc && uint32_t(s.compare - s.count - 1) < inc) s.cause |= 0x8000;  // IP7
    s.count += inc;
}

void Cpu::cop0(uint32_t op) {
    if (!kernel_mode() && !(s.status & 0x10000000)) { exception(kCpu, 0); return; }
    const int rt = rt_of(op), rd = rd_of(op);
    switch (rs_of(op)) {
    case 0x00: set_rd(rt, sext32(uint32_t(cop0_read(rd)))); return;
    case 0x01: set_rd(rt, cop0_read(rd)); return;
    case 0x04: cop0_write(rd, sext32(uint32_t(s.gpr[rt]))); extra_ += 1; return;  // console: MTC0 leva 2 ciclos
    case 0x05: cop0_write(rd, s.gpr[rt]); extra_ += 1; return;
    default:
        if (rs_of(op) & 0x10) break;  // CO: o resto do campo rs nao importa
        exception(kRi);
        return;
    }
    switch (op & 0x3F) {
    case 0x01: {  // TLBR
        if ((s.index & 63) >= 32) return;  // indice fora da TLB: nada
        const TlbEntry& e = s.tlb[s.index & 31];
        s.page_mask = e.page_mask;
        s.entry_hi = e.entry_hi & ~uint64_t(e.page_mask);
        s.entry_lo0 = e.lo0 | e.global;
        s.entry_lo1 = e.lo1 | e.global;
        return;
    }
    case 0x02: case 0x06: {  // TLBWI, TLBWR
        const uint32_t idx = ((op & 0x3F) == 0x02 ? s.index : s.random) & 63;
        if (idx >= 32) return;
        TlbEntry& e = s.tlb[idx];
        uint32_t o0, o1;
        vtlb_range(int(idx), o0, o1);
        // A mascara guarda um bit por par (o de cima), copiado para o de
        // baixo; o PFN tem 20 bits; G vale para a entrada so com G0 e G1.
        uint32_t pm = s.page_mask & (0xAAAu << 13);
        pm |= pm >> 1;
        e.page_mask = pm;
        e.entry_hi = s.entry_hi & ~uint64_t(pm);
        e.global = uint8_t(s.entry_lo0 & s.entry_lo1 & 1);
        e.lo0 = uint32_t(s.entry_lo0) & 0x03FFFFFEu;
        e.lo1 = uint32_t(s.entry_lo1) & 0x03FFFFFEu;
        // So as paginas da entrada antiga e da nova mudam na vtlb (a lista de
        // paginas usadas cresce com repeticoes: de tempos em tempos, do zero).
        if (vtlb_used_.size() > kVtlbPages / 4) {
            vtlb_rebuild();
        } else {
            uint32_t n0, n1;
            vtlb_range(int(idx), n0, n1);
            vtlb_fill(o0, o1);
            vtlb_fill(n0, n1);
        }
        return;
    }
    case 0x08: {  // TLBP
        s.index = 0x80000000u;
        const uint8_t asid = uint8_t(s.entry_hi);
        for (int i = 0; i < 32; ++i) {
            const TlbEntry& e = s.tlb[i];
            const uint64_t cmp = 0xC00000FFFFFFE000ull & ~(uint64_t(e.page_mask) | 0x1FFF);
            if ((e.entry_hi & cmp) == (s.entry_hi & cmp) && (e.global || uint8_t(e.entry_hi) == asid)) {
                s.index = uint32_t(i);
                break;
            }
        }
        return;
    }
    case 0x18:  // ERET
        if (s.status & 4) {
            s.pc = s.error_epc;
            s.status &= ~4u;
        } else {
            s.pc = s.epc;
            s.status &= ~2u;
        }
        s.npc = s.pc + 4;
        s.branch = 0;
        s.ll_bit = 0;
        return;
    default:  // funcao indefinida do CO: o VR4300 nao gera excecao (NOP)
        if (debug_log_) emux(op);
        return;
    }
}

// Extensoes de emulador para depuracao (so com destino ligado). Campos: rd
// nos bits 20 a 24, rt nos bits 15 a 19, codigo nos bits 6 a 14.
void Cpu::emux(uint32_t op) {
    const int rd = int((op >> 20) & 31), rt = int((op >> 15) & 31);
    const uint32_t code = (op >> 6) & 0x1FF;
    switch (op & 0x3F) {
    case 0x20:  // XDETECT: codigo 1 lista as funcoes 0x20 a 0x3F presentes
        set_rd(rd, code == 1 ? uint64_t((1u << 0) | (1u << 5)) : 0);
        return;
    case 0x25: {  // XLOG: texto em rd; codigo 1 com o tamanho em rt, 0 ate o zero
        uint64_t va = s.gpr[rd];
        const uint64_t len = code == 1 ? s.gpr[rt] : 4096;
        char buf[256];
        size_t n = 0;
        for (uint64_t i = 0; i < len; ++i, ++va) {
            // So KSEG0 e KSEG1, de mapeamento direto.
            if ((va & 0xFFFFFFFFC0000000ull) != 0xFFFFFFFF80000000ull) break;
            const char ch = char(debug_peek(va));
            if (code == 0 && ch == 0) break;
            buf[n++] = ch;
            if (n == sizeof buf) { debug_log_(debug_ctx_, buf, n); n = 0; }
        }
        if (n) debug_log_(debug_ctx_, buf, n);
        return;
    }
    default: return;
    }
}

// COP2 do VR4300: nao ha coprocessador, so um latch de 64 bits que as
// transferencias gravam e leem (as de 32 bits leem com extensao de sinal).
void Cpu::cop2(uint32_t op) {
    if (!(s.status & 0x40000000)) { exception(kCpu, 2); return; }
    const int rt = rt_of(op);
    switch (rs_of(op)) {
    case 0x00: case 0x02: set_rd(rt, sext32(uint32_t(s.cop2_latch))); return;  // MFC2, CFC2
    case 0x01: set_rd(rt, s.cop2_latch); return;                                // DMFC2
    case 0x04: case 0x05: case 0x06: s.cop2_latch = s.gpr[rt]; return;          // MTC2, DMTC2, CTC2
    default: exception(kRi, 2); return;
    }
}

// ---------------------------------------------------------------- execucao

uint32_t Cpu::step() {
    extra_ = 0;
    time_base_ = 0;
    exc_taken_ = false;
    s.pc_cur = s.pc;
    s.delay = s.branch;
    s.branch = 0;

    const bool irq = irq_intr_ ? (*irq_intr_ & *irq_mask_) != 0 : bus_.rcp_irq();
    if (irq) s.cause |= 0x400;
    else s.cause &= ~0x400u;
    if ((s.status & 7) == 1 && (s.cause & s.status & 0xFF00)) {
        exception(kInt);
    } else if (s.pc & 3) {
        address_error(s.pc, Access::Fetch);
    } else {
        uint32_t paddr;
        // Caminho curto: modo kernel de 32 bits buscando em kseg0/kseg1 na RDRAM.
        const uint64_t pc = s.pc;
        const bool direct = (s.status & 0x80) == 0 && ((s.status & 6) || (s.status & 0x18) == 0) &&
                            pc - 0xFFFFFFFF80000000ull < 0x40000000ull;
        if (direct) {
            paddr = uint32_t(pc) & 0x1FFFFFFF;
            cached_ = uint32_t(pc) < 0xA0000000u;
        }
        if (direct ? true : translate(s.pc, Access::Fetch, paddr)) {
            if (!direct && reverse_endian()) paddr ^= 4;
            const uint8_t* ic = icache_fetch(pc, paddr);
            jctx_.pending = extra_;  // a busca ja passou: o barramento ve esse tempo
            uint32_t op;
            if (ic) {
                op = (uint32_t(ic[0]) << 24) | (uint32_t(ic[1]) << 16) | (uint32_t(ic[2]) << 8) | ic[3];
            } else if (direct && fast_ram_ && paddr + 4 <= fast_ram_size_ && paddr < 0x03F00000 && !rdp_ld_[paddr >> kRdpMarkShift]) {
                const uint8_t* m = fast_ram_ + paddr;
                op = (uint32_t(m[0]) << 24) | (uint32_t(m[1]) << 16) | (uint32_t(m[2]) << 8) | m[3];
            } else {
                op = uint32_t(bus_.phys_read(paddr, 4));
            }
            if (trace_ && instr_ >= trace_from_ && instr_ < trace_from_ + trace_count_)
                std::fprintf(trace_, "%08X %08X\n", uint32_t(s.pc), op);
            s.pc = s.npc;
            s.npc += 4;
            if (s.lu) {
                uint64_t m = s.lu & lu_reads(op);
                if (m && lu_fp_arith(op)) m &= ~s.lu_ld;
                if (m) {  // espera o valor da instrucao anterior
                    extra_ += 1;
                    jctx_.pending = extra_;
                }
                s.lu = 0;
            }
            execute(op);
            if (!exc_taken_) lu_mark(op);
            ++instr_;
        }
    }
    const uint32_t cycles = 1 + extra_;
    // Contador de 6 bits que desce e volta a 31 ao chegar em Wired; com
    // Wired acima de 31 ele passa de 0 para 63 antes disso.
    if (s.random == s.wired || (s.wired <= 31 && s.random < s.wired)) s.random = 31;
    else s.random = (s.random - 1) & 63;
    tick_count(cycles);
    s.cycles += cycles;
    jctx_.pending = 0;
    return cycles;
}

// Contabilidade de varias instrucoes de uma vez (blocos nativos): o mesmo
// efeito de `instrs` chamadas de step() que gastaram `cycles` no total.
void Cpu::advance(uint32_t instrs, uint32_t cycles) {
    instr_ += instrs;
    uint32_t n = instrs, r = s.random;
    const uint32_t w = s.wired;
    if (n && (r == w || (w <= 31 && r < w))) {
        r = 31;
        --n;
    }
    if (n) {
        // A partir de 31 o contador passa por 32 - Wired valores (96 - Wired
        // com Wired acima de 31, dando a volta de 0 para 63).
        const uint32_t period = w <= 31 ? 32 - w : 96 - w, x = ((31 - r) & 63) + n;
        r = (31 - (x < period ? x : (period & (period - 1)) == 0 ? x & (period - 1) : x % period)) & 63;
    }
    s.random = r;
    const uint32_t total = s.count_half + cycles;
    const uint32_t inc = total / 2;
    s.count_half = uint8_t(total & 1);
    if (inc && uint32_t(s.compare - s.count - 1) < inc) s.cause |= 0x8000;  // IP7
    s.count += inc;
    s.cycles += cycles;
    jctx_.pending = 0;
}

uint32_t Cpu::run(uint32_t budget) {
    uint32_t used = 0;
    jctx_.exit = 0;
    const bool jit = jit_ && jit_on_ && !trace_ && fast_ram_ && !slow_mem_;
    while (used < budget && !jctx_.exit) {
        if (jit && !s.branch && kernel_mode() && !(s.pc & 3)) {
            const uint64_t pc = s.pc;
            uint32_t pa = uint32_t(pc) & 0x1FFFFFFF;
            bool ok, mapped = false;
            if (pc - 0xFFFFFFFF80000000ull < 0x40000000ull) {
                ok = true;
            } else {
                // Codigo mapeado (kuseg, kseg2/3) no modo de 32 bits: a mesma
                // traducao que step() faria, sem tomar excecao aqui. Em kuseg a
                // copia da TLB (vtlb) ja traz a pagina valida e com cache, como
                // tlb_lookup acharia; sem ela, a busca na TLB.
                mapped = true;
                ok = false;
                if (!(s.status & 0x80) && pc == sext32(uint32_t(pc))) {
                    const uint32_t v = pc < 0x80000000ull ? vtlb_[pc >> 12] : 0;
                    if (v & 1) {
                        pa = (v & ~0xFFFu) | (uint32_t(pc) & 0xFFF);
                        cached_ = true;
                        ok = true;
                    } else {
                        ok = tlb_lookup(pc, Access::Fetch, pa, false);
                    }
                }
            }
            // Fora do modo kernel (jogos nao usam) tudo fica com o interpretador.
            if (ok && kernel_mode() && pa + 4 <= fast_ram_size_) {
                // A interrupcao e conferida no comeco de cada bloco, como em step().
                const bool irq = irq_intr_ ? (*irq_intr_ & *irq_mask_) != 0 : bus_.rcp_irq();
                if (irq) s.cause |= 0x400;
                else s.cause &= ~0x400u;
                if (!((s.status & 7) == 1 && (s.cause & s.status & 0xFF00))) {
                    // O bloco tambem para quando Count alcanca Compare.
                    const uint32_t k = s.compare - s.count;
                    const uint64_t to_compare = (k ? uint64_t(k) : (1ull << 32)) * 2 - s.count_half;
                    uint64_t cap = budget - used;
                    if (to_compare < cap) cap = to_compare;
                    // cached_: a traducao acima (C da entrada da TLB, se mapeado).
                    const uint32_t c = jit_->run(uint32_t(cap), pa, mapped, cached_);
                    if (c) {
                        advance(jctx_.instrs, c);
                        used += c;
                        continue;
                    }
                }
            }
        }
        used += step();
    }
    return used;
}

void Cpu::branch(bool taken, uint64_t target, bool likely, bool link_ra) {
    if (link_ra) s.gpr[31] = s.npc;  // endereco depois do delay slot
    if (taken) {
        s.npc = target;
        s.branch = 1;
    } else if (likely) {
        extra_ += 1;  // o delay slot anulado ainda ocupa um ciclo (console: 2 por par)
        s.pc = s.npc;  // anula o delay slot
        s.npc += 4;
    } else {
        s.branch = 1;
    }
}

// Instrucoes de 64 bits: fora do modo kernel, com o modo de 32 bits (UX ou
// SX desligado), dao Reserved Instruction. DIV e DIVU nao entram.
static bool is_op64(uint32_t op) {
    const uint32_t p = op >> 26;
    if (p == 0) {
        const uint32_t f = op & 0x3F;
        return f == 0x14 || f == 0x16 || f == 0x17 || (f >= 0x1C && f <= 0x1F) || (f >= 0x2C && f <= 0x2F) ||
               f == 0x38 || f == 0x3A || f == 0x3B || f == 0x3C || f == 0x3E || f == 0x3F;
    }
    if (p == 0x10) return ((op >> 21) & 31) == 1 || ((op >> 21) & 31) == 5;  // DMFC0, DMTC0
    return p == 0x18 || p == 0x19 || p == 0x1A || p == 0x1B || p == 0x2C || p == 0x2D || p == 0x34 || p == 0x37 ||
           p == 0x3C || p == 0x3F;
}

void Cpu::execute(uint32_t op) {
    if (!kernel_mode() && !(s.status & (((s.status >> 3) & 3) == 1 ? 0x40 : 0x20)) && is_op64(op)) {
        exception(kRi);
        return;
    }
    const int rs = rs_of(op), rt = rt_of(op);
    const uint64_t a = s.gpr[rs], b = s.gpr[rt];
    const uint64_t target = s.pc + (simm(op) << 2);  // s.pc ja aponta o delay slot
    uint64_t v = 0;
    switch (op >> 26) {
    case 0x00: special(op); return;
    case 0x01: regimm(op); return;
    case 0x02: branch(true, (s.pc & ~0x0FFFFFFFull) | ((op & 0x03FFFFFF) << 2), false, false); return;
    case 0x03: branch(true, (s.pc & ~0x0FFFFFFFull) | ((op & 0x03FFFFFF) << 2), false, true); return;
    case 0x04: branch(a == b, target, false, false); return;
    case 0x05: branch(a != b, target, false, false); return;
    case 0x06: branch(int64_t(a) <= 0, target, false, false); return;
    case 0x07: branch(int64_t(a) > 0, target, false, false); return;
    case 0x08: {  // ADDI
        int32_t r;
        if (__builtin_add_overflow(int32_t(a), int32_t(int16_t(op)), &r)) { exception(kOv); return; }
        set_rd(rt, sext32(uint32_t(r)));
        return;
    }
    case 0x09: set_rd(rt, sext32(uint32_t(a + simm(op)))); return;
    case 0x0A: set_rd(rt, int64_t(a) < int64_t(simm(op))); return;
    case 0x0B: set_rd(rt, a < simm(op)); return;
    case 0x0C: set_rd(rt, a & (op & 0xFFFF)); return;
    case 0x0D: set_rd(rt, a | (op & 0xFFFF)); return;
    case 0x0E: set_rd(rt, a ^ (op & 0xFFFF)); return;
    case 0x0F: set_rd(rt, sext32((op & 0xFFFF) << 16)); return;
    case 0x10: cop0(op); return;
    case 0x11: cop1(op); return;
    case 0x12: cop2(op); return;
    case 0x13: exception(kRi); return;
    case 0x14: branch(a == b, target, true, false); return;
    case 0x15: branch(a != b, target, true, false); return;
    case 0x16: branch(int64_t(a) <= 0, target, true, false); return;
    case 0x17: branch(int64_t(a) > 0, target, true, false); return;
    case 0x18: {  // DADDI
        int64_t r;
        if (__builtin_add_overflow(int64_t(a), int64_t(simm(op)), &r)) { exception(kOv); return; }
        set_rd(rt, uint64_t(r));
        return;
    }
    case 0x19: set_rd(rt, a + simm(op)); return;
    case 0x1A: case 0x1B: {  // LDL, LDR
        const uint64_t addr = a + simm(op);
        uint64_t d;
        if (!load(addr & ~7ull, 8, d)) return;
        const uint32_t k = reverse_endian() ? 7 - uint32_t(addr & 7) : uint32_t(addr & 7);  // little-endian: espelhado
        if ((op >> 26) == 0x1A) {
            const int sh = int(k) * 8;
            const uint64_t keep = sh ? (b & ((1ull << sh) - 1)) : 0;
            set_rd(rt, (d << sh) | keep);
        } else {
            const int sh = int(7 - k) * 8;
            const uint64_t keep = sh ? (b & ~(~0ull >> sh)) : 0;
            set_rd(rt, (d >> sh) | keep);
        }
        return;
    }
    case 0x20: if (load(a + simm(op), 1, v)) set_rd(rt, sext8(uint8_t(v))); return;
    case 0x21: if (load(a + simm(op), 2, v)) set_rd(rt, sext16(uint16_t(v))); return;
    case 0x22: case 0x26: {  // LWL, LWR
        const uint64_t addr = a + simm(op);
        if (!load(addr & ~3ull, 4, v)) return;
        const uint32_t k = reverse_endian() ? 3 - uint32_t(addr & 3) : uint32_t(addr & 3);  // little-endian: espelhado
        const uint32_t w = uint32_t(v), old = uint32_t(b);
        uint32_t r;
        if ((op >> 26) == 0x22) {
            const int sh = int(k) * 8;
            r = (w << sh) | (sh ? (old & ((1u << sh) - 1)) : 0);
        } else {
            const int sh = int(3 - k) * 8;
            r = (w >> sh) | (sh ? (old & ~(0xFFFFFFFFu >> sh)) : 0);
            // Sem o byte de cima da palavra (deslocamento != 3) o LWR nao
            // estende o sinal: os 32 bits de cima do registrador ficam.
            if (sh) { set_rd(rt, (b & 0xFFFFFFFF00000000ull) | r); return; }
        }
        set_rd(rt, sext32(r));
        return;
    }
    case 0x23: if (load(a + simm(op), 4, v)) set_rd(rt, sext32(uint32_t(v))); return;
    case 0x24: if (load(a + simm(op), 1, v)) set_rd(rt, uint8_t(v)); return;
    case 0x25: if (load(a + simm(op), 2, v)) set_rd(rt, uint16_t(v)); return;
    case 0x27: if (load(a + simm(op), 4, v)) set_rd(rt, uint32_t(v)); return;
    // SB e SH poem no barramento o registrador inteiro deslocado para a faixa
    // do byte; a memoria grava so a faixa, mas o latch do PI ve tudo.
    case 0x28: store(a + simm(op), 1, b); return;
    case 0x29: store(a + simm(op), 2, b); return;
    case 0x2A: case 0x2E: {  // SWL, SWR: le e grava a palavra alinhada
        const uint64_t addr = a + simm(op);
        uint32_t pa;
        // O primeiro acesso e no endereco da instrucao: uma falha grava ele
        // (nao o alinhado) em BadVAddr. A pagina e a mesma.
        if (!translate(addr, Access::Store, pa)) return;
        pa &= ~3u;
        const bool re = reverse_endian();
        if (re) pa ^= 4;
        const uint32_t k = re ? 3 - uint32_t(addr & 3) : uint32_t(addr & 3);  // little-endian: espelhado
        uint8_t* c = dcache_access(addr & ~3ull, pa, true);
        const uint32_t m = c ? uint32_t(rd_be(c, 4)) : uint32_t(bus_.phys_read(pa, 4)), r32 = uint32_t(b);
        uint32_t w;
        if ((op >> 26) == 0x2A) {
            const int sh = int(k) * 8;
            w = (r32 >> sh) | (sh ? (m & ~(0xFFFFFFFFu >> sh)) : 0);
        } else {
            const int sh = int(3 - k) * 8;
            w = (r32 << sh) | (sh ? (m & ((1u << sh) - 1)) : 0);
        }
        if (c) wr_be(c, w, 4);
        else bus_.phys_write(pa, w, 4);
        return;
    }
    case 0x2B: store(a + simm(op), 4, uint32_t(b)); return;
    case 0x2C: case 0x2D: {  // SDL, SDR
        const uint64_t addr = a + simm(op);
        uint32_t pa;
        if (!translate(addr, Access::Store, pa)) return;  // como no SWL/SWR
        pa &= ~7u;
        const uint32_t k = reverse_endian() ? 7 - uint32_t(addr & 7) : uint32_t(addr & 7);  // little-endian: espelhado
        uint8_t* c = dcache_access(addr & ~7ull, pa, true, true);
        const uint64_t m = c ? rd_be(c, 8) : bus_.phys_read(pa, 8);
        uint64_t w;
        if ((op >> 26) == 0x2C) {
            const int sh = int(k) * 8;
            w = (b >> sh) | (sh ? (m & ~(~0ull >> sh)) : 0);
        } else {
            const int sh = int(7 - k) * 8;
            w = (b << sh) | (sh ? (m & ((1ull << sh) - 1)) : 0);
        }
        if (c) wr_be(c, w, 8);
        else bus_.phys_write(pa, w, 8);
        return;
    }
    case 0x2F: cache_op(op); return;  // CACHE
    case 0x30: {  // LL
        const uint64_t addr = a + simm(op);
        uint32_t pa;
        if (!load(addr, 4, v)) return;
        set_rd(rt, sext32(uint32_t(v)));
        if (debug_translate(addr, pa)) s.ll_addr = pa >> 4;
        s.ll_bit = 1;
        return;
    }
    case 0x31: {  // LWC1
        if (!cop1_usable()) return;
        if (load(a + simm(op), 4, v)) set_fpr_s(rt, uint32_t(v));
        return;
    }
    case 0x34: {  // LLD
        const uint64_t addr = a + simm(op);
        uint32_t pa;
        if (!load(addr, 8, v)) return;
        set_rd(rt, v);
        if (debug_translate(addr, pa)) s.ll_addr = pa >> 4;
        s.ll_bit = 1;
        return;
    }
    case 0x35: {  // LDC1
        if (!cop1_usable()) return;
        if (load(a + simm(op), 8, v)) set_fpr_d(rt, v);
        return;
    }
    case 0x37: if (load(a + simm(op), 8, v)) set_rd(rt, v); return;
    case 0x38: {  // SC
        const uint64_t addr = a + simm(op);
        if (s.ll_bit) {
            if (!store(addr, 4, uint32_t(b))) return;
        } else if (addr & 3) {
            address_error(addr, Access::Store);
            return;
        }
        set_rd(rt, s.ll_bit);
        return;
    }
    case 0x39: {  // SWC1
        if (!cop1_usable()) return;
        store(a + simm(op), 4, fpr_s(rt));
        return;
    }
    case 0x3C: {  // SCD
        const uint64_t addr = a + simm(op);
        if (s.ll_bit) {
            if (!store(addr, 8, b)) return;
        } else if (addr & 7) {
            address_error(addr, Access::Store);
            return;
        }
        set_rd(rt, s.ll_bit);
        return;
    }
    case 0x3D: {  // SDC1
        if (!cop1_usable()) return;
        store(a + simm(op), 8, fpr_d(rt));
        return;
    }
    case 0x3F: store(a + simm(op), 8, b); return;
    case 0x32: case 0x36: case 0x3A: case 0x3E:  // LWC2, LDC2, SWC2, SDC2
        if (!(s.status & 0x40000000)) exception(kCpu, 2);
        else exception(kRi, 2);
        return;
    default: exception(kRi); return;
    }
}

void Cpu::special(uint32_t op) {
    const int rs = rs_of(op), rt = rt_of(op), rd = rd_of(op), sa = sa_of(op);
    const uint64_t a = s.gpr[rs], b = s.gpr[rt];
    switch (op & 0x3F) {
    case 0x00: set_rd(rd, sext32(uint32_t(b) << sa)); return;
    case 0x02: set_rd(rd, sext32(uint32_t(b) >> sa)); return;
    // SRA e SRAV deslocam o registro de 64 bits e ficam com os 32 de baixo.
    case 0x03: set_rd(rd, sext32(uint32_t(int64_t(b) >> sa))); return;
    case 0x04: set_rd(rd, sext32(uint32_t(b) << (a & 31))); return;
    case 0x06: set_rd(rd, sext32(uint32_t(b) >> (a & 31))); return;
    case 0x07: set_rd(rd, sext32(uint32_t(int64_t(b) >> (a & 31)))); return;
    case 0x08: branch(true, a, false, false); return;
    case 0x09: {  // JALR
        const uint64_t link = s.npc;
        branch(true, a, false, false);
        set_rd(rd, link);
        return;
    }
    case 0x0C: exception(kSys); return;
    case 0x0D: exception(kBp); return;
    case 0x0F: return;  // SYNC
    case 0x10: set_rd(rd, s.hi); return;
    case 0x11: s.hi = a; return;
    case 0x12: set_rd(rd, s.lo); return;
    case 0x13: s.lo = a; return;
    case 0x14: set_rd(rd, b << (a & 63)); return;
    case 0x16: set_rd(rd, b >> (a & 63)); return;
    case 0x17: set_rd(rd, uint64_t(int64_t(b) >> (a & 63))); return;
    case 0x18: {  // MULT
        const int64_t r = int64_t(int32_t(a)) * int64_t(int32_t(b));
        s.lo = sext32(uint32_t(r));
        s.hi = sext32(uint32_t(uint64_t(r) >> 32));
        extra_ += 4;
        return;
    }
    case 0x19: {  // MULTU
        const uint64_t r = uint64_t(uint32_t(a)) * uint64_t(uint32_t(b));
        s.lo = sext32(uint32_t(r));
        s.hi = sext32(uint32_t(r >> 32));
        extra_ += 4;
        return;
    }
    case 0x1A: {  // DIV
        const int32_t n = int32_t(a), d = int32_t(b);
        if (d == 0) {
            s.lo = n < 0 ? 1 : ~0ull;
            s.hi = sext32(uint32_t(n));
        } else if (n == INT32_MIN && d == -1) {
            s.lo = sext32(uint32_t(n));
            s.hi = 0;
        } else {
            s.lo = sext32(uint32_t(n / d));
            s.hi = sext32(uint32_t(n % d));
        }
        extra_ += 36;
        return;
    }
    case 0x1B: {  // DIVU
        const uint32_t n = uint32_t(a), d = uint32_t(b);
        if (d == 0) {
            s.lo = ~0ull;
            s.hi = sext32(n);
        } else {
            s.lo = sext32(n / d);
            s.hi = sext32(n % d);
        }
        extra_ += 36;
        return;
    }
    case 0x1C: {  // DMULT
        const __int128 r = __int128(int64_t(a)) * __int128(int64_t(b));
        s.lo = uint64_t(r);
        s.hi = uint64_t(r >> 64);
        extra_ += 7;
        return;
    }
    case 0x1D: {  // DMULTU
        const unsigned __int128 r = (unsigned __int128)a * b;
        s.lo = uint64_t(r);
        s.hi = uint64_t(r >> 64);
        extra_ += 7;
        return;
    }
    case 0x1E: {  // DDIV
        const int64_t n = int64_t(a), d = int64_t(b);
        if (d == 0) {
            s.lo = n < 0 ? 1 : ~0ull;
            s.hi = uint64_t(n);
        } else if (n == INT64_MIN && d == -1) {
            s.lo = uint64_t(n);
            s.hi = 0;
        } else {
            s.lo = uint64_t(n / d);
            s.hi = uint64_t(n % d);
        }
        extra_ += 68;
        return;
    }
    case 0x1F: {  // DDIVU
        if (b == 0) {
            s.lo = ~0ull;
            s.hi = a;
        } else {
            s.lo = a / b;
            s.hi = a % b;
        }
        extra_ += 68;
        return;
    }
    case 0x20: {  // ADD
        int32_t r;
        if (__builtin_add_overflow(int32_t(a), int32_t(b), &r)) { exception(kOv); return; }
        set_rd(rd, sext32(uint32_t(r)));
        return;
    }
    case 0x21: set_rd(rd, sext32(uint32_t(a + b))); return;
    case 0x22: {  // SUB
        int32_t r;
        if (__builtin_sub_overflow(int32_t(a), int32_t(b), &r)) { exception(kOv); return; }
        set_rd(rd, sext32(uint32_t(r)));
        return;
    }
    case 0x23: set_rd(rd, sext32(uint32_t(a - b))); return;
    case 0x24: set_rd(rd, a & b); return;
    case 0x25: set_rd(rd, a | b); return;
    case 0x26: set_rd(rd, a ^ b); return;
    case 0x27: set_rd(rd, ~(a | b)); return;
    case 0x2A: set_rd(rd, int64_t(a) < int64_t(b)); return;
    case 0x2B: set_rd(rd, a < b); return;
    case 0x2C: {  // DADD
        int64_t r;
        if (__builtin_add_overflow(int64_t(a), int64_t(b), &r)) { exception(kOv); return; }
        set_rd(rd, uint64_t(r));
        return;
    }
    case 0x2D: set_rd(rd, a + b); return;
    case 0x2E: {  // DSUB
        int64_t r;
        if (__builtin_sub_overflow(int64_t(a), int64_t(b), &r)) { exception(kOv); return; }
        set_rd(rd, uint64_t(r));
        return;
    }
    case 0x2F: set_rd(rd, a - b); return;
    case 0x30: if (int64_t(a) >= int64_t(b)) exception(kTr); return;
    case 0x31: if (a >= b) exception(kTr); return;
    case 0x32: if (int64_t(a) < int64_t(b)) exception(kTr); return;
    case 0x33: if (a < b) exception(kTr); return;
    case 0x34: if (a == b) exception(kTr); return;
    case 0x36: if (a != b) exception(kTr); return;
    case 0x38: set_rd(rd, b << sa); return;
    case 0x3A: set_rd(rd, b >> sa); return;
    case 0x3B: set_rd(rd, uint64_t(int64_t(b) >> sa)); return;
    case 0x3C: set_rd(rd, b << (sa + 32)); return;
    case 0x3E: set_rd(rd, b >> (sa + 32)); return;
    case 0x3F: set_rd(rd, uint64_t(int64_t(b) >> (sa + 32))); return;
    default: exception(kRi); return;
    }
}

void Cpu::regimm(uint32_t op) {
    const int64_t a = int64_t(s.gpr[rs_of(op)]);
    const uint64_t target = s.pc + (simm(op) << 2);
    const int64_t imm = int64_t(simm(op));
    switch (rt_of(op)) {
    case 0x00: branch(a < 0, target, false, false); return;
    case 0x01: branch(a >= 0, target, false, false); return;
    case 0x02: branch(a < 0, target, true, false); return;
    case 0x03: branch(a >= 0, target, true, false); return;
    case 0x08: if (a >= imm) exception(kTr); return;
    case 0x09: if (uint64_t(a) >= uint64_t(imm)) exception(kTr); return;
    case 0x0A: if (a < imm) exception(kTr); return;
    case 0x0B: if (uint64_t(a) < uint64_t(imm)) exception(kTr); return;
    case 0x0C: if (a == imm) exception(kTr); return;
    case 0x0E: if (a != imm) exception(kTr); return;
    case 0x10: branch(a < 0, target, false, true); return;
    case 0x11: branch(a >= 0, target, false, true); return;
    case 0x12: branch(a < 0, target, true, true); return;
    case 0x13: branch(a >= 0, target, true, true); return;
    default: exception(kRi); return;
    }
}

// ---------------------------------------------------------------- COP1 (FPU)

bool Cpu::cop1_usable() {
    if (s.status & 0x20000000) return true;
    exception(kCpu, 1);
    return false;
}

// Com FR = 0 so ha 16 registros de 64 bits; os impares sao a metade alta dos pares.
uint32_t Cpu::fpr_s(int r) const {
    if (s.status & 0x04000000) return uint32_t(s.fpr[r]);
    return (r & 1) ? uint32_t(s.fpr[r & ~1] >> 32) : uint32_t(s.fpr[r]);
}
void Cpu::set_fpr_s(int r, uint32_t v) {
    if (s.status & 0x04000000) {
        s.fpr[r] = (s.fpr[r] & 0xFFFFFFFF00000000ull) | v;
    } else if (r & 1) {
        s.fpr[r & ~1] = (s.fpr[r & ~1] & 0xFFFFFFFFull) | (uint64_t(v) << 32);
    } else {
        s.fpr[r] = (s.fpr[r] & 0xFFFFFFFF00000000ull) | v;
    }
}
uint64_t Cpu::fpr_d(int r) const { return (s.status & 0x04000000) ? s.fpr[r] : s.fpr[r & ~1]; }
// Operacoes aritmeticas: com FR = 0 a origem fs ignora o bit baixo do indice
// (le o par); ft e fd usam o registro fisico do indice, e um resultado de 32
// bits zera os 32 de cima (n64-systemtest, "half mode").
uint32_t Cpu::src_s(int r) const { return uint32_t((s.status & 0x04000000) ? s.fpr[r] : s.fpr[r & ~1]); }
void Cpu::dst_s(int r, uint32_t v) { s.fpr[r] = v; }
void Cpu::dst_d(int r, uint64_t v) { s.fpr[r] = v; }
void Cpu::set_fpr_d(int r, uint64_t v) {
    if (s.status & 0x04000000) s.fpr[r] = v;
    else s.fpr[r & ~1] = v;
}

bool Cpu::fpu_check(uint32_t cause) {
    s.fcr31 = (s.fcr31 & ~0x3F000u) | (cause << 12);
    const uint32_t enables = (s.fcr31 >> 7) & 0x1F;
    if ((cause & kFpE) || (cause & enables)) {
        exception(kFpe);
        return true;
    }
    s.fcr31 |= (cause & 0x1F) << 2;
    return false;
}

// Resultado denormal: com FS ligado e as excecoes de underflow e de inexato
// desligadas a FPU troca pelo zero ou pelo menor normal (este quando o modo
// arredonda para longe do zero naquele sinal); senao e a excecao E.
bool Cpu::flush_ok() const {
    return (s.fcr31 & 0x01000000) && !(((s.fcr31 >> 7) & 0x1F) & (kFpU | kFpI));
}
uint32_t Cpu::flush_s(uint32_t r) const {
    const bool neg = r >> 31;
    const uint32_t rm = s.fcr31 & 3;
    return (r & 0x80000000u) | (((rm == 2 && !neg) || (rm == 3 && neg)) ? 0x00800000u : 0);
}
uint64_t Cpu::flush_d(uint64_t r) const {
    const bool neg = r >> 63;
    const uint32_t rm = s.fcr31 & 3;
    return (r & 0x8000000000000000ull) | (((rm == 2 && !neg) || (rm == 3 && neg)) ? 0x0010000000000000ull : 0);
}

void Cpu::cop1(uint32_t op) {
    if (!cop1_usable()) return;
    const int ft = rt_of(op), fs = rd_of(op);
    switch (rs_of(op)) {
    case 0x00: set_rd(ft, sext32(fpr_s(fs))); return;          // MFC1
    case 0x01: set_rd(ft, fpr_d(fs)); return;                  // DMFC1
    case 0x02:                                                 // CFC1
        if (fs == 31) set_rd(ft, sext32(s.fcr31));
        else if (fs == 0) set_rd(ft, 0x00000A00);
        else set_rd(ft, 0);
        return;
    case 0x04: set_fpr_s(fs, uint32_t(s.gpr[ft])); return;     // MTC1
    case 0x05: set_fpr_d(fs, s.gpr[ft]); return;               // DMTC1
    case 0x06:                                                 // CTC1
        if (fs == 31) {
            s.fcr31 = uint32_t(s.gpr[ft]) & 0x0183FFFF;
            const uint32_t cause = (s.fcr31 >> 12) & 0x3F;
            if ((cause & kFpE) || (cause & ((s.fcr31 >> 7) & 0x1F))) exception(kFpe);
        }
        return;
    case 0x08: {                                               // BC1F/BC1T/BC1FL/BC1TL
        const bool c = s.fcr31 & 0x00800000;
        const bool want = ft & 1;
        branch(c == want, s.pc + (simm(op) << 2), ft & 2, false);
        return;
    }
    case 0x10: fpu_op_s(op); return;
    case 0x11: fpu_op_d(op); return;
    case 0x14: fpu_op_int(op, false); return;
    case 0x15: fpu_op_int(op, true); return;
    default:
        fpu_check(kFpE);
        return;
    }
}

// Console (cpu4, lote 9): a FPU encurta a operacao pelos operandos. Soma,
// subtracao e divisao com um operando zero ou infinito, raiz de zero ou de
// infinito e multiplicacao em que um operando tem a mantissa zerada (zero,
// infinito ou potencia de dois) levam 2 ciclos no lugar de 3, 5, 8, 29 ou 58;
// a conversao do inteiro zero leva 2 no lugar de 5.
static inline bool fp_zi_s(uint32_t x) { return !(x & 0x007FFFFFu) && (!(x & 0x7F800000u) || (x & 0x7F800000u) == 0x7F800000u); }
static inline bool fp_p2_s(uint32_t x) { return !(x & 0x007FFFFFu); }
static inline bool fp_zi_d(uint64_t x) {
    const uint64_t e = x & 0x7FF0000000000000ull;
    return !(x & 0x000FFFFFFFFFFFFFull) && (!e || e == 0x7FF0000000000000ull);
}
static inline bool fp_p2_d(uint64_t x) { return !(x & 0x000FFFFFFFFFFFFFull); }

void Cpu::fpu_op_s(uint32_t op) {
    const int ft = rt_of(op), fs = rd_of(op), fd = sa_of(op);
    const uint32_t a = src_s(fs), b = uint32_t(s.fpr[ft]);  // ft: indice cru
    const uint32_t fn = op & 0x3F;
    if (fn >= 0x30) {  // C.cond.S
        const uint32_t c = fn & 15;
        bool r;
        uint32_t cause = 0;
        if (nan_s(a) || nan_s(b)) {
            r = c & 1;
            if ((c & 8) || (nan_s(a) && (a & 0x400000)) || (nan_s(b) && (b & 0x400000))) cause = kFpV;
        } else {
            const float x = as_f(a), y = as_f(b);
            r = ((c & 2) && x == y) || ((c & 4) && x < y);
        }
        if (fpu_check(cause)) return;
        s.fcr31 = r ? (s.fcr31 | 0x00800000u) : (s.fcr31 & ~0x00800000u);
        return;
    }
    auto bad_in = [](uint32_t x) { return nan_s(x) || den_s(x); };
    // Operandos das contas: E se algum nao e implementado; NaN sinalizador da
    // invalida com o NaN padrao no destino (se a excecao estiver desligada).
    auto inputs_ok = [&](uint32_t x, uint32_t y, bool two) {
        const int c = std::max(in_class_s(x), two ? in_class_s(y) : 0);
        if (c == 2) { fpu_check(kFpE); return false; }
        if (c == 1) {
            if (!fpu_check(kFpV)) dst_s(fd, kNanS);
            return false;
        }
        return true;
    };
    auto finish = [&](float rf, uint32_t cause) {
        uint32_t r = bits_f(rf);
        if (nan_s(r)) r = kNanS;
        if (den_s(r) || (cause & kFpU)) {
            if (!flush_ok()) { fpu_check(kFpE); return; }
            r = flush_s(r);
            cause |= kFpU | kFpI;
        }
        if (fpu_check(cause)) return;
        dst_s(fd, r);
    };
    float rf = 0;
    uint32_t cause = 0;
    switch (fn) {
    case 0x00:  // ADD.S
        if (!inputs_ok(a, b, true)) return;
        cause = fp_op(s.fcr31, rf, [&] { volatile float x = as_f(a), y = as_f(b); return float(x + y); });
        extra_ += fp_zi_s(a) || fp_zi_s(b) ? 1 : 2;
        finish(rf, cause);
        return;
    case 0x01:  // SUB.S
        if (!inputs_ok(a, b, true)) return;
        cause = fp_op(s.fcr31, rf, [&] { volatile float x = as_f(a), y = as_f(b); return float(x - y); });
        extra_ += fp_zi_s(a) || fp_zi_s(b) ? 1 : 2;
        finish(rf, cause);
        return;
    case 0x02:  // MUL.S
        if (!inputs_ok(a, b, true)) return;
        cause = fp_op(s.fcr31, rf, [&] { volatile float x = as_f(a), y = as_f(b); return float(x * y); });
        extra_ += fp_p2_s(a) || fp_p2_s(b) ? 1 : 4;
        finish(rf, cause);
        return;
    case 0x03:  // DIV.S
        if (!inputs_ok(a, b, true)) return;
        cause = fp_op(s.fcr31, rf, [&] { volatile float x = as_f(a), y = as_f(b); return float(x / y); });
        extra_ += fp_zi_s(a) || fp_zi_s(b) ? 1 : 28;
        finish(rf, cause);
        return;
    case 0x04:  // SQRT.S
        if (!inputs_ok(a, 0, false)) return;
        cause = host_fp(s.fcr31, [&] { volatile float x = as_f(a); rf = std::sqrt(float(x)); });
        extra_ += fp_zi_s(a) ? 1 : 28;
        finish(rf, cause);
        return;
    case 0x05:  // ABS.S
        if (!inputs_ok(a, 0, false)) return;
        if (fpu_check(0)) return;
        dst_s(fd, a & 0x7FFFFFFF);
        return;
    case 0x06:  // MOV.S: igual ao MOV.D, copia os 64 bits
        dst_d(fd, fpr_d(fs));
        return;
    case 0x07:  // NEG.S
        if (!inputs_ok(a, 0, false)) return;
        if (fpu_check(0)) return;
        dst_s(fd, a ^ 0x80000000u);
        return;
    case 0x08: case 0x09: case 0x0A: case 0x0B:  // ROUND/TRUNC/CEIL/FLOOR.L.S
    case 0x0C: case 0x0D: case 0x0E: case 0x0F:  // ROUND/TRUNC/CEIL/FLOOR.W.S
    case 0x24: case 0x25: {                      // CVT.W.S, CVT.L.S
        const bool is_long = fn == 0x25 || (fn >= 0x08 && fn <= 0x0B);
        if (bad_in(a) || inf_s(a)) { fpu_check(kFpE); return; }
        const int mode = fn >= 0x24 ? int(s.fcr31 & 3) : int(fn & 3);
        float r = 0;
        cause = host_fp((s.fcr31 & ~3u) | uint32_t(mode), [&] { volatile float x = as_f(a); r = std::nearbyint(float(x)); });
        cause &= kFpI;
        if (r != as_f(a)) cause |= kFpI;
        // Faixa do conversor: [-2^31, 2^31) para W, (-2^53, 2^53) para L.
        const double lim = is_long ? 9007199254740992.0 : 2147483648.0;
        if (double(r) >= lim || double(r) < -lim || (is_long && double(r) == -lim)) { fpu_check(kFpE); return; }
        if (fpu_check(cause)) return;
        extra_ += 4;  // console: toda conversao para inteiro leva 5 ciclos
        if (is_long) dst_d(fd, uint64_t(int64_t(r)));
        else dst_s(fd, uint32_t(int32_t(r)));
        return;
    }
    case 0x21: {  // CVT.D.S
        if (in_class_s(a) == 2) { fpu_check(kFpE); return; }
        if (in_class_s(a) == 1) {
            if (!fpu_check(kFpV)) dst_d(fd, kNanD);
            return;
        }
        if (fpu_check(0)) return;
        dst_d(fd, bits_d(double(as_f(a))));
        return;
    }
    default:
        fpu_check(kFpE);
        return;
    }
}

void Cpu::fpu_op_d(uint32_t op) {
    const int ft = rt_of(op), fs = rd_of(op), fd = sa_of(op);
    const uint64_t a = fpr_d(fs), b = s.fpr[ft];  // ft: indice cru
    const uint32_t fn = op & 0x3F;
    if (fn >= 0x30) {  // C.cond.D
        const uint32_t c = fn & 15;
        bool r;
        uint32_t cause = 0;
        if (nan_d(a) || nan_d(b)) {
            r = c & 1;
            if ((c & 8) || (nan_d(a) && (a & (1ull << 51))) || (nan_d(b) && (b & (1ull << 51)))) cause = kFpV;
        } else {
            const double x = as_d(a), y = as_d(b);
            r = ((c & 2) && x == y) || ((c & 4) && x < y);
        }
        if (fpu_check(cause)) return;
        s.fcr31 = r ? (s.fcr31 | 0x00800000u) : (s.fcr31 & ~0x00800000u);
        return;
    }
    auto bad_in = [](uint64_t x) { return nan_d(x) || den_d(x); };
    auto inputs_ok = [&](uint64_t x, uint64_t y, bool two) {
        const int c = std::max(in_class_d(x), two ? in_class_d(y) : 0);
        if (c == 2) { fpu_check(kFpE); return false; }
        if (c == 1) {
            if (!fpu_check(kFpV)) dst_d(fd, kNanD);
            return false;
        }
        return true;
    };
    auto finish = [&](double rd, uint32_t cause) {
        uint64_t r = bits_d(rd);
        if (nan_d(r)) r = kNanD;
        if (den_d(r) || (cause & kFpU)) {
            if (!flush_ok()) { fpu_check(kFpE); return; }
            r = flush_d(r);
            cause |= kFpU | kFpI;
        }
        if (fpu_check(cause)) return;
        dst_d(fd, r);
    };
    double rd = 0;
    uint32_t cause = 0;
    switch (fn) {
    case 0x00:
        if (!inputs_ok(a, b, true)) return;
        cause = fp_op(s.fcr31, rd, [&] { volatile double x = as_d(a), y = as_d(b); return double(x + y); });
        extra_ += fp_zi_d(a) || fp_zi_d(b) ? 1 : 2;
        finish(rd, cause);
        return;
    case 0x01:
        if (!inputs_ok(a, b, true)) return;
        cause = fp_op(s.fcr31, rd, [&] { volatile double x = as_d(a), y = as_d(b); return double(x - y); });
        extra_ += fp_zi_d(a) || fp_zi_d(b) ? 1 : 2;
        finish(rd, cause);
        return;
    case 0x02:
        if (!inputs_ok(a, b, true)) return;
        cause = fp_op(s.fcr31, rd, [&] { volatile double x = as_d(a), y = as_d(b); return double(x * y); });
        extra_ += fp_p2_d(a) || fp_p2_d(b) ? 1 : 7;
        finish(rd, cause);
        return;
    case 0x03:
        if (!inputs_ok(a, b, true)) return;
        cause = fp_op(s.fcr31, rd, [&] { volatile double x = as_d(a), y = as_d(b); return double(x / y); });
        extra_ += fp_zi_d(a) || fp_zi_d(b) ? 1 : 57;
        finish(rd, cause);
        return;
    case 0x04:
        if (!inputs_ok(a, 0, false)) return;
        cause = host_fp(s.fcr31, [&] { volatile double x = as_d(a); rd = std::sqrt(double(x)); });
        extra_ += fp_zi_d(a) ? 1 : 57;
        finish(rd, cause);
        return;
    case 0x05:
        if (!inputs_ok(a, 0, false)) return;
        if (fpu_check(0)) return;
        dst_d(fd, a & 0x7FFFFFFFFFFFFFFFull);
        return;
    case 0x06:
        dst_d(fd, a);
        return;
    case 0x07:
        if (!inputs_ok(a, 0, false)) return;
        if (fpu_check(0)) return;
        dst_d(fd, a ^ 0x8000000000000000ull);
        return;
    case 0x08: case 0x09: case 0x0A: case 0x0B:
    case 0x0C: case 0x0D: case 0x0E: case 0x0F:
    case 0x24: case 0x25: {
        const bool is_long = fn == 0x25 || (fn >= 0x08 && fn <= 0x0B);
        if (bad_in(a) || inf_d(a)) { fpu_check(kFpE); return; }
        const int mode = fn >= 0x24 ? int(s.fcr31 & 3) : int(fn & 3);
        double r = 0;
        cause = host_fp((s.fcr31 & ~3u) | uint32_t(mode), [&] { volatile double x = as_d(a); r = std::nearbyint(double(x)); });
        cause &= kFpI;
        if (r != as_d(a)) cause |= kFpI;
        const double lim = is_long ? 9007199254740992.0 : 2147483648.0;
        if (r >= lim || r < -lim || (is_long && r == -lim)) { fpu_check(kFpE); return; }
        if (fpu_check(cause)) return;
        extra_ += 4;
        if (is_long) dst_d(fd, uint64_t(int64_t(r)));
        else dst_s(fd, uint32_t(int32_t(r)));
        return;
    }
    case 0x20: {  // CVT.S.D
        extra_ += 1;  // console: 2 ciclos
        if (in_class_d(a) == 2) { fpu_check(kFpE); return; }
        if (in_class_d(a) == 1) {
            if (!fpu_check(kFpV)) dst_s(fd, kNanS);
            return;
        }
        float rf = 0;
        cause = fp_op(s.fcr31, rf, [&] { volatile double x = as_d(a); return float(x); });
        uint32_t r = bits_f(rf);
        if (den_s(r) || (cause & kFpU)) {
            if (!flush_ok()) { fpu_check(kFpE); return; }
            r = flush_s(r);
            cause |= kFpU | kFpI;
        }
        if (fpu_check(cause)) return;
        dst_s(fd, r);
        return;
    }
    default:
        fpu_check(kFpE);
        return;
    }
}

void Cpu::fpu_op_int(uint32_t op, bool is_long) {
    const int fs = rd_of(op), fd = sa_of(op);
    const uint32_t fn = op & 0x3F;
    const int64_t v = is_long ? int64_t(fpr_d(fs)) : int64_t(int32_t(src_s(fs)));
    // Inteiros de 64 bits alem de 2^55 nao cabem no conversor: excecao.
    if (is_long && (v >= (1ll << 55) || v < -(1ll << 55))) { fpu_check(kFpE); return; }
    if (fn == 0x20) {  // CVT.S.W/L
        float rf = 0;
        const uint32_t cause = host_fp(s.fcr31, [&] { volatile int64_t x = v; rf = float(x); });
        if (fpu_check(cause & (kFpI | kFpO))) return;
        extra_ += v ? 4 : 1;  // console: toda conversao de inteiro leva 5 ciclos; a do zero, 2
        dst_s(fd, bits_f(rf));
    } else if (fn == 0x21) {  // CVT.D.W/L
        double rd = 0;
        const uint32_t cause = host_fp(s.fcr31, [&] { volatile int64_t x = v; rd = double(x); });
        if (fpu_check(cause & kFpI)) return;
        extra_ += v ? 4 : 1;
        dst_d(fd, bits_d(rd));
    } else {
        fpu_check(kFpE);
    }
}

} // namespace playtendo::pandora
