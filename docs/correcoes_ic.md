# Correções do migOS para a iniciação científica

Defeitos que comprometeriam os experimentos do artigo, com causa, correção e medidas antes e depois. Branch `correcoes-ic`, dezembro de 2026.

## Resumo

| | Defeito | Causa | Arquivos alterados | Teste | Antes | Depois |
|---|---|---|---|---|---|---|
| A | Threads de kernel nunca executam | O `iret` de Ring 0 para Ring 0 não desempilha `useresp` e `ss`; o quadro inicial tinha 8 bytes a mais e o ponto de entrada era lido como nulo | `kernel/task/task.c` | `spawn w1` e `ps` repetido | Some do `ps` em menos de 0,5 s | Termina sozinha em 6,4 s (7,4 s com `nice 1`) |
| B | Tarefas de prioridade 1 e 2 nunca rodam | O escalonador sempre escolhia a maior prioridade, e o shell (3) está sempre pronto | `kernel/task/task.c`, `include/kernel/task.h` | Antes: `ring3` com `nice 1`. Depois: `bench hog`, com duas threads que ocupam a CPU, prioridades 1 e 5 | Parada em READY, com 3 ticks em duas leituras com 5 s de intervalo | Em 13 s, 48 ticks para a prioridade 1 e 980 para a 5; `ps` responde em até 0,52 s |
| C | Pânico com mais de 512 MB de RAM | O PMM entregava memória acima dos 512 MB que o VMM mapeia | `kernel/memory/pmm.c`, `kernel/memory/vmm.c`, `include/kernel/pmm.h`, `kernel/kernel.c`, `shell/shell.c` | `bench mem` com `-m 1024M`: blocos de 16 MB até `kmalloc` devolver NULL | Page fault em `0x2088828C` ao usar o 32º bloco | NULL após 31 blocos (496 MB), sem pânico |
| D | Cada gravação reescreve todos os arquivos | A sincronização compactava e regravava o disco inteiro | `kernel/fs/migfs.c`, `include/fs/migfs.h` | `bench fs`: 30 gravações de 64 bytes | 244 a 283 ms por gravação com um arquivo de 1 MB; 3 a 5 ms sem ele | 0,5 a 2,1 ms, com ou sem o arquivo de 1 MB |
| E | Disco cheio perde dados em silêncio | O erro de gravação era ignorado, e o espaço livre não era conferido | `kernel/fs/migfs.c`, `kernel/drivers/disk/ata.c`, `shell/shell.c`, `shell/cmd_hw.c`, `kernel/gui/gui.c`, `kernel/installer/setup.c`, `kernel/emulator/gameboy.c` | 16 cópias de 1 MB em um disco de 16 MB, e reinício | Todas dizem "sucesso"; só 22 dos 25 arquivos chegam ao disco | 14 cópias corretas e 2 erros "Disco cheio"; arquivos antigos intactos |
| F | Desligar durante uma gravação corrompe outros arquivos | A compactação movia os vizinhos antes de atualizar a tabela | `kernel/fs/migfs.c` | Encerrar o QEMU no meio da operação, e conferir o disco após cada escrita registrada | 6 de 12 cortes corromperam outros arquivos | Nenhum problema em 40 cortes, nem em 2.153 pontos de corte e 414 perdas de escrita simuladas |
| G | Downloads param mais de 1 s | A janela de 64 KB chega de uma vez, e o anel de 32 descritores não a comporta; com 4 vagas fora de ordem, o resto também se perdia | `kernel/drivers/net/e1000.c`, `include/drivers/e1000.h`, `kernel/arch/i386/isr_asm.asm`, `kernel/net/net.c`, `kernel/net/tcp.c` | 10 downloads de 200 KB de um servidor HTTP local, com captura de pacotes | 1,10 a 1,51 s por download; maior pausa de 1.482 ms; 45 segmentos repetidos | 0,01 a 0,06 s; maior pausa de 42 ms; nenhum repetido |

O comando `bench` (`kernel/bench.c`) foi criado para estas medidas. O formato do MIGFS em disco não mudou.

## Condições das medidas

- QEMU 11.1.0 (`qemu-system-i386`, emulação TCG, sem aceleração), em Windows 11 com processador Intel Core i5-13420H.
- 256 MB de RAM, salvo indicação. Placa e1000 (82540EM), rede `user` do QEMU e disco IDE.
- Nada foi medido em um computador real.
- **Relógio:** no Windows, sem o áudio `dsound` ligado ao alto-falante, o QEMU entrega cerca de 65 ticks por segundo em vez de 100. O `build.ps1` e o `tools/qemu_teste.py` já usam essa opção. Medidas feitas sem ela têm o tempo distorcido em cerca de 1,5 vez.
- **Gravação (D):** os valores mudam com a máquina hospedeira e com o modo do disco (`snapshot` ou cópia gravável). Compare apenas medidas feitas na mesma máquina. O `bench fs` converte ciclos em tempo com a frequência estimada no boot, que já errou 57% com o hospedeiro ocupado. As medidas do artigo (`tools/experimentos.py`) calibram por 1 s e não têm esse problema.

## Como repetir

Requer Python 3 e o QEMU em `C:\Program Files\qemu` (ou o caminho na variável `QEMU`). Primeiro, compile com `.\build.ps1 -NoRun -DirectBoot`. Depois:

| Comando | Conteúdo | Duração |
|---|---|---|
| `python tools/teste_fase1.py` | A, B e C, e a taxa do relógio | 40 s |
| `python tools/teste_fase2.py` | D, E e F, falhas de disco simuladas, cortes e instalação | 2 min |
| `python tools/teste_fase3.py` | G, downloads com carga e rede básica (precisa de internet) | 50 s |
| `python tools/teste_fase3.py variantes` | Tabela "Efeito de cada mudança na rede" | 5 min |

- Para rodar só um caso, passe o nome: `python tools/teste_fase2.py cortes_exaustivos`. `--help` lista todos.
- Para medir outra versão do kernel, use `--img caminho\migOS.img`. Foi assim que os testes foram conferidos contra o código anterior às correções.
- Os testes não alteram a `migOS.img` nem o `build\hd_destino.img`: usam cópias em `build\testes`.
- Feche outros programas pesados antes de medir tempos. Os avisos da GUI foram conferidos à mão e não fazem parte dos testes.

## Efeito de cada mudança na rede

Cada linha é uma compilação separada do kernel, com 10 downloads de 200 KB. Em todas, o arquivo gravado em disco foi conferido byte a byte.

| Versão | Tempo mediano | Maior pausa | Repetidos por download |
|---|---|---|---|
| Só a interrupção de recepção | 1,293 s | 1.475 ms | 29 |
| Só 48 vagas fora de ordem | 1,294 s | 1.491 ms | 22 |
| Só o anel de 256 descritores | 0,026 s | 17 ms | 0 |
| Tudo, sem a interrupção | 0,021 s | 8 ms | 0 |
| Tudo, sem o aviso de janela livre | 14,772 s | 5.108 ms | 0 |
| **Tudo** | 0,045 s | 42 ms | 0 |

As três versões com "só" uma mudança já incluem o aviso de janela livre, e nelas o `net_poll` trata até um anel inteiro por chamada.

- **O anel maior é o que elimina a pausa.** A interrupção sozinha não resolve, porque a rajada chega antes de o kernel conseguir reagir.
- **O aviso de janela livre é indispensável com o anel maior.** Sem ele, a janela chega a zero e o servidor fica parado.
- **A interrupção não mostrou ganho consistente no QEMU.** Com 200 KB, o tempo máximo foi menor com ela em uma rodada (25,7 contra 44,4 ms) e maior em outra (42 contra 34 ms); com 300 bytes, 4,7 contra 9,3 ms e depois 12 contra 7 ms. As medianas variam entre rodadas mais do que entre as duas versões. Em uma placa real o efeito pode ser diferente e não foi medido.

Com o `bench hog` ocupando a CPU, a mediana foi de 0,019 s e a maior pausa, de 223 ms: a espera é pela vez do shell no escalonador, não pela rede.

## Outros defeitos encontrados e corrigidos

| Defeito | Correção |
|---|---|
| Iniciado pelo pendrive em um PC cujo disco não tem MIGFS, o migOS gravava nesse disco já no boot (22 setores, a partir do 1025) | O disco não é alterado; os arquivos ficam só na RAM, com aviso |
| O driver ATA não conferia o status após o último setor, e uma falha de gravação passava por sucesso | O erro é detectado e devolvido |
| Uma falha de leitura do superbloco ou da tabela levava o migOS a formatar o disco | O disco não é alterado |
| Um arquivo que não pudesse ser carregado era apagado do disco na gravação seguinte | A entrada e os setores são preservados, com aviso no boot |
| O driver ATA desistia após cerca de 0,1 s de espera. Com um disco sem defeito, mas limitado a 5 gravações por segundo, ele declarava "Falha no disco", e o arquivo que estava sendo gravado podia ficar com conteúdo errado | O driver espera alguns segundos antes de desistir (caso `disco_lento` de `tools/teste_fase2.py`) |

Os cinco foram reproduzidos antes da correção e testados depois dela, com falhas ou lentidão simuladas no QEMU.

## Limitações conhecidas

- O PMM gerencia até 512 MB. O boot e o `meminfo` mostram também a RAM detectada, contada só até 4 GB.
- O shell parado consome sua fatia de tempo inteira: cerca de 20% da CPU durante o `bench hog`.
- O heap não devolve memória ao PMM. Para medir memória depois do `bench mem`, reinicie.
- O MIGFS não compacta: com o espaço livre fragmentado, um arquivo grande pode ser recusado.
- Com o disco cheio, um arquivo regravado no mesmo lugar pode ser perdido em um corte de energia; os demais não são afetados.
- Em discos SATA (AHCI), o driver não força a gravação do cache, e esse caminho não foi testado.
- O migSearch e os favoritos do navegador apagam o arquivo antes de regravar, e podem perdê-lo com o disco cheio.
- Alguns servidores HTTPS recusam a conexão (`TLS Alert 2/40`, visto em www.wikipedia.org). Já ocorria antes destas correções.
- A janela TCP é de no máximo 64 KB, o que limita a velocidade com servidores distantes.
