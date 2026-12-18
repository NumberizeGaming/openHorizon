# Serenity Studio for Windows

Write apps for HorizonOS on Windows, in **Serenity**, the small, friendly language of Serenity Studio.

![Serenity Studio](../screenshots/studio.png)

- **Run (F5)** starts your app inside **openHorizon**, right on Windows: a modified openHorizon (its own grayscale desktop, its RAM disk and the same Serenity interpreter) opens in a window with your app running in it. Errors show in the output panel, and the editor jumps to the line.
- **Export app** makes a `.hzapp` file. Copy it to HorizonOS 2.0 and double-click it in Files.
- **Examples:** Hello, Bouncing Ball, Clock, Paint and Snake.
- **Guide (F1):** the whole language on one page.

![Paint, running in openHorizon from Serenity Studio](../screenshots/studio-run.png)

Serenity Studio is also built into HorizonOS 2.0, where Run starts your app directly on the system.

## Keys

| Key | What it does |
|---|---|
| F5 or Ctrl+R | Run in openHorizon |
| Esc | Stop the running app |
| Ctrl+N, Ctrl+O, Ctrl+S | New, open, save |
| F1 | The Serenity guide |
| Tab | Four spaces |

Enter keeps the line's indent, and adds a step after a line that opens a block (`on`, `func`, `if ... then`, `for`, `while`, `repeat`, `else`).

## How Run works

openHorizon normally runs on a PC (or a virtual machine). For Studio, the same source files are built for Windows with `-DOH_HOSTED`:

- `openhorizon/shell/gui.c`: the desktop, windows, Files and the Serenity app window;
- `openhorizon/kernel/fs.c` and `lib.c`: the RAM disk, memory and text;
- `openhorizon/serenity/serenity.c`: the language.

`ohhost.c` stands in for the hardware: Windows provides the screen (an 800x600 picture), the mouse, the keyboard, the clock and the beeper. Your program is copied to the RAM disk as `R:\<name>.ser` and opened, just as `gui run R:\<name>.ser` would on openHorizon. Apps that `save()` keep their data on the RAM disk until Studio closes.

The 8x16 text font is drawn at startup from Windows' own Consolas, since on a PC it comes from the BIOS.

## Build it

You need [Zig](https://ziglang.org), used as the C compiler. From the openHorizon folder:

```powershell
.\studio\build.ps1 -Zig C:\path\zig.exe
```

`hzapp.h` (the HorizonOS app format, from the App Store SDK) and `serenity-runtime.hzapp` (the HorizonOS app that Export app fills in, built by HorizonOS 2.0) come with it.

The result is `SerenityStudio.exe`, a single 32-bit Windows program with nothing to install.
