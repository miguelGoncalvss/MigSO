# migOS — Registro de Evolução, Arquitetura de Rede/HTTPS, Navegador (`migBrowser`) e Contexto para Próximas Sessões

> **Objetivo deste documento**: servir como memória técnica permanente dentro de `docs/` para que qualquer sessão futura retome o desenvolvimento com contexto total, sem re-descobrir decisões de engenharia, métricas ou planos pendentes.
> **Data de registro**: 18/12/2026 | **Estado do build**: 56 módulos C + 5 arquivos Assembly | **0 erros, 0 warnings** | **Kernel**: `424.852 / 491.520 bytes` (~66 KB livres no teto atual de 480 KB).

---

## 1. Resumo das Mudanças Implementadas (Da Rede Bare-Metal até o `migBrowser` HTTPS)

### 1.1 Subsistema de Rede, Segurança e Análise de Pacotes
- **Driver PCI Intel PRO/1000 (`include/drivers/e1000.h`, `kernel/drivers/net/e1000.c`)**:
  - Enumeração PCI (`Class 0x02`), ativação de *Bus Mastering*, mapeamento `BAR0` via `vmm_ioremap(..., VMM_PAGE_CACHE_DISABLE)`.
  - Anéis DMA de 32 descritores RX e 8 TX (buffers de 2 KB alinhados em 4 KB).
  - Leitura do MAC de fábrica (`EEPROM` / `RAL0` / `RAH0`), detecção de link físico (`1000 Mbps Full-Duplex`) e suporte a *MAC Spoofing* em hardware (`e1000_set_mac` / `e1000_restore_hw_mac`).
- **Pilha TCP/IP Lite (`include/net/net.h`, `kernel/net/net.c`)**:
  - Ethernet II, ARP (cache 16 entradas + resposta automática), IPv4 (checksum RFC 1071), ICMP Ping real (RTT via PIT 100 Hz + resposta automática), UDP, cliente DHCP 4-way (`DISCOVER -> OFFER -> REQUEST -> ACK`) no boot e resolvedor DNS real (UDP/53).
  - Exporta `net_send_ipv4_auto()` para envio IPv4 roteado com resolução ARP automática; `net_poll()` com burst de até 32 quadros por iteração.
- **TCP Bare-Metal RFC 793 (`include/net/tcp.h`, `kernel/net/tcp.c`)**:
  - Até 4 sockets simultâneos (`TCP_MAX_CONNS = 4`), máquina de estados completa (`SYN_SENT`, `ESTABLISHED`, `FIN_WAIT_1/2`, `CLOSE_WAIT`, `LAST_ACK`, `TIME_WAIT`).
  - Handshake de 3 vias com opção MSS (`1380 B`), checksum sobre pseudo-cabeçalho IPv4, buffer circular RX de 64 KB por socket (no KHeap), fila de 4 slots para segmentos fora-de-ordem (*OOO*) e retransmissão por timeout baseada no PIT 100 Hz.
  - Respeita bloqueios do firewall `migFW` (código `-10`).
- **TLS 1.2 Bare-Metal 100% em C Freestanding (`include/net/tls.h`, `kernel/net/tls.c`)**:
  - **Justificativa da escolha**: em vez de portar OpenSSL/mbedTLS (que estourariam o limite de 480 KB do kernel e exigiriam POSIX/libc completa), implementamos uma pilha TLS 1.2 moderna e enxuta (~20 KB compilados) focada nas suítes AEAD mais suportadas da Web atual:
    - `SHA-256`, `HMAC-SHA256` e `TLS 1.2 PRF-SHA256` (RFC 5246);
    - CSPRNG semeado em `RDTSC` + `PIT` + `MAC` + `IP`;
    - `X25519` (Curve25519 ECDHE, RFC 7748, named group `0x001D`);
    - `AES-128-GCM` (`0xC02F` ECDHE-RSA, `0xC02B` ECDHE-ECDSA — RFC 5288);
    - `ChaCha20-Poly1305` (`0xCCA8` ECDHE-RSA, `0xCCA9` ECDHE-ECDSA — RFC 8439);
    - Extensões **SNI (`0x0000`)** e **Extended Master Secret (`0x0017`, RFC 7627)**;
    - Extrator **ASN.1 DER X.509** que recupera o `Common Name (CN)` e o `Issuer` do certificado do servidor para exibição no cadeado HTTPS do navegador e no `curl`.
- **Cliente HTTP/HTTPS 1.1 + Gzip/Deflate (`include/net/http.h`, `kernel/net/http.c`)**:
  - `GET` e `POST` (`application/x-www-form-urlencoded`), parser e resolvedor de URLs relativas (`http_resolve_url`), redirecionamentos automáticos `301/302/303/307/308` (até 5 saltos, subindo `http://` -> `https://`).
  - Decodificador `Transfer-Encoding: chunked` e descompressor **RFC 1951 `inflate` / `zlib` / `gzip`** em C puro (reutilizado tanto no `Content-Encoding: gzip/deflate` quanto no decodificador **PNG**!).
  - Integração com `migShield`: troca `User-Agent` para string genérica minimalista quando `stealth_mode` ou `cloak_hostname` está ativo.
- **Segurança & Análise (`include/net/net_sec.h`, `kernel/net/net_sec.c`, `kernel/gui/apps/app_net.c`)**:
  - **migFW**: modos `OFF`/`BALANCED`/`STRICT`, 16 regras dinâmicas, log de bloqueios, **Anti-ARP Spoofing**.
  - **migShield**: *MAC Spoofing* em hardware (`RAL0/RAH0`), Stealth (anti-ping + IP ID aleatório), Hostname Cloaking (DHCP sem Option 12), DNS privado (`1.1.1.1`/`9.9.9.9`), Modo Pânico e persistência em `/system.cfg`.
  - **migShark**: analisador estilo Wireshark em camadas (`Frame -> Ethernet II -> ARP/IPv4 -> ICMP/UDP/TCP -> DHCP/DNS/HTTP/TLS`) + Hex/ASCII dump, atualizado com filtros **`TCP`** e **`HTTP`/`TLS`** (tanto no CLI `shark tcp`/`shark http` quanto na GUI em 3 painéis).

### 1.2 Navegador Web Bare-Metal (`migBrowser v0.6`)
- **Decodificador de Imagens (`include/gui/browser_img.h`, `kernel/gui/apps/browser_img.c`)**:
  - **BMP** (24-bit e 32-bit uncompressed);
  - **PNG** (RFC 2083: Grayscale, RGB, RGBA, Gray+Alpha e Indexed `PLTE`/`tRNS`, todos os 5 filtros None/Sub/Up/Average/Paeth + `http_inflate_zlib` + alpha blending sobre branco);
  - **GIF** (`GIF87a`/`GIF89a` com decodificador LZW completo e transparência).
- **Motor HTML & Layout (`include/gui/browser_html.h`, `kernel/gui/apps/browser_html.c`)**:
  - Tokenizer/parser tolerante a falhas, ignora `<script>`/`<style>`/`<svg>`/comentários, extrai `<title>`, decodifica entidades HTML e normaliza UTF-8 (acentos PT-BR/pontuação) para a fonte 8x8.
  - Layout em fluxo para `<h1>..<h4>`, `<p>`, `<br>`, `<hr>`, `<ul>/<ol>/<li>`, `<b>/<strong>`, `<code>/<pre>`, `<blockquote>`, `<a href>` clicável com resolução relativa, `<form>`/`<input>`/`<button>`/`<submit>` (com URL-encoding) e `<img>` inline (até 6 por página).
  - Páginas locais embutidas `about:home` e `about:migos`.
- **Interface Gráfica `migBrowser` (`include/gui/app_browser.h`, `kernel/gui/apps/app_browser.c`, `kernel/gui/gui.c`)**:
  - Janela `WIN_ID_BROWSER` no desktop System 7 (`900x580` em Full HD), até **4 abas** (`+`/`x`), barra de navegação (`<`, `>`, `R`, `Home`, cadeado **`HTTPS`** clicável com pop-up de Cifra/CN/Emissor X.509, barra de URL editável, `Ir`, `Fav`, `Src`, `Save`).
  - Favoritos persistentes salvos em `/bookmarks.cfg` no **MIGFS**; `Save` grava `/web_page.html`; rolagem por mouse wheel (`mouse_consume_scroll`), scrollbar lateral e teclado (`Up/Down/PgUp/PgDn/Home`).
  - Acessível por 4 caminhos: ícone **`migWeb`** no desktop, menu `Special -> migBrowser (Web HTTPS)`, dropdown `NET: ON -> Abrir migBrowser (Web)` e comando CLI `browser [url]` / `web [url]` + `curl <url>` / `wget <url> [arq]` em `shell/cmd_hw.c`.

### 1.3 Motor de Busca Bare-Metal (`migSearch v1.0`)
- **Índice Invertido, BM25 Ponto Fixo & Persistência (`include/search/migsearch.h`, `kernel/search/search_index.c`)**:
  - Alocado dinamicamente no `KHeap` (~845 KB para até `256` documentos, `4.096` termos únicos em tabela hash FNV-1a de `8.192` buckets e `32.768` postings).
  - Tokenizador UTF-8 -> ASCII (normalização de acentos PT-BR), filtro de ~100 *stopwords* PT-BR/EN e *stemming* leve de plurais.
  - **BM25 em ponto fixo inteiro (Q10 / escala `1024`)** com aproximação inteira `fixed_ln_q10()` (zero dependência de `libm`/FPU), boost de título/URL (`3x`), bônus de cobertura/proximidade e **PageRank inteiro** (5 iterações com `d = 0.85` e redistribuição de *dangling nodes*).
  - **Operadores & Instant Answers**: `type:local`, `type:web`, `site:<domínio>`, `-exclusão`, calculadora aritmética (`=(1024*480)/512`), conversor Dec/Hex/Bin (`0xFF`, `hex`, `bin`) e cartões rápidos `cmd <comando>`.
  - **Persistência binária em arquivo único (`/migsearch.idx`)**: respeita o limite `MIGFS_MAX_FILES = 64` ocupando apenas 1 slot, com header `"MSCH"` + checksum FNV-1a e preservação automática no `build.ps1` entre rebuilds.
- **Mini-Crawler HTTP/HTTPS & Indexador Local (`kernel/search/search_crawl.c`)**:
  - **Indexador MIGFS (`migsearch_index_migfs`)**: indexa automaticamente arquivos de texto/config/HTML do sistema sob URLs virtuais `migfs:///<arquivo>`.
  - **Auto-indexação passiva no `migBrowser`**: indexa páginas HTTP/HTTPS `200 OK` visitadas (pausa automaticamente quando `migShield` Stealth está ligado).
  - **Mini-Crawler BFS (`crawl <url> [prof] [max] [-ext]`)**: URL Frontier BFS, deduplicação por hash, parser leve de `robots.txt` (`User-agent: *` + `Disallow:`), cancelamento seguro via `ESC`/`Ctrl+C`, extração de `<a href>` para o grafo de links e recálculo de PageRank + salvamento automático em `/migsearch.idx`.
- **Interface Integrada no `migBrowser` & Shell (`kernel/search/search_html.c`, `app_browser.c`, `shell/cmd_hw.c`)**:
  - Rotas dinâmicas `about:search`, `about:search?q=...`, `about:search?mode=crawl`, `about:search?stats=1` e visualização local `migfs:///...` direto nas abas do `migBrowser`.
  - Omnibox do `migBrowser` busca primeiro no `migSearch` (com fallback de 1 clique para DuckDuckGo Lite HTTPS e FrogFind HTTP); comandos CLI `search`, `crawl` e `index [status|local|list|save|clear|auto]`.

---

## 2. Evidências Reais Validadas no QEMU (Testes E2E)

| Teste Executado | Resultado Medido |
| :--- | :--- |
| Compilação completa (`build.ps1 -NoRun`) | 56/56 módulos C + 5 ASM, 0 erros, 0 warnings (`424.852 / 491.520 B`) |
| `curl http://info.cern.ch` | HTTP `200 OK` (primeiro site da Web, CERN 1991) |
| `curl https://example.com` | HTTP `200 OK`, `577 B`, `290 ms`, `TLS 1.2 ECDHE-ECDSA-AES128-GCM`, `CN: example.com`, `Emissor: Cloudflare TLS Issuing ECC CA 3` |
| `shark http` | Capturou `TLSv1.2 ChangeCipherSpec`, `Handshake (Finished)`, `Application Data (Cifrado)` e `Alert` |
| `browser` (`about:home`) | Renderização limpa com abas, barra de favoritos, formulários e links (`docs/Prints/31_browser_home.png`) |
| `browser https://example.com` | Carregou em `180 ms`, cadeado verde `HTTPS`, cifra `ECDHE-ECDSA-AES128-GCM` (`docs/Prints/32_browser_https_example.png`) |
| `browser https://httpbin.org/image/png` | PNG `100x100` (`8090 B`) baixado via **TLS 1.2** e decodificado pixel-a-pixel em `670 ms` (`docs/Prints/33_browser_https_png.png`) |
| `search =(1024*480)/512` / `0xFF` / `cmd crawl` | Instant Answers imediatos (`960 / 0x3c0`, `Dec: 255 | Hex: 0xff | Bin: 0b11111111`, referência do comando) |
| `crawl http://info.cern.ch 1 5` | BFS HTTP real: 2 páginas indexadas, `27` links descobertos em `3200 ms`, **PageRank `1.66`** em `TheProject.html` (`docs/Prints/36_migsearch_crawler_cli.png`) |
| `crawl https://example.com 0 1` | Crawl sobre **TLS 1.2**: `HTTP 200`, `21 tokens` em `1920 ms`, salvo em `/migsearch.idx` |
| `search hypertext` / `browser about:search?q=hypertext` | Retornou `The World Wide Web project` em **`0 ms`** (`Score 2.35`, `BM25 2.18`, `PR 1.66`) com snippet e fallback (`docs/Prints/34_migsearch_home.png`, `docs/Prints/35_migsearch_results.png`) |
| Cold Reboot + `index status` / `index list` | `/migsearch.idx` (`17.896 B`) recarregado intacto: `8 docs` (`5 Local + 3 Crawl`), `273 termos`, `320 postings` (`docs/Prints/37_migsearch_persist.png`) |

---

## 3. Evolução Futura (Nível 2 Opcional) & Pontos de Atenção Técnicos

1. **Nível 2 Opcional (`migSearch Server` em Go ou Rust)**:
   - Caso queira expandir futuramente para busca global em milhões de páginas Web, basta subir um binário único em **Go ou Rust** (crawler concorrente + índice Web) expondo `GET http://10.0.2.2:8080/search?q=...` com HTML semântico mínimo — 100% compatível com o `migBrowser` sem reescrever o motor local.
2. **Pontos de Atenção Técnicos para Futuras Expansões**:
   - Restam **~66 KB livres** no limite atual de `480 KB` do kernel (`TOTAL_CHUNKS = 15` em `boot/stage2.asm` e `MIGFS_SUPER_LBA = 1025` em `include/fs/migfs.h`). Se adicionarmos recursos grandes no futuro (ex.: TLS 1.3 completo ou JPEG decoder), valerá expandir o teto do bootloader/MIGFS.
   - As imagens `.png` em `docs/Prints/` permanecem ignoradas no `.gitignore` para não sobrecarregar o GitHub, mas todas ficam prontas para embutir no artigo IEEE (`docs/artigo_tutorial_ieee.pdf`).
