<#
.SYNOPSIS
    migOS USB Creator - Gravador Grafico de Pendrive Bootavel para Windows.
.DESCRIPTION
    Interface grafica estilo Windows Media Creation Tool / Rufus para gravar
    migOS.img em um pendrive USB com seguranca (filtra exclusivamente discos USB
    removiveis, bloqueando discos internos do Windows).
#>

param(
    [string]$ImagePath = "$PSScriptRoot\migOS.img"
)

# 1. Auto-elevacao para Administrador (necessario para escrita raw em \\.\PhysicalDriveN)
$identity = [Security.Principal.WindowsIdentity]::GetCurrent()
$principal = New-Object Security.Principal.WindowsPrincipal($identity)
if (-not $principal.IsInRole([Security.Principal.WindowsBuiltInRole]::Administrator)) {
    Start-Process powershell.exe -Verb RunAs -ArgumentList @(
        "-ExecutionPolicy", "Bypass",
        "-File", "`"$PSCommandPath`"",
        "-ImagePath", "`"$ImagePath`""
    )
    exit 0
}

Add-Type -AssemblyName System.Windows.Forms
Add-Type -AssemblyName System.Drawing

# P/Invoke Win32 para abertura direta segura de PhysicalDrive (raw sector write)
Add-Type @"
using System;
using System.IO;
using System.Runtime.InteropServices;
using Microsoft.Win32.SafeHandles;

public static class RawDiskWriter {
    private const uint GENERIC_READ  = 0x80000000;
    private const uint GENERIC_WRITE = 0x40000000;
    private const uint FILE_SHARE_READ  = 0x00000001;
    private const uint FILE_SHARE_WRITE = 0x00000002;
    private const uint OPEN_EXISTING = 3;
    private const uint FILE_FLAG_NO_BUFFERING = 0x20000000;
    private const uint FILE_FLAG_WRITE_THROUGH = 0x80000000;

    [DllImport("kernel32.dll", SetLastError = true, CharSet = CharSet.Auto)]
    private static extern SafeFileHandle CreateFile(
        string lpFileName, uint dwDesiredAccess, uint dwShareMode,
        IntPtr lpSecurityAttributes, uint dwCreationDisposition,
        uint dwFlagsAndAttributes, IntPtr hTemplateFile);

    [DllImport("kernel32.dll", SetLastError = true)]
    private static extern bool FlushFileBuffers(SafeFileHandle hFile);

    public static void WriteImage(int diskNumber, string imagePath, Action<int, string> onProgress) {
        string devPath = @"\\.\PhysicalDrive" + diskNumber;
        byte[] imgBytes = File.ReadAllBytes(imagePath);

        // Garante alinhamento multiplo de 4096 bytes para FILE_FLAG_NO_BUFFERING
        int paddedLen = ((imgBytes.Length + 4095) / 4096) * 4096;
        byte[] aligned = new byte[paddedLen];
        Array.Copy(imgBytes, aligned, imgBytes.Length);

        SafeFileHandle handle = CreateFile(
            devPath,
            GENERIC_READ | GENERIC_WRITE,
            FILE_SHARE_READ | FILE_SHARE_WRITE,
            IntPtr.Zero,
            OPEN_EXISTING,
            FILE_FLAG_WRITE_THROUGH,
            IntPtr.Zero
        );

        if (handle.IsInvalid) {
            int err = Marshal.GetLastWin32Error();
            throw new IOException("Falha ao abrir " + devPath + " (Win32 Error " + err + "). Feche janelas do Explorer usando o pendrive.");
        }

        try {
            using (FileStream fs = new FileStream(handle, FileAccess.Write, 65536, false)) {
                int chunkSize = 65536; // 64 KB por bloco
                int offset = 0;
                while (offset < aligned.Length) {
                    int toWrite = Math.Min(chunkSize, aligned.Length - offset);
                    fs.Write(aligned, offset, toWrite);
                    offset += toWrite;
                    int pct = (int)((long)offset * 100L / aligned.Length);
                    if (onProgress != null) {
                        onProgress(pct, string.Format("Gravando setores raw... {0} KB / {1} KB ({2}%)",
                            offset / 1024, aligned.Length / 1024, pct));
                    }
                }
                fs.Flush();
                FlushFileBuffers(handle);
            }
        } finally {
            if (!handle.IsClosed) handle.Close();
        }
    }
}
"@

function Get-UsbDisks {
    $results = @()
    $sysDiskNum = $null
    try {
        $sysPart = Get-Partition -DriveLetter $env:SystemDrive.Substring(0,1) -ErrorAction SilentlyContinue
        if ($sysPart) { $sysDiskNum = $sysPart.DiskNumber }
    } catch {}

    $disks = Get-Disk | Where-Object {
        $_.BusType -eq 'USB' -and
        $_.Number -ne $sysDiskNum -and
        $_.Size -gt 0
    }

    foreach ($d in $disks) {
        $letters = (Get-Partition -DiskNumber $d.Number -ErrorAction SilentlyContinue |
                    Where-Object { $_.DriveLetter } |
                    ForEach-Object { "$($_.DriveLetter):" }) -join ", "
        if (-not $letters) { $letters = "Sem letra" }
        $gb = [Math]::Round($d.Size / 1GB, 2)
        $results += [PSCustomObject]@{
            Number  = $d.Number
            Model   = $d.FriendlyName
            SizeGB  = $gb
            Letters = $letters
            Display = "PhysicalDrive$($d.Number)  |  $($d.FriendlyName)  |  $gb GB  [$letters]"
        }
    }
    return $results
}

# ============================================================
# Construcao da Janela Windows Forms (Estilo Instalador)
# ============================================================
[System.Windows.Forms.Application]::EnableVisualStyles()

$form = New-Object System.Windows.Forms.Form
$form.Text = "migOS v0.6 - Criador de Pendrive Bootavel"
$form.Size = New-Object System.Drawing.Size(600, 440)
$form.StartPosition = "CenterScreen"
$form.FormBorderStyle = "FixedDialog"
$form.MaximizeBox = $false
$form.BackColor = [System.Drawing.Color]::White

# Banner superior azul
$header = New-Object System.Windows.Forms.Panel
$header.Dock = "Top"
$header.Height = 68
$header.BackColor = [System.Drawing.Color]::FromArgb(15, 45, 82)
$form.Controls.Add($header)

$lblTitle = New-Object System.Windows.Forms.Label
$lblTitle.Text = "migOS v0.6 - Media Creation Tool (USB)"
$lblTitle.Font = New-Object System.Drawing.Font("Segoe UI", 14, [System.Drawing.FontStyle]::Bold)
$lblTitle.ForeColor = [System.Drawing.Color]::White
$lblTitle.Location = New-Object System.Drawing.Point(18, 12)
$lblTitle.AutoSize = $true
$header.Controls.Add($lblTitle)

$lblSub = New-Object System.Windows.Forms.Label
$lblSub.Text = "Cria um pendrive bootavel com o Instalador migOS Setup para PCs e notebooks antigos"
$lblSub.Font = New-Object System.Drawing.Font("Segoe UI", 9)
$lblSub.ForeColor = [System.Drawing.Color]::FromArgb(190, 215, 245)
$lblSub.Location = New-Object System.Drawing.Point(20, 40)
$lblSub.AutoSize = $true
$header.Controls.Add($lblSub)

# Secao 1: Imagem migOS.img
$lblImg = New-Object System.Windows.Forms.Label
$lblImg.Text = "1. Imagem de Instalacao (migOS.img):"
$lblImg.Font = New-Object System.Drawing.Font("Segoe UI", 9.5, [System.Drawing.FontStyle]::Bold)
$lblImg.Location = New-Object System.Drawing.Point(20, 86)
$lblImg.AutoSize = $true
$form.Controls.Add($lblImg)

$txtImg = New-Object System.Windows.Forms.TextBox
$txtImg.Location = New-Object System.Drawing.Point(20, 110)
$txtImg.Size = New-Object System.Drawing.Size(445, 24)
$txtImg.Text = $ImagePath
$form.Controls.Add($txtImg)

$btnBrowse = New-Object System.Windows.Forms.Button
$btnBrowse.Text = "Procurar..."
$btnBrowse.Location = New-Object System.Drawing.Point(475, 108)
$btnBrowse.Size = New-Object System.Drawing.Size(90, 26)
$form.Controls.Add($btnBrowse)

# Secao 2: Selecao de Pendrive USB
$lblUsb = New-Object System.Windows.Forms.Label
$lblUsb.Text = "2. Selecione o Pendrive USB (discos internos do Windows sao bloqueados):"
$lblUsb.Font = New-Object System.Drawing.Font("Segoe UI", 9.5, [System.Drawing.FontStyle]::Bold)
$lblUsb.Location = New-Object System.Drawing.Point(20, 152)
$lblUsb.AutoSize = $true
$form.Controls.Add($lblUsb)

$cmbUsb = New-Object System.Windows.Forms.ComboBox
$cmbUsb.DropDownStyle = "DropDownList"
$cmbUsb.Location = New-Object System.Drawing.Point(20, 178)
$cmbUsb.Size = New-Object System.Drawing.Size(445, 26)
$form.Controls.Add($cmbUsb)

$btnRefresh = New-Object System.Windows.Forms.Button
$btnRefresh.Text = "Atualizar"
$btnRefresh.Location = New-Object System.Drawing.Point(475, 176)
$btnRefresh.Size = New-Object System.Drawing.Size(90, 26)
$form.Controls.Add($btnRefresh)

# Caixa de aviso
$pnlWarn = New-Object System.Windows.Forms.Panel
$pnlWarn.Location = New-Object System.Drawing.Point(20, 218)
$pnlWarn.Size = New-Object System.Drawing.Size(545, 58)
$pnlWarn.BackColor = [System.Drawing.Color]::FromArgb(255, 248, 215)
$pnlWarn.BorderStyle = "FixedSingle"
$form.Controls.Add($pnlWarn)

$lblWarn = New-Object System.Windows.Forms.Label
$lblWarn.Text = "ATENCAO: Todos os arquivos do pendrive selecionado serao apagados!`r`nNo PC antigo (<=2015), entre na BIOS/Boot Menu (F12/F2/ESC) em modo Legacy/CSM e escolha o USB."
$lblWarn.Font = New-Object System.Drawing.Font("Segoe UI", 8.5)
$lblWarn.ForeColor = [System.Drawing.Color]::FromArgb(130, 80, 0)
$lblWarn.Location = New-Object System.Drawing.Point(10, 10)
$lblWarn.Size = New-Object System.Drawing.Size(525, 42)
$pnlWarn.Controls.Add($lblWarn)

# Progresso e Status
$progress = New-Object System.Windows.Forms.ProgressBar
$progress.Location = New-Object System.Drawing.Point(20, 294)
$progress.Size = New-Object System.Drawing.Size(545, 24)
$progress.Minimum = 0
$progress.Maximum = 100
$form.Controls.Add($progress)

$lblStatus = New-Object System.Windows.Forms.Label
$lblStatus.Text = "Pronto. Conecte um pendrive USB e clique em Gravar."
$lblStatus.Font = New-Object System.Drawing.Font("Segoe UI", 9)
$lblStatus.Location = New-Object System.Drawing.Point(20, 326)
$lblStatus.Size = New-Object System.Drawing.Size(545, 22)
$form.Controls.Add($lblStatus)

# Botao Gravar
$btnWrite = New-Object System.Windows.Forms.Button
$btnWrite.Text = "Gravar migOS no Pendrive"
$btnWrite.Font = New-Object System.Drawing.Font("Segoe UI", 10, [System.Drawing.FontStyle]::Bold)
$btnWrite.BackColor = [System.Drawing.Color]::FromArgb(30, 111, 217)
$btnWrite.ForeColor = [System.Drawing.Color]::White
$btnWrite.FlatStyle = "Flat"
$btnWrite.Location = New-Object System.Drawing.Point(345, 354)
$btnWrite.Size = New-Object System.Drawing.Size(220, 36)
$form.Controls.Add($btnWrite)

$script:UsbList = @()

function Refresh-UsbDropdown {
    $cmbUsb.Items.Clear()
    $script:UsbList = @(Get-UsbDisks)
    if ($script:UsbList.Count -eq 0) {
        $cmbUsb.Items.Add("Nenhum pendrive USB detectado (conecte e clique em Atualizar)") | Out-Null
        $cmbUsb.SelectedIndex = 0
        $btnWrite.Enabled = $false
    } else {
        foreach ($u in $script:UsbList) {
            $cmbUsb.Items.Add($u.Display) | Out-Null
        }
        $cmbUsb.SelectedIndex = 0
        $btnWrite.Enabled = $true
    }
}

$btnBrowse.Add_Click({
    $ofd = New-Object System.Windows.Forms.OpenFileDialog
    $ofd.Filter = "migOS Disk Image (*.img)|*.img|Todos (*.*)|*.*"
    if ($ofd.ShowDialog() -eq "OK") {
        $txtImg.Text = $ofd.FileName
    }
})

$btnRefresh.Add_Click({ Refresh-UsbDropdown })

$btnWrite.Add_Click({
    $img = $txtImg.Text
    if (-not (Test-Path $img)) {
        [System.Windows.Forms.MessageBox]::Show("Arquivo '$img' nao encontrado! Execute build.ps1 primeiro.", "Erro", "OK", "Error") | Out-Null
        return
    }
    if ($script:UsbList.Count -eq 0) { return }

    $target = $script:UsbList[$cmbUsb.SelectedIndex]
    $confirmMsg = "CONFIRMACAO FINAL:`r`n`r`nDisco USB: $($target.Display)`r`nImagem: $img`r`n`r`nTODOS OS DADOS deste pendrive serao apagados permanentemente. Deseja continuar?"
    $res = [System.Windows.Forms.MessageBox]::Show($confirmMsg, "Confirmar Gravacao no Pendrive", "YesNo", "Warning")
    if ($res -ne "Yes") { return }

    $btnWrite.Enabled = $false
    $btnRefresh.Enabled = $false
    $progress.Value = 5
    $lblStatus.Text = "Limpando particoes e desmontando volumes do pendrive..."
    [System.Windows.Forms.Application]::DoEvents()

    try {
        # Remove particoes existentes no pendrive USB para liberar acesso exclusivo de escrita raw
        Clear-Disk -Number $target.Number -RemoveData -RemoveOEM -Confirm:$false -ErrorAction SilentlyContinue
        Start-Sleep -Milliseconds 600

        $cb = [Action[int, string]]{
            param($pct, $msg)
            $progress.Value = [Math]::Min(100, [Math]::Max(0, $pct))
            $lblStatus.Text = $msg
            [System.Windows.Forms.Application]::DoEvents()
        }

        [RawDiskWriter]::WriteImage($target.Number, $img, $cb)

        $progress.Value = 100
        $lblStatus.Text = "[OK] Pendrive bootavel migOS v0.6 gravado com sucesso!"
        [System.Windows.Forms.MessageBox]::Show(
            "Pendrive bootavel do migOS criado com sucesso!`r`n`r`nAgora conecte o pendrive no computador antigo, ative Boot Legacy/CSM na BIOS e inicialize pelo USB para abrir o migOS Setup.",
            "Concluido", "OK", "Information"
        ) | Out-Null
    } catch {
        $lblStatus.Text = "Erro: $($_.Exception.Message)"
        [System.Windows.Forms.MessageBox]::Show("Erro ao gravar pendrive:`r`n$($_.Exception.Message)", "Erro", "OK", "Error") | Out-Null
    } finally {
        $btnWrite.Enabled = $true
        $btnRefresh.Enabled = $true
    }
})

Refresh-UsbDropdown
[void]$form.ShowDialog()
