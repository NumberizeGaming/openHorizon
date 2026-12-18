# Builds SerenityStudio.exe: Serenity Studio for Windows.
#
# Needs Zig (https://ziglang.org) as the C compiler. It builds openHorizon's
# desktop, RAM disk and Serenity (../shell, ../kernel, ../serenity) for Windows.
# serenity-runtime.hzapp is the HorizonOS app that "Export app" fills in,
# built by HorizonOS 2.0 (from the App Store SDK and Serenity).
#
# Usage:  .\build.ps1 -Zig C:\path\zig.exe [-OutDir folder]
param([string]$Zig = "zig", [string]$OutDir = ".")
$ErrorActionPreference = "Stop"
Set-Location $PSScriptRoot
New-Item -ItemType Directory -Force build | Out-Null
$rt = "$PSScriptRoot/serenity-runtime.hzapp"
if (-not (Test-Path $rt)) { throw "serenity-runtime.hzapp is missing" }
$rt = (Resolve-Path $rt).Path -replace '\\', '/'
# the runtime, built in
Set-Content build/runtime.c -Encoding ascii -Value ("__asm__(`".section .rdata,\`"dr\`"\n.balign 16\n.globl _g_ser_runtime\n_g_ser_runtime:\n.incbin \`"$rt\`"\n.globl _g_ser_runtime_end\n_g_ser_runtime_end:\n.text`");")
$oh = Split-Path $PSScriptRoot -Parent
$flags = @("-target", "x86-windows-gnu", "-O2", "-Wall", "-Wno-unused-function", "-fno-sanitize=all", "-fno-builtin")
$hosted = $flags + @("-DOH_HOSTED", "-ffreestanding", "-I$oh/kernel", "-I$oh/shell", "-I$oh/serenity")
$objs = @()
function Cc([string[]]$a, [string]$src, [string]$obj) {
    $ErrorActionPreference = "Continue"
    & $Zig cc @a -c $src -o $obj 2>&1 | ForEach-Object { Write-Host "$_" }
    if ($LASTEXITCODE -ne 0) { throw "$src failed" }
    $script:objs += $obj
}
Cc $hosted "$oh/kernel/lib.c" "build/lib.o"
Cc $hosted "$oh/kernel/fs.c" "build/fs.o"
Cc $hosted "$oh/shell/gui.c" "build/gui.o"
Cc $hosted "$oh/serenity/serenity.c" "build/serenity.o"
Cc $hosted "ohhost.c" "build/ohhost.o"
Cc ($flags + @("-I$oh/serenity", "-I$PSScriptRoot")) "studio.c" "build/studio.o"
Cc $flags "build/runtime.c" "build/runtime.o"
$ErrorActionPreference = "Continue"
& $Zig rc /fo build/studio.res studio.rc 2>&1 | ForEach-Object { Write-Host "$_" }
if ($LASTEXITCODE -eq 0) { $objs += "build/studio.res" }
& $Zig cc -target x86-windows-gnu -O2 -o (Join-Path $OutDir "SerenityStudio.exe") @objs "-Wl,--subsystem,windows" -luser32 -lgdi32 -lcomdlg32 -lkernel32 2>&1 | ForEach-Object { Write-Host "$_" }
if ($LASTEXITCODE -ne 0) { throw "link failed" }
Write-Host ("SerenityStudio.exe: {0} KB" -f [math]::Round((Get-Item (Join-Path $OutDir "SerenityStudio.exe")).Length / 1024))
