#!/usr/bin/env python3
"""Gera s_cpu5_tests.inc (lote 10): sobras do modelo de barramento. Leituras
seguidas de DMEM e RDRAM com intervalos de 0 a 16, pares com o cartucho e
acessos de 64 bits a RDRAM sem cache. Uso: gen_cpu5.py > s_cpu5_tests.inc"""
N1, N2 = 16, 80
T = []
def li(reg, a): return 'li %s, 0x%08X' % (reg, a)
# %2 = RDRAM sem cache, %3 = DMEM; $t4 VI_V_CURRENT, $t5 MI_INTR, $t6 SP_STATUS, $t7 cartucho.
A = {'rvi': 'lw $t0, 0($t4)', 'rmi': 'lw $t0, 0($t5)', 'wvi': 'sw $zero, 0($t4)', 'rcart': 'lw $t0, 0($t7)',
     'ulw': 'lw $t0, 0(%2)', 'usw': 'sw $zero, 64(%2)', 'dlw': 'lw $t0, 0(%3)', 'dsw': 'sw $zero, 64(%3)',
     'uld': 'ld $t0, 0(%2)', 'usd': 'sd $zero, 64(%2)', 'ulh': 'lhu $t0, 2(%2)', 'usb': 'sb $zero, 67(%2)'}
PRE = '\n'.join([li('$t4', 0xA4400010), li('$t5', 0xA4300008), li('$t6', 0xA4040010), li('$t7', 0xB0000000)])
for a, b in (('dlw', 'ulw'), ('ulw', 'dlw'), ('dlw', 'dlw'), ('ulw', 'ulw'), ('dlw', 'rvi'), ('rvi', 'ulw'), ('rmi', 'ulw'), ('dlw', 'rmi')):
    for k in range(0, 17):
        T.append(('%s_n%d_%s' % (a, k, b), PRE, A[a] + '\n' + 'nop\n' * k + A[b]))
for a, b in (('rcart', 'ulw'), ('ulw', 'rcart'), ('rcart', 'dlw'), ('dlw', 'rcart'), ('rcart', 'rvi'), ('rvi', 'rcart'), ('usw', 'rcart'),
             ('rcart', 'usw'), ('dsw', 'rcart'), ('rcart', 'dsw'), ('rcart', 'rcart')):
    for k in (0, 1, 2, 3, 4, 6, 8):
        T.append(('%s_n%d_%s' % (a, k, b), PRE, A[a] + '\n' + 'nop\n' * k + A[b]))
for a, b in (('uld', 'uld'), ('usd', 'usd'), ('uld', 'ulw'), ('ulw', 'uld'), ('usd', 'ulw'), ('usd', 'uld'), ('usw', 'uld'), ('ulh', 'ulh'),
             ('usb', 'usb'), ('usb', 'ulw'), ('uld', 'dlw'), ('dlw', 'uld')):
    for k in (0, 1, 2, 3, 4, 6, 8):
        T.append(('%s_n%d_%s' % (a, k, b), PRE, A[a] + '\n' + 'nop\n' * k + A[b]))
for a in A:
    T.append((a, PRE, A[a]))
    T.append((a + '_x3', PRE, '\n'.join([A[a]] * 3)))
for k in (1, 4, 8, 12):
    T.append(('nop%d' % k, 'nop', '\n'.join(['nop'] * k)))
s = lambda x: x.replace('\n', '\\n')
print('// Gerado por gen_cpu5.py: nao editar.')
for name, pre, body in T:
    for n in (N1, N2):
        print('BODY5(c5_%s_%d, %d, "%s", "%s")' % (name, n, n, s(pre), s(body)))
print('static const c5test_t c5tests[] = {')
for name, pre, body in T:
    for n in (N1, N2):
        print('    {"%s", c5_%s_%d, %d, %d},' % (name, name, n, n, body.count('\n') + 1))
print('};')
