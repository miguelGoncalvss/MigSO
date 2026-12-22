<#
.SYNOPSIS
    Script de build, linkagem e inicializacao do migOS.
.DESCRIPTION
    Compila o bootloader (NASM 16-bit), o kernel (x86 32-bit Assembly/C),
    drivers, libc e shell em uma imagem de disco inicializavel migOS.img.
.PARAMETER NoRun
    Se definido, compila e gera a imagem sem iniciar o QEMU.
.PARAMETER Clean
    Se definido, apenas limpa os artefatos de compilacao anteriores.
.PARAMETER Rom
    Caminho de uma ROM de Game Boy sua, incluida na imagem como pokemon.gb. O projeto nao distribui ROMs.
#>

param(
    [switch]$NoRun,
    [switch]$Clean,
    [switch]$Rebuild,
    [switch]$Serial,
    [switch]$Windowed,
    [switch]$InstallTest,
    [switch]$BootInstalled,
    [switch]$DirectBoot,
    [string]$Resolution = "",
    [string]$Rom = "",
    [ValidateSet("sdl", "gtk")][string]$Display = "sdl"
)

$ErrorActionPreference = "Stop"

# ============================================================
# 1. Configuracao do Ambiente & PATH
# ============================================================
$DevKitPath = "C:\w64devkit\bin"
if ((Test-Path $DevKitPath) -and ($env:Path -notlike "*$DevKitPath*")) {
    $env:Path = "$DevKitPath;" + $env:Path
}

# Localiza o montador NASM
$NasmExec = $null
if (Test-Path ".\nasm.exe") {
    $NasmExec = ".\nasm.exe"
} elseif (Get-Command nasm -ErrorAction SilentlyContinue) {
    $NasmExec = "nasm"
} elseif (Test-Path "boot\nasm.exe") {
    $NasmExec = "boot\nasm.exe"
} else {
    Write-Error "[ERRO] Executavel do NASM (nasm.exe) nao encontrado!"
    exit 1
}

# ============================================================
# 2. Diretorios & Limpeza
# ============================================================
$BuildDir = "$PSScriptRoot\build"

Write-Host "========================================" -ForegroundColor Cyan
Write-Host "   migOS Build System - v0.6            " -ForegroundColor Green
Write-Host "========================================" -ForegroundColor Cyan

# Fecha instancias anteriores do QEMU para liberar o arquivo de imagem
try {
    Get-Process -Name "qemu-system-x86_64", "qemu-system-i386" -ErrorAction SilentlyContinue | Stop-Process -Force -ErrorAction SilentlyContinue
    Start-Sleep -Milliseconds 150
} catch {}

Write-Host "[1/7] Preparando diretorio de build e preservando saves..." -ForegroundColor Yellow
if (-not (Test-Path $BuildDir)) {
    New-Item -ItemType Directory -Path $BuildDir | Out-Null
}

# Preserva saves (*.sav) do migOS.img anterior ANTES de limpar/regerar a imagem!
$MIGFS_SUPER_LBA = 1025
$MIGFS_FILE_TABLE_LBA = 1026
$MIGFS_DATA_START_LBA = 1035
$MIGFS_MAGIC = 0x4D494746

$PreservedSaves = @()
$PrevImgPath = "$PSScriptRoot\migOS.img"
if ((Test-Path $PrevImgPath) -and (-not $Clean)) {
    try {
        $PrevData = [System.IO.File]::ReadAllBytes($PrevImgPath)
        if ($PrevData.Length -ge ($MIGFS_SUPER_LBA * 512 + 4)) {
            $PrevMagic = [System.BitConverter]::ToUInt32($PrevData, $MIGFS_SUPER_LBA * 512)
            if ($PrevMagic -eq $MIGFS_MAGIC) {
                $TableOffset = $MIGFS_FILE_TABLE_LBA * 512
                for ($ei = 0; $ei -lt 64; $ei++) {
                    $EntryOff = $TableOffset + ($ei * 64)
                    $InUse = [System.BitConverter]::ToUInt32($PrevData, $EntryOff + 48)
                    if ($InUse -eq 1) {
                        $NameBytes = [byte[]]::new(32)
                        [System.Array]::Copy($PrevData, $EntryOff, $NameBytes, 0, 32)
                        $NullPos = [System.Array]::IndexOf($NameBytes, [byte]0)
                        if ($NullPos -lt 0) { $NullPos = 32 }
                        $FName = [System.Text.Encoding]::ASCII.GetString($NameBytes, 0, $NullPos).Trim()
                        $FSize = [System.BitConverter]::ToUInt32($PrevData, $EntryOff + 32)
                        $FStartSec = [System.BitConverter]::ToUInt32($PrevData, $EntryOff + 40)

                        if (($FName.EndsWith(".sav") -or $FName -eq "migsearch.idx") -and $FSize -gt 0 -and $FStartSec -gt 0) {
                            $SavDataOffset = $FStartSec * 512
                            if ($SavDataOffset + $FSize -le $PrevData.Length) {
                                $SavBytes = [byte[]]::new($FSize)
                                [System.Array]::Copy($PrevData, $SavDataOffset, $SavBytes, 0, $FSize)
                                Write-Host "      [Persist] Preservando arquivo persistente '$FName' ($FSize bytes)!" -ForegroundColor Green
                                $PreservedSaves += @{ Name = $FName; Bytes = $SavBytes; Flags = 0 }
                            }
                        }
                    }
                }
            }
        }
    } catch {}
}

if ($Clean -or $Rebuild) {
    Remove-Item -Path "$BuildDir\*" -Recurse -Force -ErrorAction SilentlyContinue
}

# Limpeza de binarios residuais na raiz
Remove-Item "$PSScriptRoot\*.bin", "$PSScriptRoot\*.o", "$PSScriptRoot\*.tmp", "$PSScriptRoot\migOS.img" -Force -ErrorAction SilentlyContinue

if ($Clean) {
    Write-Host "[OK] Limpeza concluida com sucesso." -ForegroundColor Green
    exit 0
}

# Timestamp do header mais recente para compilacao incremental segura
$LatestHeaderTime = (Get-ChildItem -Path "$PSScriptRoot\include" -Recurse -Filter "*.h" | Sort-Object LastWriteTimeUtc -Descending | Select-Object -First 1).LastWriteTimeUtc

function Test-NeedsCompile {
    param([string]$SrcPath, [string]$ObjPath, [bool]$CheckHeaders)
    if ($Rebuild -or (-not (Test-Path $ObjPath))) { return $true }
    $objTime = (Get-Item $ObjPath).LastWriteTimeUtc
    $srcTime = (Get-Item $SrcPath).LastWriteTimeUtc
    if ($srcTime -gt $objTime) { return $true }
    if ($CheckHeaders -and $LatestHeaderTime -and ($LatestHeaderTime -gt $objTime)) { return $true }
    return $false
}

# ============================================================
# 3. Montagem dos Arquivos Assembly
# ============================================================
Write-Host "[2/7] Montando Bootloader e Assembly..." -ForegroundColor Yellow

# Bootloader Stage 1 (16-bit MBR - 512 bytes)
if (Test-NeedsCompile "boot\boot.asm" "$BuildDir\boot.bin" $false) {
    & $NasmExec -f bin "boot\boot.asm" -o "$BuildDir\boot.bin"
    if ($LASTEXITCODE -ne 0) { throw "Falha na montagem de boot.asm" }
}

# Bootloader Stage 2 (E820 + VESA VBE + Kernel @1MB - 4096 bytes)
if (Test-NeedsCompile "boot\stage2.asm" "$BuildDir\stage2.bin" $false) {
    & $NasmExec -f bin "boot\stage2.asm" -o "$BuildDir\stage2.bin"
    if ($LASTEXITCODE -ne 0) { throw "Falha na montagem de stage2.asm" }
}

# Entry Point do Kernel (32-bit Protected Mode)
if (Test-NeedsCompile "kernel\arch\i386\kernel_entry.asm" "$BuildDir\kernel_entry.o" $false) {
    & $NasmExec -f win32 "kernel\arch\i386\kernel_entry.asm" -o "$BuildDir\kernel_entry.o"
    if ($LASTEXITCODE -ne 0) { throw "Falha na montagem de kernel_entry.asm" }
}

# GDT & TSS Flush Assembly Helpers
if (Test-NeedsCompile "kernel\arch\i386\gdt_asm.asm" "$BuildDir\gdt_asm.o" $false) {
    & $NasmExec -f win32 "kernel\arch\i386\gdt_asm.asm" -o "$BuildDir\gdt_asm.o"
    if ($LASTEXITCODE -ne 0) { throw "Falha na montagem de gdt_asm.asm" }
}

# ISR Assembly Stubs (Excecoes de CPU, Timer Preemptivo, Yield e Syscalls)
if (Test-NeedsCompile "kernel\arch\i386\isr_asm.asm" "$BuildDir\isr_asm.o" $false) {
    & $NasmExec -f win32 "kernel\arch\i386\isr_asm.asm" -o "$BuildDir\isr_asm.o"
    if ($LASTEXITCODE -ne 0) { throw "Falha na montagem de isr_asm.asm" }
}

# ============================================================
# 4. Compilacao dos Modulos C
# ============================================================
Write-Host "[3/7] Compilando modulos C do Kernel, Drivers, LibC e Shell..." -ForegroundColor Yellow

$GccFlags = @(
    "-m32",
    "-std=gnu99",
    "-ffreestanding",
    "-fno-pie",
    "-fno-stack-protector",
    "-fno-asynchronous-unwind-tables",
    "-funsigned-char",
    "-mno-stack-arg-probe",
    "-m80387",
    "-mfpmath=387",
    "-mno-sse",
    "-mno-sse2",
    "-O2",
    "-Wall",
    "-Wextra",
    "-Werror=implicit-function-declaration",
    "-Wno-unused-parameter",
    "-Wno-unused-variable",
    "-Wno-unused-but-set-variable",
    "-Wno-missing-field-initializers",
    "-Wno-sign-compare",
    "-Wno-unused-function",
    "-I$PSScriptRoot\include",
    "-I$PSScriptRoot\include\kernel",
    "-I$PSScriptRoot\include\arch\i386",
    "-I$PSScriptRoot\include\drivers",
    "-I$PSScriptRoot\include\net",
    "-I$PSScriptRoot\include\search",
    "-I$PSScriptRoot\include\fs",
    "-I$PSScriptRoot\include\libc",
    "-I$PSScriptRoot\include\shell",
    "-I$PSScriptRoot\include\gui",
    "-I$PSScriptRoot\include\games",
    "-I$PSScriptRoot\include\editor",
    "-I$PSScriptRoot\include\interpreter",
    "-I$PSScriptRoot\include\emulator",
    "-I$PSScriptRoot\include\installer"
)

$Core_Sources = @(
    @{ Src = "kernel\kernel.c";                    Obj = "$BuildDir\kernel.o" },
    @{ Src = "kernel\sysconfig.c";                 Obj = "$BuildDir\sysconfig.o" },
    @{ Src = "kernel\bench.c";                     Obj = "$BuildDir\bench.o" },
    @{ Src = "kernel\arch\i386\cpu.c";             Obj = "$BuildDir\cpu.o" },
    @{ Src = "kernel\arch\i386\gdt.c";             Obj = "$BuildDir\gdt.o" },
    @{ Src = "kernel\arch\i386\idt.c";             Obj = "$BuildDir\idt.o" },
    @{ Src = "kernel\arch\i386\isr.c";             Obj = "$BuildDir\isr.o" },
    @{ Src = "kernel\arch\i386\pic.c";             Obj = "$BuildDir\pic.o" },
    @{ Src = "kernel\arch\i386\timer.c";           Obj = "$BuildDir\timer.o" },
    @{ Src = "kernel\memory\pmm.c";                Obj = "$BuildDir\pmm.o" },
    @{ Src = "kernel\memory\kheap.c";              Obj = "$BuildDir\kheap.o" },
    @{ Src = "kernel\memory\vmm.c";                Obj = "$BuildDir\vmm.o" },
    @{ Src = "kernel\task\task.c";                 Obj = "$BuildDir\task.o" },
    @{ Src = "kernel\syscall\syscall.c";           Obj = "$BuildDir\syscall.o" },
    @{ Src = "kernel\fs\migfs.c";                  Obj = "$BuildDir\migfs.o" },
    @{ Src = "kernel\fs\vfs.c";                    Obj = "$BuildDir\vfs.o" },
    @{ Src = "kernel\installer\setup.c";           Obj = "$BuildDir\setup.o" },
    @{ Src = "kernel\editor\editor.c";             Obj = "$BuildDir\editor.o" },
    @{ Src = "kernel\interpreter\txt_interp.c";    Obj = "$BuildDir\txt_interp.o" },
    @{ Src = "kernel\emulator\gameboy.c";          Obj = "$BuildDir\gameboy.o" },
    @{ Src = "kernel\drivers\pci\pci.c";           Obj = "$BuildDir\pci.o" },
    @{ Src = "kernel\drivers\bga\bga.c";           Obj = "$BuildDir\bga.o" },
    @{ Src = "kernel\drivers\video\fb.c";          Obj = "$BuildDir\fb.o" },
    @{ Src = "kernel\drivers\video\gpu.c";         Obj = "$BuildDir\gpu.o" },
    @{ Src = "kernel\drivers\serial\serial.c";     Obj = "$BuildDir\serial.o" },
    @{ Src = "kernel\drivers\vga\vga.c";           Obj = "$BuildDir\vga.o" },
    @{ Src = "kernel\drivers\disk\ata.c";          Obj = "$BuildDir\ata.o" },
    @{ Src = "kernel\drivers\disk\ahci.c";         Obj = "$BuildDir\ahci.o" },
    @{ Src = "kernel\drivers\disk\disk.c";         Obj = "$BuildDir\disk.o" },
    @{ Src = "kernel\drivers\net\e1000.c";         Obj = "$BuildDir\e1000.o" },
    @{ Src = "kernel\net\net.c";                   Obj = "$BuildDir\net.o" },
    @{ Src = "kernel\net\net_sec.c";               Obj = "$BuildDir\net_sec.o" },
    @{ Src = "kernel\net\tcp.c";                   Obj = "$BuildDir\tcp.o" },
    @{ Src = "kernel\net\tls.c";                   Obj = "$BuildDir\tls.o" },
    @{ Src = "kernel\net\http.c";                  Obj = "$BuildDir\http.o" },
    @{ Src = "kernel\search\search_index.c";       Obj = "$BuildDir\search_index.o" },
    @{ Src = "kernel\search\search_crawl.c";       Obj = "$BuildDir\search_crawl.o" },
    @{ Src = "kernel\search\search_html.c";        Obj = "$BuildDir\search_html.o" },
    @{ Src = "kernel\drivers\rtc\rtc.c";           Obj = "$BuildDir\rtc.o" },
    @{ Src = "kernel\drivers\sound\sound.c";       Obj = "$BuildDir\sound.o" },
    @{ Src = "kernel\drivers\keyboard\keyboard.c"; Obj = "$BuildDir\keyboard.o" },
    @{ Src = "kernel\drivers\mouse\mouse.c";       Obj = "$BuildDir\mouse.o" },
    @{ Src = "kernel\gui\gfx.c";                   Obj = "$BuildDir\gfx.o" },
    @{ Src = "kernel\gui\apps\app_sysmon.c";       Obj = "$BuildDir\app_sysmon.o" },
    @{ Src = "kernel\gui\apps\app_net.c";          Obj = "$BuildDir\app_net.o" },
    @{ Src = "kernel\gui\apps\browser_img.c";      Obj = "$BuildDir\browser_img.o" },
    @{ Src = "kernel\gui\apps\browser_html.c";     Obj = "$BuildDir\browser_html.o" },
    @{ Src = "kernel\gui\apps\app_browser.c";      Obj = "$BuildDir\app_browser.o" },
    @{ Src = "kernel\gui\gui.c";                   Obj = "$BuildDir\gui.o" },
    @{ Src = "kernel\games\snake.c";               Obj = "$BuildDir\snake.o" },
    @{ Src = "libc\string.c";                      Obj = "$BuildDir\string.o" },
    @{ Src = "libc\stdlib.c";                      Obj = "$BuildDir\stdlib.o" },
    @{ Src = "libc\stdio.c";                       Obj = "$BuildDir\stdio.o" },
    @{ Src = "libc\time.c";                        Obj = "$BuildDir\time.o" },
    @{ Src = "shell\readline.c";                   Obj = "$BuildDir\readline.o" },
    @{ Src = "shell\cmd_hw.c";                     Obj = "$BuildDir\cmd_hw.o" },
    @{ Src = "shell\shell.c";                      Obj = "$BuildDir\shell.o" }
)

$CompiledCount = 0
foreach ($item in $Core_Sources) {
    if (Test-NeedsCompile $item.Src $item.Obj $true) {
        & gcc @GccFlags -c $item.Src -o $item.Obj
        if ($LASTEXITCODE -ne 0) { throw "Erro ao compilar $($item.Src)" }
        $CompiledCount++
    }
}
Write-Host "      Modulos recompilados: $CompiledCount / $($Core_Sources.Count)" -ForegroundColor Gray

# ============================================================
# 5. Linkagem do Kernel
# ============================================================
Write-Host "[4/7] Linkando modulos do Kernel e GUI..." -ForegroundColor Yellow

# ATENCAO: kernel_entry.o DEVE ser o primeiro objeto para posicionar _start em 0x00100000
$LinkObjects = @(
    "$BuildDir\kernel_entry.o",
    "$BuildDir\gdt_asm.o",
    "$BuildDir\isr_asm.o",
    "$BuildDir\kernel.o",
    "$BuildDir\sysconfig.o",
    "$BuildDir\bench.o",
    "$BuildDir\cpu.o",
    "$BuildDir\gdt.o",
    "$BuildDir\idt.o",
    "$BuildDir\isr.o",
    "$BuildDir\pic.o",
    "$BuildDir\timer.o",
    "$BuildDir\pmm.o",
    "$BuildDir\kheap.o",
    "$BuildDir\vmm.o",
    "$BuildDir\task.o",
    "$BuildDir\syscall.o",
    "$BuildDir\migfs.o",
    "$BuildDir\vfs.o",
    "$BuildDir\setup.o",
    "$BuildDir\editor.o",
    "$BuildDir\txt_interp.o",
    "$BuildDir\gameboy.o",
    "$BuildDir\pci.o",
    "$BuildDir\bga.o",
    "$BuildDir\fb.o",
    "$BuildDir\gpu.o",
    "$BuildDir\serial.o",
    "$BuildDir\vga.o",
    "$BuildDir\ata.o",
    "$BuildDir\ahci.o",
    "$BuildDir\disk.o",
    "$BuildDir\e1000.o",
    "$BuildDir\net.o",
    "$BuildDir\net_sec.o",
    "$BuildDir\tcp.o",
    "$BuildDir\tls.o",
    "$BuildDir\http.o",
    "$BuildDir\search_index.o",
    "$BuildDir\search_crawl.o",
    "$BuildDir\search_html.o",
    "$BuildDir\rtc.o",
    "$BuildDir\sound.o",
    "$BuildDir\keyboard.o",
    "$BuildDir\mouse.o",
    "$BuildDir\gfx.o",
    "$BuildDir\app_sysmon.o",
    "$BuildDir\app_net.o",
    "$BuildDir\browser_img.o",
    "$BuildDir\browser_html.o",
    "$BuildDir\app_browser.o",
    "$BuildDir\gui.o",
    "$BuildDir\snake.o",
    "$BuildDir\string.o",
    "$BuildDir\stdlib.o",
    "$BuildDir\stdio.o",
    "$BuildDir\time.o",
    "$BuildDir\readline.o",
    "$BuildDir\cmd_hw.o",
    "$BuildDir\shell.o"
)

& ld -m i386pe --image-base 0x0 -T "linker.ld" @LinkObjects -o "$BuildDir\kernel.tmp"
if ($LASTEXITCODE -ne 0) { throw "Erro durante o processo de linkagem (ld)" }

& objcopy -O binary "$BuildDir\kernel.tmp" "$BuildDir\kernel.bin"
if ($LASTEXITCODE -ne 0) { throw "Erro ao extrair imagem binaria do Kernel (objcopy)" }

# ============================================================
# 6. Padding do Kernel & Criacao da Imagem Final
# ============================================================
Write-Host "[5/7] Gerando imagem de disco (migOS.img)..." -ForegroundColor Yellow

# Layout do disco: LBA 0 = Stage1 (512B), LBA 1..8 = Stage2 (4KB), LBA 9..968 = Kernel (480KB), LBA 1025+ = MIGFS
$SectorSize = 512
$TargetSectors = 960
$TargetKernelSize = $TargetSectors * $SectorSize
$DiskTotalSectors = 32768 # 16 MB
$DiskTotalSize = $DiskTotalSectors * $SectorSize

$RawKernelData = [System.IO.File]::ReadAllBytes("$BuildDir\kernel.bin")
$CurrentKernelSize = $RawKernelData.Length

Write-Host "      Tamanho do Kernel compilado: $CurrentKernelSize bytes / Limite: $TargetKernelSize bytes" -ForegroundColor Gray

if ($CurrentKernelSize -gt $TargetKernelSize) {
    Write-Error "[ERRO FATAL] O Kernel ($CurrentKernelSize bytes) ultrapassou o limite de $TargetKernelSize bytes ($TargetSectors setores)!"
    exit 1
}

$PaddedKernelData = [byte[]]::new($TargetKernelSize)
[System.Array]::Copy($RawKernelData, $PaddedKernelData, $CurrentKernelSize)
[System.IO.File]::WriteAllBytes("$BuildDir\kernel_padded.bin", $PaddedKernelData)

# Le Stage 1 (512 bytes) e Stage 2 (4096 bytes)
$BootData   = [System.IO.File]::ReadAllBytes("$BuildDir\boot.bin")
$Stage2Data = [System.IO.File]::ReadAllBytes("$BuildDir\stage2.bin")

# Cria a imagem de disco final de 16MB (32768 setores)
$FinalImageData = [byte[]]::new($DiskTotalSize)
[System.Array]::Copy($BootData, 0, $FinalImageData, 0, $BootData.Length)
[System.Array]::Copy($Stage2Data, 0, $FinalImageData, 512, $Stage2Data.Length)
$KernelOffset = 9 * $SectorSize
[System.Array]::Copy($PaddedKernelData, 0, $FinalImageData, $KernelOffset, $PaddedKernelData.Length)

# ============================================================
# Formatacao e Injecao de Arquivos no MIGFS (LBA 1025+)
# ============================================================
$FilesToPack = @()

$DefaultReadme = @"
====================================================
           BEM-VINDO AO migOS (v0.5)               
====================================================

migOS eh um Sistema Operacional x86 (IA-32) desenvolvido
do zero por Miguel para a disciplina de Sistemas Operacionais.

Principais componentes ativos:
 [OK] Bootloader MBR (16-bit) -> Protected Mode (32-bit)
 [OK] GDT (4GB Flat) e IDT (256 Vetores de Interrupcao)
 [OK] PIC 8259A & PIT 8254 Timer (100 Hz)
 [OK] Driver de Teclado PS/2 (Shift, Caps, Setas, Modificadores)
 [OK] Driver de Video VGA 80x25 / BGA 640x480 True Color
 [OK] PMM (Physical Memory Manager - Frames 4KB Bitmap)
 [OK] KHeap (Alocador de Heap kmalloc / kfree)
 [OK] MIGFS Persistente com Gravacao em Disco ATA/IDE
 [OK] Editor de Texto Visual (CLI: 'edit'/'nano' & GUI: 'TextEdit')
 [OK] Interpretador e Executor de Scripts .txt ('run'/'exec')
 [OK] Emulador de Game Boy Nativo Bare-Metal ('pokemon'/'gameboy')

Comandos disponiveis no shell:
 - pokemon / gameboy    : Emulador de Game Boy (build.ps1 -Rom)
 - ls                   : Lista os arquivos do disco
 - cat <arquivo>        : Exibe o conteudo de um arquivo
 - edit / nano <arq>    : Abre o Editor de Texto no Terminal
 - run / exec <arq.txt> : Executa script ou interpretador .txt
 - calc <expressao>     : Avalia expressoes matematicas
 - gui / desktop        : Inicia a Interface Grafica System 7
"@

$DefaultDemo = @"
# Script Demonstrativo do migOS
echo ====================================
echo   Iniciando Script de Teste migOS   
echo ====================================
set A=50
set B=25
calc `$A + `$B * 2
echo Calculo realizado com sucesso!
ls
"@

$DefaultCalc = @"
# Script de Calculo
set RAIO=10
set PI=3
calc `$PI * `$RAIO * `$RAIO
echo Area calculada!
"@

$DefaultManual = @"
Manual migOS:
- Comandos CLI: ls, cd, pwd, mkdir, rmdir, mv, cp, rm, touch, write, cat, edit, run
- GUI Desktop: Duplo clique para abrir pastas/arquivos, use botoes para criar pastas, mover, copiar e excluir!
"@

$DefaultScript = @"
# Script em Subpasta
echo ====================================
echo   Executando Script em /scripts!    
echo ====================================
calc 15 * 6
echo [OK] Script concluido!
"@

$FilesToPack += @{ Name = "readme.txt"; Bytes = [System.Text.Encoding]::ASCII.GetBytes($DefaultReadme); Flags = 1 }
$FilesToPack += @{ Name = "demo.txt";   Bytes = [System.Text.Encoding]::ASCII.GetBytes($DefaultDemo);   Flags = 0 }
$FilesToPack += @{ Name = "calc.txt";   Bytes = [System.Text.Encoding]::ASCII.GetBytes($DefaultCalc);   Flags = 0 }
$FilesToPack += @{ Name = "docs";       Bytes = [byte[]]::new(0);                                      Flags = 4 }
$FilesToPack += @{ Name = "docs/manual.txt"; Bytes = [System.Text.Encoding]::ASCII.GetBytes($DefaultManual); Flags = 0 }
$FilesToPack += @{ Name = "scripts";    Bytes = [byte[]]::new(0);                                      Flags = 4 }
$FilesToPack += @{ Name = "scripts/teste.txt"; Bytes = [System.Text.Encoding]::ASCII.GetBytes($DefaultScript); Flags = 0 }

# Arquivo de 1 MB para os testes e medidas de disco: conteudo pseudoaleatorio, igual em toda compilacao
$TestBytes = [byte[]]::new(1048576)
[System.Random]::new(2026).NextBytes($TestBytes)
$FilesToPack += @{ Name = "dados.bin"; Bytes = $TestBytes; Flags = 0 }

# ROM de Game Boy, so quando pedida com -Rom
if ($Rom) {
    if (-not (Test-Path $Rom)) { throw "ROM nao encontrada: $Rom" }
    $RomBytes = [System.IO.File]::ReadAllBytes((Resolve-Path $Rom).Path)
    Write-Host "      [Game Boy] Incluindo ROM '$([System.IO.Path]::GetFileName($Rom))' ($($RomBytes.Length) bytes) como 'pokemon.gb'..." -ForegroundColor Magenta
    $FilesToPack += @{ Name = "pokemon.gb"; Bytes = $RomBytes; Flags = 0 }
}

# Reinjeta saves (*.sav) preservados antes da limpeza
foreach ($sav in $PreservedSaves) {
    $FilesToPack = $FilesToPack | Where-Object { $_.Name -ne $sav.Name }
    $FilesToPack += $sav
}

# Grava os arquivos no MIGFS dentro do $FinalImageData
$CurLba = $MIGFS_DATA_START_LBA
$TableBytes = [byte[]]::new(8 * 512)
$PackedCount = 0

foreach ($f in $FilesToPack) {
    if ($PackedCount -ge 64) { break }
    
    $fName = $f.Name
    $fBytes = $f.Bytes
    $fSize = $fBytes.Length
    $fFlags = $f.Flags
    $fSectors = [Math]::Max(1, [int][Math]::Ceiling($fSize / 512.0))
    
    $EntryOff = $PackedCount * 64
    $NameEnc = [System.Text.Encoding]::ASCII.GetBytes($fName)
    $CopyNameLen = [Math]::Min(31, $NameEnc.Length)
    [System.Array]::Copy($NameEnc, 0, $TableBytes, $EntryOff, $CopyNameLen)
    $TableBytes[$EntryOff + $CopyNameLen] = 0
    
    $NowEpoch = [uint32][System.DateTimeOffset]::UtcNow.ToUnixTimeSeconds()
    [System.Array]::Copy([System.BitConverter]::GetBytes([uint32]$fSize), 0, $TableBytes, $EntryOff + 32, 4)
    [System.Array]::Copy([System.BitConverter]::GetBytes([uint32]$fFlags), 0, $TableBytes, $EntryOff + 36, 4)
    [System.Array]::Copy([System.BitConverter]::GetBytes([uint32]$CurLba), 0, $TableBytes, $EntryOff + 40, 4)
    [System.Array]::Copy([System.BitConverter]::GetBytes([uint32]$fSectors), 0, $TableBytes, $EntryOff + 44, 4)
    [System.Array]::Copy([System.BitConverter]::GetBytes([uint32]1), 0, $TableBytes, $EntryOff + 48, 4)
    [System.Array]::Copy([System.BitConverter]::GetBytes([uint32]$NowEpoch), 0, $TableBytes, $EntryOff + 52, 4)
    [System.Array]::Copy([System.BitConverter]::GetBytes([uint32]$NowEpoch), 0, $TableBytes, $EntryOff + 56, 4)
    
    $DataOffset = $CurLba * 512
    if ($DataOffset + $fSize -le $DiskTotalSize) {
        [System.Array]::Copy($fBytes, 0, $FinalImageData, $DataOffset, $fSize)
    }
    
    $CurLba += $fSectors
    $PackedCount++
}

# Grava Tabela de Arquivos no $FinalImageData
$TableDataOffset = $MIGFS_FILE_TABLE_LBA * 512
[System.Array]::Copy($TableBytes, 0, $FinalImageData, $TableDataOffset, $TableBytes.Length)

# Grava Superbloco no $FinalImageData
# Flag 0x01 = Midia de Instalacao (abre migOS Setup); -DirectBoot usa 0x02 (pula direto para o Shell)
$SbFlags = if ($DirectBoot) { [uint32]2 } else { [uint32]1 }
$SuperBlockBytes = [byte[]]::new(512)
[System.Array]::Copy([System.BitConverter]::GetBytes([uint32]$MIGFS_MAGIC), 0, $SuperBlockBytes, 0, 4)
[System.Array]::Copy([System.BitConverter]::GetBytes([uint32]1), 0, $SuperBlockBytes, 4, 4)
[System.Array]::Copy([System.BitConverter]::GetBytes([uint32]$PackedCount), 0, $SuperBlockBytes, 8, 4)
[System.Array]::Copy([System.BitConverter]::GetBytes([uint32]$CurLba), 0, $SuperBlockBytes, 12, 4)
[System.Array]::Copy([System.BitConverter]::GetBytes([uint32]32000), 0, $SuperBlockBytes, 16, 4)
[System.Array]::Copy([System.BitConverter]::GetBytes($SbFlags), 0, $SuperBlockBytes, 20, 4)
$LabelBytes = [System.Text.Encoding]::ASCII.GetBytes("migOS_INSTALL_MEDIA")
[System.Array]::Copy($LabelBytes, 0, $SuperBlockBytes, 24, [Math]::Min(31, $LabelBytes.Length))

$SuperDataOffset = $MIGFS_SUPER_LBA * 512
[System.Array]::Copy($SuperBlockBytes, 0, $FinalImageData, $SuperDataOffset, $SuperBlockBytes.Length)

# Escreve tanto na pasta build quanto na raiz para compatibilidade
[System.IO.File]::WriteAllBytes("$BuildDir\migOS.img", $FinalImageData)
[System.IO.File]::WriteAllBytes("$PSScriptRoot\migOS.img", $FinalImageData)

Write-Host "[6/7] migOS.img gerada com sucesso! ($DiskTotalSize bytes / $DiskTotalSectors setores)" -ForegroundColor Green

# ============================================================
# 7. Execucao no QEMU
# ============================================================
if ($NoRun) {
    Write-Host "[7/7] Modo -NoRun ativado. Compilacao concluida sem iniciar QEMU." -ForegroundColor Cyan
    exit 0
}

Write-Host "[7/7] Inicializando migOS no QEMU..." -ForegroundColor Green

$QemuCandidates = @(
    "C:\Program Files\qemu\qemu-system-x86_64.exe",
    "C:\Program Files\qemu\qemu-system-i386.exe"
)

$QemuExec = $null
foreach ($q in $QemuCandidates) {
    if (Test-Path $q) {
        $QemuExec = $q
        break
    }
}

if (-not $QemuExec) {
    if (Get-Command "qemu-system-x86_64" -ErrorAction SilentlyContinue) {
        $QemuExec = "qemu-system-x86_64"
    } elseif (Get-Command "qemu-system-i386" -ErrorAction SilentlyContinue) {
        $QemuExec = "qemu-system-i386"
    }
}

if ($QemuExec) {
    # ============================================================
    # Adaptador Imediato de Monitor (Detecta resolucao fisica real via Win32)
    # ============================================================
    $TargetW = 1920
    $TargetH = 1080

    if ($Resolution -match "^(\d+)x(\d+)$") {
        $TargetW = [int]$Matches[1]
        $TargetH = [int]$Matches[2]
    } elseif ($Windowed) {
        $TargetW = 1280
        $TargetH = 720
    } else {
        try {
            if (-not ("MigMonitorHelper" -as [type])) {
                Add-Type -TypeDefinition @"
using System;
using System.Runtime.InteropServices;
public class MigMonitorHelper {
    [StructLayout(LayoutKind.Sequential, CharSet = CharSet.Auto)]
    public struct DEVMODE {
        [MarshalAs(UnmanagedType.ByValTStr, SizeConst = 32)] public string dmDeviceName;
        public short dmSpecVersion, dmDriverVersion, dmSize, dmDriverExtra;
        public int dmFields, dmPositionX, dmPositionY, dmDisplayOrientation, dmDisplayFixedOutput;
        public short dmColor, dmDuplex, dmYResolution, dmTTOption, dmCollate;
        [MarshalAs(UnmanagedType.ByValTStr, SizeConst = 32)] public string dmFormName;
        public short dmLogPixels;
        public int dmBitsPerPel, dmPelsWidth, dmPelsHeight, dmDisplayFlags, dmDisplayFrequency;
    }
    [DllImport("user32.dll", CharSet = CharSet.Auto)]
    public static extern bool EnumDisplaySettings(string deviceName, int modeNum, ref DEVMODE devMode);
}
"@
            }
            Add-Type -AssemblyName System.Windows.Forms
            $prim = [System.Windows.Forms.Screen]::PrimaryScreen
            if ($prim) {
                $dm = New-Object MigMonitorHelper+DEVMODE
                $dm.dmSize = [System.Runtime.InteropServices.Marshal]::SizeOf($dm)
                if ([MigMonitorHelper]::EnumDisplaySettings($prim.DeviceName, -1, [ref]$dm) -and $dm.dmPelsWidth -ge 640 -and $dm.dmPelsHeight -ge 480) {
                    $TargetW = [int]$dm.dmPelsWidth
                    $TargetH = [int]$dm.dmPelsHeight
                } else {
                    $TargetW = [int]$prim.Bounds.Width
                    $TargetH = [int]$prim.Bounds.Height
                }
            }
        } catch {}
    }

    # Limites seguros para VRAM 32MB + BGA (largura multipla de 8, maximo 2560x1600)
    if ($TargetW -gt 2560 -or $TargetH -gt 1600) {
        # Mantem exatamente o aspect ratio do monitor (ex: 3840x2160 -> 1920x1080)
        $Scale = [Math]::Min(2560.0 / $TargetW, 1600.0 / $TargetH)
        $TargetW = [int]([Math]::Floor(($TargetW * $Scale) / 8.0) * 8)
        $TargetH = [int][Math]::Floor($TargetH * $Scale)
    } else {
        $TargetW = [int]([Math]::Floor($TargetW / 8.0) * 8)
    }
    if ($TargetW -lt 640) { $TargetW = 640 }
    if ($TargetH -lt 480) { $TargetH = 480 }

    Write-Host "      [Display Adapter] Monitor alvo: ${TargetW}x${TargetH} @ 32-bit (EDID nativo + 32MB VRAM, backend: $Display)" -ForegroundColor Cyan

    $TargetHdPath = "$BuildDir\hd_destino.img"
    $QemuArgs = @(
        "-m", "256M",
        "-vga", "none",
        "-device", "VGA,vgamem_mb=32,edid=on,xres=$TargetW,yres=$TargetH",
        "-netdev", "user,id=net0",
        "-device", "e1000,netdev=net0",
        "-rtc", "base=localtime",
        "-audiodev", "dsound,id=snd0",
        "-machine", "pcspk-audiodev=snd0"
    )

    if ($BootInstalled) {
        if (-not (Test-Path $TargetHdPath)) {
            Write-Error "[ERRO] '$TargetHdPath' nao encontrado! Rode '.\build.ps1 -InstallTest' e instale no Disco 1 primeiro."
            exit 1
        }
        Write-Host "      [Modo Boot Instalado] Inicializando diretamente do HD instalado ($TargetHdPath)..." -ForegroundColor Magenta
        $QemuArgs += @("-drive", "format=raw,file=$TargetHdPath")
    } elseif ($InstallTest) {
        if (-not (Test-Path $TargetHdPath)) {
            Write-Host "      [InstallTest] Criando HD virtual vazio de 32 MB em $TargetHdPath..." -ForegroundColor Magenta
            $EmptyHd = [byte[]]::new(32 * 1024 * 1024)
            [System.IO.File]::WriteAllBytes($TargetHdPath, $EmptyHd)
        }
        Write-Host "      [InstallTest] Boot pela midia migOS.img (Disco 0) + HD destino 32 MB (Disco 1)!" -ForegroundColor Magenta
        $QemuArgs += @(
            "-drive", "format=raw,index=0,media=disk,file=$PSScriptRoot\migOS.img",
            "-drive", "format=raw,index=1,media=disk,file=$TargetHdPath"
        )
    } else {
        $QemuArgs += @("-drive", "format=raw,file=$PSScriptRoot\migOS.img")
    }

    if ($Display -eq "sdl") {
        $QemuArgs += @("-display", "sdl")
        if (-not $Windowed) {
            $QemuArgs += "-full-screen"
        }
    } else {
        if (-not $Windowed) {
            $QemuArgs += @("-display", "gtk,full-screen=on,zoom-to-fit=on")
        } else {
            $QemuArgs += @("-display", "gtk,zoom-to-fit=on")
        }
    }
    if ($Serial) {
        $QemuArgs += @("-serial", "stdio")
    }
    & $QemuExec @QemuArgs
} else {
    Write-Warning "[AVISO] Executavel do QEMU nao encontrado nos caminhos padrao. Imagem 'migOS.img' gerada e pronta para execucao."
}