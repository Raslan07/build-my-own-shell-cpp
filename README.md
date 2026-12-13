# POSIX Shell in C++23

A modular POSIX-compliant shell implementation in **C++23**, featuring an interactive REPL alongside standalone, unit-tested components for every stage of shell parsing, expansion, process management, pipelines, redirections, signals, history, and job control.

---

## Features & Architecture

| Module | Purpose |
| :--- | :--- |
| [src/main.cpp](src/main.cpp) | Interactive REPL with quoting, unquoted backslash escaping, `PATH` executable lookup, `fork`/`execvp`/`waitpid`, and core built-ins (`echo`, `exit`, `type`, `pwd`, `cd`) |
| [src/pipeline.hpp](src/pipeline.hpp) | Typed token stream (`TokenKind`, `Token`) and `parsePipeline()` splitting on unquoted `\|` while rejecting empty command slots |
| [src/redirects.hpp](src/redirects.hpp) | `parseRedirects()` separating ordered arguments from ordered redirections (`<`, `>`, `>>`, `<<`, `<<-`, `>&`, `<&`) with POSIX default descriptors |
| [src/redirect_applier.hpp](src/redirect_applier.hpp) | `applyRedirects()` left-to-right `open`/`dup2`/`close` descriptor table simulation |
| [src/heredoc.hpp](src/heredoc.hpp) | `collectHereDocs()` gathering `<<` and `<<-` bodies, quoted-delimiter expansion flags, and leading-tab stripping |
| [src/builtins.hpp](src/builtins.hpp) | `ShellState`, logical `cd -L` path normalization (`PWD`/`OLDPWD`, `~`, `-`), `pwd`, and `exit` status handling |
| [src/expand.hpp](src/expand.hpp) | `expandLine()` parameter expansion (`$NAME`, `${NAME}`, `${NAME:-word}`, `${NAME:=word}`, `${NAME:+word}`, `${#NAME}`) with quote removal |
| [src/glob.hpp](src/glob.hpp) | Iterative two-cursor POSIX 2.13 pathname expansion (`*`, `?`, `[...]`, `[!...]`, component & hidden-file rules, byte-order sorting) |
| [src/cmdsub.hpp](src/cmdsub.hpp) | `substituteCommands()` nested `$(...)` expansion with quoted-parenthesis handling and trailing-newline stripping |
| [src/list_runner.hpp](src/list_runner.hpp) | `parseCommandList()` and `runCommandList()` for left-to-right `&&`, `\|\|`, and `;` lists with `$?` tracking |
| [src/process_model.hpp](src/process_model.hpp) | `ProcessTable` modeling `fork`, `exec`, `wait`, `kill`, zombies, signals (`128 + sig`), and `init` orphan reparenting |
| [src/pipe_planner.hpp](src/pipe_planner.hpp) | `planPipeline()` lowest-free-descriptor `pipe`/`dup2`/`close`/`exec`/`wait` call planner |
| [src/signals_model.hpp](src/signals_model.hpp) | `SignalTerminalModel` for `fork`/`exec` disposition inheritance and foreground process-group signal delivery |
| [src/history.hpp](src/history.hpp) | `HistoryList` and `expandHistory()` (`!!`, `!N`, `!-N`, `!$`, `!*`, `!string`, `^old^new`) |
| [src/jobs.hpp](src/jobs.hpp) | `JobTable` for `fg`, `bg`, `jobs`, Ctrl-Z stopping, MRU `+`/`-` markers, and background completion reporting |
| [src/shell_capstone.hpp](src/shell_capstone.hpp) | `WholeShell::runLine()` integrating lexing, expansion, field splitting, globbing, pipelines, redirections, and execution planning |
| [src/vt_buffer.hpp](src/vt_buffer.hpp) | Self-contained VT100/ANSI screen buffer with SGR colors, cursor control, and scrollback |
| [src/tui_state.hpp](src/tui_state.hpp) | JSON telemetry encoder/decoder for live TUI snapshots (`--status-fd`) |
| [src/tree.hpp](src/tree.hpp) | Self-contained directory tree builder/formatter powering `tree` and the TUI `Files` tab |
| [tui/main.cpp](tui/main.cpp) | FTXUI + `forkpty()` split-pane TUI dashboard (`shell_tui`) with live Jobs, Files tree, History, Vars, and Aliases sidebar |

---

## Building

Requires a POSIX environment (Linux / macOS / WSL), **CMake >= 3.13**, a **C++23** compiler, and `readline`.

```sh
cmake -B build -S .
cmake --build ./build
./build/shell       # Interactive CLI shell
./build/shell_tui   # FTXUI split-pane Terminal UI
ctest --test-dir ./build --output-on-failure
```

---

## Project Tracking
- [TASK.md](TASK.md) — Stage specifications and requirements
- [PROGRESS.md](PROGRESS.md) — Chronological implementation and verification log
