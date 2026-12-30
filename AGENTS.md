# bordwerk — notes for coding agents

These notes are for every agent working on this repository.
`CLAUDE.md` only imports this file, so put shared instructions here, not there.

bordwerk is a generic, game-like terminal user interface for projects that already have a command line and features of
their own. A host project embeds bordwerk (a git submodule and one CMake target) and registers its commands, metrics and
file actions; bordwerk gives it a full-screen terminal front end with a title screen, a card hub, a file manager, a
dashboard, a command runner and a log. A project that cannot change its code can instead describe its CLI in a
manifest (`bord.json`) and run it through `bordwerk-run`. bordwerk is C++17, built on taktwerk
and letterwerk (banners and pictures as text).

Read [docs/DESIGN.md](docs/DESIGN.md) first: the architecture, the host API and the decisions (D-1 and so on) that
comments refer to. [docs/GUIDE.md](docs/GUIDE.md) is for the projects that use bordwerk.

## Layout
- `include/bord/<group>/`, `src/<group>/`, `tests/<group>/`: one library, `bord` (`bord::bord`), grouped by purpose:
  - `term`: the terminal: raw mode, alternate screen, input decoding (keys, UTF-8, mouse, paste), resize, the cell
    buffer and its diffing writer, colour depth. Knows nothing of widgets.
  - `ui`: drawing on cells: canvas, styles and themes, layout, widgets, animation, sprites (letterwerk bridge).
  - `fs`: file listing and file operations for the file manager (POSIX; blocking, so workers only), with the
    safety rules below. Depends on taktwerk only.
  - `host`: the API a host project uses: commands and their parameters, metrics, file actions, the registry.
    Depends on taktwerk only, so host code never sees the UI.
  - `log`: the logging model (levels, `Logger<N>`, `LineInbox`, `LogStore`,
    filters and search, export, the bridge from taktwerk's logger). Depends on taktwerk only, so host code can log.
  - `cli`: the manifest adapter (`bord.json` → a Registry) and the child-process runner. Includes only `host` of
    bordwerk.
  - `app`: the shell: main loop, scenes and transitions, keymap, HUD, palette, workers, the built-in scenes
    (title, hub, files, dashboard, runner, log, settings, help) and the log panel.
- `apps/demo/`: `bordwerk-demo`, a host with sample commands and metrics. `apps/run/`: `bordwerk-run`, the
  manifest adapter.
- `external/taktwerk`, `external/letterwerk`: git submodules. **Never edit files under `external/`.** A change one of
  them needs is made in its own repository with its own rules and workflow; bordwerk then moves the submodule to that
  commit in a commit of its own. letterwerk reuses bordwerk's taktwerk (its CMake skips its own when `takt::base` exists).
- `hemmwerk`: git submodule, the merge gate; never edit it here. `gate/` has its settings for this project, `fuzz/` one
  fuzz target per parser: a new parser gets one, and an entry in `gate/gate.toml`. `BORD_HEMMWERK`, off by default,
  builds with the frozen flags of the gate; only the gate turns it on.

Layering, checked by the `bord_layering` test: `term`, `fs`, `host` and `log` include nothing of bordwerk, and nothing of
letterwerk; `cli` only `host`; `ui` only `term`; `app` anything. No public header includes `letter/`: letterwerk is a private
dependency, so a host needs only bordwerk's and taktwerk's headers.

## Rules inherited from taktwerk
bordwerk follows taktwerk's AGENTS.md (`external/taktwerk/AGENTS.md`) for code style, with the deviations of the next
section. In short:
- C++17. No exceptions and no RTTI (`takt::options` compiles with `-fno-exceptions -fno-rtti`): no `throw`, `try`,
  `dynamic_cast` or `typeid`; never call a throwing std member (`vector::at`, `optional::value`, `stoi`, the
  `std::filesystem` overloads without `std::error_code`). Errors are `takt::Status`/`takt::Result<T>`; contract
  violations `TAKT_ASSERT`. Functions are `noexcept`. `takt::Result<T>` needs nothrow copies, so for heap types
  return a `Status` and fill an out-parameter.
- Every loop has an explicit bound: event loops (a quit flag and a frame limit in tests), input parsing (the
  buffer's size), directory listings (an entry limit), reading a child's output (a size limit and a `Deadline`).
- Durations, frame timing and animation come from `takt::MonotonicClock`.
- MISRA C++:2023 style: fixed-width types, brace-init, explicit casts, `final` classes, `[[nodiscard]]`, braces on
  every branch; a deviation gets a `// Deviation (MISRA C++:2023 Rule X.Y.Z): reason` comment. 4-space indent,
  120 columns, `lower_case` functions, `CamelCase` types, `kConstant`, `member_`. `.clang-format` and `.clang-tidy`
  follow taktwerk's.
- Floats: no `==` on computed values, float→int through `takt::saturating_cast`/`saturating_round`.
- Warning-free with `-Werror` under every preset, and clean under `tidy`.
- taktwerk's "Rules learned" section applies as written (final classes, no Qt macro names such as `emit`,
  `X() noexcept = default;`, no recursion).

## Deviations from taktwerk, because bordwerk is an interactive application library, not real-time code
Each of these is the rule for all of bordwerk; anything else from taktwerk holds.
- **The heap is allowed** (`std::string`, `std::vector`, `std::unique_ptr`, `std::function`) where sizes come from
  data: screens, file lists, output text, host registrations. taktwerk's fixed-capacity types are preferred where a
  bound is natural (key chords, escape sequences, the input queue).
- **The UI thread never blocks.** It never reads a directory, runs a command or waits on a lock a worker holds; it
  polls queues each frame. Blocking work (file operations, host commands, metric sampling, child processes) runs on
  worker threads.
- **Wall-clock time** is needed for file dates and log timestamps. It is read only through `app`'s clock function,
  never `std::chrono::system_clock` or `time()` elsewhere, so tests can fix it.
- **The terminal is always restored**: raw mode and the alternate screen are held by an RAII guard, and the fatal
  signal handlers and `TAKT_ASSERT` failure path restore the terminal before the program ends.
- **No curses.** bordwerk writes VT/ANSI sequences itself (POSIX `termios` now; the Windows console in VT mode later), so
  it needs no system library beyond libc and works in a static build.

## Rules learned building bordwerk
(Add here what a build or review taught, with the toolchain it was verified on.)
- On 32-bit x86 (`gcc-*-32`), `std::size_t` is 32 bits wide, so a cast between it and `std::uint32_t` is a
  `-Wuseless-cast` error there: widen by initialisation (`std::size_t{x}`, or a brace-initialised variable) and narrow
  a size with `takt::saturating_narrow` (GCC 15.2, `-m32`).
- Hosts may build bordwerk as `Release` (`-O3`), which no preset uses. GCC 15 at `-O3` reports false
  `-Wnull-dereference` inside libstdc++ when a `std::vector` of structs is copy-assigned into an empty one:
  copy-construct and move in instead (GCC 15.2, Ubuntu).
- `tidy` must pass with clang-tidy 18 and 21 (Ubuntu 26.04's `clang-tidy` is 21; the preset takes the
  first of `clang-tidy`, `clang-tidy-18` on the PATH, or `-DBORD_CLANG_TIDY_EXE=...`). 21's misc-const-correctness
  also checks pointees and misses out-parameters such as getpwuid_r's `passwd**`: a NOLINT there names the reason.
- GCC's `-Wuseless-cast` fires on casting a prvalue to a type that is the same on this target (`int64_t` → `time_t` on
  64-bit) but not on casting a named variable; where the cast is needed on another target (32-bit `time_t`), cast a
  variable (`src/app/clock.cpp`; GCC 15.2).
- clang-tidy's `misc-misleading-bidirectional` also fires on `\x` escapes of bidirectional controls: tests that need
  them in their input carry a NOLINT naming that (`tests/log/test_text.cpp`; clang-tidy 18 and 21).
- taktwerk's test harness holds 512 tests in one program and ends it when there are more, so each group of tests is a
  program of its own (`bord_add_tests()` in `tests/CMakeLists.txt`).
- A class that hosts derive from has only pure and inline functions. The type information of a class is where its first
  other function is defined; in bordwerk's library, compiled without RTTI, it would be missing, and a host with RTTI could
  not be linked (`tests/embed`; GCC 15.2, Clang 21).
- A target of bordwerk's own links `takt::options bord_warnings`, in this order: the second overrides what the taktwerk of a
  host says about warnings as errors, and the last option on the command line wins.

## Safety rules
The file manager changes the user's files. These are enforced in the file-operation code, not in the scenes, except
the one about what the user sees, which the scenes and the input decoder keep:
- Nothing is deleted, moved or overwritten without a confirmation that names the paths (or a host action the user
  started that says what it does). Delete goes to the trash (XDG trash on Linux) unless the user picks "delete
  permanently" in the confirmation.
- File operations never follow a symbolic link when deleting or moving a tree, and stay on one file system. A mount
  point is never deleted, trashed or moved: that would empty what is mounted there.
- A move to another file system deletes from the source only what is in the copy, as it is now. What the copy skipped,
  and what is new or has changed since, stays, and the user is told.
- What the user did not see is not acted on (D-18): keys act on the rows of the listing that is shown and on the
  user's own marks, whose number stays in sight; a question that comes by itself starts on its harmless button; the
  text of a paste is never handled as keys.
- Tests that touch files work only in their own temporary folders.

## Build & test
```bash
git submodule update --init external/taktwerk external/letterwerk
git -C external/letterwerk submodule update --init external/stb
cmake --preset gcc-debug && cmake --build --preset gcc-debug && ctest --preset gcc-debug
./build/gcc-debug/apps/demo/bordwerk-demo
```
- Before finishing a change, run `gcc-release`, `clang-release`, `asan`, `tidy`, `gcc-release-32` too, and `tsan`
  once code uses threads. All warning-free, all tests passing.
- The merge gate must pass too: `python3 hemmwerk/checks/run.py` on Ubuntu 26.04 (docs/GUIDE.md, section 4). A result that
  is ignored on purpose, and every NOLINT, needs a comment with the reason. To update hemmwerk, change the submodule and
  the commit in the three workflows that call it together.
- Build with few jobs where memory is short (`CMAKE_BUILD_PARALLEL_LEVEL=2`): GCC can crash when it runs out.
- Interactive behaviour is tested headless: the `term` layer has a memory backend (scripted input, captured cells),
  so tests drive scenes frame by frame and compare cells, never a real terminal.
