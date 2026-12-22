# Resumo das medidas

Gerado por `tools/analisar.py` a partir dos CSV desta pasta.

| Medida | Unidade | n | Média | Mediana | Desvio padrão | Mínimo | Máximo |
|---|---|---|---|---|---|---|---|
| boot: ate_kernel_ms | ms | 30 | 559.6 | 557.8 | 20.63 | 541.1 | 654.7 |
| boot: ate_pronto_ms | ms | 30 | 1832 | 1819 | 57.15 | 1764 | 2061 |
| boot: ram_usada_kb | KB | 30 | 8928 | 8928 | 0 | 8928 | 8928 |
| boot: mhz_estimado_no_boot | MHz | 30 | 2607 | 2614 | 34.62 | 2552 | 2687 |
| boot: kernel ate pronto | ms | 30 | 1272 | 1258 | 45.04 | 1218 | 1407 |
| antes: yield 0 | us | 150 | 1.669 | 1.439 | 0.4923 | 1.324 | 3.469 |
| antes: ping 32 | us | 150 | 77.05 | 66.27 | 43.28 | 32.95 | 339.5 |
| antes: escrita 4096 | us | 150 | 194552 | 183446 | 42566 | 168497 | 458799 |
| antes: taxa de escrita 4096 | MB/s | 150 | 0.02166 | 0.02233 | 0.002865 | 0.008928 | 0.02431 |
| antes: leitura 4096 | us | 150 | 722.1 | 650.6 | 165.2 | 589.3 | 1493 |
| antes: taxa de leitura 4096 | MB/s | 150 | 5.888 | 6.295 | 0.9735 | 2.744 | 6.95 |
| antes: escrita 65536 | us | 150 | 207773 | 196208 | 38223 | 176790 | 383685 |
| antes: taxa de escrita 65536 | MB/s | 150 | 0.3226 | 0.334 | 0.04005 | 0.1708 | 0.3707 |
| antes: leitura 65536 | us | 150 | 11547 | 10995 | 2157 | 9692 | 22205 |
| antes: taxa de leitura 65536 | MB/s | 150 | 5.809 | 5.96 | 0.7406 | 2.951 | 6.762 |
| antes: escrita 1048576 | us | 150 | 381777 | 366805 | 57310 | 336714 | 772707 |
| antes: taxa de escrita 1048576 | MB/s | 150 | 2.785 | 2.859 | 0.2697 | 1.357 | 3.114 |
| antes: leitura 1048576 | us | 150 | 181989 | 175472 | 27426 | 161054 | 364206 |
| antes: taxa de leitura 1048576 | MB/s | 150 | 5.844 | 5.976 | 0.5648 | 2.879 | 6.511 |
| antes: download 4096 | ms | 30 | 8.842 | 8.805 | 4.813 | 3.052 | 22.8 |
| antes: vazao 4096 | Mbit/s | 30 | 4.914 | 3.722 | 2.665 | 1.437 | 10.74 |
| antes: maior pausa 4096 | ms | 30 | 6.134 | 5.836 | 3.83 | 2.122 | 19.97 |
| antes: repetidos 4096 | segmentos | 30 | 0 | 0 | 0 | 0 | 0 |
| antes: download 65536 | ms | 30 | 14.82 | 13.37 | 7.381 | 4.128 | 33.13 |
| antes: vazao 65536 | Mbit/s | 30 | 45.86 | 39.58 | 27.1 | 15.83 | 127 |
| antes: maior pausa 65536 | ms | 30 | 6.76 | 6.493 | 4.48 | 1.803 | 24.01 |
| antes: repetidos 65536 | segmentos | 30 | 0 | 0 | 0 | 0 | 0 |
| antes: download 204800 | ms | 30 | 1317 | 1283 | 192.9 | 1070 | 2065 |
| antes: vazao 204800 | Mbit/s | 30 | 1.265 | 1.277 | 0.1557 | 0.7935 | 1.532 |
| antes: maior pausa 204800 | ms | 30 | 1279 | 1238 | 192 | 1049 | 2021 |
| antes: repetidos 204800 | segmentos | 30 | 44.97 | 45 | 0.1826 | 44 | 45 |
| antes: download 500000 | ms | 30 | 1413 | 1424 | 344.4 | 1123 | 3033 |
| antes: vazao 500000 | Mbit/s | 30 | 2.931 | 2.81 | 0.4626 | 1.319 | 3.561 |
| antes: maior pausa 500000 | ms | 30 | 1337 | 1331 | 345.1 | 1042 | 2978 |
| antes: repetidos 500000 | segmentos | 30 | 45 | 45 | 0 | 45 | 45 |
| depois: yield 0 | us | 150 | 1.719 | 1.437 | 0.6516 | 1.3 | 5.175 |
| depois: yield 1 | us | 150 | 1.842 | 1.623 | 0.5075 | 1.476 | 3.501 |
| depois: yield 2 | us | 150 | 2.046 | 1.639 | 0.6835 | 1.463 | 4.224 |
| depois: yield 4 | us | 150 | 1.885 | 1.622 | 0.6289 | 1.486 | 5.249 |
| depois: yield 8 | us | 150 | 1.983 | 1.65 | 0.6782 | 1.506 | 5.448 |
| depois: yield 16 | us | 150 | 2.231 | 1.823 | 0.7027 | 1.551 | 3.501 |
| depois: yield 24 | us | 150 | 2.009 | 1.718 | 0.6704 | 1.587 | 4.983 |
| depois: ping 32 | us | 150 | 128 | 93.82 | 96.86 | 36.38 | 509.6 |
| depois: escrita 4096 | us | 150 | 2041 | 1530 | 1644 | 953.8 | 16002 |
| depois: taxa de escrita 4096 | MB/s | 150 | 2.537 | 2.677 | 0.9493 | 0.256 | 4.294 |
| depois: leitura 4096 | us | 150 | 1042 | 904.6 | 425.4 | 615.7 | 2981 |
| depois: taxa de leitura 4096 | MB/s | 150 | 4.474 | 4.528 | 1.45 | 1.374 | 6.653 |
| depois: escrita 65536 | us | 150 | 13117 | 12364 | 2417 | 10998 | 29984 |
| depois: taxa de escrita 65536 | MB/s | 150 | 5.107 | 5.3 | 0.6358 | 2.186 | 5.959 |
| depois: leitura 65536 | us | 150 | 12174 | 11460 | 2229 | 10172 | 25705 |
| depois: taxa de leitura 65536 | MB/s | 150 | 5.508 | 5.719 | 0.7145 | 2.55 | 6.443 |
| depois: escrita 1048576 | us | 150 | 195873 | 187094 | 26633 | 176342 | 387243 |
| depois: taxa de escrita 1048576 | MB/s | 150 | 5.423 | 5.605 | 0.5294 | 2.708 | 5.946 |
| depois: leitura 1048576 | us | 150 | 189163 | 178575 | 28063 | 168127 | 338146 |
| depois: taxa de leitura 1048576 | MB/s | 150 | 5.631 | 5.872 | 0.6058 | 3.101 | 6.237 |
| depois: download 4096 | ms | 30 | 3.301 | 2.893 | 2.252 | 1.938 | 13.83 |
| depois: vazao 4096 | Mbit/s | 30 | 11.82 | 11.33 | 3.559 | 2.369 | 16.91 |
| depois: maior pausa 4096 | ms | 30 | 2.937 | 2.479 | 2.175 | 1.768 | 13.32 |
| depois: repetidos 4096 | segmentos | 30 | 0 | 0 | 0 | 0 | 0 |
| depois: download 65536 | ms | 30 | 7.824 | 6.899 | 3.603 | 3.414 | 16.6 |
| depois: vazao 65536 | Mbit/s | 30 | 81.76 | 76.8 | 36.17 | 31.58 | 153.6 |
| depois: maior pausa 65536 | ms | 30 | 2.904 | 2.506 | 1.162 | 1.653 | 5.686 |
| depois: repetidos 65536 | segmentos | 30 | 0 | 0 | 0 | 0 | 0 |
| depois: download 204800 | ms | 30 | 20.62 | 18.96 | 6.358 | 10.76 | 31.59 |
| depois: vazao 204800 | Mbit/s | 30 | 87.38 | 86.44 | 28.28 | 51.86 | 152.3 |
| depois: maior pausa 204800 | ms | 30 | 4.752 | 4.047 | 2.146 | 2.079 | 11.08 |
| depois: repetidos 204800 | segmentos | 30 | 0 | 0 | 0 | 0 | 0 |
| depois: download 500000 | ms | 30 | 44.18 | 40.04 | 18.75 | 20.2 | 85.7 |
| depois: vazao 500000 | Mbit/s | 30 | 108.5 | 99.91 | 47.66 | 46.67 | 198 |
| depois: maior pausa 500000 | ms | 30 | 5.273 | 4.175 | 3.03 | 1.935 | 13.19 |
| depois: repetidos 500000 | segmentos | 30 | 0 | 0 | 0 | 0 | 0 |
| compilacao completa | s | 30 | 22.42 | 22.47 | 1.83 | 19.62 | 25.33 |
| tamanho do kernel | bytes | 30 | 432468 | 432468 | 0 | 432468 | 432468 |

## cortes_antes

| versao | execucao | cortes | cortes_ruins | perdas | perdas_ruins | erros | confere |
|---|---|---|---|---|---|---|---|
| antes | 1 | 88682 | 12295 | 222 | 18 | conteudo invalido: g1 (1048576 bytes); conteudo invalido: demo.txt (231 bytes); conteudo invalido: demo.txt (4 bytes); alterado: scripts/teste.txt; conteudo invalido: scripts/teste.txt (186 bytes); alterado: dados.bin; conteudo invalido: dados.bin (1048576 bytes); sobrepostos: dados.bin e g1; conteudo invalido: docs/manual.txt (208 bytes) | True |
| antes | 2 | 65560 | 22723 | 132 | 52 | alterado: dados.bin; conteudo invalido: dados.bin (1048576 bytes); conteudo invalido: g1 (1048576 bytes); conteudo invalido: demo.txt (231 bytes); alterado: scripts/teste.txt; conteudo invalido: scripts/teste.txt (186 bytes); conteudo invalido: manuais/manual.txt (208 bytes); sobrepostos: dados.bin e g1; conteudo invalido: demo.txt (4 bytes) | True |
| antes | 3 | 73702 | 18459 | 162 | 34 | alterado: dados.bin; conteudo invalido: dados.bin (1048576 bytes); conteudo invalido: g1 (1048576 bytes); conteudo invalido: demo.txt (231 bytes); conteudo invalido: demo.txt (4 bytes); alterado: scripts/teste.txt; conteudo invalido: scripts/teste.txt (186 bytes); sobrepostos: dados.bin e g1 | True |
| antes | 4 | 57341 | 13970 | 132 | 25 | alterado: dados.bin; conteudo invalido: dados.bin (1048576 bytes); conteudo invalido: bench.tmp (64 bytes); conteudo invalido: g1 (1048576 bytes); conteudo invalido: demo.txt (231 bytes); conteudo invalido: demo.txt (4 bytes); alterado: scripts/teste.txt; conteudo invalido: scripts/teste.txt (186 bytes) | True |
| antes | 5 | 53292 | 22585 | 102 | 39 | alterado: dados.bin; conteudo invalido: dados.bin (1048576 bytes); conteudo invalido: bench.tmp (64 bytes); conteudo invalido: g1 (1048576 bytes); conteudo invalido: demo.txt (231 bytes); conteudo invalido: demo.txt (4 bytes); alterado: scripts/teste.txt; conteudo invalido: scripts/teste.txt (186 bytes); conteudo invalido: docs/manual.txt (208 bytes); sobrepostos: dados.bin e g1 | True |

## cortes_depois

| versao | execucao | cortes | cortes_ruins | perdas | perdas_ruins | erros | confere |
|---|---|---|---|---|---|---|---|
| depois | 1 | 2153 | 0 | 414 | 0 |  | True |
| depois | 2 | 2153 | 0 | 414 | 0 |  | True |
| depois | 3 | 2153 | 0 | 414 | 0 |  | True |
| depois | 4 | 2153 | 0 | 414 | 0 |  | True |
| depois | 5 | 2153 | 0 | 414 | 0 |  | True |

## estabilidade_depois

| versao | maquinas | minutos | operacao | execucoes | falhas |
|---|---|---|---|---|---|
| depois | 4 | 30.0 | acesso inválido no anel 3 | 335 | 0 |
| depois | 4 | 30.0 | atualização de data | 325 | 0 |
| depois | 4 | 30.0 | criação de thread | 323 | 0 |
| depois | 4 | 30.0 | cópia de 1 MB | 320 | 0 |
| depois | 4 | 30.0 | download de 64 KB | 314 | 0 |
| depois | 4 | 30.0 | gravação de arquivo | 321 | 0 |
| depois | 4 | 30.0 | instrução privilegiada no anel 3 | 328 | 0 |
| depois | 4 | 30.0 | ping | 330 | 0 |
| depois | 4 | 30.0 | processo no anel 3 | 308 | 0 |
| depois | 4 | 30.0 | trocas de tarefa | 317 | 0 |

## linhas_depois

| subsistema | linhas |
|---|---|
| Inicializacao | 741 |
| Processador e interrupcoes | 1097 |
| Memoria | 923 |
| Tarefas e chamadas de sistema | 757 |
| Sistema de arquivos | 1206 |
| Drivers | 4365 |
| Rede e TLS | 4166 |
| Interface grafica e navegador | 5628 |
| Biblioteca C e shell | 4364 |
| Aplicacoes, busca e instalador | 4891 |
