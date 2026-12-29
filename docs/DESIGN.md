# bordwerk — design

## 1. What bordwerk is for
Many projects already have a command line and features, and would like a friendly full-screen front end in the terminal, one that also works over SSH, without writing a TUI
itself. bordwerk is that front end, written once:
- **Embedded**: the host adds bordwerk as a submodule, links `bord::bord`, registers its commands, metrics and file
  actions in a few lines, and calls `bord::app::run()` from a new `tui` subcommand (or its own binary).
- **Wrapped**: a project that cannot change describes its CLI in `bord.json` and runs `bordwerk-run bord.json`. bordwerk runs
  the CLI as a child process and shows its output.

It should feel **game-like**: a title screen with an animated banner, a hub of cards to pick from like a level
select, smooth transitions, a HUD, toasts and small rewards for milestones, all driven by the keyboard (mouse
optional). Under the game skin it is a serious tool with two built-in features every host gets: a **file manager**
and a **dashboard**.

## 2. Goals and non-goals
Goals: no dependency beyond libc, taktwerk and letterwerk (no curses); works in any VT100-compatible terminal, over
SSH, in 16 colours, 256 or truecolour, degrading cleanly; a host API small enough to learn in ten minutes;
testable headless, frame by frame; Linux first, macOS through the POSIX code, Windows (VT console) later.

Non-goals: a general widget toolkit competing with FTXUI or notcurses; a GUI; sound; network features of its own.

## 3. Architecture
One library, `bord`, in five groups (`fs` and `cli` are described in AGENTS.md), plus programs:

```
   host project code ──► bord/host  (commands, metrics, file actions; taktwerk only)
                     └──► bord/log   (Logger, LineInbox: logging from any thread; taktwerk only)
                              │
   bord/term ◄── bord/ui ◄── bord/app ──► built-in scenes: title, hub, files, dashboard, runner, log, settings, help
   (VT I/O)     (cells,      (loop, scenes,
                 widgets)     workers)          letterwerk (private): banners, sprites, picture previews
```

| Group | Contents | May include |
|---|---|---|
| `term` | `Terminal` (raw mode + alternate screen RAII guard, size, resize notification through a self-pipe), `InputDecoder` (bytes → `Event`: keys with modifiers, UTF-8 text, SGR mouse, bracketed paste, focus), `Screen` (front and back `CellBuffer`, diffing writer that emits the fewest escapes), `ColorDepth` detection (`COLORTERM`, `TERM`, `NO_COLOR`), `MemoryBackend` for tests | taktwerk |
| `ui` | `Canvas` (a clipped view on a cell buffer), `Style`/`Theme`, layout (`split_rows`, `split_columns`, fixed/flex/percent), widgets (`Text`, `List`, `Table`, `Tree`, `Gauge`, `Sparkline`, `BarChart`, `LogView`, `TextInput`, `Dialog`, `Tabs`, `Menu`, `Card`), animation (`Tween`, easing, `FrameClock`), `Sprite` (multi-frame cell art; made from letterwerk banners or pictures in `src/ui/`) | `term`, taktwerk, letterwerk in sources only |
| `log` | The logging model: the six levels and level guessing, terminal-safe text, `Logger<N>` (lock-free records from any thread), `LineInbox` (text lines), `LogStore` (the ring of lines the panel shows), `FilteredLines`/`MatchCursor` (filter, filter-out words, search), export to text or CSV, the bridge from taktwerk's logger | taktwerk |
| `host` | `Registry`; `CommandSpec` (name, title, summary, icon glyph, `ParamSpec`s, run function), `ParamSpec` (flag, integer with range, number, text, path, choice), `Invocation` and `Output` (lines, progress, result status), `MetricSpec` (name, unit, kind: gauge/counter/text/series, sample function, period), `FileActionSpec` (name, which files it applies to, run function), `Milestone` (a metric threshold that unlocks a badge) | taktwerk |
| `app` | `App` and `run(Registry&, AppOptions)`, the main loop, `Scene` and the scene stack with transitions, `Keymap`, HUD and status bar, command palette, toasts, `Workers` (thread pool with result queues), settings and state persistence, the built-in scenes | everything |

The `host` group knowing nothing of the UI is the key decision: host feature code stays testable and front-end
free, and the same registration could drive another front end later.

## 4. Host API (sketch; the headers are the contract)
```cpp
#include <bord/host/registry.hpp>
#include <bord/app/run.hpp>

int tui_main() noexcept {
    bord::host::Registry reg{"Sweeper", "Free disk space"};
    reg.add_command({.name = "scan", .title = "Scan", .summary = "Find what fills the disks",
                     .params = {bord::host::ParamSpec::path("root", "/")},
                     .run = [](bord::host::Invocation const& in, bord::host::Output& out) noexcept {
                         out.line("Scanning " + in.text("root"));  // runs on a worker thread
                         out.progress(0.5F);
                         return takt::Status{};
                     }});
    reg.add_metric({.name = "disk.free", .unit = "GiB", .kind = bord::host::MetricKind::gauge,
                    .period_ms = 2000, .sample = [](bord::host::Sample& s) noexcept { /* ... */ }});
    reg.add_file_action({.name = "clean", .title = "Clean folder", .applies = bord::host::Applies::directories,
                         .run = /* ... */});
    return bord::app::run(reg, {}) ? 0 : 1;
}
```
(C++17 has no designated initialisers; the real API uses small builder functions or aggregate fields set one by one.)

Rules of the API: run and sample functions are called on worker threads and may block; they report through the
`Output`/`Sample` object only (thread-safe, queued to the UI); cancellation is a token they poll; a command's
parameters are shown as a form generated from its `ParamSpec`s, so a host writes no UI code.

## 5. Threading
- The **UI thread** owns the terminal and all UI state. Each frame: drain input, drain worker results, update
  scenes and tweens with the frame's `dt`, draw into the back buffer, flush the diff. It sleeps in `poll()` on the
  terminal and a wake pipe until the next frame is due (30 fps while animating, idle otherwise).
- **Workers** (a small pool) run host commands, metric samples and file operations. Results go back through a queue
  of messages; a worker never touches UI state. The wake pipe gets a byte when a result is queued.
- **Signals**: SIGWINCH and SIGTERM/SIGHUP/SIGINT write to the self-pipe; the second kind makes the App quit as if the
  user had (D-14). Fatal signals restore the terminal first.
- **Stopping** cancels the running jobs' tokens before the workers are joined (D-16).

## 6. Scenes (game layer)
A `Scene` has `on_enter`, `on_event`, `update(dt)`, `draw(Canvas&)`, `on_exit`. The `App` keeps a stack (push for
dialogs and sub-screens, replace for navigation) and plays a transition (wipe, slide, dissolve) between them.

| Scene | What it shows |
|---|---|
| Title | The host's name as an animated letterwerk banner (glint, typewriter, starfield), "press any key" |
| Hub | Cards in a grid: one per host command group, plus Files, Dashboard, Log, Settings; selection animates; badges |
| Files | Two-pane file manager: navigation, sort, filter, hidden toggle, bookmarks, preview (text, picture via letterwerk), copy/move/rename/mkdir/trash with confirmation and progress, host file actions on the selection; read-only when the host asks (`AppOptions::files_read_only`, D-11) |
| Dashboard | Tiles bound to metrics: gauges, sparklines, counters, text; layout from settings; alert colours on thresholds |
| Runner | The form for a command's parameters, then its live output, progress and result |
| Log | The log panel full size (the same filters and search) |
| Log panel | Not a scene: the lower half of the screen under any scene but the title and the Log scene (D-12): the log's lines with time and level, level toggles, search with marks and next/previous, a filter, filter-out words, export of the lines shown |
| Settings | Theme, colour depth, animation level (full/reduced/off), key bindings, dashboard layout |
| Help | Key bindings of the current scene |

Game-like touches are cosmetic and switchable (`animations: off` for slow links and screen readers): HUD with the
host's name, clock and a status line; toasts; milestones from metric thresholds or command counts unlock badges
shown in the hub; a theme set (classic, neon, amber, mono).

## 7. Persistence
`$XDG_CONFIG_HOME/bordwerk/<host>/settings.json` (theme, layout, bindings, bookmarks) and
`$XDG_STATE_HOME/bordwerk/<host>/state.json` (badges, history), written with taktwerk's JSON writer, atomically
(write-then-rename).

## 8. Platforms
Linux: GCC 9+ / Clang 10+, CMake 3.21+, glibc or musl. macOS: the POSIX code (reviewed only, never run on a Mac).
Windows: later, `SetConsoleMode` with `ENABLE_VIRTUAL_TERMINAL_PROCESSING`/`_INPUT` and the same decoder, in
`*_win32.cpp` files next to `*_posix.cpp`, as taktwerk does.

## 9. Decisions and open questions
The code refers to these by number.
- D-1 One library with groups and a layering test, not four libraries: simpler for hosts, same discipline.
- D-2 Own VT layer, no curses: no system dependency, static builds, matches taktwerk's minimalism.
- D-3 letterwerk stays a private dependency of `bord`; bordwerk's taktwerk is shared with letterwerk.
- D-4 Submodules at `external/taktwerk` and `external/letterwerk`.
- D-6 Windows comes later; until then Linux (and macOS by review), but platform code
  is still kept in `*_posix.cpp` files so the Windows port slots in.
- D-7 Milestones and badges are kept, and optional at both ends: a host that registers no
  `Milestone` shows no badges, and the user can switch badges off in Settings (`badges: off`; the hub and toasts
  then show none, and progress is still recorded so turning them on again loses nothing).
- D-8 Widgets are immediate-mode: free functions `draw_*` / `*_navigate` over small state structs that scenes
  keep (`ListState`, `LogState`, `DialogState`; `TextInput` is the one class). No widget tree or virtual widgets;
  scenes are the only polymorphic UI type. Fits a game loop that redraws every frame.
- D-9 The UI thread takes one lock, the post queue's, only to swap it out (`Workers::drain`); jobs and their
  queue are on other locks. Shared run state between a job and its scene goes through `Workers::post`.
- D-10 Built-in scenes are created by factories in `bord/app/scenes.hpp`; their classes stay in `src/app/`.
- D-11 A host can make the file manager read-only with
  `AppOptions::files_read_only`: it still lists, filters, previews, bookmarks and runs the host's file actions, but
  copy, move, rename, new folder and delete are refused (a toast) and not shown in the keys. It is a host option,
  not a user setting, so nothing in the interface turns it off. The files scene refuses both where an operation
  starts and where its job is run (the one path to the `fs` functions that change files), and it is read-only until
  it has read the option. Host file actions stay: they run the host's code, with the host's own checks. The `fs`
  layer itself has no read-only switch: a host that must never change files from bordwerk sets the option.
- D-12 A log panel in the lower half of the screen, with search, filter,
  filter-out and export. The `log` group has the six built-in levels; it includes nothing else of bordwerk, like `host`, so host code can log
  without the UI. The App owns one `LogStore` and drains the host's `LogSource`s and its own `LineInbox` each frame;
  `App::log()` lines and toasts go in with a level. The panel is the App's (not a scene), drawn under the topmost
  non-overlay scene when that scene allows it (`Scene::hides_log_panel()`) and the area between the bars has at least
  14 rows; overlays are drawn over it. Keys: the App takes Ctrl+G/F9 (focus) and Ctrl+T/F12 (show/hide) before the
  scene, and every event while the panel has the focus; Escape/Tab/q there give the focus back instead of popping.
  The search marks and never hides; the filter text and the filter-out words
  hide. Export writes the lines shown on a worker, refuses an existing file (`kCreateNew`) and asks before
  overwriting it (the Safety rules): while the worker runs, the panel's keys wait ("Writing…"), so no key typed
  meanwhile can answer the question, and only `y` answers yes. A scene that needs the whole height for a while hides
  the panel (the file manager while a dialog is open, so a confirmation shows every path). The panel's focus goes
  back to the scene whenever the screen changes (push, pop, replace) or the panel is not drawn. Wall-clock milliseconds come from `bord::app::wall_now_ms()`. This amends
  D-9: the UI thread also takes each `LineInbox`'s mutex while it drains it. A producer holds that mutex only for a
  bounded copy into storage reserved at `init()` (no allocation, no I/O), and the drain releases it before the line
  is stored, so the UI thread never waits for more than one such copy.
- D-13 The log panel shows INFO and above by default: TRACE and DEBUG are detail, kept and
  counted (the header says "shown/total"), shown once the user turns their level on ('1', '2', '0'); 'r' returns to
  this default (`log::kPanelDefaultLevels`). A `LogFilter` itself still starts with every level on. What is already
  shown elsewhere goes to the log as DEBUG: each line of a command's, file action's or file operation's output, which
  its own pane shows, unless the line names a level (`log::detect_level()`, so "error: …" stays ERROR and still shows).
  `App::log(text)` from a host still guesses with INFO as the fallback.
- D-14 SIGTERM, SIGHUP
  and SIGINT ask bordwerk to quit, never end the process at once: the first is recorded for
  `Backend::take_termination()`, wakes the loop, and the App quits as if the user had (settings saved, terminal
  restored); `App::run()` and `bord::app::run()` return `kInterrupted` (`App::quit_signal()` says which). The first is
  also passed on to the handler the host had installed before bordwerk, if it was a function (not `SIG_DFL`, `SIG_IGN` or
  an `SA_SIGINFO` handler), so a host that cancels its work on these signals still does. A second one before the
  Terminal stops restores the terminal and ends the process with the signal's default action, so a program that
  never gets to its next frame still ends. Before, the handler restored the terminal and re-raised the signal with the
  previous disposition: with a host handler that only sets a flag, the program kept running on a restored terminal.
  SIGQUIT and the fatal signals keep that restore-and-re-raise.
- D-15
  `App::request_quit()` may be called from any thread: it sets an atomic flag and wakes the backend, and the next
  frame quits as if the user had (settings saved, terminal restored); `run()` returns kOk. A host that builds its own
  `term::Terminal` and `App` (instead of `bord::app::run()`) can so end the loop from a command's job, use the
  terminal for another program, and run a new App afterwards.
- D-16 Stopping the App (after a quit by a key, a signal or `request_quit()`) cancels the CancelTokens
  registered with `App::cancel_on_stop()`; the runner and the file manager register every run's. The App's
  destructor then waits up to 0.5 s for the workers and, if a job is still running (one that does not poll its
  token), writes "<app name>: waiting for a running job to end" on stderr before it joins: the terminal is restored
  by then, so the user sees why the program has not ended. A thread cannot be stopped safely, so a host job that never
  polls its token still delays the end.
- D-17 A host
  may mark one file action as the one that opens files (`FileActionSpec::opens`, `"opens"` in a manifest). Enter on a file
  runs it on that file alone, with its confirmation if it has one; Enter on a directory (or a link to one) still
  enters it; the key bar reads "Enter Open / <title>". The registry refuses a second opener (kAlreadyExists) and an
  opener that applies to directories only (kInvalidArgument). Without one, Enter on a file does nothing, as before.
  The action stays in the action menu too. In a read-only file manager it runs as host actions do there: the host's
  code, with the host's own checks.
- D-18 What the file manager may lose or
  hit by accident:
  - The text of a paste is never handled as keys. A paste may pause for up to 5 s (a slow connection), its markers
    too; only real silence counts, not a read that a worker's wake() ended. After that it is delivered as far as it
    came, the user is told so, and its rest is dropped until the end marker, however late that comes. If the marker was
    lost, what is no text brings the keyboard back: Escape, a cursor key, the mouse, the next paste. Ctrl+C on its own
    after half a second of silence is always the user's.
  - A pane has no entries while another directory is read, so no key acts on an old row under the new path. The old
    rows stay in sight for up to 150 ms, to look at only: an empty pane in between flickers. '*' turns around the marks
    of the rows shown only. Marks the filter hides stay and count, and next to a filter the pane says how many there
    are.
  - "Cannot trash … Delete it permanently?" starts on "Skip": it comes by itself, so a key may be on its way already.
  - A move to another file system is a copy and a delete. It notes each entry when its copy begins, and deletes only
    what is still exactly that: type, size, modification and change time (not the inode number, which FAT and FUSE may
    change). What was skipped, what is new or has changed and what cannot be deleted stays and is logged as a warning;
    the rest goes. This is stricter than mv, which deletes the source whatever happened to it meanwhile; a log that is
    being written to is therefore copied but not deleted. Where the source could not be deleted at all (a directory
    that may not be written to, a read-only file system), nothing is copied. What cannot be told: see move_entry().
  - Mount points are refused by delete, trash and move. A Btrfs subvolume that is not mounted by itself is none.
  - A copied file loses the set-user-ID and set-group-ID bits unless owner and group stay the same. A copied directory
    keeps the set-group-ID bit, which only hands its group on to new files.
- D-19:
  - A copy keeps what belongs to a file: times, permissions, on Linux its access lists and other extended attributes
    (not the labels of security modules), hard links within the tree, holes; a move also the owner, where that is
    allowed. What the target cannot keep does not fail the copy. It is logged, and after a move, when the original is
    gone, the user is told, unless it is only the permissions, which many file systems do not have. What cannot be
    copied at all (a FIFO, a mount point, a symbolic link on FAT) is left out, and the user is told how much that was.
  - A rename never replaces a file, also where a file system has neither RENAME_NOREPLACE nor hard links: the new name is
    taken first with an empty file that must not have existed, and the rename goes over that one.
  - A directory that holds the home directory is refused by delete, trash and move, like the home directory itself, and
    so is a link on the way to it. Where a mount shows the home directory in another place, a delete leaves it there.
  - A confirmation names every path (of more than 500 the rest is counted). A text that is higher than the window scrolls
    (`ui::ScrollState`), in dialogs and in the help; the selected button is always in sight. In a window too small for
    that, Enter chooses nothing, and the dialog asks for a larger one.
  - A refresh does not move the cursor, unless a certain entry was asked for (going up, a new folder, a rename that
    worked: after one that failed, the new name is another file's). A mark lasts as long as its file is listed.
  - A picture is decoded for the preview when the cursor has rested on it for 150 ms, only its first frame, and fits the
    pane in both directions.
  - `Scene::help_keys()` is the full list for the help; `key_hints()` stays the short one of the bottom bar.
  - A child process has a session of its own and no terminal, so a password prompt fails at once with the program's own
    message. It also means that the end of bordwerk's terminal does not reach it: bordwerk stops it (D-16). When it is stopped,
    everything in its process group, on Linux in its session, has 2 s to end, and its output is read until then. After it
    has ended by itself, only what is in the pipe is read: a program it left behind may write for ever.
  - A program that bordwerk may not signal (it runs as another user, through sudo) is waited for, and the user is told.
    Leaving it would close its output, and end it in the middle of its work.
  - Cancel and the end of bordwerk reach the programs of file actions and metrics too (`Output::cancel()`,
    `MetricSample::cancel`). What still waits for a worker then does not begin any more.
  - The output of a metric is read without what goes to stderr.
  - Workers know what a job is for (`Lane`): runs and metrics never take all of them, so a listing, a preview or a file
    operation does not wait for a scan. There are five by default, at most three of them for runs. A run that has to
    wait says so, and ends at once when it is cancelled.
  - What a run writes goes through a bounded inbox (`detail::RunInbox`), which the UI empties in one go: a program that
    writes faster than the screen can follow waits, as it would for a terminal. When it is cancelled it does not wait any
    more. The inbox is small, for what it holds is handled within one frame. There is no other limit: the last lines of a
    command say how it ended. Of a line that writes over itself for longer than a line may be, the end is kept.
  - Settings and state are written only when something was changed here, together with what another bordwerk wrote since
    (`merge_settings()`, `merge_state()`). A file with a mistake is not used, the user is told the line, and it is given
    another name before bordwerk writes one (`set_aside()`), which the user is told, also on standard error; when nothing can
    be written it gets its name back. Instances that end at the same moment, because their window or
    session was closed, do this one after the other (`update_settings()`, `fs::DirectoryLock`).
  - SIGHUP soon after any first request to end is the same one (D-14): the system and the shell both send it when a
    window is closed, and systemd ends a session with SIGTERM and SIGHUP. After such a request it has no effect either
    while the App stops its jobs. Without a window, a job that does not listen gets 5 s more, then the process ends
    (`Backend::end_process()`).
  - The width of a character comes from the Unicode data (`scripts/width-table.py` writes `src/term/width_table.hpp`).
    Terminals and fonts disagree about symbols and pictures (`term::width_varies()`): after such a glyph the next cell is
    placed explicitly and written again. Automatic line breaks are off, so nothing in the last cell scrolls the screen.
    A terminal that is set to show letters of "ambiguous" width in two cells (box lines, Greek) is not supported.
  - Accents, vowel signs and the vowels of Hangul syllables are kept in the cell of their letter (`Cell::marks`, up to
    three), so names that differ only in them do not look the same. Joiners and variation selectors are left out.
  - The output of a run is shown as a terminal would show it, as text: tabs line up, escape sequences go, and of a line
    that writes over itself the end stays.
  - A name with letters outside ASCII is written as text on the title screen: the banner's font does not have them.
  - The registry says why it refuses something (`std::string* why`), for hosts and for the authors of manifests.
  - Leaving a running command's screen cancels it, so Escape and `q` ask first; `c` cancels at once, as the key bar
    says. Quitting (Ctrl+C) does not ask. When the command ends by itself the question goes, and an Escape or `q` that
    comes within 400 ms was meant for the question: it does not leave the screen.
  - A metric that has been sampled is never "waiting", also when its sample says `kNotRunning`: that is how a service
    that is down is reported (`MetricState::sampled`).
  - The dashboard says how many tiles are above and below the ones shown, and how many of them are at a bad level or
    failing, or else at a warn level, in words and in that level's colour.
  - The log panel remembers the number of the line at the top of its view, not its row: new lines, old ones that leave
    and other filters do not move the text. A search brings its match into sight along the line as well; when it is
    cleared, the view goes back to the start of the lines. The place is also kept when the window changes its size.
  - Long lines of a run's output and of the log are cut, not wrapped, so a line stays a row; Left and Right move along
    them (`ui::LogState::column`, `ui::slice_text()`).
  - A path that is too long for a question loses its beginning, not the name of the file (`ui::fit_text_end()`).
  - `log::detect_level()` looks at a line without its escape sequences: a coloured "error:" is an error.
  - A host may have RTTI and exceptions. The classes it derives from (`Scene`, `Backend`, `Output`) are therefore defined
    in their headers completely: the library is compiled without RTTI, so it has no type information to link against.
  - `BORD_WARNINGS_AS_ERRORS` decides for bordwerk's and letterwerk's code also when the host brings its own taktwerk, through
    the interface library `bord_warnings`, which comes after `takt::options` on the command line. When it is off, a
    host's `CMAKE_COMPILE_WARNING_AS_ERROR` does not reach that code either.
