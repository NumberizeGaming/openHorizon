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
    [string]$OutDir = "."
)

$ErrorActionPreference = "Stop"
Set-Location $PSScriptRoot
New-Item -ItemType Directory -Force build | Out-Null

function Invoke-Tool([string]$exe, [string[]]$toolArgs, [string]$what) {
    $ErrorActionPreference = "Continue"
    & $exe @toolArgs 2>&1 | ForEach-Object { Write-Host "$_" }
    if ($LASTEXITCODE -ne 0) { throw "$what failed" }
}

# 1. The kernel: kernel/ (the core) and shell/ (console, shell, startup),
#    compiled for 32-bit x86 with no operating system underneath.
$cflags = @("-target", "x86-freestanding-none", "-mcpu=i686", "-ffreestanding", "-fno-stack-protector",
            "-fno-pic", "-O2", "-Wall", "-Wno-unused-function", "-fno-sanitize=all", "-Ikernel", "-Ishell", "-c")
Invoke-Tool $Nasm @("-f", "bin", "kernel/bios16.asm", "-o", "build/bios16.bin") "bios16.asm"
Invoke-Tool $Nasm @("-f", "elf32", "-i", "build/", "kernel/entry.asm", "-o", "build/entry.o") "entry.asm"
$objs = @("build/entry.o")
foreach ($src in @(Get-ChildItem kernel/*.c) + @(Get-ChildItem shell/*.c)) {
    $obj = "build/" + $src.BaseName + ".o"
    Invoke-Tool $Zig (@("cc") + $cflags + @($src.FullName, "-o", $obj)) $src.Name
    $objs += $obj
}
Invoke-Tool $Zig (@("cc", "-target", "x86-freestanding-none", "-mcpu=i686", "-nostdlib", "-static",
                    "-T", "kernel/link.ld", "-Wl,--build-id=none", "-o", "build/kernel.elf") + $objs) "link"
Invoke-Tool $Zig @("objcopy", "-O", "binary", "build/kernel.elf", "build/kernel.raw") "objcopy"

# 2. The boot loader, told how many CD sectors the kernel takes and its
#    checksum (the dword sum), so it can check the copy it loads.
$kern = [IO.File]::ReadAllBytes("$PSScriptRoot/build/kernel.raw")
$sectors = [math]::Ceiling($kern.Length / 2048)
$padded = New-Object byte[] ($sectors * 2048)
[Array]::Copy($kern, $padded, $kern.Length)
[uint64]$sum = 0
for ($i = 0; $i -lt $padded.Length; $i += 4) { $sum += [BitConverter]::ToUInt32($padded, $i) }
$sum = [uint32]($sum % 4294967296)
Invoke-Tool $Nasm @("-f", "bin", "-DBOOT_LBA=24", "-DKERNEL_SECTORS=$sectors", ("-DKERNEL_SUM=0x{0:X8}" -f $sum),
                    "boot/boot.asm", "-o", "build/boot.bin") "boot loader"

# 3. Boot loader + kernel, then the CD image around them.
$boot = [IO.File]::ReadAllBytes("$PSScriptRoot/build/boot.bin")
$img = New-Object byte[] ($boot.Length + $padded.Length)
[Array]::Copy($boot, $img, $boot.Length)
[Array]::Copy($padded, 0, $img, $boot.Length, $padded.Length)
[IO.File]::WriteAllBytes("$PSScriptRoot/build/openhorizon.bin", $img)
Invoke-Tool $Nasm @("-f", "bin", "-i", "build/", "boot/iso.asm", "-o", (Join-Path $OutDir "openHorizon.iso")) "ISO"
Write-Host ("openHorizon.iso: kernel {0} KB ({1} sectors), checksum {2:X8}" -f [math]::Round($kern.Length / 1024), $sectors, $sum)