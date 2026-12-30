# bordwerk: the full guide

bordwerk gives a command-line program a full-screen terminal front end: a title screen, a hub of cards, a runner with
forms built from your commands' parameters, a file manager, a dashboard of your metrics, a log and settings. This
guide is for developers of a host project. There are two ways in, and the first takes no code at all.

| | Wrapped (`bordwerk-run`) | Embedded (`bord::bord`) |
|---|---|---|
| Changes to the host | none | a `tui` subcommand (or a binary) and a registration function |
| Commands run as | child processes | function calls on bordwerk's worker threads |
| Metrics | parsed from a command's output | a C++ function returning a number or text |
| Fits | any CLI, any language | C++17 projects, especially ones built on taktwerk |

## 1. Wrapped: describe the CLI in `bord.json`
Write a manifest (the full format is documented in `include/bord/cli/manifest.hpp`; `examples/system.bord.json`
is a complete example) and run:
```bash
bordwerk-run my-tool.bord.json --check   # validates, lists what it declares
bordwerk-run my-tool.bord.json           # the front end
```
A command runs `program args... --param=value...` (flags as `--name` when set); a metric runs `program args...`
every `period_ms` and takes the first number of its output (or a JSON key, or the first line as text); a file action
runs `program args... <selected paths>`. Exit code 0 counts as success.

The program gets no terminal and no input: what asks for a password or a confirmation fails, so pass the option that
makes it not ask (`sudo -n`, `git -c core.askPass=true`, `--yes`). Cancel and quitting send it, and what it has started,
SIGTERM and give them two seconds to clean up. What runs as another user (`sudo`) cannot be stopped that way: bordwerk says
so and waits for it. A command that starts a daemon must redirect the daemon's output (`>/dev/null 2>&1`): the pipe is
closed when the command has ended.

## 2. Embedded: link bordwerk and register
Add bordwerk as a submodule, with its own submodules:
```bash
git submodule add https://github.com/Emre-Balci/bordwerk.git external/bordwerk
git -C external/bordwerk submodule update --init external/taktwerk external/letterwerk
git -C external/bordwerk/external/letterwerk submodule update --init external/stb
```
```cmake
# After your own add_subdirectory(external/taktwerk), if you have one: bordwerk then reuses your taktwerk.
add_subdirectory(external/bordwerk)
target_link_libraries(my-tool PRIVATE bord::bord)
```
bordwerk only builds its library when it is not the top-level project (no demo, no tests), and letterwerk stays a private
dependency: your code sees bordwerk's and taktwerk's headers only.

If your project uses [hemmwerk](https://github.com/Emre-Balci/hemmwerk) too, include its flags first and set
`BORD_HEMMWERK` to `ON`: bordwerk and letterwerk then take your `product_flags`, and the `hemmwerk` folder here may stay
empty. The option is off by default. A taktwerk that you add yourself has its own option for this.

Your compiler flags stay yours. bordwerk is compiled without exceptions and RTTI, your code may have both (a run function
just must not let an exception out). A warning that your compiler has for bordwerk's code does not stop your build, even if
your own taktwerk or `CMAKE_COMPILE_WARNING_AS_ERROR` makes warnings errors; `-DBORD_WARNINGS_AS_ERRORS=ON` changes that.
(A `-Werror=<warning>` in your `CMAKE_CXX_FLAGS` still holds for bordwerk too.) With `-fsanitize=undefined` and RTTI
add `-fno-sanitize=vptr`: that check needs the type information that bordwerk's classes do not have ("undefined reference to
typeinfo for bord::term::…").

Then register what you have and run:
```cpp
#include "bord/app/app.hpp"
#include "bord/host/registry.hpp"

int run_tui() noexcept {
    bord::host::Registry registry{"My Tool", "One line about it"};

    bord::host::CommandSpec scan{};
    scan.name = "scan";
    scan.title = "Scan";
    scan.summary = "Find what is there";
    scan.group = "Inspect";                       // commands of one group share a hub card
    scan.params.push_back(bord::host::ParamSpec::path("root", "Folder", "/"));
    scan.params.push_back(bord::host::ParamSpec::integer("depth", "Depth", 3, 1, 64));
    scan.run = [](const bord::host::Invocation& in, bord::host::Output& out) noexcept {
        // Runs on a worker thread; may block. Poll in.cancel().cancelled() in long loops.
        out.line("Scanning " + std::string{in.text("root")});
        out.progress(0.5F, "halfway");
        return takt::Status::kOk;
    };
    (void)registry.add_command(std::move(scan));

    bord::host::MetricSpec free_space{};
    free_space.name = "disk.free";
    free_space.title = "Free space";
    free_space.unit = "GiB";
    free_space.kind = bord::host::MetricKind::kGauge;
    free_space.max = 500.0;
    free_space.warn_at = 20.0;
    free_space.lower_is_worse = true;
    free_space.sample = [](bord::host::MetricSample& s) noexcept { s.value = 123.4; return takt::Status::kOk; };
    (void)registry.add_metric(std::move(free_space));

    const takt::Status status{bord::app::run(registry)};
    return (status == takt::Status::kNotSupported) ? 2 : 0;   // kNotSupported: not a terminal, use the plain CLI
}
```
What else a registry can hold:
- **File actions** (`FileActionSpec`): offered in the file manager's action menu ('a') for the selected paths,
  confirmed first unless `confirm = false`. One of them may set `opens = true` (it must apply to files): Enter on a
  file then runs it on that file, and the key bar shows "Enter Open / <its title>" (D-17; `"opens": true` in a
  manifest).
- **Milestones** (`MilestoneSpec`): badges shown in the hub, for a number of successful runs of a command or a metric
  reaching a value. Optional: register none and the hub shows no badges; users can also turn badges off.

### Hosts built on taktwerk's `CommandLine`
Keep your handlers: declare each command's parameters for the form and let `run_common_command` call the handler
with `--name=value` options built from the form (`include/bord/host/takt_cli.hpp`):
```cpp
scan.run = bord::host::run_common_command(*cli.find("scan"));
```
The handler then runs on a bordwerk worker thread instead of your console thread; if two of your handlers must not run
at the same time, guard them.

### Logging to bordwerk's log panel
bordwerk's log (the panel in the lower half of the screen and the Log scene) shows the commands' output, toasts and
anything the host logs. The commands' output is logged as DEBUG (its own pane already shows it) unless a line names a
level ("error: …" is ERROR), and the panel shows INFO and above until the user turns DEBUG or TRACE on: log what a
person should see at INFO or above, and detail, or what your own screens already show, at DEBUG. To log from your
own code, on any thread including real-time ones, give bordwerk a `bord::log::Logger` (`include/bord/log/logger.hpp`):
```cpp
#include "bord/log/logger.hpp"
#include "bord/log/source.hpp"

bord::log::Logger<4096U> g_log{};  // static storage: it embeds its lock-free queue

int tui_main() noexcept {
    // ... registry as above ...
    bord::app::AppOptions options{};
    options.log_sources.push_back(bord::log::log_source(g_log));
    g_log.info("started with {} commands", registry.commands().size());  // format: a string literal, "{}" args
    return bord::app::run(registry, options) == takt::Status::kOk ? 0 : 1;
}
```
- `g_log.trace/debug/info/warn/error/fatal(format, args...)` never blocks, allocates or formats; when its queue is
  full the record is dropped and counted (the panel shows the count). bordwerk drains the sources each frame.
- Text that already exists as lines goes through a `bord::log::LineInbox` (also a source; it locks, so not for
  real-time threads). A program that logs with taktwerk's `takt::Logger` keeps its loggers and drains them with
  `bord::log::takt_sink` into such an inbox (`include/bord/log/takt_bridge.hpp`).
- Code that has the `App` can call `app.post_log(level, text)` from any thread, or `app.log(text)` on the UI thread.
- `AppOptions::log_panel = false` removes the panel (the Log scene stays); `AppOptions::log_history_lines` sets how
  many lines are kept (10000 by default).

## 3. Rules a host must keep
- Run and sample functions are `noexcept` and return a `takt::Status`; they report only through `Output` /
  `MetricSample` (bordwerk queues it to the UI thread).
- They may block, but should poll the `CancelToken` so Cancel and quitting are quick (a command finds it in its
  `Invocation`, a file action at `Output::cancel()`, a metric in `MetricSample::cancel`): quitting cancels all of them,
  and a function that never polls it keeps the program from ending (after the terminal is restored, bordwerk says on stderr
  that it is waiting; DESIGN.md D-16).
- SIGTERM, SIGHUP and SIGINT make bordwerk quit as if the user had, and `bord::app::run()` then returns `kInterrupted`.
  bordwerk passes the first one on to the handler your program installed before it, if any: a program that sets a cancel
  flag on these signals keeps doing so, and its running command can stop. A second signal ends the process at once, but
  not a SIGHUP soon after the first, which comes along when a window or a session is closed
  (DESIGN.md D-14).
- `Registry::add_command()` and its siblings refuse what cannot work (a name used twice, a default outside its range).
  Give them a `std::string*` and they say in a sentence what is wrong.
- The registry, and anything the functions capture by reference, must outlive `bord::app::run()`.
- Settings and state are kept per host under `$XDG_CONFIG_HOME/bordwerk/<name>/` and `$XDG_STATE_HOME/bordwerk/<name>/`.
- `Output::line()` may wait: a command that writes faster than the screen can follow is slowed down to it.
- A scene of your own that submits long jobs says so (`Workers::submit(job, Lane::kRun)`), so that they leave a worker
  for the others.
- The file manager copies, moves, renames and deletes (to the trash) with bordwerk's own checks (DESIGN.md, AGENTS.md
  "Safety rules"), not yours. If your program can run with privileges your own rules guard (for example as root),
  start bordwerk with a read-only file manager: browsing, preview and your file actions stay, bordwerk's own changes go.
  ```cpp
  bord::app::AppOptions options{};
  options.files_read_only = (geteuid() == 0);
  return bord::app::run(registry, options);
  ```

## 4. Building bordwerk itself
```bash
git clone https://github.com/Emre-Balci/bordwerk.git
cd bordwerk
git submodule update --init                                     # not --recursive
git -C external/letterwerk submodule update --init external/stb
cmake --preset gcc-debug && cmake --build --preset gcc-debug && ctest --preset gcc-debug
./build/gcc-debug/apps/demo/bordwerk-demo
```
Linux with GCC 9+ or Clang 10+, CMake 3.21+, Ninja. Presets: `gcc-debug`, `gcc-release`, `clang-debug`,
`clang-release`, `asan`, `tsan`, `tidy`, `gcc-debug-32` and `gcc-release-32` (32-bit x86: `g++ -m32`, needs
`g++-multilib` and glibc 2.34 or later), and `msvc-*` for the later Windows port. All builds are warning-free.

Every pull request must also pass [hemmwerk](https://github.com/Emre-Balci/hemmwerk), a merge gate: warnings, clang-tidy,
narrowing, ignored results, recursion, lock-free atomics, six test builds (four with sanitizers) and fuzzing of what comes
from outside: the terminal's input, manifests and log text. It also proves that `bord::log::Logger` never waits. On Ubuntu
26.04 (WSL is fine):
```bash
bash hemmwerk/checks/install_tools.sh      # once
python3 hemmwerk/checks/run.py             # every check of a merge
python3 hemmwerk/checks/run.py planted     # does every check find its planted faults?
```
`gate/gate.toml` has the settings, and the reason for each check that is off. `gate/baseline.txt` lists recursion
inside the C++ library (`std::sort`, `std::map`), whose depth is bounded: it may only shrink.

## 5. Keys
Arrows or hjkl move, Enter opens, Esc or q goes back, `?` shows the keys of the current screen, `:` or Ctrl+P opens
the command palette, Ctrl+C quits.

The file manager: Tab switches pane, Space marks and `*` turns the marks around, `c`/`m`/`d` copy, move and delete (to
the trash) after a confirmation, `n` makes a folder, `R` renames, `a` runs the host's file actions, `/` filters, `s`
sorts by the next column and `S` turns the order around, `.` shows hidden files, `r` reads the folders again, `b`
bookmarks the folder and `B` lists the bookmarks, `~` goes home, `p` previews. A host can start it read-only
(`AppOptions::files_read_only`): then only browsing, preview and the host's file actions remain.

A running command: `c` cancels it; Esc and `q` ask first, because leaving its screen cancels it too. Its output scrolls
with the arrows, PageUp, PageDown, Home and End (End follows new lines); Left and Right move along lines that are longer
than the window. Afterwards `r` runs it again and `e` goes back to its form.

The log panel: Ctrl+G (or F9) gives it the keyboard and back, Ctrl+T (or F12) shows or hides it (it needs a window of
at least 16 rows). While it has the keyboard: `/` searches (marks matching lines and never hides any; `n`/`N`, or
Down/Up while typing, go to the next newer or older match), `f` filters (shows only matching lines), `x` hides lines
containing a word (`X` takes the last word back), `1`-`6` toggle TRACE…FATAL (`0` all; the panel starts with INFO and
above, so TRACE and DEBUG lines are kept but hidden until turned on), `c` matches case (for the search and the filter;
each hidden word keeps the setting it was added with), `r` resets them all (INFO and above, no filter, no hidden words,
no search, match case off), `e` exports the lines shown,
Up/Down/PageUp/PageDown/Home/End scroll (End follows new lines), and Left/Right move along long lines. Once you have
scrolled, the text stands still, whatever is logged meanwhile. In the search and filter prompts the lines change as
you type, Enter keeps the text and Esc clears it; in the word and export prompts Esc cancels. The export suggests
`bordwerk-log-YYYY-MM-DD-HHMMSS.txt` in the current directory; Tab switches text and CSV, and a name ending in `.csv` or
`.txt` chooses the format. An existing file is overwritten only after you answer `y` to a question that names it.
Esc, Tab or q give the keyboard back to the screen above. The hub's Log card shows the same log full size. The file
manager hides the panel while one of its dialogs is open, so a confirmation always shows every path it names.
