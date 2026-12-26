#!/usr/bin/env python3
"""Gera s_cpu4_tests.inc (lote 9): custo da FPU por classe de operando,
acessos a registros do RCP, PIF e cartucho, leituras seguidas com intervalos
finos, e os lacos com tempo acesso a acesso (TR2). Uso: gen_cpu4.py > s_cpu4_tests.inc"""
N1, N2 = 16, 80
T = []      # (nome, preparo, corpo)
RISKY = []  # idem, por ultimo e com diario no cartao antes de cada um
# Operandos: %2 = RDRAM sem cache, %3 = DMEM, %4 = tabela (ver fptab_t em s_batch9.c).
# Tabela: doubles em 8*i, floats em 128 + 4*i, inteiros de 32 bits em 192 + 4*i, de 64 em 224 + 8*i.
V = ['z', 'one', 'two', 'three', 'seven', 'x15', 'x125', 'pi', 'e', 'nz', 'half', 'big', 'inf', 'nan', 'den', 'third']
def ld(fmt, reg, v):
    i = V.index(v)
    return 'ldc1 $f%d, %d(%%4)' % (reg, 8 * i) if fmt == 'd' else 'lwc1 $f%d, %d(%%4)' % (reg, 128 + 4 * i)
PAIRS = [('z', 'one'), ('one', 'z'), ('z', 'z'), ('one', 'one'), ('one', 'two'), ('two', 'two'), ('one', 'three'), ('three', 'one'),
         ('x15', 'x125'), ('three', 'seven'), ('pi', 'e'), ('nz', 'one'), ('half', 'two'), ('pi', 'z'), ('z', 'pi')]
RPAIRS = [('inf', 'one'), ('one', 'inf'), ('big', 'big'), ('nan', 'one'), ('den', 'one'), ('one', 'den')]
for fmt in 'sd':
    for op in ('add', 'sub', 'mul', 'div'):
        for a, b in PAIRS + RPAIRS:
            t = ('f_%s%s_%s_%s' % (op, fmt, a, b), ld(fmt, 12, a) + '\n' + ld(fmt, 14, b), '%s.%s $f0, $f12, $f14' % (op, fmt))
            risky = (a, b) in RPAIRS or (op == 'div' and b == 'z')
            (RISKY if risky else T).append(t)
        # Como no teste de tempo do PeterLemon: o resultado volta a ser operando.
        T.append(('f_%s%s_chain_z_one' % (op, fmt), ld(fmt, 0, 'z') + '\n' + ld(fmt, 14, 'one'), '%s.%s $f0, $f0, $f14' % (op, fmt)))
UN = [('sqrt', 's', 's'), ('sqrt', 'd', 'd'), ('cvt.d', 's', 's'), ('cvt.s', 'd', 'd'), ('cvt.w', 's', 's'), ('cvt.w', 'd', 'd'),
      ('cvt.l', 'd', 'd'), ('trunc.w', 'd', 'd'), ('abs', 'd', 'd'), ('neg', 's', 's')]
for op, fmt, src in UN:
    for a in ('z', 'one', 'two', 'three', 'x15', 'pi', 'nz'):
        T.append(('f_%s%s_%s' % (op.replace('.', ''), fmt, a), ld(src, 12, a), '%s.%s $f0, $f12' % (op, fmt)))
    for a in ('inf', 'nan', 'den'):
        RISKY.append(('f_%s%s_%s' % (op.replace('.', ''), fmt, a), ld(src, 12, a), '%s.%s $f0, $f12' % (op, fmt)))
INTS = ['i0', 'i1', 'i7', 'ibig', 'ineg']
for op, src in (('cvt.s.w', 'w'), ('cvt.d.w', 'w'), ('cvt.s.l', 'l'), ('cvt.d.l', 'l')):
    for k, a in enumerate(INTS):
        pre = 'lwc1 $f12, %d(%%4)' % (192 + 4 * k) if src == 'w' else 'ldc1 $f12, %d(%%4)' % (224 + 8 * k)
        T.append(('f_%s_%s' % (op.replace('.', ''), a), pre, '%s $f0, $f12' % op))

# Registros do RCP, PIF e cartucho: $t4 e $t5 trazem os enderecos.
REGS = {'vicur': 0xA4400010, 'miintr': 0xA4300008, 'aistat': 0xA450000C, 'pistat': 0xA4600010, 'sistat': 0xA4800018,
        'spstat': 0xA4040010, 'dpcstat': 0xA410000C, 'risel': 0xA470000C, 'pifram': 0xBFC007E4, 'pifrom': 0xBFC00000,
        'cart': 0xB0000000, 'cartfar': 0xB0100000}
WREGS = {'vicur': 0xA4400010, 'mimask': 0xA430000C, 'aistat': 0xA450000C, 'pistat': 0xA4600010, 'sistat': 0xA4800018,
         'spstat': 0xA4040010, 'dpcstat': 0xA410000C}
def li(reg, a): return 'li %s, 0x%08X' % (reg, a)
for n, a in REGS.items(): T.append(('r_' + n, li('$t4', a), 'lw $t0, 0($t4)'))
for n, a in WREGS.items(): T.append(('w_' + n, li('$t4', a), 'sw $zero, 0($t4)'))
A = {'rvi': 'lw $t0, 0($t4)', 'rmi': 'lw $t0, 0($t5)', 'wvi': 'sw $zero, 0($t4)', 'wsp': 'sw $zero, 0($t6)', 'rcart': 'lw $t0, 0($t7)',
     'ulw': 'lw $t0, 0(%2)', 'usw': 'sw $zero, 64(%2)', 'dlw': 'lw $t0, 0(%3)', 'dsw': 'sw $zero, 64(%3)'}
PRE = '\n'.join([li('$t4', 0xA4400010), li('$t5', 0xA4300008), li('$t6', 0xA4040010), li('$t7', 0xB0000000)])
for a, b in (('rvi', 'rvi'), ('rvi', 'rmi'), ('wvi', 'wvi'), ('wsp', 'wsp'), ('usw', 'rvi'), ('wvi', 'ulw'), ('rvi', 'usw'),
             ('dsw', 'rvi'), ('rcart', 'rcart'), ('rvi', 'dlw'), ('wvi', 'usw'), ('usw', 'wvi')):
    for k in (0, 1, 2, 4, 8):
        T.append(('%s_n%d_%s' % (a, k, b), PRE, A[a] + '\n' + 'nop\n' * k + A[b]))
# Leituras seguidas com os intervalos que faltaram no cpu3 (o console sobe em degraus de 3 ciclos).
for a, b, gaps in (('ulw', 'ulw', range(0, 13)), ('dlw', 'dlw', range(0, 13)), ('ulw', 'dlw', range(0, 9)), ('dlw', 'ulw', range(0, 9))):
    for k in gaps:
        T.append(('%s_n%d_%s' % (a, k, b), PRE, A[a] + '\n' + 'nop\n' * k + A[b]))
for a in ('ulw', 'dlw', 'rvi'):
    T.append(('%s_x3' % a, PRE, '\n'.join([A[a]] * 3)))
for k in (1, 4, 8, 12):
    T.append(('nop%d' % k, 'nop', '\n'.join(['nop'] * k)))

# TR2: tempo de cada volta (COUNT gravado em memoria com cache).
TR = []
for a, b, gaps in (('ulw', 'ulw', list(range(0, 9)) + [10, 12]), ('dlw', 'dlw', range(0, 9)), ('rvi', 'rvi', range(0, 9)),
                   ('ulw', 'dlw', (0, 2, 4)), ('usw', 'usw', (0, 4)), ('usw', 'ulw', (0, 4))):
    for k in gaps:
        TR.append(('%s_n%d_%s' % (a, k, b), A[a] + '\n' + 'nop\n' * k + A[b]))
for a in ('ulw', 'dlw', 'rvi', 'usw', 'dsw'):
    TR.append((a, A[a]))
# Fila de escritas contra a rajada do VI (suite wq).
WQ = [('dsw', ['dsw']), ('usw', ['usw']), ('dsw_usw', ['dsw', 'usw']), ('usw_dsw', ['usw', 'dsw']), ('usw_usw', ['usw', 'usw']),
      ('dsw_dsw_usw', ['dsw', 'dsw', 'usw']), ('usw_x4', ['usw'] * 4), ('dsw_x3', ['dsw'] * 3), ('ulw_dsw', ['ulw', 'dsw']),
      ('dlw', ['dlw']), ('rvi', ['rvi'])]

s = lambda x: x.replace('\n', '\\n')
print('// Gerado por gen_cpu4.py: nao editar.')
for name, pre, body in T + RISKY:
    for n in (N1, N2):
        print('BODY4(c4_%s_%d, %d, "%s", "%s")' % (name, n, n, s(pre), s(body)))
print('static const c3test_t c4tests[] = {')
for name, pre, body in T + RISKY:
    for n in (N1, N2):
        print('    {"%s", c4_%s_%d, %d, %d},' % (name, name, n, n, body.count('\n') + 1))
print('};')
print('#define C4_SAFE %d' % (len(T) * 2))
for name, body in TR: print('TR2(t2_%s, "%s")' % (name, s(body)))
for name, ops in WQ: print('TR2(wq_%s, "%s")' % (name, s('\n'.join(A[o] for o in ops))))
print('static const tr2test_t tr2tests[] = {' + ', '.join('{"%s", t2_%s}' % (n, n) for n, _ in TR) + '};')
print('static const tr2test_t wqtests[] = {' + ', '.join('{"%s", wq_%s}' % (n, n) for n, _ in WQ) + '};')
