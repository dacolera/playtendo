// CPU (VR4300): tempo de sequencias de instrucoes em ticks do COUNT (2
// ciclos da CPU), com o cache quente (cada teste roda 2 vezes; vale a 2a) e as
// interrupcoes desligadas. "n" e quantas vezes o corpo repete.
#include "common.h"

static float fa = 1.25f, fb = 0.75f;
static double da = 1.25, db = 0.75;
static uint32_t mem_word[8] __attribute__((aligned(16)));

#define BODY(name, n, setup, body, ...)                                              \
    static uint32_t name(void) {                                                         \
        uint32_t c0, c1;                                                                 \
        asm volatile(".set noreorder\n.set mips3\n" setup                                \
                     "mfc0 %0, $9\n"                                                     \
                     ".rept " #n "\n" body "\n.endr\n"                                   \
                     "mfc0 %1, $9\n.set reorder\n"                                       \
                     : "=&r"(c0), "=&r"(c1)                                               \
                     : "r"(mem_word), "f"(fa), "f"(fb), "f"(da), "f"(db)                  \
                     : "memory" __VA_OPT__(,) __VA_ARGS__);                                                \
        return c1 - c0;                                                                  \
    }

// Operandos: %2 = endereco de mem_word, %3/%4 = float, %5/%6 = double.
BODY(t_empty, 0, "", "")
BODY(t_nop, 1024, "", "nop")
BODY(t_addu_dep, 1024, "li $t0, 1\nli $t1, 3\n", "addu $t0, $t0, $t1", "t0", "t1")
BODY(t_addu_ind, 1024, "li $t0, 1\nli $t1, 3\n", "addu $t2, $t0, $t1\naddu $t3, $t0, $t1", "t0", "t1", "t2", "t3")
BODY(t_lw, 512, "", "lw $t0, 0(%2)\nlw $t1, 4(%2)", "t0", "t1")
BODY(t_lw_use, 512, "", "lw $t0, 0(%2)\naddu $t1, $t0, $t0", "t0", "t1")
BODY(t_ld_use, 512, "", "ld $t0, 0(%2)\ndaddu $t1, $t0, $t0", "t0", "t1")
BODY(t_sw, 1024, "", "sw $zero, 0(%2)")
BODY(t_sw_lw, 512, "", "sw $zero, 0(%2)\nlw $t0, 0(%2)", "t0")
BODY(t_mult, 256, "li $t0, 12345\nli $t1, 678\n", "mult $t0, $t1\nmflo $t2", "t0", "t1", "t2", "lo", "hi")
BODY(t_multu_free, 256, "li $t0, 12345\nli $t1, 678\n", "multu $t0, $t1\nnop\nnop\nnop\nnop\nmflo $t2", "t0", "t1", "t2", "lo", "hi")
BODY(t_dmult, 256, "li $t0, 12345\nli $t1, 678\n", "dmult $t0, $t1\nmflo $t2", "t0", "t1", "t2", "lo", "hi")
BODY(t_div, 128, "li $t0, 1234567\nli $t1, 678\n", "div $zero, $t0, $t1\nmflo $t2", "t0", "t1", "t2", "lo", "hi")
BODY(t_ddiv, 128, "li $t0, 1234567\nli $t1, 678\n", "ddiv $zero, $t0, $t1\nmflo $t2", "t0", "t1", "t2", "lo", "hi")
BODY(t_mfhi_after_mult, 256, "li $t0, 12345\nli $t1, 678\n", "mult $t0, $t1\nmfhi $t2", "t0", "t1", "t2", "lo", "hi")
BODY(t_branch, 256, "", "beq $zero, $zero, 1f\nnop\n1:")
BODY(t_branch_nt, 256, "li $t0, 1\n", "beq $t0, $zero, 1f\nnop\n1:", "t0")
BODY(t_beql_nt, 256, "li $t0, 1\n", "beql $t0, $zero, 1f\nnop\n1:", "t0")
BODY(t_jal, 256, "", "bal 1f\nnop\n1:", "ra")
BODY(t_mfc0, 256, "", "mfc0 $t0, $12", "t0")
BODY(t_mtc0_use, 128, "mfc0 $t1, $12\n", "mtc0 $t1, $12\nmfc0 $t0, $12", "t0", "t1")
BODY(t_adds_dep, 256, "mov.s $f0, %3\n", "add.s $f0, $f0, %4", "$f0")
BODY(t_adds_ind, 256, "", "add.s $f0, %3, %4\nadd.s $f2, %3, %4", "$f0", "$f2")
BODY(t_muls_dep, 256, "mov.s $f0, %3\n", "mul.s $f0, $f0, %4", "$f0")
BODY(t_muld_dep, 256, "mov.d $f0, %5\n", "mul.d $f0, $f0, %6", "$f0")
BODY(t_divs, 64, "", "div.s $f0, %3, %4\nmov.s $f2, $f0", "$f0", "$f2")
BODY(t_divd, 64, "", "div.d $f0, %5, %6\nmov.d $f2, $f0", "$f0", "$f2")
BODY(t_sqrts, 64, "", "sqrt.s $f0, %3\nmov.s $f2, $f0", "$f0", "$f2")
BODY(t_sqrtd, 64, "", "sqrt.d $f0, %5\nmov.d $f2, $f0", "$f0", "$f2")
BODY(t_cvtsw, 256, "li $t0, 7\nmtc1 $t0, $f4\n", "cvt.s.w $f0, $f4\nmov.s $f2, $f0", "t0", "$f0", "$f2", "$f4")
BODY(t_truncws, 256, "", "trunc.w.s $f0, %3\nmfc1 $t0, $f0", "t0", "$f0")
BODY(t_mtc1_use, 256, "li $t0, 7\n", "mtc1 $t0, $f4\nmov.s $f2, $f4", "t0", "$f2", "$f4")
BODY(t_lwc1_use, 256, "", "lwc1 $f4, 0(%2)\nmov.s $f2, $f4", "$f2", "$f4")
BODY(t_cfc1, 256, "", "cfc1 $t0, $31", "t0")
BODY(t_cache_hit, 256, "", "cache 0x19, 0(%2)")

typedef struct {
    const char *name;
    uint32_t (*fn)(void);
    int n;
} ctest_t;

static const ctest_t ctests[] = {
    {"empty", t_empty, 0},          {"nop", t_nop, 1024},           {"addu dep", t_addu_dep, 1024},
    {"addu ind x2", t_addu_ind, 1024}, {"lw x2", t_lw, 512},        {"lw use", t_lw_use, 512},
    {"ld use", t_ld_use, 512},      {"sw", t_sw, 1024},             {"sw lw", t_sw_lw, 512},
    {"mult mflo", t_mult, 256},     {"multu 4nop mflo", t_multu_free, 256}, {"dmult mflo", t_dmult, 256},
    {"div mflo", t_div, 128},       {"ddiv mflo", t_ddiv, 128},     {"mult mfhi", t_mfhi_after_mult, 256},
    {"branch taken", t_branch, 256}, {"branch not taken", t_branch_nt, 256}, {"beql not taken", t_beql_nt, 256},
    {"bal", t_jal, 256},            {"mfc0 status", t_mfc0, 256},   {"mtc0 mfc0 status", t_mtc0_use, 128},
    {"add.s dep", t_adds_dep, 256}, {"add.s ind x2", t_adds_ind, 256}, {"mul.s dep", t_muls_dep, 256},
    {"mul.d dep", t_muld_dep, 256}, {"div.s use", t_divs, 64},      {"div.d use", t_divd, 64},
    {"sqrt.s use", t_sqrts, 64},    {"sqrt.d use", t_sqrtd, 64},    {"cvt.s.w use", t_cvtsw, 256},
    {"trunc.w.s mfc1", t_truncws, 256}, {"mtc1 use", t_mtc1_use, 256}, {"lwc1 use", t_lwc1_use, 256},
    {"cfc1", t_cfc1, 256},          {"cache hit wb inv", t_cache_hit, 256},
};

void suite_cpu(void) {
    out_begin("cpu");
    out_printf("test,n,ticks_min,ticks_max\n");
    for (unsigned t = 0; t < sizeof ctests / sizeof ctests[0]; ++t) {
        uint32_t lo = ~0u, hi = 0;
        for (int r = 0; r < 4; ++r) {
            disable_interrupts();
            const uint32_t c = ctests[t].fn();
            enable_interrupts();
            if (r == 0) continue;  // aquece o cache
            if (c < lo) lo = c;
            if (c > hi) hi = c;
        }
        out_printf("%s,%d,%lu,%lu\n", ctests[t].name, ctests[t].n, (unsigned long)lo, (unsigned long)hi);
    }
    out_end();
}
