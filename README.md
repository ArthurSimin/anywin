# anywin

A Windows → Linux relinker. It takes an x86-64 PE executable (and the DLLs it ships with) and
produces one native Linux ELF that calls Linux implementations of the Win32 functions it imports.
No Wine, no PE loader and no compatibility layer at run time: the Windows code is placed, relocated
and bound to the runtime when the ELF is built.

```sh
make                                   # builds build/anywin and build/libanywin.o
build/anywin app.exe -o app            # relink (DLLs next to the exe are bundled automatically)
./app                                  # an ordinary X11 program
build/anywin --list app.exe            # which imports are implemented, which DLLs get bundled
build/anywin --bundle-all app.exe      # also every .dll/.pyd in the exe's folder tree (plugins,
                                       # Python extension modules: loaded by computed path)
```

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
   file-backed registry), ws2_32, shell32, winmm, setupapi, opengl32 (WGL over GLX) and
   Windows x64 SEH, including C++ exception unwinding.
3. Windows, input, clipboard and the system tray go through a hand-written X11 wire-protocol
   client, and text through a small TrueType rasterizer, so ordinary programs need no X11 or
   font libraries and the output is a static ELF.
4. Programs that use OpenGL are the exception: the GPU driver exists only as a shared library,
   so they are linked against the system libc and `dlopen` `libGL`, `libX11` and
   `libpulse-simple` at run time. Everything else is still relinked in at build time;
   `--static` forces a static link (then OpenGL fails cleanly).

Rules: only general Win32 mechanisms, never application-specific behavior
(`tests/no_overfit.sh` checks this); each new capability gets a regression test.

## What it runs

| Program | What it is | State |
|---|---|---|
| **Fogo Cruzado** (Nuitka) | 2D RTS: Python 3.12 compiled with Nuitka, pygame 2.6 (SDL2, SDL_mixer, SDL_ttf), numpy 2 with OpenBLAS, 84 modules incl. 63 `.pyd` (`--bundle-all`) | menus and games run with sound; system fonts through the registry's Fonts key |
| **SuperTuxKart 1.5** | 3D racing game: SDL2, OpenGL 4.x renderer, OpenAL, curl, 21 DLLs, C++ exceptions | menus, kart selection and races play with keyboard and mouse on a real desktop |
| **PuTTY** | SSH/Telnet client | config dialog (TreeView, combos, ListBox), SSH sessions over async Winsock |
| `todo.exe` | MinGW Win32 GUI app | fully working: ListView, menus, dialogs, tray icon, persistence |
| `StartupSentinel.exe` | Rust GUI app | runs: registry, services backed by systemd, shell folders, COM basics |
| `Calculator.exe`, `hello_*`, `nethello`, `winsocktest` | console and small GUI samples | run |

Not there yet: COM beyond the basics, joysticks and haptics, IME, overlapped I/O, Direct3D,
catch blocks in MSVC-compiled C++ (`__CxxFrameHandler3/4` let exceptions pass; MinGW C++ is fine).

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

[![Windows APIs implemented](docs/img/badge-api-8c77ebcb36.svg)](docs/COVERAGE.md)
[![sample imports](docs/img/badge-imports-8c77ebcb36.svg)](docs/COVERAGE.md)
[![sample programs](docs/img/badge-programs-8c77ebcb36.svg)](docs/COVERAGE.md)
[![runtime exports](docs/img/badge-apis-8c77ebcb36.svg)](docs/COVERAGE.md)

[![coverage map](docs/img/progress-8c77ebcb36.svg)](docs/COVERAGE.md)

<!-- coverage-text:start -->
**Windows APIs implemented: 1,591 / 18,319 (8.68%).** Started modules: 1,591 / 7,873 (20.21%). Sample-program imports: 1,446 / 1,447 (99.93%). Runtime exports: 2,635.
<!-- coverage-text:end -->

<sub>One square per API. The denominator is Microsoft's Win32 metadata
(`Microsoft.Windows.SDK.Win32Metadata`, 18,319 entry points across 368 DLLs): green is
implemented, grey is known but not implemented. The second section zooms in on modules where work
has started; the third is the union of imports across the sample programs (SuperTuxKart counted
with all its DLLs). C runtime names and COM methods are outside the Win32 denominator.
Regenerate with `make coverage`; the per-module table is in [`docs/COVERAGE.md`](docs/COVERAGE.md).</sub>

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
