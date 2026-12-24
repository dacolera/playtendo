#!/usr/bin/env python3
"""Gera s_cpu3_tests.inc: pares de acessos sem cache (RDRAM e DMEM) com 0 a 8
instrucoes de intervalo, em dois tamanhos (N1 e N2 repeticoes) como no
gen_cpu2.py. Uso: gen_cpu3.py > s_cpu3_tests.inc"""
N1, N2 = 16, 80
GAPS = (0, 1, 2, 3, 4, 5, 6, 8)
T = []  # (nome, corpo)
# Operandos: %2 = RDRAM sem cache, %3 = DMEM.
OPS = {
    'ulw': 'lw $t0, 0(%2)', 'usw': 'sw $zero, 64(%2)', 'uld': 'ld $t0, 0(%2)', 'usd': 'sd $zero, 64(%2)',
    'ulbu': 'lbu $t0, 0(%2)', 'usb': 'sb $zero, 64(%2)',
    'dlw': 'lw $t0, 0(%3)', 'dsw': 'sw $zero, 64(%3)', 'dld': 'ld $t0, 0(%3)', 'dsd': 'sd $zero, 64(%3)',
}
# Acessos de 64 bits a DMEM ficam por ultimo (RISKY): no console a bateria
# parou nos primeiros testes quando eles vinham na frente.
RISKY = ('dld', 'dsd')
for op in OPS:
    if op not in RISKY: T.append((op, OPS[op]))
PAIRS = (('usw', 'ulw'), ('usw', 'usw'), ('ulw', 'usw'), ('ulw', 'ulw'), ('usd', 'uld'), ('usd', 'usd'), ('uld', 'uld'),
         ('usw', 'uld'), ('usd', 'ulw'), ('dsw', 'dsw'), ('dsw', 'dlw'), ('dlw', 'dlw'), ('dlw', 'dsw'), ('dsd', 'dsd'),
         ('dsw', 'ulw'), ('usw', 'dlw'), ('dsw', 'usw'), ('usw', 'dsw'))
for a, b in PAIRS:
    if a in RISKY or b in RISKY: continue
    for k in GAPS:
        T.append(('%s_n%d_%s' % (a, k, b), OPS[a] + '\n' + 'nop\n' * k + OPS[b]))
# Intervalos longos depois de uma escrita: no console (cpuvit, execucao 30) a
# escrita nao segura a CPU, mas o acesso seguinte espera o barramento
# (10,3 ciclos depois de uma escrita na DMEM, 16,5 na RDRAM).
for a, b in (('usw', 'usw'), ('usw', 'ulw'), ('dsw', 'dsw'), ('dsw', 'dlw')):
    for k in (10, 12, 16, 20):
        T.append(('%s_n%d_%s' % (a, k, b), OPS[a] + '\n' + 'nop\n' * k + OPS[b]))
# So o intervalo (base para tirar o custo dos nops).
for k in (1, 4, 8):
    T.append(('nop%d' % k, '\n'.join(['nop'] * k)))

NSAFE = len(T)
for op in RISKY:
    T.append((op, OPS[op]))
for k in (0, 4):
    T.append(('dsd_n%d_dsd' % k, OPS['dsd'] + '\n' + 'nop\n' * k + OPS['dsd']))

print('// Gerado por gen_cpu3.py: nao editar.')
s = lambda x: x.replace('\n', '\\n')
for name, body in T:
    for n in (N1, N2):
        print('BODY3(c3_%s_%d, %d, "%s")' % (name, n, n, s(body)))
print('static const c3test_t c3tests[] = {')
for name, body in T:
    for n in (N1, N2):
        print('    {"%s", c3_%s_%d, %d, %d},' % (name, name, n, n, body.count('\n') + 1))
print('};')
print('#define C3_SAFE %d' % (NSAFE * 2))
