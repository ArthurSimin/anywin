# Contributing to anywin

Thanks for helping. The most useful contributions are reports of programs that fail, and the Win32
functions that make them work. [`AGENTS.md`](AGENTS.md) holds the project's rules in full (it is
written for people and coding agents alike); this page is the short version.

## Reporting a program

Open a [compatibility report](https://github.com/gringoestrangeiro/anywin/discussions/new?category=compatibility-reports)
(one thread per program), or an issue if it is a bug in anywin itself. Include:

- the program's name and version (a link only for free/open-source programs; never for commercial
  games or software);
- the output of `build/anywin --list program.exe` (which imports are missing);
- the log of a run with `ANYWIN_DEBUG=1 ./program 2> log.txt` (unimplemented functions are
  printed when called; the debug flag adds failed `GetProcAddress` / `LoadLibrary` lookups);
- what you expected and what happened instead.

Do not attach or link game files, DLLs, executables, cracks or ways to obtain commercial software.
Screenshots and text logs only. The full format, statuses and rules are in
[docs/COMPATIBILITY.md](docs/COMPATIBILITY.md).

## Building and testing

```sh
make                       # build/anywin and build/libanywin.o
make test                  # relink and run the test suite (tests/run.sh); missing tools = SKIP
tests/bcrypt.sh            # one test on its own (most take the build directory as an argument)
tests/no_overfit.sh        # checks that the runtime has no application-specific code
```

The tests need MinGW-w64 and Xvfb (see the requirements in the [README](README.md#requirements)).
Logs go to `build/tests/<name>.log`. CI runs `make test` on every push and pull request.

## Adding a Win32 function

1. Find the runtime file for its area: `runtime/k32_*.c` (kernel32), `runtime/user32_*.c`,
   `runtime/gdi_*.c`, `runtime/ws2_*.c`, `runtime/bcrypt.c`, and so on. A new file is named after
   the Win32 area it implements, never after the program that needed it, and is added to
   `runtime/SCOPED_SRCS` so the build compiles it.
2. Define the export with the macro from `runtime/aw.h`; it uses the Windows calling convention:

   ```c
   API(kernel32, DWORD, GetTickCount, (void))
   {
       ...
   }
   ```

3. Behave like Windows, including the error paths: return values, `SetLastError` codes, buffer-size
   rules. When in doubt, check Microsoft's documentation and, where it is silent, Wine's
   conformance tests (`dlls/*/tests`), which record what real Windows does. Do not copy Wine's
   implementation: Wine is LGPL and anywin is Apache-2.0.
4. Add a regression test under `tests/`: a MinGW-built probe (`tests/<area>_probe.c`) and a script
   that relinks and runs it (`tests/<area>.sh`, copy an existing pair such as `tests/bcrypt.sh`),
   then register the script in `tests/run.sh`.
5. If the coverage changes, run `make coverage` to regenerate `docs/COVERAGE.md` and the badges.

## Rules that matter most

- **General Win32 mechanisms only.** The runtime never contains behavior specific to one program.
- **Static first.** Every output is one ELF with no Wine and no loader of ours. A new host library
  (linked or `dlopen`ed) is allowed only as a measured, documented exception (see `AGENTS.md`).
- **Correctness before speed**, and performance claims come with measurements against Wine on the
  same machine.
- Do not commit `build*/` directories or `.exe` files (except `todo.exe`).

## Commits and pull requests

Commit messages start with the area (`runtime: ...`, `tool: ...`, `tests: ...`) and explain what
changed and why. Pull requests should pass `make test`.

By contributing you agree that your contribution is licensed under the
[Apache License 2.0](LICENSE), as section 5 of the license provides.
