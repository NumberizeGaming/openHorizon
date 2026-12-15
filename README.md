# openHorizon

**The open-source base of [HorizonOS](https://github.com/NumberizeGaming/HorizonOS).**

openHorizon is a small 32-bit operating system for x86 PCs, written from scratch in C and assembly. It boots from a CD image, starts a command line, and lets you work with files on a RAM disk and on FAT drives. That's all it does, on purpose.

HorizonOS has a desktop, a web browser, games, sound and networking. openHorizon is the part underneath: the boot loader, the kernel core, the drivers it needs to start and read disks, and a shell. Think of it like AOSP is to Android: a bare-bones base you can read, learn from, change and build your own system on.

![openHorizon starting up](screenshots/boot.png)

## What's in it

- **Boot loader**: loads the kernel from the CD with a progress bar, checks the copy with a checksum, reads the memory map and switches to 32-bit protected mode.
- **Kernel core**: interrupts, the timer, the real-time clock, a memory allocator, and power off (ACPI) and restart.
- **Keyboard**: PS/2, with Shift, Ctrl and Caps Lock.
- **Drives**: hard disks, CDs and USB sticks (plugged in before startup), all through the PC BIOS. Partitions use MBR or GPT.
- **File systems**:
  - FAT12, FAT16 and FAT32, read and write, with long file names.
  - ISO 9660 (CDs), read-only.
  - A RAM disk.
- **Console**: 80x25 text with colours and 1000 lines of scrollback.
- **Shell**: drive letters, command history and Tab completion.

The whole system is about 3,300 lines, and the kernel is 54 KB.

## The commands

![The openHorizon shell](screenshots/shell.png)

| Command | What it does |
|---|---|
| `help` | Show the commands |
| `cls` | Clear the screen |
| `echo <text>` | Print text |
| `ver` | Which openHorizon this is |
| `date`, `time` | Today's date and the time |
| `mem` | Memory in use and free |
| `drives` | Drives with letters and free space |
| `C:` | Switch to drive C |
| `dir [folder]` | List a folder (also `ls`) |
| `cd <folder>` | Go into a folder: `cd docs`, `cd ..`, `cd \`, `cd C:\docs` |
| `type <file>` | Show a text file (also `cat`) |
| `write <file> <text>` | Make a file with a line of text |
| `mkdir <name>` | Make a folder (also `md`) |
| `del <name>` | Delete a file or folder (also `rm`) |
| `copy <file> <where>` | Copy a file (also `cp`) |
| `move <from> <to>` | Move or rename (also `mv`, `ren`) |
| `reboot`, `shutdown` | Restart or turn off |

`R:` is the RAM disk, which empties when you restart. Your drives get letters from `C:` up. Files you save there are kept.

**Keys:**
- Up/Down: bring back earlier commands.
- Tab: complete command and file names.
- PgUp/PgDn: scroll back through the screen.
- Ctrl+C: cancel the line.

## Try it

Download `openHorizon.iso` from the [releases](https://github.com/NumberizeGaming/openHorizon/releases), or build it yourself (below). Then boot it in any of these:

- **QEMU:** `qemu-system-i386 -cdrom openHorizon.iso -m 32`
- **VirtualBox or VMware:** make a new "Other" 32-bit virtual machine with at least 16 MB of memory, and attach the ISO as its CD.
- **A real PC:** write the ISO to a USB stick and boot from it. This needs legacy BIOS boot (CSM), not UEFI.

To see a drive, add a FAT-formatted disk to the virtual machine. In QEMU, that's `-drive file=disk.img,format=raw`.

## Build it

You need two free tools:

- [NASM](https://nasm.us), the assembler.
- [Zig](https://ziglang.org), used only as a C compiler and linker for bare-metal x86.

Then, in PowerShell:

```powershell
.\build.ps1 -Nasm C:\path\to\nasm.exe -Zig C:\path\to\zig.exe
```

If both are on your PATH, `.\build.ps1` is enough. The result is `openHorizon.iso`, and a build takes a few seconds.

## How it's laid out

```
boot/
  boot.asm      the boot loader (16-bit real mode -> 32-bit protected mode)
  iso.asm       builds the bootable CD image around it
kernel/
  entry.asm     kernel entry point and interrupt stubs
  bios16.asm    calls the BIOS from protected mode (for disk access)
  arch.c        interrupts, timer, clock, PCI, CPU info, power
  lib.c         memory, strings, printf, the heap
  input.c       the PS/2 keyboard
  fs.c          the file tree and the RAM disk
  disk.c        drives and partitions
  biosdisk.c    reading and writing sectors through the BIOS
  fat.c         FAT12/16/32 and ISO 9660
  kernel.h      everything above, declared in one place
  link.ld       where the kernel goes in memory (1 MB)
shell/
  startup.c     kmain() and the startup log
  console.c     the text screen, keyboard input and line editor
  shell.c       the commands
  oh.h          declarations for the shell side
build.ps1       the build
```

**How it starts:**
1. The BIOS loads `boot.asm` from the CD.
2. `boot.asm` copies the kernel to 1 MB and jumps to `kmain()` in `startup.c`.
3. `kmain()` sets up memory, interrupts, the screen, the drives and the keyboard, then hands over to the shell.

## Make it your own

**Adding a command** takes two steps in `shell/shell.c`:

1. Write a `cmd_` function:

```c
static void cmd_hello(const char *args) {
    con_printf("Hello, %s!\n", args[0] ? args : "world");
}
```

2. Add it to the `cmds[]` table, and `help` will list it:

```c
{"hello", cmd_hello, "Say hello: hello <name>"},
```

**Renaming your system:** change `OS_NAME` and `OS_VERSION` in `kernel/kernel.h`. For the startup screen, also change `msg_title` in `boot/boot.asm`.

**Bigger additions:** HorizonOS's code shows how. Its editions add:
- a graphical desktop with windows (VESA graphics);
- a network card driver with TCP/IP and HTTPS;
- sound cards with WAV and MP3;
- its own USB driver;
- pictures, games and more.

## Licence

openHorizon is under the [MIT licence](LICENSE): use it, change it and share it, also in closed or commercial projects. Just keep the copyright notice and the licence text.

Made by [NumberizeGaming](https://github.com/NumberizeGaming).
