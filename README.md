# openHorizon

**The open-source base of [HorizonOS](https://github.com/NumberizeGaming/HorizonOS).**

openHorizon is a small 32-bit operating system for x86 PCs, written from scratch in C and assembly. It boots from a CD image (or a hard disk, once installed), starts a command line, and lets you work with files on a RAM disk and on FAT drives. It also has a plain grayscale desktop that runs Serenity apps.

HorizonOS has a full desktop, a web browser, games, sound and networking. openHorizon is the part underneath: the boot loader, the kernel core, the drivers it needs to start and read disks, and a shell. Think of it like AOSP is to Android: a bare-bones base you can read, learn from, change and build your own system on.

![openHorizon starting up](screenshots/boot.png)

## New in 1.2.1

- **The `purge` command.** Erases everything in memory and restarts the system, for when openHorizon is in a state it cannot recover from; the restart refreshes it. It counts down 5 seconds first (any key cancels). Files that live only in memory are lost.

## New in 1.2

![The startup animation](screenshots/startup.png)

- **Two editions, GUI and CLI.** They are now separate downloads built from the same sources: `openHorizon-GUI.iso` starts the desktop, `openHorizon-CLI.iso` starts the command line (shell, editor, installer, scripts). The CLI edition has no desktop and is about half the size.
- **A startup animation.** An orb rises out of the water into a brightening sky, with a black bar at the bottom that says "openHorizon". The GUI edition draws it in graphics, the CLI edition in the text screen (the `intro` command plays it again). Any key skips it.
- **Pops, and the `usage` command.** Everything openHorizon does, idle, working or at any other time, is a **Pop**: a timer tick, an interrupt, waking from a rest, checking for a key, a character written, a frame drawn, a disk transfer, a command, a step of a Serenity app. `usage` shows how many Pops happen per second, what kinds they are, and the last 30 seconds (`usage live` keeps updating). The GUI edition has a Usage window on the desktop.

## New in 1.1.1

- A **Kernel Error** screen with the memory addresses, if the kernel ever fails (the hidden `crash` command shows it).

## New in 1.1

- **A desktop.** (GUI edition) A simple black, white and grey desktop with a mouse: Files, a text reader, About, and Serenity apps (made in Serenity Studio), which run in their own colours.
- **Install to a hard disk.** `install` is the text version of HorizonOS's Sakura Installer. It puts openHorizon on a partition, on free space or on a whole disk, and adds the Sakura boot menu, so you can pick a system when the PC starts.
- **A text editor.** `edit notes.txt` opens a full-screen editor with find, go to line, and cut and paste lines.
- **Scripts.** Put one command per line in a `.ohs` file and type its name, or use `run`. A drive with `autorun.ohs` on it runs that script at startup.
- **More commands:** `tree`, `find`, `calc`, `hex`, `history`, `color`, `uptime`, `beep`, `disks` and `format`.
- **Serenity Studio for Windows** ([its own repo](https://github.com/NumberizeGaming/SerenityStudio)): write Serenity apps on Windows; Run opens them in openHorizon's own desktop, built for Windows from `shell/gui.c` with `-DOH_HOSTED`.

![The openHorizon desktop](screenshots/desktop.png)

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
- **Shell**: drive letters, command history, Tab completion and scripts.
- **Editor**: a full-screen text editor.
- **Desktop**: VESA graphics, a PS/2 mouse, windows, Files and the Serenity language.
- **Installer**: Sakura, with its boot menu, for MBR hard disks.

The whole system is about 7,500 lines (1,700 of them are the Serenity language), and the kernel is 187 KB.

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
| `edit <file>` | Edit a text file |
| `run <script>` | Run a script (or type its name) |
| `pause` | Wait for a key (for scripts) |
| `tree [folder]` | A folder and everything in it |
| `find <text> [where]` | Find lines with that text in a file or folder |
| `hex <file> [from]` | A file's bytes |
| `calc <sum>` | Work out a sum: `calc (2 + 3) * 4.5` |
| `history` | The commands you typed |
| `color <bg><fg>` | Text colours: `color 0a` |
| `uptime` | How long it has been running |
| `beep [pitch]` | A beep from the PC speaker |
| `disks` | Disks and their partitions |
| `format C: [name]` | Make a drive an empty FAT32 drive |
| `install` | Install openHorizon on a hard disk |
| `usage`, `usage live` | Pops per second: what openHorizon is doing |
| `intro` | Play the startup animation again |
| `reboot`, `shutdown` | Restart or turn off |
| `purge` | Erases everything in memory and restarts. Only for when openHorizon is stuck in a state it cannot recover from. It counts down 5 seconds first (any key cancels). Files that live only in memory are lost |

`R:` is the RAM disk, which empties when you restart. Your drives get letters from `C:` up. Files you save there are kept.

**Keys:**
- Up/Down: bring back earlier commands.
- Tab: complete command and file names.
- PgUp/PgDn: scroll back through the screen.
- Ctrl+C: cancel the line.

**In the editor:** Ctrl+S saves, Ctrl+F finds, Ctrl+G goes to a line, Ctrl+K cuts a line, Ctrl+U puts it back, Esc leaves.

**On the desktop:** double-click to open; drag windows by their title bar; the wheel and the arrow keys scroll; Ctrl+W closes a window; the Power off icon turns the computer off. The desktop is the GUI edition; the installer (`install`) and the editor are in the CLI edition.

## Try it

Download `openHorizon-GUI.iso` (the desktop) or `openHorizon-CLI.iso` (the command line) from the [releases](https://github.com/NumberizeGaming/openHorizon/releases), or build it yourself (below). Then boot it in any of these:

- **QEMU:** `qemu-system-i386 -cdrom openHorizon-CLI.iso -m 32`
- **VirtualBox or VMware:** make a new "Other" 32-bit virtual machine with at least 16 MB of memory, and attach the ISO as its CD.
- **A real PC:** write the ISO to a USB stick and boot from it. This needs legacy BIOS boot (CSM), not UEFI.

To see a drive, add a FAT-formatted disk to the virtual machine. In QEMU, that's `-drive file=disk.img,format=raw`.

For the desktop, give it 64 MB or more: `qemu-system-i386 -cdrom openHorizon-GUI.iso -m 128`.

**Installing:** add an empty disk (for example `qemu-img create disk.img 512M`), boot the CD, type `install` and follow the steps. Then start the virtual machine from the disk alone.

## Build it

You need two free tools:

- [NASM](https://nasm.us), the assembler.
- [Zig](https://ziglang.org), used only as a C compiler and linker for bare-metal x86.

Then, in PowerShell:

```powershell
.\build.ps1 -Nasm C:\path\to\nasm.exe -Zig C:\path\to\zig.exe
```

If both are on your PATH, `.\build.ps1` is enough. The result is `openHorizon-GUI.iso` and `openHorizon-CLI.iso` (`-Edition gui` or `-Edition cli` builds just one), and a build takes a few seconds.

## How it's laid out

```
boot/
  boot.asm      the boot loader (16-bit real mode -> 32-bit protected mode);
                built with -DHDD it starts from a hard-disk partition
  mbr.asm       the Sakura boot menu (the disk's first sectors)
  vbr.asm       the boot sector of an installed partition
  sakura.asm    puts those three into the kernel for the install command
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
  shell.c       the commands and scripts
  edit.c        the text editor
  install.c     disks, format and install (Sakura)
  gui.c         the desktop (GUI edition): graphics, the mouse, windows, Files, Usage, Serenity apps
  intro.c       the startup animation (graphics and text versions)
  beep.c        the PC speaker
  oh.h          declarations for the shell side
serenity/
  serenity.c    the Serenity language (the same one HorizonOS and Serenity Studio use)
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
- a full desktop with a taskbar, apps and themes;
- a network card driver with TCP/IP and HTTPS;
- sound cards with WAV and MP3;
- its own USB driver;
- pictures, games and more.

## Licence

openHorizon is under the [MIT licence](LICENSE): use it, change it and share it, also in closed or commercial projects. Just keep the copyright notice and the licence text.

Made by [NumberizeGaming](https://github.com/NumberizeGaming).
