#!/usr/bin/env python3
"""Gera s_cpu2_tests.inc: sequencias de instrucoes da CPU em dois tamanhos
(N1 e N2 repeticoes), para separar o custo por repeticao do custo fixo da
medida. Uso: gen_cpu2.py > s_cpu2_tests.inc"""
N1, N2 = 32, 128
T = []  # (nome, preparo, corpo)
def t(name, body, setup=''):
    T.append((name, setup, body))

# Operandos: %2 = mem (com cache), %3/%4 = float, %5/%6 = double,
# %7 = mem sem cache (RDRAM), %8 = DMEM.
t('nop', 'nop')
t('addu_dep', 'addu $t0, $t0, $t1', 'li $t0, 1\nli $t1, 3\n')
# Cargas com cache.
t('lw_free', 'lw $t0, 0(%2)')
t('lw_use_rs', 'lw $t0, 0(%2)\naddu $t1, $t0, $t2')
t('lw_use_rt', 'lw $t0, 0(%2)\naddu $t1, $t2, $t0')
t('lw_nop_use', 'lw $t0, 0(%2)\nnop\naddu $t1, $t0, $t0')
t('lw_sw_data', 'lw $t0, 0(%2)\nsw $t0, 4(%2)')
t('lw_nop_sw_data', 'lw $t0, 0(%2)\nnop\nsw $t0, 4(%2)')
t('lw_base', 'lw $t0, 8(%2)\nlw $t1, 0($t0)')
t('lw_nop_base', 'lw $t0, 8(%2)\nnop\nlw $t1, 0($t0)')
t('lw_branch', 'lw $t0, 0(%2)\nbne $t0, $zero, 1f\nnop\n1:')
t('nop_branch', 'nop\nbne $t3, $zero, 1f\nnop\n1:', 'li $t3, 0\n')
t('lw_other_use', 'lw $t0, 0(%2)\naddu $t1, $t2, $t2')
t('lbu_use', 'lbu $t0, 0(%2)\naddu $t1, $t0, $t0')
t('lh_use', 'lh $t0, 0(%2)\naddu $t1, $t0, $t0')
t('ld_free', 'ld $t0, 0(%2)')
t('ld_use', 'ld $t0, 0(%2)\ndaddu $t1, $t0, $t0')
t('lwl_lwr', 'lwl $t0, 0(%2)\nlwr $t0, 3(%2)')
t('lwc1_free', 'lwc1 $f4, 0(%2)')
t('lwc1_mov', 'lwc1 $f4, 0(%2)\nmov.s $f2, $f4')
t('lwc1_add', 'lwc1 $f4, 0(%2)\nadd.s $f2, $f4, %3')
t('ldc1_mov', 'ldc1 $f4, 0(%2)\nmov.d $f2, $f4')
t('lwc1_mfc1', 'lwc1 $f4, 0(%2)\nmfc1 $t0, $f4')
# Escritas com cache.
t('sw', 'sw $zero, 0(%2)')
t('sd', 'sd $zero, 0(%2)')
t('sb', 'sb $zero, 0(%2)')
t('swc1', 'swc1 %3, 0(%2)')
t('sw_lw', 'sw $zero, 0(%2)\nlw $t0, 0(%2)')
t('sw_lw_other', 'sw $zero, 0(%2)\nlw $t0, 16(%2)')
t('sw_nop', 'sw $zero, 0(%2)\nnop')
t('addu_sw', 'addu $t0, $t1, $t1\nsw $t0, 0(%2)')
# RDRAM sem cache e DMEM (laco de copia das listas do XBUS).
t('ulw_free', 'lw $t0, 0(%7)')
t('ulw_use', 'lw $t0, 0(%7)\naddu $t1, $t0, $t0')
t('uld_free', 'ld $t0, 0(%7)')
t('uld_use', 'ld $t0, 0(%7)\ndaddu $t1, $t0, $t0')
t('usw', 'sw $zero, 64(%7)')
t('usd', 'sd $zero, 64(%7)')
t('usw_usw', 'sw $zero, 64(%7)\nsw $zero, 68(%7)')
for k in (0, 1, 2, 4, 8):
    t('usw_n%d_ulw' % k, 'sw $zero, 64(%7)\n' + 'nop\n' * k + 'lw $t0, 0(%7)')
for k in (0, 1, 2, 4, 8):
    t('ulw_n%d_usw' % k, 'lw $t0, 0(%7)\n' + 'nop\n' * k + 'sw $zero, 64(%7)')
t('ulw_usw_data', 'lw $t0, 0(%7)\nsw $t0, 64(%7)')
t('uld_usw_usw', 'ld $t0, 0(%7)\ndsrl32 $t1, $t0, 0\nsw $t1, 64(%7)\nsw $t0, 68(%7)')
t('uld_usd', 'ld $t0, 0(%7)\nsd $t0, 64(%7)')
t('ulw_dmem_sw', 'lw $t0, 0(%7)\nsw $t0, 0(%8)')
t('uld_dmem_sw_sw', 'ld $t0, 0(%7)\ndsrl32 $t1, $t0, 0\nsw $t1, 0(%8)\nsw $t0, 4(%8)')
t('dmem_lw', 'lw $t0, 0(%8)')
t('dmem_lw_use', 'lw $t0, 0(%8)\naddu $t1, $t0, $t0')
t('dmem_sw', 'sw $zero, 0(%8)')
t('dmem_sw_sw', 'sw $zero, 0(%8)\nsw $zero, 4(%8)')
t('dmem_sw_lw', 'sw $zero, 0(%8)\nlw $t0, 0(%8)')
# COP0.
t('mfc0_same', 'mfc0 $t0, $12')
t('mfc0_alt', 'mfc0 $t0, $12\nmfc0 $t1, $12')
t('mfc0_count', 'mfc0 $t0, $9')
t('mfc0_nop', 'mfc0 $t0, $12\nnop')
t('mfc0_use', 'mfc0 $t0, $12\naddu $t1, $t0, $t0')
t('mfc0_nop_use', 'mfc0 $t0, $12\nnop\naddu $t1, $t0, $t0')
t('dmfc0_epc', 'dmfc0 $t0, $14')
t('mtc0_status', 'mtc0 $t1, $12', 'mfc0 $t1, $12\n')
t('mtc0_nop', 'mtc0 $t1, $12\nnop', 'mfc0 $t1, $12\n')
t('mtc0_mfc0', 'mtc0 $t1, $12\nmfc0 $t0, $12', 'mfc0 $t1, $12\n')
t('mtc0_nop_mfc0', 'mtc0 $t1, $12\nnop\nmfc0 $t0, $12', 'mfc0 $t1, $12\n')
t('mtc0_epc', 'mtc0 $t1, $14', 'mfc0 $t1, $14\n')
# Desvios.
t('beq_taken', 'beq $zero, $zero, 1f\nnop\n1:')
t('beq_not', 'beq $t0, $zero, 1f\nnop\n1:', 'li $t0, 1\n')
t('beql_taken', 'beql $zero, $zero, 1f\nnop\n1:')
t('beql_not', 'beql $t0, $zero, 1f\nnop\n1:', 'li $t0, 1\n')
t('bal', 'bal 1f\nnop\n1:')
t('j', 'j 1f\nnop\n1:')
t('jal', 'jal 1f\nnop\n1:')
t('la_only', 'la $t0, 1f\n1:')
t('la_jr', 'la $t0, 1f\njr $t0\nnop\n1:')
t('la_jalr', 'la $t0, 1f\njalr $t0\nnop\n1:')
t('beq_taken_skip', 'beq $zero, $zero, 1f\nnop\nnop\nnop\n1:')
# Multiplicacao e divisao.
for op, kind in (('mult', 0), ('multu', 0), ('dmult', 0), ('dmultu', 0), ('div', 1), ('divu', 1), ('ddiv', 1), ('ddivu', 1)):
    args = '$zero, $t0, $t1' if kind else '$t0, $t1'
    setup = 'li $t0, 1234567\nli $t1, 678\n'
    t(op + '_only', '%s %s' % (op, args), setup)
    t(op + '_mflo', '%s %s\nmflo $t2' % (op, args), setup)
    t(op + '_n2_mflo', '%s %s\nnop\nnop\nmflo $t2' % (op, args), setup)
t('mult_n8_mflo', 'mult $t0, $t1\n' + 'nop\n' * 8 + 'mflo $t2', 'li $t0, 1234567\nli $t1, 678\n')
t('mflo_only', 'mflo $t2')
t('mthi', 'mthi $t0')
t('dsll', 'dsll $t0, $t0, 1', 'li $t0, 1\n')
t('dsllv', 'dsllv $t0, $t0, $t1', 'li $t0, 1\nli $t1, 1\n')
t('daddu', 'daddu $t0, $t0, $t1', 'li $t0, 1\nli $t1, 3\n')
# FPU: cada conta sozinha (resultado sem uso), seguida de uso, e em cadeia.
S1 = ['sqrt.s', 'abs.s', 'neg.s', 'mov.s', 'cvt.d.s', 'cvt.w.s', 'trunc.w.s', 'round.w.s', 'ceil.w.s', 'floor.w.s', 'cvt.l.s', 'trunc.l.s']
D1 = ['sqrt.d', 'abs.d', 'neg.d', 'mov.d', 'cvt.s.d', 'cvt.w.d', 'trunc.w.d', 'cvt.l.d', 'trunc.l.d']
def use(op):  # copia no formato do resultado
    res = op.split('.')[1]
    return 'mov.d $f2, $f0' if res in ('d', 'l') else 'mov.s $f2, $f0'
def nm(op): return op.replace('.', '')
for op in ('add.s', 'sub.s', 'mul.s', 'div.s'):
    t(nm(op) + '_free', '%s $f0, %%3, %%4' % op)
    t(nm(op) + '_use', '%s $f0, %%3, %%4\n%s' % (op, use(op)))
    t(nm(op) + '_dep', '%s $f0, $f0, %%4' % op, 'mov.s $f0, %3\n')
for op in ('add.d', 'sub.d', 'mul.d', 'div.d'):
    t(nm(op) + '_free', '%s $f0, %%5, %%6' % op)
    t(nm(op) + '_use', '%s $f0, %%5, %%6\n%s' % (op, use(op)))
    t(nm(op) + '_dep', '%s $f0, $f0, %%6' % op, 'mov.d $f0, %5\n')
for op in S1:
    t(nm(op) + '_free', '%s $f0, %%3' % op)
    t(nm(op) + '_use', '%s $f0, %%3\n%s' % (op, use(op)))
for op in D1:
    t(nm(op) + '_free', '%s $f0, %%5' % op)
    t(nm(op) + '_use', '%s $f0, %%5\n%s' % (op, use(op)))
for op in ('cvt.s.w', 'cvt.d.w'):
    t(nm(op) + '_free', '%s $f0, $f4' % op, 'li $t0, 7\nmtc1 $t0, $f4\n')
    t(nm(op) + '_use', '%s $f0, $f4\n%s' % (op, use(op)), 'li $t0, 7\nmtc1 $t0, $f4\n')
for op in ('cvt.s.l', 'cvt.d.l'):
    t(nm(op) + '_free', '%s $f0, $f4' % op, 'li $t0, 7\ndmtc1 $t0, $f4\n')
    t(nm(op) + '_use', '%s $f0, $f4\n%s' % (op, use(op)), 'li $t0, 7\ndmtc1 $t0, $f4\n')
t('adds_mfc1', 'add.s $f0, %3, %4\nmfc1 $t0, $f0')
t('adds_swc1', 'add.s $f0, %3, %4\nswc1 $f0, 0(%2)')
t('adds_nop_use', 'add.s $f0, %3, %4\nnop\nmov.s $f2, $f0')
t('muls_adds_ind', 'mul.s $f0, %3, %4\nadd.s $f2, %3, %4')
t('muls_adds_dep', 'mul.s $f0, %3, %4\nadd.s $f2, $f0, %4')
t('c_eq_s', 'c.eq.s %3, %4')
t('c_eq_s_nop_bc1t', 'c.eq.s %3, %3\nnop\nbc1t 1f\nnop\n1:')
t('c_eq_s_nop_bc1f', 'c.eq.s %3, %3\nnop\nbc1f 1f\nnop\n1:')
t('c_eq_d', 'c.eq.d %5, %6')
t('mtc1_free', 'mtc1 $t0, $f4', 'li $t0, 7\n')
t('mtc1_use', 'mtc1 $t0, $f4\nmov.s $f2, $f4', 'li $t0, 7\n')
t('mtc1_cvt', 'mtc1 $t0, $f4\ncvt.s.w $f0, $f4', 'li $t0, 7\n')
t('dmtc1_free', 'dmtc1 $t0, $f4', 'li $t0, 7\n')
t('mfc1_free', 'mfc1 $t0, %3')
t('mfc1_use', 'mfc1 $t0, %3\naddu $t1, $t0, $t0')
t('dmfc1_free', 'dmfc1 $t0, %5')
t('cfc1', 'cfc1 $t0, $31')
t('cfc1_use', 'cfc1 $t0, $31\naddu $t1, $t0, $t0')
t('ctc1', 'ctc1 $t0, $31', 'cfc1 $t0, $31\n')

print('// Gerado por gen_cpu2.py: nao editar.')
for name, setup, body in T:
    for n in (N1, N2):
        s = lambda x: x.replace('\n', '\\n')
        print('BODY2(c2_%s_%d, %d, "%s", "%s")' % (name, n, n, s(setup), s(body)))
print('static const c2test_t c2tests[] = {')
for name, setup, body in T:
    for n in (N1, N2):
        print('    {"%s", c2_%s_%d, %d, %d},' % (name, name, n, n, body.count('\n') + 1 - body.count('1:')))
print('};')
