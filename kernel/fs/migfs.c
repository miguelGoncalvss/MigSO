#include <fs/migfs.h>
#include <kernel/kheap.h>
#include <kernel/sync.h>
#include <libc/string.h>
#include <libc/stdio.h>
#include <drivers/ata.h>
#include <drivers/disk.h>
#include <drivers/rtc.h>
#include <drivers/serial.h>

static migfs_file_t file_table[MIGFS_MAX_FILES];
// Espelho exato da tabela gravada no disco de boot: define quais setores estao ocupados.
// Uma entrada em uso aqui e livre em file_table e um arquivo que nao pode ser carregado.
static migfs_disk_entry_t disk_table[MIGFS_MAX_FILES];
static migfs_disk_entry_t next_table[MIGFS_MAX_FILES]; // Rascunho da proxima tabela
static int migfs_is_disk_backed = 0;
static uint32_t migfs_sb_flags = 0;

int migfs_is_persisted(void) {
    return migfs_is_disk_backed;
}

int migfs_is_install_media(void) {
    return ((migfs_sb_flags & MIGFS_SB_FLAG_INSTALL_MEDIA) != 0) &&
           ((migfs_sb_flags & MIGFS_SB_FLAG_INSTALLED) == 0);
}

static uint32_t sectors_for(uint32_t size) {
    return size / 512 + ((size % 512) ? 1 : 0);
}

static uint32_t entry_sectors(const migfs_disk_entry_t* e) {
    uint32_t needed = sectors_for(e->size);
    return (e->sector_count > needed) ? e->sector_count : needed;
}

static uint32_t disk_total_sectors(int disk_id) {
    const disk_device_t* d = disk_get(disk_id);
    return (d && d->total_sectors) ? d->total_sectors : 32000;
}

static int entry_is_valid(const migfs_disk_entry_t* e, uint32_t total) {
    uint32_t count = entry_sectors(e);
    if (count == 0) return 1;
    return e->start_sector >= MIGFS_DATA_START_LBA && e->start_sector < total &&
           count <= total - e->start_sector;
}

// Primeira sequencia livre com 'count' setores no disco de boot, ou 0 se nao houver
static uint32_t find_free_extent(uint32_t count) {
    uint32_t total = disk_total_sectors(disk_get_boot_id());
    uint32_t start = MIGFS_DATA_START_LBA;
    int moved;

    do {
        if (start >= total || count > total - start) return 0;
        moved = 0;
        for (size_t i = 0; i < MIGFS_MAX_FILES; i++) {
            const migfs_disk_entry_t* e = &disk_table[i];
            if (!e->in_use || !entry_is_valid(e, total)) continue;
            uint32_t end = e->start_sector + entry_sectors(e);
            if (start < end && e->start_sector < start + count) {
                start = end;
                moved = 1;
            }
        }
    } while (moved);
    return start;
}

static int write_file_data(int disk_id, uint32_t lba, const char* data, uint32_t size) {
    uint32_t full_sectors = size / 512;
    uint32_t tail_bytes = size % 512;
    if (!data) return 0;

    if (full_sectors > 0 && disk_write(disk_id, lba, full_sectors, data) != 0) return -1;
    if (tail_bytes > 0) {
        char sec_buf[512];
        memset(sec_buf, 0, 512);
        memcpy(sec_buf, data + (full_sectors * 512), tail_bytes);
        if (disk_write(disk_id, lba + full_sectors, 1, sec_buf) != 0) return -1;
    }
    return 0;
}

static int write_superblock(int disk_id, const migfs_disk_entry_t* entries, uint32_t sb_flags) {
    migfs_superblock_t sb;
    memset(&sb, 0, sizeof(sb));
    sb.magic = MIGFS_MAGIC;
    sb.version = MIGFS_VERSION;
    sb.next_free_lba = MIGFS_DATA_START_LBA;
    for (size_t i = 0; i < MIGFS_MAX_FILES; i++) {
        if (!entries[i].in_use) continue;
        uint32_t end = entries[i].start_sector + entry_sectors(&entries[i]);
        if (end > sb.next_free_lba) sb.next_free_lba = end;
        sb.file_count++;
    }
    sb.total_sectors = disk_total_sectors(disk_id);
    sb.flags = sb_flags;
    strncpy(sb.label, (sb_flags & MIGFS_SB_FLAG_INSTALLED) ? "migOS_INSTALLED_HD" : "migOS_PERSISTENT_HD", 31);
    sb.label[31] = '\0';
    return disk_write(disk_id, MIGFS_SUPER_LBA, 1, &sb);
}

static void fill_entry(migfs_disk_entry_t* e, const migfs_file_t* f, uint32_t start, uint32_t count) {
    memset(e, 0, sizeof(*e));
    strncpy(e->name, f->name, MIGFS_MAX_FILENAME - 1);
    e->size = f->size;
    e->flags = f->flags;
    e->start_sector = start;
    e->sector_count = count;
    e->in_use = 1;
    e->created_time = f->created_time;
    e->modified_time = f->modified_time;
}

// Efetiva next_table no disco de boot gravando so os setores que mudaram. Cada setor da
// tabela e gravado inteiro ou nao e gravado, entao uma queda deixa a entrada antiga ou a nova.
static int commit_next_table(void) {
    int boot_id = disk_get_boot_id();
    const uint8_t* next = (const uint8_t*)next_table;
    uint8_t* mirror = (uint8_t*)disk_table;

    for (uint32_t s = 0; s < MIGFS_FILE_TABLE_SECTORS; s++) {
        if (memcmp(mirror + s * 512, next + s * 512, 512) == 0) continue;
        if (disk_write(boot_id, MIGFS_FILE_TABLE_LBA + s, 1, next + s * 512) != 0) return MIGFS_ERR_IO;
        memcpy(mirror + s * 512, next + s * 512, 512);
    }

    // A tabela ja vale por si: a carga so usa do superbloco a assinatura e as flags
    if (write_superblock(boot_id, disk_table, migfs_sb_flags) != 0) {
        klog("MIGFS", "Falha ao atualizar o superbloco (tabela ja gravada)");
    }
    disk_flush(boot_id);
    return 0;
}

// Persiste o arquivo f no slot: conteudo em area livre, depois a tabela, depois o superbloco.
// Nao altera file_table: quem chama so publica a mudanca na RAM se o retorno for 0.
static int commit_file(size_t slot, const migfs_file_t* f, int write_data) {
    if (!migfs_is_disk_backed) return 0; // Sem disco MIGFS: arquivos so na RAM

    const migfs_disk_entry_t* old = &disk_table[slot];
    int boot_id = disk_get_boot_id();
    uint32_t start = old->start_sector;
    uint32_t count = old->sector_count;

    if (write_data || f->dirty || !old->in_use) {
        count = sectors_for(f->size);
        start = 0;
        if (count > 0) {
            start = find_free_extent(count);
            if (start == 0) {
                // Sem area livre: so resta regravar por cima, se couber no lugar atual
                if (!old->in_use || entry_sectors(old) < count ||
                    !entry_is_valid(old, disk_total_sectors(boot_id))) {
                    return MIGFS_ERR_NOSPACE;
                }
                start = old->start_sector;
            }
            if (write_file_data(boot_id, start, f->data, f->size) != 0) return MIGFS_ERR_IO;
            disk_flush(boot_id); // O conteudo precisa chegar ao disco antes da tabela
        }
    }

    memcpy(next_table, disk_table, sizeof(next_table));
    fill_entry(&next_table[slot], f, start, count);
    return commit_next_table();
}

static int commit_delete(size_t slot) {
    if (!migfs_is_disk_backed || !disk_table[slot].in_use) return 0;
    memcpy(next_table, disk_table, sizeof(next_table));
    memset(&next_table[slot], 0, sizeof(next_table[slot]));
    return commit_next_table();
}

// Grava todos os arquivos da RAM, de forma compacta, em qualquer disco destino (IDE ou SATA AHCI).
// Usado pelo instalador e para formatar; o dia a dia usa commit_file.
int migfs_sync_to_disk_device(int disk_id, uint32_t sb_flags) {
    if (!disk_get(disk_id)) {
        return -1;
    }

    // O disco de boot ja tem os arquivos: basta gravar pendencias e trocar as flags
    if (disk_id == disk_get_boot_id() && migfs_is_disk_backed) {
        int ret = migfs_sync_to_disk();
        if (ret != 0) return ret;
        if (write_superblock(disk_id, disk_table, sb_flags) != 0) return -3;
        disk_flush(disk_id);
        migfs_sb_flags = sb_flags;
        return 0;
    }

    static migfs_disk_entry_t sync_entries[MIGFS_MAX_FILES];
    memset(sync_entries, 0, sizeof(sync_entries));

    // Distribui os arquivos e confere o espaco antes de gravar qualquer setor
    uint32_t total = disk_total_sectors(disk_id);
    uint32_t current_lba = MIGFS_DATA_START_LBA;
    if (total <= current_lba) return MIGFS_ERR_NOSPACE;
    for (size_t i = 0; i < MIGFS_MAX_FILES; i++) {
        if (file_table[i].in_use && file_table[i].name[0] != '\0') {
            uint32_t sectors = sectors_for(file_table[i].size);
            if (sectors > total - current_lba) return MIGFS_ERR_NOSPACE;
            fill_entry(&sync_entries[i], &file_table[i], sectors ? current_lba : 0, sectors);
            current_lba += sectors;
        }
    }

    for (size_t i = 0; i < MIGFS_MAX_FILES; i++) {
        if (sync_entries[i].in_use &&
            write_file_data(disk_id, sync_entries[i].start_sector, file_table[i].data, file_table[i].size) != 0) {
            return -2;
        }
    }

    if (disk_write(disk_id, MIGFS_FILE_TABLE_LBA, MIGFS_FILE_TABLE_SECTORS, sync_entries) != 0) {
        return -2;
    }
    if (write_superblock(disk_id, sync_entries, sb_flags) != 0) {
        return -3;
    }
    disk_flush(disk_id);

    if (disk_id == disk_get_boot_id()) {
        memcpy(disk_table, sync_entries, sizeof(disk_table));
        migfs_sb_flags = sb_flags;
        migfs_is_disk_backed = 1;
    }
    return 0;
}

// Grava no disco de boot o que ainda estiver so na RAM (as operacoes de arquivo ja persistem sozinhas)
int migfs_sync_to_disk(void) {
    if (!migfs_is_disk_backed) return -1;

    int result = 0;
    for (size_t i = 0; i < MIGFS_MAX_FILES; i++) {
        if (!file_table[i].in_use || (!file_table[i].dirty && disk_table[i].in_use)) continue;
        int ret = commit_file(i, &file_table[i], 1);
        if (ret == 0) file_table[i].dirty = 0;
        else result = ret;
    }
    disk_flush(disk_get_boot_id());
    return result;
}

// Carrega os arquivos persistidos do disco de boot para a memoria
int migfs_load_from_disk(void) {
    int boot_id = disk_get_boot_id();
    if (boot_id < 0) {
        return -1;
    }

    migfs_superblock_t sb;
    memset(&sb, 0, sizeof(sb));
    if (disk_read(boot_id, MIGFS_SUPER_LBA, 1, &sb) != 0) {
        return -2;
    }

    if (sb.magic != MIGFS_MAGIC) {
        return -3; // Superbloco invalido ou disco virgem
    }

    if (disk_read(boot_id, MIGFS_FILE_TABLE_LBA, MIGFS_FILE_TABLE_SECTORS, disk_table) != 0) {
        memset(disk_table, 0, sizeof(disk_table));
        return -4;
    }
    migfs_sb_flags = sb.flags;

    // Limpa tabela em memoria antes de preencher
    for (size_t i = 0; i < MIGFS_MAX_FILES; i++) {
        if (file_table[i].in_use && file_table[i].data) {
            kfree(file_table[i].data);
        }
        memset(&file_table[i], 0, sizeof(migfs_file_t));
    }

    uint32_t now = rtc_get_unix_timestamp();
    uint32_t total = disk_total_sectors(boot_id);
    int lost = 0;

    for (size_t i = 0; i < MIGFS_MAX_FILES; i++) {
        const migfs_disk_entry_t* e = &disk_table[i];
        if (e->in_use && e->name[0] != '\0') {
            uint32_t sectors = entry_sectors(e);
            char* file_buf = entry_is_valid(e, total) ? (char*)kmalloc(sectors * 512 + 1) : NULL;

            // Se nao puder ser lido, o arquivo fica fora da lista, mas continua em disk_table:
            // a entrada e os setores dele sao preservados no disco
            if (!file_buf || (e->size > 0 && disk_read(boot_id, e->start_sector, sectors, file_buf) != 0)) {
                kfree(file_buf);
                klog("MIGFS", "Arquivo ilegivel preservado no disco:");
                klog("MIGFS", e->name);
                lost++;
                continue;
            }

            strncpy(file_table[i].name, e->name, MIGFS_MAX_FILENAME - 1);
            file_table[i].name[MIGFS_MAX_FILENAME - 1] = '\0';
            file_table[i].size = e->size;
            file_table[i].flags = e->flags;
            file_table[i].created_time = e->created_time ? e->created_time : now;
            file_table[i].modified_time = e->modified_time ? e->modified_time : now;
            file_table[i].data = file_buf;
            file_table[i].data[e->size] = '\0';
            file_table[i].in_use = 1;
        }
    }

    if (lost > 0) {
        printf("[MIGFS] AVISO: %d arquivo(s) ilegivel(is). Preservados no disco, mas fora da lista.\n", lost);
    }
    migfs_is_disk_backed = 1;
    return 0;
}

// Arquivos embutidos na imagem do migOS carregados no primeiro boot
static void migfs_load_embedded_files(void) {
    const char* readme_content = 
        "====================================================\n"
        "           BEM-VINDO AO migOS (v0.5)               \n"
        "====================================================\n\n"
        "migOS eh um Sistema Operacional x86 (IA-32) desenvolvido\n"
        "do zero por Miguel para a disciplina de Sistemas Operacionais.\n\n"
        "Principais componentes ativos:\n"
        " [OK] Bootloader MBR (16-bit) -> Protected Mode (32-bit)\n"
        " [OK] GDT (4GB Flat) e IDT (256 Vetores de Interrupcao)\n"
        " [OK] PIC 8259A & PIT 8254 Timer (100 Hz)\n"
        " [OK] Driver de Teclado PS/2 (Shift, Caps, Setas, Modificadores)\n"
        " [OK] Driver de Video VGA 80x25 / BGA 640x480 True Color\n"
        " [OK] PMM (Physical Memory Manager - Frames 4KB Bitmap)\n"
        " [OK] KHeap (Alocador de Heap kmalloc / kfree)\n"
        " [OK] MIGFS Persistente com Gravacao em Disco ATA/IDE\n"
        " [OK] Editor de Texto Visual (CLI: 'edit'/'nano' & GUI: 'TextEdit')\n"
        " [OK] Interpretador e Executor de Scripts .txt ('run'/'exec')\n\n"
        "Comandos de arquivos no shell:\n"
        " - ls                   : Lista os arquivos do disco\n"
        " - cat <arquivo>        : Exibe o conteudo de um arquivo\n"
        " - edit / nano <arq>    : Abre o Editor de Texto no Terminal\n"
        " - run / exec <arq.txt> : Executa script ou interpretador .txt\n"
        " - touch <arquivo>      : Cria um novo arquivo vazio\n"
        " - write <arq> <texto>  : Escreve dados em um arquivo\n"
        " - sync                 : Sincroniza dados com o disco ATA\n"
        " - rm <arquivo>         : Deleta um arquivo\n\n"
        "Digite 'help' para a lista completa de comandos!\n";

    const char* kernel_c_content =
        "/*\n"
        " * migOS - kernel/kernel.c\n"
        " * Ponto de entrada do sistema operacional\n"
        " */\n"
        "#include <kernel/kernel.h>\n"
        "#include <kernel/pmm.h>\n"
        "#include <kernel/kheap.h>\n"
        "#include <fs/migfs.h>\n"
        "#include <shell/shell.h>\n\n"
        "void kernel_main(void) {\n"
        "    vga_init();\n"
        "    idt_init();\n"
        "    isr_init();\n"
        "    pic_remap();\n"
        "    timer_init(100);\n"
        "    keyboard_init();\n\n"
        "    // Gerenciadores de Memoria e Sistema de Arquivos\n"
        "    pmm_init(PMM_DEFAULT_RAM_SIZE);\n"
        "    kheap_init(KHEAP_START_ADDRESS, KHEAP_INITIAL_SIZE);\n"
        "    migfs_init();\n\n"
        "    shell_init();\n"
        "    __asm__ volatile (\"sti\");\n\n"
        "    while (1) {\n"
        "        shell_update();\n"
        "        __asm__ volatile (\"hlt\");\n"
        "    }\n"
        "}\n";

    const char* hello_content =
        "Ola, desenvolvedor! Este arquivo esta armazenado e persistido\n"
        "no disco ATA primario (MIGFS) do migOS!\n"
        "Voce pode criar, ler, editar e remover arquivos dinamicamente,\n"
        "tanto pelo terminal (edit/nano) quanto pela interface grafica!\n";

    const char* system_cfg_content =
        "OS_NAME=migOS\n"
        "VERSION=0.5\n"
        "ARCH=x86_IA32_32BIT\n"
        "PIT_FREQUENCY=100Hz\n"
        "PMM_FRAME_SIZE=4096\n"
        "HEAP_BASE=0x00200000\n"
        "HEAP_SIZE_INITIAL=1MB\n"
        "FS_TYPE=MIGFS_ATA_PERSISTENT\n"
        "AUTHOR=Miguel_Goncalves\n";

    const char* matrix_quote_content =
        "\"Voce toma a pilula azul: a historia acaba e voce acorda\n"
        "na sua cama acreditando no que quiser.\n"
        "Voce toma a pilula vermelha: voce fica no Pais das Maravilhas\n"
        "e eu te mostro ate onde vai a toca do coelho.\"\n"
        " -- Morpheus (migOS Shell: digite 'matrix')\n";

    const char* demo_script_content =
        "# Script Demonstrativo do migOS\n"
        "# Interpretador de Scripts .txt com Operacoes Aritmeticas e Variaveis\n"
        "echo ====================================================\n"
        "echo    Iniciando Demonstracao do migOS Script Engine   \n"
        "echo ====================================================\n"
        "echo Sistema: migOS IA-32 Bare-Metal Edition\n"
        "set USER=Miguel\n"
        "echo Bem-vindo ao interpretador de scripts, $USER!\n"
        "echo.\n"
        "echo Executando calculos matematicos no interpretador:\n"
        "calc 15 + 25 * 2\n"
        "calc (100 - 20) / 4\n"
        "calc 256 * 16\n"
        "echo.\n"
        "echo Verificando memoria do sistema:\n"
        "meminfo\n"
        "echo.\n"
        "echo Listando arquivos salvos no disco persistente:\n"
        "ls\n"
        "echo.\n"
        "echo [SUCESSO] Script executado com 100% de exito!\n";

    const char* calc_script_content =
        "# Calculadora e Interpretador Matematico migOS\n"
        "echo [CALC] Testando operacoes aritmeticas com precedencia:\n"
        "calc 10 + 20\n"
        "calc 50 - 18\n"
        "calc 12 * 12\n"
        "calc 1024 / 16\n"
        "calc (10 + 5) * (8 - 2)\n"
        "calc 256 + 512 + 1024\n"
        "echo [OK] Todos os calculos foram interpretados e exibidos com sucesso!\n";

    migfs_create("readme.txt", readme_content, strlen(readme_content), 0);
    migfs_create("kernel.c", kernel_c_content, strlen(kernel_c_content), 0);
    migfs_create("hello.txt", hello_content, strlen(hello_content), 0);
    migfs_create("system.cfg", system_cfg_content, strlen(system_cfg_content), MIGFS_FILE_READONLY);
    migfs_create("secret.txt", matrix_quote_content, strlen(matrix_quote_content), 0);
    migfs_create("demo.txt", demo_script_content, strlen(demo_script_content), 0);
    migfs_create("calc.txt", calc_script_content, strlen(calc_script_content), 0);

    // Pastas padrao e arquivos de exemplo em subdiretorios
    migfs_mkdir("docs");
    const char* manual_txt = "Manual migOS:\n- ls / cd / pwd / mkdir / rmdir / mv / cp\n- edit / nano / run / calc / gui\n";
    migfs_create("docs/manual.txt", manual_txt, strlen(manual_txt), 0);

    migfs_mkdir("scripts");
    const char* sub_script = "# Script em Subpasta\necho [OK] Executando dentro de /scripts!\ncalc 12 * 8\n";
    migfs_create("scripts/teste.txt", sub_script, strlen(sub_script), 0);
}

void migfs_init(void) {
    memset(file_table, 0, sizeof(file_table));

    // Inicializa disco ATA primario
    ata_init();

    // Tenta carregar os arquivos existentes do disco
    int ret = migfs_load_from_disk();
    if (ret == 0) {
        for (size_t i = 0; i < MIGFS_MAX_FILES; i++) {
            if (disk_table[i].in_use) return;
        }
    } else {
        // Disco de outro sistema ou com falha de leitura: nunca grava nele sem o usuario pedir.
        // A formatacao fica para o instalador
        printf("[MIGFS] AVISO: %s Os arquivos ficarao so na RAM.\n",
               (ret == -3) ? "disco sem MIGFS." : "disco ausente ou com falha de leitura.");
    }

    // Cria os arquivos padrao (persistidos se o disco tiver um MIGFS vazio)
    migfs_load_embedded_files();
}

int migfs_format_disk(void) {
    memset(file_table, 0, sizeof(file_table));
    memset(disk_table, 0, sizeof(disk_table));
    migfs_is_disk_backed = 0; // Cria os arquivos na RAM e depois grava tudo de uma vez
    migfs_load_embedded_files();
    return migfs_sync_to_disk_device(disk_get_boot_id(), migfs_sb_flags);
}

void migfs_path_normalize(const char* path, char* out, size_t out_size) {
    if (!out || out_size == 0) return;
    out[0] = '\0';
    if (!path || path[0] == '\0') {
        strncpy(out, "/", out_size - 1);
        out[out_size - 1] = '\0';
        return;
    }

    char temp[MIGFS_MAX_FILENAME * 2];
    size_t ti = 0;

    for (size_t i = 0; path[i] != '\0' && ti < sizeof(temp) - 2; i++) {
        char c = path[i];
        if (c == '\\') c = '/';
        if (c == '/' && ti > 0 && temp[ti - 1] == '/') {
            continue;
        }
        temp[ti++] = c;
    }
    temp[ti] = '\0';

    char segments[8][MIGFS_MAX_FILENAME];
    int seg_count = 0;

    char* p = temp;
    if (*p == '/') p++;

    while (*p != '\0') {
        char* start = p;
        while (*p != '/' && *p != '\0') p++;
        size_t len = p - start;
        if (len > 0) {
            char seg[MIGFS_MAX_FILENAME];
            if (len >= MIGFS_MAX_FILENAME) len = MIGFS_MAX_FILENAME - 1;
            strncpy(seg, start, len);
            seg[len] = '\0';

            if (strcmp(seg, ".") == 0) {
                // ignora
            } else if (strcmp(seg, "..") == 0) {
                if (seg_count > 0) seg_count--;
            } else {
                if (seg_count < 8) {
                    strncpy(segments[seg_count++], seg, MIGFS_MAX_FILENAME - 1);
                }
            }
        }
        if (*p == '/') p++;
    }

    if (seg_count == 0) {
        strncpy(out, "/", out_size - 1);
        out[out_size - 1] = '\0';
    } else {
        out[0] = '\0';
        for (int i = 0; i < seg_count; i++) {
            size_t cur = strlen(out);
            if (cur + 1 + strlen(segments[i]) < out_size) {
                out[cur] = '/';
                out[cur + 1] = '\0';
                strcat(out, segments[i]);
            }
        }
    }
}

void migfs_path_combine(const char* base, const char* rel, char* out, size_t out_size) {
    if (!out || out_size == 0) return;
    if (!rel || rel[0] == '\0') {
        migfs_path_normalize(base, out, out_size);
        return;
    }

    if (rel[0] == '/' || rel[0] == '\\') {
        migfs_path_normalize(rel, out, out_size);
        return;
    }

    char joined[MIGFS_MAX_FILENAME * 2];
    joined[0] = '\0';

    if (base && base[0] != '\0' && strcmp(base, "/") != 0) {
        strncpy(joined, base, sizeof(joined) - 1);
        joined[sizeof(joined) - 1] = '\0';
        size_t len = strlen(joined);
        if (len > 0 && joined[len - 1] != '/') {
            strcat(joined, "/");
        }
    } else {
        strcpy(joined, "/");
    }

    strncat(joined, rel, sizeof(joined) - strlen(joined) - 1);
    migfs_path_normalize(joined, out, out_size);
}

void migfs_get_parent_dir(const char* path, char* out_parent, size_t out_size) {
    if (!out_parent || out_size == 0) return;
    char norm[MIGFS_MAX_FILENAME];
    migfs_path_normalize(path, norm, sizeof(norm));

    if (strcmp(norm, "/") == 0) {
        strncpy(out_parent, "/", out_size - 1);
        out_parent[out_size - 1] = '\0';
        return;
    }

    char* last_slash = strrchr(norm, '/');
    if (!last_slash || last_slash == norm) {
        strncpy(out_parent, "/", out_size - 1);
        out_parent[out_size - 1] = '\0';
    } else {
        *last_slash = '\0';
        strncpy(out_parent, norm, out_size - 1);
        out_parent[out_size - 1] = '\0';
    }
}

// Slot livre na RAM e no disco. Recusa o nome de um arquivo preservado que nao pode ser carregado
static int find_free_slot(const char* target) {
    int slot = -4; // Limite maximo de arquivos atingido
    for (int i = MIGFS_MAX_FILES - 1; i >= 0; i--) {
        if (file_table[i].in_use) continue;
        if (!disk_table[i].in_use) slot = i;
        else if (strcasecmp(disk_table[i].name, target) == 0) return MIGFS_ERR_IO;
    }
    return slot;
}

static char* new_buffer(const char* content, size_t size) {
    char* data = (char*)kmalloc(size + 1);
    if (!data) return NULL;
    if (content) memcpy(data, content, size);
    else memset(data, 0, size);
    data[size] = '\0';
    return data;
}

// Troca o conteudo de f por data (que passa a pertencer ao MIGFS), persistindo antes de mudar a RAM
static int replace_data(migfs_file_t* f, char* data, size_t size) {
    migfs_file_t updated = *f;
    updated.data = data;
    updated.size = size;
    updated.modified_time = rtc_get_unix_timestamp();

    int ret = commit_file((size_t)(f - file_table), &updated, 1);
    if (ret != 0) {
        kfree(data);
        return ret;
    }
    kfree(f->data);
    updated.dirty = 0;
    *f = updated;
    return 0;
}

int migfs_create(const char* name, const char* content, size_t size, uint32_t flags) {
    if (!name || name[0] == '\0') return -1;

    char clean_name[MIGFS_MAX_FILENAME];
    migfs_path_normalize(name, clean_name, sizeof(clean_name));

    const char* target = clean_name;
    if (target[0] == '/') target++;
    if (target[0] == '\0') return -1;

    // Se ja existe, sobrescreve o conteudo
    migfs_file_t* existing = migfs_open(target);
    if (existing) {
        return migfs_write(target, content, size);
    }

    int slot = find_free_slot(target);
    if (slot < 0) return slot;

    migfs_file_t f;
    memset(&f, 0, sizeof(f));
    strncpy(f.name, target, MIGFS_MAX_FILENAME - 1);
    f.size = size;
    f.flags = flags;
    f.created_time = rtc_get_unix_timestamp();
    f.modified_time = f.created_time;
    f.in_use = 1;
    f.data = new_buffer(content, size);
    if (!f.data) return -3; // Falha de memoria no Heap

    int ret = commit_file((size_t)slot, &f, 1);
    if (ret != 0) {
        kfree(f.data);
        return ret;
    }
    file_table[slot] = f;
    return 0;
}

int migfs_add_buffer(const char* name, char* data, size_t size, uint32_t flags) {
    if (!name || name[0] == '\0' || !data) return -1;
    if (migfs_exists(name)) return -2;

    const char* target = name;
    if (target[0] == '/') target++;

    uint32_t now = rtc_get_unix_timestamp();

    int i = find_free_slot(target);
    if (i < 0) return i;

    strncpy(file_table[i].name, target, MIGFS_MAX_FILENAME - 1);
    file_table[i].name[MIGFS_MAX_FILENAME - 1] = '\0';
    file_table[i].size = size;
    file_table[i].flags = flags;
    file_table[i].data = data;
    file_table[i].created_time = now;
    file_table[i].modified_time = now;
    file_table[i].in_use = 1;
    file_table[i].dirty = 1;
    return 0;
}

migfs_file_t* migfs_open(const char* name) {
    if (!name || name[0] == '\0') return NULL;

    char clean_name[MIGFS_MAX_FILENAME];
    migfs_path_normalize(name, clean_name, sizeof(clean_name));

    const char* target = clean_name;
    if (target[0] == '/') target++;
    if (target[0] == '\0') return NULL;

    for (size_t i = 0; i < MIGFS_MAX_FILES; i++) {
        if (file_table[i].in_use) {
            const char* fname = file_table[i].name;
            if (fname[0] == '/') fname++;

            if (strcmp(fname, target) == 0 || strcasecmp(fname, target) == 0) {
                return &file_table[i];
            }
        }
    }

    return NULL;
}

const char* migfs_read(const char* name) {
    migfs_file_t* f = migfs_open(name);
    return f ? f->data : NULL;
}

int migfs_write(const char* name, const char* content, size_t size) {
    if (!name || name[0] == '\0') return -1;

    migfs_file_t* f = migfs_open(name);
    if (!f) {
        // Se nao existe, cria o arquivo
        return migfs_create(name, content, size, 0);
    }

    if (f->flags & MIGFS_FILE_READONLY) {
        return -2; // Arquivo somente leitura
    }

    char* data = new_buffer(content, size);
    if (!data) {
        return -3; // Falha de memoria no Heap
    }
    return replace_data(f, data, size);
}

int migfs_append(const char* name, const char* content, size_t size) {
    if (!name || name[0] == '\0' || size == 0) return 0;

    migfs_file_t* f = migfs_open(name);
    if (!f) {
        return migfs_create(name, content, size, 0);
    }

    if (f->flags & MIGFS_FILE_READONLY) {
        return -2;
    }

    size_t new_size = f->size + size;
    char* data = (char*)kmalloc(new_size + 1);
    if (!data) {
        return -3;
    }
    if (f->data) memcpy(data, f->data, f->size);
    memcpy(data + f->size, content, size);
    data[new_size] = '\0';
    return replace_data(f, data, new_size);
}

int migfs_touch(const char* name) {
    if (!name || name[0] == '\0') return -1;

    migfs_file_t* f = migfs_open(name);
    if (!f) {
        return migfs_create(name, "", 0, 0);
    }

    migfs_file_t updated = *f;
    updated.modified_time = rtc_get_unix_timestamp();
    int ret = commit_file((size_t)(f - file_table), &updated, 0);
    if (ret != 0) return ret;
    updated.dirty = 0;
    *f = updated;
    return 0;
}

int migfs_delete(const char* name) {
    if (!name || name[0] == '\0') return -1;

    migfs_file_t* f = migfs_open(name);
    if (!f) return -1;

    if (f->flags & MIGFS_FILE_READONLY) {
        return -2; // Nao e permitido deletar arquivo protegido
    }

    int ret = commit_delete((size_t)(f - file_table));
    if (ret != 0) return ret;

    kfree(f->data);
    memset(f, 0, sizeof(*f));
    return 0;
}

int migfs_exists(const char* name) {
    return migfs_open(name) != NULL;
}

int migfs_is_dir(const char* path) {
    if (!path || path[0] == '\0') return 1;

    char clean_name[MIGFS_MAX_FILENAME];
    migfs_path_normalize(path, clean_name, sizeof(clean_name));

    if (strcmp(clean_name, "/") == 0) return 1;

    const char* target = clean_name;
    if (target[0] == '/') target++;

    for (size_t i = 0; i < MIGFS_MAX_FILES; i++) {
        if (file_table[i].in_use) {
            const char* fname = file_table[i].name;
            if (fname[0] == '/') fname++;

            if ((strcmp(fname, target) == 0 || strcasecmp(fname, target) == 0) &&
                (file_table[i].flags & MIGFS_FILE_DIRECTORY)) {
                return 1;
            }

            size_t tlen = strlen(target);
            if (strncasecmp(fname, target, tlen) == 0 && fname[tlen] == '/') {
                return 1;
            }
        }
    }

    return 0;
}

int migfs_mkdir(const char* path) {
    if (!path || path[0] == '\0') return -1;

    char clean_name[MIGFS_MAX_FILENAME];
    migfs_path_normalize(path, clean_name, sizeof(clean_name));

    const char* target = clean_name;
    if (target[0] == '/') target++;
    if (target[0] == '\0') return -1;

    if (migfs_exists(target) || migfs_is_dir(target)) {
        return -2; // Ja existe
    }

    int slot = find_free_slot(target);
    if (slot < 0) return slot;

    migfs_file_t f;
    memset(&f, 0, sizeof(f));
    strncpy(f.name, target, MIGFS_MAX_FILENAME - 1);
    f.flags = MIGFS_FILE_DIRECTORY;
    f.created_time = rtc_get_unix_timestamp();
    f.modified_time = f.created_time;
    f.in_use = 1;

    int ret = commit_file((size_t)slot, &f, 1);
    if (ret != 0) return ret;
    file_table[slot] = f;
    return 0;
}

int migfs_rmdir(const char* path) {
    if (!path || path[0] == '\0') return -1;

    char clean_name[MIGFS_MAX_FILENAME];
    migfs_path_normalize(path, clean_name, sizeof(clean_name));

    const char* target = clean_name;
    if (target[0] == '/') target++;
    if (target[0] == '\0') return -1;

    size_t tlen = strlen(target);

    // Verifica se ha arquivos dentro da pasta
    for (size_t i = 0; i < MIGFS_MAX_FILES; i++) {
        if (file_table[i].in_use) {
            const char* fname = file_table[i].name;
            if (fname[0] == '/') fname++;

            if (strncasecmp(fname, target, tlen) == 0 && fname[tlen] == '/') {
                return -2; // Diretorio nao vazio
            }
        }
    }

    for (size_t i = 0; i < MIGFS_MAX_FILES; i++) {
        if (file_table[i].in_use) {
            const char* fname = file_table[i].name;
            if (fname[0] == '/') fname++;

            if ((strcmp(fname, target) == 0 || strcasecmp(fname, target) == 0) &&
                (file_table[i].flags & MIGFS_FILE_DIRECTORY)) {
                int ret = commit_delete(i);
                if (ret != 0) return ret;

                kfree(file_table[i].data);
                memset(&file_table[i], 0, sizeof(file_table[i]));
                return 0;
            }
        }
    }

    return -3;
}

int migfs_move(const char* src, const char* dest) {
    if (!src || !dest || src[0] == '\0' || dest[0] == '\0') return -1;

    migfs_file_t* sf = migfs_open(src);
    if (!sf) return -1;

    if (sf->flags & MIGFS_FILE_READONLY) return -2;

    char clean_dest[MIGFS_MAX_FILENAME];
    migfs_path_normalize(dest, clean_dest, sizeof(clean_dest));

    const char* d_target = clean_dest;
    if (d_target[0] == '/') d_target++;

    char new_path[MIGFS_MAX_FILENAME];

    if (migfs_is_dir(clean_dest)) {
        const char* base_name = sf->name;
        char* last_slash = strrchr(sf->name, '/');
        if (last_slash) base_name = last_slash + 1;

        if (d_target[0] == '\0') {
            strncpy(new_path, base_name, MIGFS_MAX_FILENAME - 1);
        } else {
            strncpy(new_path, d_target, MIGFS_MAX_FILENAME - 1);
            new_path[MIGFS_MAX_FILENAME - 1] = '\0';
            strncat(new_path, "/", MIGFS_MAX_FILENAME - strlen(new_path) - 1);
            strncat(new_path, base_name, MIGFS_MAX_FILENAME - strlen(new_path) - 1);
        }
    } else {
        strncpy(new_path, d_target, MIGFS_MAX_FILENAME - 1);
    }
    new_path[MIGFS_MAX_FILENAME - 1] = '\0';

    // Monta os nomes novos em next_table, grava a tabela e so entao renomeia na RAM
    static uint8_t renamed[MIGFS_MAX_FILES];
    memset(renamed, 0, sizeof(renamed));
    memcpy(next_table, disk_table, sizeof(next_table));

    if (sf->flags & MIGFS_FILE_DIRECTORY) {
        char old_prefix[MIGFS_MAX_FILENAME];
        char new_prefix[MIGFS_MAX_FILENAME];
        snprintf(old_prefix, sizeof(old_prefix), "%s/", sf->name);
        snprintf(new_prefix, sizeof(new_prefix), "%s/", new_path);

        size_t old_plen = strlen(old_prefix);
        for (size_t i = 0; i < MIGFS_MAX_FILES; i++) {
            if (file_table[i].in_use && &file_table[i] != sf) {
                if (strncmp(file_table[i].name, old_prefix, old_plen) == 0) {
                    char child_new[MIGFS_MAX_FILENAME];
                    snprintf(child_new, sizeof(child_new), "%s%s", new_prefix, file_table[i].name + old_plen);
                    memset(next_table[i].name, 0, MIGFS_MAX_FILENAME);
                    strncpy(next_table[i].name, child_new, MIGFS_MAX_FILENAME - 1);
                    renamed[i] = 1;
                }
            }
        }
    }

    size_t slot = (size_t)(sf - file_table);
    uint32_t now = rtc_get_unix_timestamp();
    memset(next_table[slot].name, 0, MIGFS_MAX_FILENAME);
    strncpy(next_table[slot].name, new_path, MIGFS_MAX_FILENAME - 1);
    next_table[slot].modified_time = now;
    renamed[slot] = 1;

    if (migfs_is_disk_backed) {
        int ret = commit_next_table();
        if (ret != 0) return ret;
    }

    for (size_t i = 0; i < MIGFS_MAX_FILES; i++) {
        if (renamed[i]) memcpy(file_table[i].name, next_table[i].name, MIGFS_MAX_FILENAME);
    }
    sf->modified_time = now;
    return 0;
}

int migfs_copy(const char* src, const char* dest) {
    if (!src || !dest || src[0] == '\0' || dest[0] == '\0') return -1;

    migfs_file_t* sf = migfs_open(src);
    if (!sf) return -1;

    char clean_dest[MIGFS_MAX_FILENAME];
    migfs_path_normalize(dest, clean_dest, sizeof(clean_dest));

    const char* d_target = clean_dest;
    if (d_target[0] == '/') d_target++;

    char new_path[MIGFS_MAX_FILENAME];

    if (migfs_is_dir(clean_dest)) {
        const char* base_name = sf->name;
        char* last_slash = strrchr(sf->name, '/');
        if (last_slash) base_name = last_slash + 1;

        if (d_target[0] == '\0') {
            strncpy(new_path, base_name, MIGFS_MAX_FILENAME - 1);
        } else {
            strncpy(new_path, d_target, MIGFS_MAX_FILENAME - 1);
            new_path[MIGFS_MAX_FILENAME - 1] = '\0';
            strncat(new_path, "/", MIGFS_MAX_FILENAME - strlen(new_path) - 1);
            strncat(new_path, base_name, MIGFS_MAX_FILENAME - strlen(new_path) - 1);
        }
    } else {
        strncpy(new_path, d_target, MIGFS_MAX_FILENAME - 1);
    }
    new_path[MIGFS_MAX_FILENAME - 1] = '\0';

    if (sf->flags & MIGFS_FILE_DIRECTORY) {
        return migfs_mkdir(new_path);
    } else {
        return migfs_create(new_path, sf->data, sf->size, sf->flags & ~MIGFS_FILE_READONLY);
    }
}

int migfs_get_dir_items(const char* dir_path, migfs_dir_item_t* items, size_t max_items, size_t* out_count) {
    if (!items || max_items == 0 || !out_count) return -1;
    *out_count = 0;

    char clean_dir[MIGFS_MAX_FILENAME];
    migfs_path_normalize(dir_path, clean_dir, sizeof(clean_dir));

    const char* target = clean_dir;
    if (target[0] == '/') target++;
    size_t target_len = strlen(target);

    size_t count = 0;

    // Adiciona ".." para subir de nivel caso nao esteja na raiz
    if (strcmp(clean_dir, "/") != 0 && count < max_items) {
        strncpy(items[count].name, "..", MIGFS_MAX_FILENAME - 1);
        items[count].name[MIGFS_MAX_FILENAME - 1] = '\0';
        char parent[MIGFS_MAX_FILENAME];
        migfs_get_parent_dir(clean_dir, parent, sizeof(parent));
        strncpy(items[count].full_path, parent, MIGFS_MAX_FILENAME - 1);
        items[count].full_path[MIGFS_MAX_FILENAME - 1] = '\0';
        items[count].size = 0;
        items[count].flags = MIGFS_FILE_DIRECTORY;
        items[count].is_dir = 1;
        items[count].created_time = 0;
        items[count].modified_time = 0;
        count++;
    }

    for (size_t i = 0; i < MIGFS_MAX_FILES && count < max_items; i++) {
        if (!file_table[i].in_use) continue;

        const char* fname = file_table[i].name;
        if (fname[0] == '/') fname++;
        if (fname[0] == '\0') continue;

        size_t flen = strlen(fname);

        if (target_len == 0) {
            // Listagem da raiz: pega arquivos sem barra ou captura pastas de topo
            char* slash = strchr(fname, '/');
            if (!slash) {
                strncpy(items[count].name, fname, MIGFS_MAX_FILENAME - 1);
                items[count].name[MIGFS_MAX_FILENAME - 1] = '\0';
                migfs_path_combine(clean_dir, fname, items[count].full_path, sizeof(items[count].full_path));
                items[count].size = file_table[i].size;
                items[count].flags = file_table[i].flags;
                items[count].is_dir = (file_table[i].flags & MIGFS_FILE_DIRECTORY) ? 1 : 0;
                items[count].created_time = file_table[i].created_time;
                items[count].modified_time = file_table[i].modified_time;
                count++;
            } else {
                size_t dlen = slash - fname;
                char dirname[MIGFS_MAX_FILENAME];
                if (dlen >= MIGFS_MAX_FILENAME) dlen = MIGFS_MAX_FILENAME - 1;
                strncpy(dirname, fname, dlen);
                dirname[dlen] = '\0';

                int already = 0;
                for (size_t k = 0; k < count; k++) {
                    if (strcmp(items[k].name, dirname) == 0) {
                        already = 1;
                        break;
                    }
                }
                if (!already && count < max_items) {
                    strncpy(items[count].name, dirname, MIGFS_MAX_FILENAME - 1);
                    items[count].name[MIGFS_MAX_FILENAME - 1] = '\0';
                    migfs_path_combine(clean_dir, dirname, items[count].full_path, sizeof(items[count].full_path));
                    items[count].size = 0;
                    items[count].flags = MIGFS_FILE_DIRECTORY;
                    items[count].is_dir = 1;
                    items[count].created_time = file_table[i].created_time;
                    items[count].modified_time = file_table[i].modified_time;
                    count++;
                }
            }
        } else {
            // Listagem de subdiretorio: ex: target = "docs"
            if (flen > target_len && strncasecmp(fname, target, target_len) == 0 && fname[target_len] == '/') {
                const char* rel = fname + target_len + 1;
                char* slash = strchr(rel, '/');
                if (!slash) {
                    strncpy(items[count].name, rel, MIGFS_MAX_FILENAME - 1);
                    items[count].name[MIGFS_MAX_FILENAME - 1] = '\0';
                    migfs_path_combine(clean_dir, rel, items[count].full_path, sizeof(items[count].full_path));
                    items[count].size = file_table[i].size;
                    items[count].flags = file_table[i].flags;
                    items[count].is_dir = (file_table[i].flags & MIGFS_FILE_DIRECTORY) ? 1 : 0;
                    items[count].created_time = file_table[i].created_time;
                    items[count].modified_time = file_table[i].modified_time;
                    count++;
                } else {
                    size_t dlen = slash - rel;
                    char dirname[MIGFS_MAX_FILENAME];
                    if (dlen >= MIGFS_MAX_FILENAME) dlen = MIGFS_MAX_FILENAME - 1;
                    strncpy(dirname, rel, dlen);
                    dirname[dlen] = '\0';

                    int already = 0;
                    for (size_t k = 0; k < count; k++) {
                        if (strcmp(items[k].name, dirname) == 0) {
                            already = 1;
                            break;
                        }
                    }
                    if (!already && count < max_items) {
                        strncpy(items[count].name, dirname, MIGFS_MAX_FILENAME - 1);
                        items[count].name[MIGFS_MAX_FILENAME - 1] = '\0';
                        migfs_path_combine(clean_dir, dirname, items[count].full_path, sizeof(items[count].full_path));
                        items[count].size = 0;
                        items[count].flags = MIGFS_FILE_DIRECTORY;
                        items[count].is_dir = 1;
                        items[count].created_time = file_table[i].created_time;
                        items[count].modified_time = file_table[i].modified_time;
                        count++;
                    }
                }
            }
        }
    }

    *out_count = count;
    return 0;
}

size_t migfs_get_file_count(void) {
    size_t count = 0;
    for (size_t i = 0; i < MIGFS_MAX_FILES; i++) {
        if (file_table[i].in_use) {
            count++;
        }
    }
    return count;
}

size_t migfs_get_total_used_bytes(void) {
    size_t total = 0;
    for (size_t i = 0; i < MIGFS_MAX_FILES; i++) {
        if (file_table[i].in_use) {
            total += file_table[i].size;
        }
    }
    return total;
}

migfs_file_t* migfs_get_file_by_index(size_t index) {
    if (index >= MIGFS_MAX_FILES) return NULL;
    if (file_table[index].in_use) {
        return &file_table[index];
    }
    return NULL;
}


