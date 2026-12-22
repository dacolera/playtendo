# rdptime

ROM de teste que mede no console o tempo do RDP pelos contadores do DPC.
Explicacao, resultados e modelo em docs/pandora_rdp_timing.md.

Compilar (libdragon, branch preview, toolchain do pacote
gcc-toolchain-mips64 das releases da libdragon):

```
export N64_INST=/caminho/da/libdragon
make
```

No console, a ROM mostra a tabela na tela e grava `rdptime.csv` na raiz do
cartao SD do flashcart quando a libdragon consegue (EverDrive, SC64, 64drive).
