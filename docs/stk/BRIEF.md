# SuperTuxKart bring-up: shared brief for the parallel workers

Goal: `build/tuxkart/build-x86_64/bin/supertuxkart.exe` (MinGW x86-64 build of SuperTuxKart 1.5-git,
SDL2 windowing, OpenGL 3.x renderer via glad + SDL_GL_GetProcAddress, OpenAL Soft audio, 21 DLLs)
must relink with anywin and actually run (menu rendered, playable). Full game data is in
`build/tuxkart/data` (the exe finds it at `../../data`).

Read `README.md` first, then the runtime sources relevant to your area.

## How the runtime works (short)
- `tool/anywin.c` relinks the PE + DLLs into one ELF with `build/libanywin.o`. Each import
  `DLL!Func` binds to the symbol `__aw_<ns>_<Func>` (ns = `aw_normalize_module(dll)`, see
  `runtime/modmap.h`; all CRT names map to `msvcrt`). Missing ones become stubs that print
  `[anywin] unimplemented function called: X` and abort.
- Define exports with the macros in `runtime/aw.h`: `API(mod, ret, Name, (args)) { ... }`
  (ms_abi), `APIDATA` for data exports, `ALIAS`, `API_ASM`. A namespace "exists" (so the DLL is a
  "system DLL", answers LoadLibrary/GetProcAddress) as soon as it has one export.
- Windows calling convention (`ms_abi`) at every boundary; callbacks into PE code must be called
  through ms_abi function-pointer types; callbacks from Linux libraries into PE code need wrappers.
- The output ELF is static, except that programs referencing `opengl32.dll` are now linked
  **dynamically** (libc.so), so `dlopen` of system libraries (libGL, libX11, libpulse, ...) works
  there. Runtime code can detect this with `extern char _DYNAMIC[] __attribute__((weak));`
  (`_DYNAMIC != NULL` means dynamic). Code that dlopens must fail cleanly in a static build.
- The runtime talks to X11 with its own wire-protocol client (`runtime/x11.c`, `plat_*`
  functions); there is no Xlib in the runtime.

## Rules for parallel work (4 workers share this tree)
- **Build only into your own dir**: `make BUILD=build-<you>` (e.g. `build-wA`), and relink with
  `build-<you>/anywin -r build-<you>/libanywin.o ...`. Never write into `build/`.
- Put new code in the files you own (listed in your task; already registered in
  `runtime/SCOPED_SRCS`, files that do not exist yet are simply skipped by the Makefile). If you
  must add another file, append one line to `runtime/SCOPED_SRCS` (re-read it right before).
- Edit existing runtime files only when needed (bug in an existing function your area depends on),
  keep those edits small and local; other workers may be editing nearby files.
- Do not edit `tool/anywin.c` (the lead owns it). Do not commit, do not touch git state.
- Do not run `make test` for the whole suite into `build/`; `tests/run.sh build-<you>` is fine.
- Test with small MinGW programs (`x86_64-w64-mingw32-gcc`, see `tests/*_probe.c` and
  `tests/*.sh` for the pattern), relinked and run under `xvfb-run -a` with `ANYWIN_STRICT=1`.
  Never open windows on the user's real display. Put scratch programs in `build-<you>/`; a probe
  worth keeping can go to `tests/` (named `stk_<area>_probe.c` + `.sh`).
- Real implementations, not "return success" fakes, wherever the game's behavior depends on the
  result. A clean failure (documented error code) is fine for things the game can live without
  (joystick HID enumeration, IME, DNS SRV queries...). Never silently report success for an
  operation that did not happen when the caller will rely on it.
- Missing-import lists with the importing modules: `docs/stk/list_*.txt`.

## Final report (your last message)
List what you implemented (real vs. clean-failure stubs), the files you touched, how you tested,
and anything you saw that will still break the game. Keep it short.
