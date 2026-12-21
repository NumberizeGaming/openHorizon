# Builds openHorizon.iso: a bootable CD image for x86 PCs (legacy BIOS).
#
# Needs NASM (https://nasm.us) and Zig (https://ziglang.org), which is used
# as the C compiler and linker. Nothing else.
#
# Usage:  .\build.ps1 -Nasm C:\path\nasm.exe -Zig C:\path\zig.exe
#         .\build.ps1                         (if nasm and zig are on your PATH)
param(
    [string]$Nasm = "nasm",
    [string]$Zig = "zig",
    [string]$OutDir = ".",
    [ValidateSet("both", "cli", "gui")][string]$Edition = "both"      # which ISOs to make
)

$ErrorActionPreference = "Stop"
Set-Location $PSScriptRoot
New-Item -ItemType Directory -Force build | Out-Null

function Invoke-Tool([string]$exe, [string[]]$toolArgs, [string]$what) {
    $ErrorActionPreference = "Continue"
    & $exe @toolArgs 2>&1 | ForEach-Object { Write-Host "$_" }
    if ($LASTEXITCODE -ne 0) { throw "$what failed" }
}

# 1. The Sakura pieces the install command writes to a hard disk: the boot
#    menu, the partition's boot sector and the hard-disk version of the loader.
Invoke-Tool $Nasm @("-f", "bin", "-DOPENHORIZON", "boot/mbr.asm", "-o", "build/sakura-mbr.bin") "mbr.asm"
Invoke-Tool $Nasm @("-f", "bin", "-DOPENHORIZON", "-DLOADER_COUNT=12", "boot/vbr.asm", "-o", "build/sakura-vbr.bin") "vbr.asm"
Invoke-Tool $Nasm @("-f", "bin", "-DHDD", "boot/boot.asm", "-o", "build/sakura-loader.bin") "boot.asm (hard disk)"
Invoke-Tool $Nasm @("-f", "elf32", "-i", "build/", "boot/sakura.asm", "-o", "build/sakura.o") "sakura.asm"

# 2. Two editions, built from the same sources:
#      CLI  - the command line: shell, editor, installer, scripts (no desktop)
#      GUI  - the desktop, which starts right after the startup animation
#    Each is: kernel/ (the core) + shell/ (console, shell, editor, ...) and,
#    for the GUI edition, shell/gui.c and serenity/ (the Serenity language),
#    for 32-bit x86 with no operating system underneath.
Invoke-Tool $Nasm @("-f", "bin", "kernel/bios16.asm", "-o", "build/bios16.bin") "bios16.asm"
Invoke-Tool $Nasm @("-f", "elf32", "-i", "build/", "kernel/entry.asm", "-o", "build/entry.o") "entry.asm"

function Build-Edition([string]$ed, [string]$isoName) {
    $dir = "build/$ed"
    New-Item -ItemType Directory -Force $dir | Out-Null
    $flags = @("-target", "x86-freestanding-none", "-mcpu=i686", "-ffreestanding", "-fno-stack-protector",
               "-fno-pic", "-O2", "-Wall", "-Wno-unused-function", "-fno-sanitize=all", "-Ikernel", "-Ishell", "-Iserenity", "-c")
    $sources = @(Get-ChildItem kernel/*.c) + @(Get-ChildItem shell/*.c)
    if ($ed -eq "cli") { $flags += "-DOH_CLI"; $sources = $sources | Where-Object { $_.Name -ne "gui.c" } }
    else { $sources += @(Get-ChildItem serenity/*.c) }
    $objs = @("build/entry.o", "build/sakura.o")
    foreach ($src in $sources) {
        $obj = "$dir/" + $src.BaseName + ".o"
        Invoke-Tool $Zig (@("cc") + $flags + @($src.FullName, "-o", $obj)) $src.Name
        $objs += $obj
    }
    Invoke-Tool $Zig (@("cc", "-target", "x86-freestanding-none", "-mcpu=i686", "-nostdlib", "-static",
                        "-T", "kernel/link.ld", "-Wl,--build-id=none", "-o", "$dir/kernel.elf") + $objs) "link ($ed)"
    Invoke-Tool $Zig @("objcopy", "-O", "binary", "$dir/kernel.elf", "$dir/kernel.raw") "objcopy ($ed)"

    # 3. The boot loader, told how many CD sectors the kernel takes and its
    #    checksum (the dword sum), so it can check the copy it loads.
    $kern = [IO.File]::ReadAllBytes("$PSScriptRoot/$dir/kernel.raw")
    $sectors = [math]::Ceiling($kern.Length / 2048)
    $padded = New-Object byte[] ($sectors * 2048)
    [Array]::Copy($kern, $padded, $kern.Length)
    [uint64]$sum = 0
    for ($i = 0; $i -lt $padded.Length; $i += 4) { $sum += [BitConverter]::ToUInt32($padded, $i) }
    $sum = [uint32]($sum % 4294967296)
    Invoke-Tool $Nasm @("-f", "bin", "-DBOOT_LBA=24", "-DKERNEL_SECTORS=$sectors", ("-DKERNEL_SUM=0x{0:X8}" -f $sum),
                        "boot/boot.asm", "-o", "$dir/boot.bin") "boot loader ($ed)"

    # 4. Boot loader + kernel, then the CD image around them.
    $boot = [IO.File]::ReadAllBytes("$PSScriptRoot/$dir/boot.bin")
    $img = New-Object byte[] ($boot.Length + $padded.Length)
    [Array]::Copy($boot, $img, $boot.Length)
    [Array]::Copy($padded, 0, $img, $boot.Length, $padded.Length)
    [IO.File]::WriteAllBytes("$PSScriptRoot/build/openhorizon.bin", $img)
    Invoke-Tool $Nasm @("-f", "bin", "-i", "build/", "boot/iso.asm", "-o", (Join-Path $OutDir $isoName)) "ISO ($ed)"
    Write-Host ("{0}: kernel {1} KB ({2} sectors), checksum {3:X8}" -f $isoName, [math]::Round($kern.Length / 1024), $sectors, $sum)
}

if ($Edition -ne "gui") { Build-Edition "cli" "openHorizon-CLI.iso" }
if ($Edition -ne "cli") { Build-Edition "gui" "openHorizon-GUI.iso" }
