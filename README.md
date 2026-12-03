# anywin

[![CI](https://github.com/gringoestrangeiro/anywin/actions/workflows/ci.yml/badge.svg)](https://github.com/gringoestrangeiro/anywin/actions/workflows/ci.yml)
[![License: Apache-2.0](https://img.shields.io/badge/license-Apache--2.0-blue.svg)](LICENSE)

A Windows → Linux relinker. It takes an x86-64 PE executable (and the DLLs it ships with) and
produces one native Linux ELF that calls Linux implementations of the Win32 functions it imports.
No Wine, no PE loader and no compatibility layer at run time: the Windows code is placed, relocated
and bound to the runtime when the ELF is built.

## Status

Experimental, and growing one program at a time. It runs real programs, games included (see
[What it runs](#what-it-runs)), but most Windows programs will still stop at a Win32 function that
is not implemented yet: about 10% of the Win32 API is there ([coverage](docs/COVERAGE.md)).

- **64-bit (x86-64) programs only.** 32-bit programs are not supported yet.
- **One relink per program.** The output contains the program's own code, so it is for your own
  use: a relinked commercial program cannot be shared any more than the original can.
- **Not there yet:** game controllers, anti-cheat, XAudio2, IME, Direct3D without
  DXVK, catch blocks in MSVC-compiled C++. The full list is under [What it runs](#what-it-runs).

## Requirements

- x86-64 Linux with an X server (Xorg, or XWayland on a Wayland desktop) for GUI programs.
- To build anywin and relink programs: a C compiler (gcc; `CC` selects another), GNU make,
  binutils, and the static C library (`libc.a`: part of `glibc` on Arch, `libc6-dev` on
  Debian/Ubuntu, `glibc-static` on Fedora).
- To run a relinked program: nothing for an ordinary program, which is a static ELF. Programs that
  use OpenGL, Vulkan (including Direct3D through DXVK) or sound load the host's `libGL`,
  `libvulkan`, `libX11` / `libxcb` and `libpulse-simple` (see [How it works](#how-it-works)).
- To run the tests: MinGW-w64 (`x86_64-w64-mingw32-gcc`), Xvfb and xdotool; some tests also use
  clang, ImageMagick 7 (`magick`), metacity and Mesa's lavapipe. A test whose tools are missing is
  skipped.

## Quick start

`todo.exe`, a small Win32 GUI program built with MinGW, is in the repository:

```sh
git clone https://github.com/gringoestrangeiro/anywin && cd anywin
make                       # builds build/anywin (the relinker) and build/libanywin.o (the runtime)
build/anywin todo.exe -o todo
./todo                     # a native Linux program: a to-do list with a ListView, menus and a tray icon
```

With your own program:

```sh
build/anywin --list app.exe            # which imports are implemented, which DLLs get bundled
build/anywin app.exe -o app            # relink (DLLs next to the exe are bundled automatically)
./app                                  # an ordinary X11 program
build/anywin --bundle-all app.exe      # also every .dll/.pyd in the exe's folder tree (plugins,
                                       # Python extension modules: loaded by computed path)
ANYWIN_DEBUG=1 ./app                   # also log failed GetProcAddress / LoadLibrary lookups
ANYWIN_STRICT=1 ./app                  # exit at the first unimplemented function instead
```

An import that is not implemented is bound to a stub that prints
`[anywin] unimplemented function called: ...` the first time it is called and returns 0, which
some programs survive and most do not. If a program you care about fails, open an issue with the
`--list` output and the log; see [CONTRIBUTING.md](CONTRIBUTING.md).

## How it works

1. `anywin` reads the PE and follows its imports (regular and delay-load) into the DLLs in the
   exe's folder, each module's imports searched in its own folder first (Windows' altered
   search path). Every import is bound at relink time either to another bundled module or to
   `__aw_<dll>_<function>` in the runtime. Image bases are assigned and relocations applied
   at relink time, and the result is linked into one ELF together with `libanywin.o`.
   Modules from subfolders keep their relative path, so `LoadLibrary("...\\sub\\x.pyd")` and
   `GetModuleFileName` see the same files as on Windows.
2. The runtime (`runtime/`) implements Win32 in C, using the Windows calling convention
   (`ms_abi`) at the boundary. It covers kernel32, msvcrt/UCRT, user32, gdi32, advapi32 (a
   file-backed registry), ws2_32, shell32, winmm, setupapi, opengl32 (WGL over GLX), vulkan-1
   and Windows x64 SEH, including C++ exception unwinding.
3. Windows, input, clipboard and the system tray go through a hand-written X11 wire-protocol
   client, and text through a small TrueType rasterizer, so ordinary programs need no X11 or
   font libraries and the output is a static ELF. Input reaches programs as window messages, raw
   input (`WM_INPUT`) and DirectInput 8; relative mouse motion is the device's own (XInput 2 raw
   motion), so mouse look works when a game recenters the pointer every frame.
4. Programs that use OpenGL are the exception: the GPU driver exists only as a shared library,
   so they are linked against the system libc and `dlopen` `libGL`, `libX11` and
   `libpulse-simple` at run time. Everything else is still relinked in at build time;
   `--static` forces a static link (then OpenGL fails cleanly). Sound (winmm `waveOut` and Core
   Audio/WASAPI) goes through that `libpulse-simple` and so exists only in a dynamically linked
   program; a static one sees no audio device.
5. Vulkan is the same kind of exception. The runtime's `vulkan-1.dll` hands every Vulkan command
   to the host's `libvulkan.so.1` through generated ms_abi → SysV thunks (`tools/gen_vk_thunks.py`
   from the Khronos registry; Vulkan structures have the same layout on both sides).
   `VK_KHR_win32_surface` is offered to the program and backed by the host's xcb surface: the
   HWND gets an X child window over its client area that follows moves, resizes and show/hide.
   So Direct3D 9/10/11 programs run with DXVK's unmodified `d3d11.dll` / `dxgi.dll` (etc.) next
   to the exe: they are bundled like any DLL, and DXVK renders on the host GPU.

Rules: only general Win32 mechanisms, never application-specific behavior
(`tests/no_overfit.sh` checks this); each new capability gets a regression test.

## What it runs

| Program | What it is | State |
|---|---|---|
| **Fogo Cruzado** (Nuitka) | 2D RTS: Python 3.12 compiled with Nuitka, pygame 2.6 (SDL2, SDL_mixer, SDL_ttf), numpy 2 with OpenBLAS, 84 modules incl. 63 `.pyd` (`--bundle-all`) | menus and games run with sound; system fonts through the registry's Fonts key |
| **Geometry Dash 2.2** | 2D rhythm platformer: cocos2d-x with GLFW, OpenGL, FMOD, Steam API, 17 DLLs, raw input | fully playable: menus and levels with mouse and keyboard, fullscreen on a real desktop, its FMOD sound through Core Audio (WASAPI), online levels and the daily/weekly screens over HTTPS, and real Steam authentication through the running client when relinked with `--steam` |
| **Far Cry 5** | 3D open-world shooter: Dunia engine (MSVC x64), Direct3D 11 through bundled **DXVK 2.4.1**, Wwise audio, DirectInput 8, Easy Anti-Cheat DLL bundled, ~2,000 imports | fully playable: menus, cutscenes and gameplay with voices and sound effects through Core Audio (WASAPI), keyboard and mouse look; fullscreen on a real desktop (reverse-PRIME NVIDIA + Intel) |
| **SuperTuxKart 1.5** | 3D racing game: SDL2, OpenGL 4.x renderer, OpenAL, curl, 21 DLLs, C++ exceptions | menus, kart selection and races play with keyboard and mouse on a real desktop |
| **PuTTY** | SSH/Telnet client | config dialog (TreeView, combos, ListBox), SSH sessions over async Winsock |
| `todo.exe` | MinGW Win32 GUI app | fully working: ListView, menus, dialogs, tray icon, persistence |
| `StartupSentinel.exe` | Rust GUI app | runs: registry, services backed by systemd, shell folders, COM basics |
| `Calculator.exe`, `hello_*`, `nethello`, `winsocktest` | console and small GUI samples | run |
| D3D11 probe (`tests/d3d11_dxvk_probe.c`) with **DXVK 3.2** | D3D11 device, flip-model DXGI swap chain, shaders, vertex/constant buffers, `ResizeBuffers` | renders and presents into its window on the host GPU (NVIDIA, Intel) and on lavapipe: `tests/d3d11_dxvk.sh` |

Steam is opt-in at relink time: `build/anywin --steam game.exe`. The runtime forwards every
`ISteam*` interface method to the running native Steam client (`steamclient.so`); it does not
synthesize ownership, identity, language or country. Without `--steam` a reference to
`steam_api64`/`steam_api` does not make the program dynamic, and a program already dynamic for
OpenGL still refuses Steam, so `SteamAPI_Init` fails cleanly with a message naming `--steam`.

HTTPS is static too: the Schannel implementation runs on the OpenSSL DLLs the program itself
ships, embedded in the ELF at relink time (`--bundle libssl-3-x64.dll --bundle libcrypto-3-x64.dll`),
so no host OpenSSL is involved and the result is still one static ELF. Without those DLLs the
package reports `SEC_E_SECPKG_NOT_FOUND` and HTTPS fails cleanly.
`tests/steam_api.sh` checks the forwarding against a fake client that is logged off and owns
nothing (a hard-coded `true` cannot pass) and, when a client is running, against the real one.

Not there yet: COM beyond the basics, game controllers (DirectInput has only the system keyboard
and mouse) and haptics, XAudio2, IME, overlapped I/O, Direct3D
without DXVK's DLLs (and with them only D3D11 is tested; D3D shared resources, GDI interop on DXGI
surfaces and exclusive fullscreen are not there), catch blocks in MSVC-compiled C++
(`__CxxFrameHandler3/4` let exceptions pass; MinGW C++ is fine).

## Profiling

```sh
ANYWIN_KEEP_SYMBOLS=1 build/anywin --count-calls app.exe -o app   # keep symbols, count runtime calls
tools/prof/record.sh -n run1 ./app                                # perf + LBR call stacks, compressed
tools/prof/attribute.py build/prof/run1                           # program vs anywin vs GL driver
tools/prof/report.sh build/prof/run1 --stdio                      # perf report with names for the PE code
```

`record.sh` writes `build/prof/NAME/`: `perf.data`, `calls.txt` (calls per runtime function) and a
copy of the program with function names for the exe and DLLs, taken from their PDBs, exports and
`.pdata` (`tools/prof/pe_syms.py`). For kernel time too, run `sudo sysctl kernel.perf_event_paranoid=1` first.

## Progress

[![Windows APIs implemented](docs/img/badge-api-6b31e5bde3.svg)](docs/COVERAGE.md)
[![sample imports](docs/img/badge-imports-6b31e5bde3.svg)](docs/COVERAGE.md)
[![sample programs](docs/img/badge-programs-6b31e5bde3.svg)](docs/COVERAGE.md)
[![runtime exports](docs/img/badge-apis-6b31e5bde3.svg)](docs/COVERAGE.md)

[![coverage map](docs/img/progress-6b31e5bde3.svg)](docs/COVERAGE.md)

<!-- coverage-text:start -->
**Windows APIs implemented: 1,962 / 18,319 (10.71%).** Started modules: 1,962 / 8,977 (21.86%). Sample-program imports: 1,936 / 1,936 (100.00%). Runtime exports: 3,433.
<!-- coverage-text:end -->

<sub>One square per API. The denominator is Microsoft's Win32 metadata
(`Microsoft.Windows.SDK.Win32Metadata`, 18,319 entry points across 368 DLLs): green is
implemented, grey is known but not implemented. The second section zooms in on modules where work
has started; the third is the union of imports across the sample programs (SuperTuxKart counted
with all its DLLs; Far Cry 5 only with the imports its files declare, since its main DLL resolves
the rest at run time). C runtime names and COM methods are outside the Win32 denominator.
Regenerate with `make coverage`; the per-module table is in [`docs/COVERAGE.md`](docs/COVERAGE.md).</sub>

## Benchmark: D3D11 through DXVK 3.2, anywin vs Wine 11.23 (Staging)

Reproduce with `tests/d3d11_dxvk.sh` (builds the probe, fetches DXVK 3.2) and then
`DISPLAY=:0 python3 -I tests/bench_d3d11.py 5` (GPU) or `python3 -I tests/bench_d3d11.py 5 --xvfb`
(lavapipe on a private Xvfb). The same `d3d11_dxvk.exe`, `d3d11.dll` and `dxgi.dll` run under both;
Wine loads DXVK as native `d3d11`/`dxgi` from a fresh prefix, every run starting with no wineserver.
Per run: time to the first presented frame; 600 frames of 1000 constant-buffer updates and draws at
sync interval 0 (CPU of all processes per frame); then 6 s of single-draw frames with vsync (CPU and
memory of all processes). Medians of 5 runs, 2026-12-02, commit `874cc6a` plus this change: i5-11400H
(12 threads), GeForce GTX 1650 (driver 620.73.04, picked by DXVK on both sides), Cinnamon desktop.

| | anywin | Wine 11.23 |
|---|---|---|
| Time to first frame | **242 ms** | 987 ms |
| CPU per frame (1000 draws), all processes | **0.82 ms** | 0.97 ms |
| CPU at vsync (one draw per frame) | **3.2 %** | 5.5 % |
| Memory, RSS (all processes) | **276 MB** | 714 MB |
| Memory, PSS (all processes) | **186 MB** | 359 MB |
| Processes | **1** | 9 |
| On disk | **16.6 MB**, one ELF (exe and DLLs inside) | exe + DLLs (13.5 MB) + Wine (560 MB) + 395 MB prefix |
| Frame rate (sync interval 0) | 120 | 120 |

The frame rate is capped by the display (FIFO presentation on this PRIME setup) on both sides, so
the CPU columns are the comparison. Most of anywin's memory is the host GPU stack Wine maps too
(NVIDIA driver ~180 MB RSS, libLLVM 34 MB pulled in by the loader's other ICDs); anywin's own part is
the 10 MB ELF image and ~20 MB of heap, and the dynamic exception (glibc, libvulkan, libxcb)
3.4 MB RSS. On lavapipe (`--xvfb`, the CPU does the rendering) anywin is again far ahead on startup
(33 vs 489 ms), PSS (75 vs 255 MB) and processes (1 vs 9), while CPU per frame is the same within
noise (median 92 vs 90 ms, per-run ranges 89-96 and 90-103 ms): the software rasterizer dominates.
Not measured: a real game, D3D9/D3D10, other GPUs and drivers.

## Benchmark: Geometry Dash 2.2, anywin vs Wine 11.23 (Staging)

One run each, 2026-12-02, commit `267e9fa` plus the uncommitted changes of that day: i5-11400H
(12 threads), GeForce GTX 1650 through PRIME offload (`prime-run`, driver 620.73.04; the NVIDIA GL
library was checked to be loaded in both), Cinnamon desktop at 1920x1080. Both started from the
same state (throw-away `HOME`, fresh `WINEPREFIX`, no mono or gecko) and were measured on the same
screen (the first-launch notice over the main menu), 20 s after launch. The same
`GeometryDash.exe` and DLLs are used for both.

| | anywin | Wine 11.23 |
|---|---|---|
| Memory, PSS (all processes) | **240 MB** | 443 MB |
| Memory, RSS (all processes) | **300 MB** | 830 MB |
| Processes | **1** | 10 |
| Idle CPU at the menu (5 s) | **2.2 %** | 9.0 % |
| On disk | **42.5 MB**, one ELF (exe and DLLs inside) | exe + DLLs (38.6 MB) + Wine (601 MB) + 382 MB prefix = 1,021 MB |

Wine's memory is the game process (285 MB) plus `explorer.exe` (96 MB), `winedevice.exe`,
`wineserver` and five more service processes. Not counted on either side: the game's `Resources`
folder (307 MB) and the host libraries both need (glibc, libGL, libX11, libpulse). The anywin
ELF is dynamically linked (the OpenGL exception in `AGENTS.md`). Caveats: a single run with a 5 s
CPU window, so the CPU figures are rough; startup was not measured. The Steam bridge is a
separate, opt-in exception (`--steam`) and was not enabled for this benchmark; `AGENTS.md`
records its measured cost.

## Benchmark: anywin vs Wine 11.11 (Staging)

Reproduce with `python3 -I tests/bench.py [runs]` (needs `Xvfb`, `xdotool`, `wine`); it uses a
private Xvfb display, a throw-away `HOME` and a fresh `WINEPREFIX`. Medians of 7 runs on one
machine (12 cores, Linux 6.18, Xvfb, no window manager), 2026-11-26, commit `75294b7`. The same
`todo.exe` and `bench_cpu.exe` binaries are used for both.

**todo.exe (GUI)**

| | anywin | Wine 11.11 |
|---|---|---|
| Time to window visible | **15 ms** | 548 ms |
| Memory, RSS (all processes) | **7.7 MB** | 452 MB |
| Memory, PSS (shared counted once) | **7.7 MB** | 202 MB |
| Processes | **1** | 9 |
| Idle CPU (5 s) | **0.0 %** | 1.2 % |
| On disk | 2.0 MB, single static ELF | `todo.exe` + Wine (491 MB) + 375 MB prefix |
| One-time setup | relink 95 ms | prefix init ~10 s |

**Console hello world, process start to exit**

| anywin | Wine, cold (no wineserver) | Wine, warm (wineserver running) |
|---|---|---|
| **1.2 ms** | 415 ms | 7.6 ms |

**CPU / CRT micro-benchmark** (`tests/bench_cpu.c`, MinGW `-O2`, lower is better)

| Test | anywin | Wine |
|---|---|---|
| 400M-iteration integer loop | 391 ms | 387 ms |
| 6M malloc/free | **57 ms** | 225 ms |
| sort 4M integers | 315 ms | 319 ms |
| 1.5M `snprintf` (ints, string, float) | **167 ms** | 338 ms |
| memcpy 2 GB (1 MB blocks) | 86 ms | 81 ms |
| Total | **1022 ms** | 1351 ms |

Startup and memory are where anywin wins: no wineserver, no prefix, no Windows DLLs loaded, one
small process. Plain compute is the same (native x86-64 code either way). `malloc` uses glibc's
allocator directly, and `snprintf` formats `%f` with exact integer arithmetic instead of two glibc
passes. Caveats: one machine, GUI startup polled with `xdotool` (accurate to ~10-20 ms), and only
one small GUI program and one synthetic CRT test were measured.

## License

anywin is licensed under the [Apache License, Version 2.0](LICENSE). You may use, modify and
redistribute it, including commercially, as long as you keep the copyright and license notices and
the attribution in [`NOTICE`](NOTICE): a work that contains or is derived from anywin's code must
show that notice. Every program relinked with anywin contains its runtime, so distributing a relinked
program also means including `NOTICE`. The license covers anywin's own code only; the Windows
programs and DLLs you relink keep their own licenses.
