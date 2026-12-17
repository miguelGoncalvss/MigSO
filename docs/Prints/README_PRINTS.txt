================================================================================
  migOS v0.6 - CATALOGO DE CAPTURAS DE TELA (docs/Prints/)
  Resolucao Nativa: 1920x1080 @ 32-bit True Color [16:9 Widescreen] (VBE+EDID+WC)
  Fluxo documentado: .\build.ps1 -InstallTest -> Instalacao -> Boot HD -> GUI
================================================================================

PARTE 1 - INSTALADOR GRAFICO "migOS Setup" (.\build.ps1 -InstallTest)
--------------------------------------------------------------------------------
01_setup_boas_vindas.png
    Tela 1 do assistente migOS Setup em 1920x1080 fullscreen com opcoes de
    instalacao em disco, Live Desktop e Live Shell.

02_setup_hardware.png
    Tela 2 (Verificacao de Hardware): CPU (SSE2 ativo), 255 MB RAM via BIOS
    E820, GPU QEMU/Bochs em 1920x1080x32 [16:9 Widescreen] + PAT WC, Mouse PS/2
    e 2 discos fisicos detectados (midia 16 MB + HD destino 32 MB).

03_setup_disco_destino.png
    Tela 3 (Selecao de Disco Destino): Disco 0 identificado como 16 MB (BOOT),
    Disco 1 (32 MB) selecionado automaticamente e checkbox de confirmacao
    marcado antes da formatacao.

04_setup_personalizacao.png
    Tela 4 (Personalizacao): configuracao interativa de Usuario (miguel),
    Hostname (migOS-PC), Ambiente padrao (Terminal Shell / Desktop Grafico) e
    Perfil de Energia da CPU (Balanced / Performance / Powersave).

05_setup_instalacao_progresso.png
    Tela 5 (Instalacao ao Vivo): barra de progresso real (22%) gravando Stage 1
    MBR, Stage 2 (E820+VBE) e copiando o Kernel migOS v0.6 para o disco destino.

06_setup_concluido.png
    Tela 6 (Concluido): confirmacao de instalacao e verificacao bem-sucedidas
    no HD destino com opcoes "Continuar no Shell" e "Reiniciar Agora".


PARTE 2 - BOOT INDEPENDENTE PELO HD INSTALADO & SHELL 1920x1080
--------------------------------------------------------------------------------
07_boot_hd_instalado_shell.png
    Boot autonomo somente pelo HD de 32 MB (sem a midia de instalacao):
    banner do kernel em 1920x1080x32 (VBE+EDID+WC), prompt "migOS-PC:/>" e
    saida dos comandos `hwinfo` e `lsblk` listando o HD como [BOOT / MIGFS].

08_shell_display_gpuinfo.png
    Comandos `display` e `gpuinfo` exibindo o Adaptador de Monitor (EDID
    1920x1080 nativo 1:1, grade 240x67 colunas/linhas, 32 MB VRAM, PAT WC e
    SIMD Blit SSE2 128-bit).

09_shell_fonte_2x_hidpi.png
    Demonstracao do modo HiDPI `display scale 2` (fonte 16x32 grande, 120x33
    caracteres, ideal para monitores 27"/2K) com `display` e `ls` mostrando
    todos os arquivos migrados + `/system.cfg` no HD instalado.


PARTE 3 - INTERFACE GRAFICA COMPLETA (System 7 Desktop em 1920x1080)
--------------------------------------------------------------------------------
10_gui_desktop_inicial.png
    Area de trabalho inicial em 1920x1080: janelas "System Profile - About
    migOS" e "System Monitor - CPU / RAM / GPU" ao vivo, barra superior com
    relogio CMOS RTC e icones ancorados a borda direita + Lixeira.

11_gui_menu_migOS.png
    Menu dropdown principal "migOS" aberto (About, System Monitor, Text Editor,
    Paint/Desenho, Exit to Terminal).

12_gui_widget_relogio_rtc.png
    Widget dropdown "CMOS Real-Time Clock" aberto no canto superior direito
    exibindo data real, hora real e uptime do sistema.

13_gui_migOS_hd_arquivos.png
    Gerenciador de Arquivos "migOS HD - /" aberto exibindo arquivos e pastas
    reais persistidos no HD instalado (incluindo pokemon.gb e system.cfg).

14_gui_textedit.png
    Editor de texto grafico "TextEdit - readme.txt" aberto com barra de acoes
    (Novo, Abrir, Salvar, Executar, Limpar).

15_gui_desenho_paint.png
    Aplicativo "Desenho" (Paint) aberto com paleta de cores, ferramentas
    Caneta/Borracha, espessuras 1-8px e desenho tracado no canvas.

16_gui_gameboy_pokemon.png
    Emulador bare-metal "POKEMON RED - migBoy" rodando em janela dentro da GUI
    em paralelo com todos os outros aplicativos.

17_gui_menu_special_multijanelas.png
    Visao panoramica completa da GUI 1920x1080 com o menu "Special" aberto e
    todas as 6 janelas simultaneas organizadas na tela (System Profile, System
    Monitor, migOS HD, TextEdit, Desenho e Pokemon Red).

18_gui_header_system_monitor.png
    Novo botao "System Monitor" integrado diretamente no cabecalho superior
    com painel dropdown de telemetria ao vivo (CPU%, RAM E820, PAT WC), troca
    rapida de perfil de energia e abertura/ocultacao da janela do Monitor.

19_gui_menu_edit.png
    Menu superior "Edit" 100% funcional (Insert Date/Time, Clear Text Buffer,
    Clear Paint Canvas, Pen Tool, Eraser Tool) com a janela System Monitor
    aberta a partir do cabecalho.

20_gui_menu_view.png
    Menu superior "View" 100% funcional (Arrange Windows, Show All Apps, Close
    All Windows, Refresh Desktop, Toggle System Monitor).

21_gui_menu_help_e_guia.png
    Menu superior "Help" 100% funcional junto com a nova janela interativa
    "Help - Guia do migOS v0.6" (abas Guia de Uso e Atalhos & Shell).

22_snake_fullscreen_gameplay.png
    migOS Snake Game classico em caracteres ASCII (+, -, |, @, o, *, $)
    adaptado para tela cheia 1920x1080 com fonte retro 2x e velocidade calma
    controlada diretamente pelo PIT 100 Hz (180 ms/passo).

23_snake_game_over.png
    Caixa azul classica de Game Over centralizada na arena fullscreen, com
    correcao definitiva do travamento na derrota ([R/Enter/Espaco] reinicia
    na hora e [Q/ESC] retorna limpo ao sistema).


PARTE 4 - SUBSISTEMA DE REDE BARE-METAL (Intel e1000 + TCP/IP + DHCP + GUI)
--------------------------------------------------------------------------------
24_rede_shell_ifconfig_ping.png
    Boot com deteccao automatica da placa PCI Intel PRO/1000 MT (82540EM),
    conexao DHCP real (IP 10.0.2.15, GW 10.0.2.2, DNS 10.0.2.3) e comandos
    estilo Linux `ifconfig`, `arp` e `ping 10.0.2.2 3` (0% de perda).

25_gui_header_rede_dropdown.png
    Indicador ao vivo "NET: ON" no cabecalho superior direito da GUI com
    painel dropdown verde mostrando eth0 CONECTADO (1000 Mbps), IP, Gateway e
    acoes rapidas (Network Manager, DHCP, Ping e Desconectar).

26_gui_network_manager.png
    Aplicativo "Network Manager - eth0" aberto na GUI exibindo placa PCI,
    endereco MAC, IPv4, trafego RX/TX ao vivo e diagnostico "[PING OK]
    Resposta de 10.0.2.2: tempo<10ms TTL=255".

27_rede_shark_cli_dissector.png
    Analisador de pacotes `migShark` no Terminal (`shark` e `shark inspect 1`):
    captura colorida (DHCP, ICMP, novo IP 10.0.2.16 apos MAC spoofing, pacote
    DROP bloqueado pelo migFW) + dissector em camadas + Hex/ASCII dump.

28_gui_firewall_migfw.png
    Aba "Firewall" (migFW) na GUI: modos OFF/BALANCED/STRICT, Anti-ARP Spoof,
    regras ativas (`#1 DROP OUT ICMP hits=1`) e log de pacotes bloqueados.

29_gui_privacidade_migshield.png
    Aba "Privacidade" (migShield) na GUI: MAC fabrica vs MAC mascarado em
    hardware (`22:ba:04:e4:b6:ca [MASCARADO!]`), Modo Stealth, Ocultar
    Hostname DHCP, DNS Privado (1.1.1.1 / 9.9.9.9) e botao Modo Panico.

30_gui_migshark_pacotes.png
    Aba "migShark" (Wireshark-like 3 paineis) na GUI: lista colorida com
    filtros (ALL/ARP/ICMP/DHCP/DNS/TCP/HTTP/DROP), arvore dissector em camadas
    (Frame -> Ethernet II -> IPv4 -> ICMP) e inspetor Hex + ASCII em tempo real.


PARTE 5 - NAVEGADOR WEB BARE-METAL (migBrowser + TCP + TLS 1.2 + PNG DECODER)
--------------------------------------------------------------------------------
31_browser_home.png
    Navegador grafico "migBrowser v0.6" em execucao na GUI System 7 exibindo
    a pagina inicial embutida (about:home), barra de abas (+/x), barra de
    navegacao (< > R Home [LOCAL] URL Ir Fav Src Save), barra de favoritos
    persistentes (MIGFS), formularios de pesquisa (HTTPS/HTTP), links rapidos
    e o icone "migWeb" no desktop.

32_browser_https_example.png
    Acesso real a https://example.com via pilha TCP (RFC 793) + TLS 1.2
    bare-metal proprio (X25519 + ECDHE-ECDSA-AES128-GCM + SNI + X.509) em
    180 ms, com cadeado verde [HTTPS] clicavel na barra de endereco e barra
    de status exibindo "HTTPS TLS1.2 200 | 577 B | 180 ms | ECDHE-ECDSA-AES128-GCM".

33_browser_https_png.png
    Teste do decodificador nativo de imagens PNG (RFC 2083 + inflate zlib +
    filtros Paeth/Sub/Up/Avg + alpha blending) sobre HTTPS TLS 1.2 bare-metal:
    imagem PNG 100x100 (8090 B) baixada de https://httpbin.org/image/png e
    renderizada pixel-a-pixel em 32-bit True Color dentro do viewport em 670 ms.
================================================================================
