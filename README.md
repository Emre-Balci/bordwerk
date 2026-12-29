# bordwerk

```text
██████╗  ██████╗ ██████╗ ██████╗ ██╗    ██╗███████╗██████╗ ██╗  ██╗
██╔══██╗██╔═══██╗██╔══██╗██╔══██╗██║    ██║██╔════╝██╔══██╗██║ ██╔╝
██████╔╝██║   ██║██████╔╝██║  ██║██║ █╗ ██║█████╗  ██████╔╝█████╔╝
██╔══██╗██║   ██║██╔══██╗██║  ██║██║███╗██║██╔══╝  ██╔══██╗██╔═██╗
██████╔╝╚██████╔╝██║  ██║██████╔╝╚███╔███╔╝███████╗██║  ██║██║  ██╗
╚═════╝  ╚═════╝ ╚═╝  ╚═╝╚═════╝  ╚══╝╚══╝ ╚══════╝╚═╝  ╚═╝╚═╝  ╚═╝

      board ─────── taxi ─────── take off ─────── cruise ─────── land
```

**A flight deck for your command line.** Bordwerk gives a command-line program a full-screen
front end that works in any terminal and over SSH.

*(Bord + Werk: German for "on board" + "works". Tray tables up, please.)*

<p align="center">
  <img src="docs/cockpit.svg" width="560" alt="A terminal cockpit with gauges, a chart and a log">
</p>

## On board

| Part | You get |
|---|---|
| Title screen and hub of cards | A game-like animated title screen and a hub of cards. |
| File manager | Two panes, copy, move, delete to trash, marks, bookmarks, filters, sort, preview, host actions. |
| Dashboard of live metrics | Live numbers that the host registers. |
| Command runner | Forms generated from each command's parameters; live output, cancel, run again. |
| Log panel | The lower half: levels, search, filter, filter-out words, export to text or CSV. |

```text
    +-----------------------------------------+
    | your commands, metrics and file actions |
    +--------------------+--------------------+
                         |
                         v
                    [ bordwerk ]
                         |
      +--------+---------+---------+---------+--------+
      |        |         |         |         |        |
    title     hub      files   dashboard  runner     log
```

**Keys.** Arrows or `hjkl` move; Enter opens; Esc or `q` goes back; `?` shows the keys of the
current screen; `:` or Ctrl+P opens the command palette; Ctrl+C quits.

Every other key is in [the guide](docs/GUIDE.md#5-keys).

## No code at all

Describe your program's commands in a `bord.json` file and run it. The program itself does not change:

```bash
bordwerk-run examples/system.bord.json
bordwerk-run my-tool.bord.json --check
```

The first line starts a working example; `--check` only validates a file and lists what it declares.

## Built in

Bordwerk is C++17 on [taktwerk](https://github.com/Emre-Balci/taktwerk) and
[letterwerk](https://github.com/Emre-Balci/letterwerk) (git submodules). No curses: it speaks VT/ANSI itself.

A project that can change its code links like this:

```cmake
add_subdirectory(external/taktwerk)
add_subdirectory(external/letterwerk)
add_subdirectory(external/bordwerk)
target_link_libraries(my_app PRIVATE bord::bord)
```

Bordwerk uses the taktwerk and letterwerk that the project already added, or its own.
Register commands, metrics and file actions with `bord::host::Registry`, then call `bord::app::run()`.
The host may log from any thread through `bord::log::Logger`; bordwerk draws everything else.
Details are in [the guide](docs/GUIDE.md).

## Take off

```bash
git clone https://github.com/Emre-Balci/bordwerk.git
cd bordwerk
git submodule update --init
git -C external/letterwerk submodule update --init external/stb
cmake --preset gcc-debug && cmake --build --preset gcc-debug && ctest --preset gcc-debug
./build/gcc-debug/apps/demo/bordwerk-demo
```

Needs Linux, GCC 9+ or Clang 10+, CMake 3.21+, Ninja. No Windows terminal support yet.
The other presets are in [the guide](docs/GUIDE.md#4-building-bordwerk-itself).

## The flight manual

- [docs/GUIDE.md](docs/GUIDE.md): both ways in, every key, building.
- [docs/DESIGN.md](docs/DESIGN.md): architecture and decisions.

```text
      ______________________
     |  __________________  |
     | |  > _             | |
     | |__________________| |
     |______________________|
       VT/ANSI inside. No curses.
```

[MIT](LICENSE). Take the controls; the terminal is yours.
