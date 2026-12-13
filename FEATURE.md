# Features, Add-Ons & Implementation Prompts

This document tracks what the shell already supports in `src/main.cpp` and `src/*.hpp`, what features and add-ons can be added next to make it more powerful and efficient, and ready-to-use prompts you can send to implement each part.

---

## 1. Currently Implemented

### Live in `src/main.cpp` (POSIX REPL)
- **Lexing & Quoting**: Single quotes (`'...'`), double quotes (`"..."` with `\"`, `\\`, `\$`, `` \` `` escapes), unquoted backslash escaping (`\x`), `#` comments, operator tokens (`|`, `||`, `&&`, `;`, `<`, `>`, `>>`, `<<`, `<<-`, `>&`, `<&`), and `IoNumber` prefixes (`2>`).
- **History Expansion & Built-in**: `!!`, `!N`, `!-N`, `!$`, `!*`, `!string`, `^old^new`, `history`, and `history -c` (`src/history.hpp`).
- **Parameter Expansion & Variables**: `$NAME`, `${NAME}`, `$?`, `${NAME:-word}`, `${NAME:=word}`, `${NAME:+word}`, `${#NAME}`, `NAME=value` assignments, and `unset` (`src/expand.hpp`).
- **Field Splitting & Globbing**: Unquoted field splitting on space/tab, preserving empty quoted strings (`""`, `''`), and POSIX 2.13 pathname expansion (`*`, `?`, `[...]`, `[!...]`) on unquoted wildcards (`src/glob.hpp`).
- **Command Lists & Pipelines**: `&&`, `||`, `;` left-to-right list execution (`src/list_runner.hpp`) and multi-stage `|` pipelines via POSIX `pipe`, `fork`, `dup2`, and `waitpid` (`src/pipeline.hpp`).
- **Redirections & Here-Documents**: `<`, `>`, `>>`, `n>&m`, `n<&m`, `n>&-` (`src/redirects.hpp`), and `<<` / `<<-` heredocs with variable expansion for unquoted delimiters (`src/heredoc.hpp`).
- **Built-in Commands**: `echo`, `pwd`, `cd` (`HOME`, `~`, `~/...`, `-`/`OLDPWD`), `exit` (mod 256, non-numeric exit `2`, `>2` args error without exiting), `type` (multiple args), `unset`, and `history` (`src/builtins.hpp`).
- **External Execution**: `PATH` lookup skipping directories, direct `/` path execution, `_exit(127)` in failed children, and `$?` tracking (`WEXITSTATUS` / `128 + WTERMSIG`).

### Standalone Models in `src/*.hpp` (Not Yet Wired into Live POSIX Execution in `src/main.cpp`)
- `src/cmdsub.hpp`: `$(...)` command substitution (currently backed by a 5-command toy runner).
- `src/jobs.hpp`: Job table (`fg`, `bg`, `jobs`, Ctrl-Z, `+`/`-` MRU markers, synthetic PIDs).
- `src/signals_model.hpp`: Signal dispositions (`fork`/`exec` inheritance, foreground process-group delivery).
- `src/process_model.hpp`: Process table (`fork`/`exec`/`wait`/`kill`, zombies, `init` orphan reparenting).
- `src/pipe_planner.hpp`, `src/redirect_applier.hpp`, `src/shell_capstone.hpp`: Simulation/planner helpers.

---

## 2. Features & Add-Ons We Can Add

### A. Wire Existing Models into Real POSIX Execution
1. **Real Command Substitution (`$(...)` and `` `...` ``)**: Execute inner commands via `pipe()` + `fork()` + sub-pipeline execution, capture stdout, strip trailing newlines, and handle nested `$(...)`.
2. **Real Job Control (`&`, `jobs`, `fg`, `bg`, Ctrl-Z, `SIGCHLD`)**: Run background jobs with `&`, assign per-job process groups (`setpgid`, `tcsetpgrp`), ignore interactive job-control signals in the shell (`SIGINT`, `SIGTSTP`, `SIGTTIN`, `SIGTTOU`) while resetting them in children, and reap/report finished background jobs asynchronously via `waitpid(..., WNOHANG | WUNTRACED)`.

### B. Core POSIX & Environment Features
3. **Environment Export & Prefix Assignments**: `export [NAME[=value] ...]`, `env`, and per-command prefix assignments (`FOO=bar cmd`) applied only to the child's environment.
4. **General Tilde & Special Parameters**: Expand `~` / `~/` in normal arguments (not just `cd`), plus special parameters (`$$` shell PID, `$0`, `$1`..`$9`, `$#`, `$@`, `$*`, `$-`).
5. **Brace & Arithmetic Expansion**: `{a,b,c}`, `{1..10}` brace expansion and `$(( ... ))` integer arithmetic evaluation (`+`, `-`, `*`, `/`, `%`, comparisons, bitwise, ternary, assignment).
6. **Process Substitution**: `<(cmd)` and `>(cmd)` using `/dev/fd/<n>` or FIFOs so commands like `diff <(sort a) <(sort b)` work.

### C. Interactive Terminal UX & Productivity Add-Ons
7. **Raw-Mode Line Editor & Tab Completion**: Replace `std::getline` with `termios` raw mode (or `readline`) for cursor movement, Ctrl-A/E/K/U/W/L, Up/Down history browsing, Ctrl-R incremental search, and Tab completion for built-ins, `PATH` executables, files, and `$VAR` names.
8. **Persistent History & Shell RC Startup**: Load/save history to `HISTFILE` (respecting `HISTSIZE` / `HISTFILESIZE` and deduplicating consecutive repeats) and source `~/.myshrc` on startup.
9. **Multiline Continuation & Custom Prompt**: Handle trailing `\` and unclosed quotes/`|`/`&&`/`||` across lines with a secondary prompt (`> `), and customizable `PS1` prompt tokens (user, host, cwd, git branch, exit status indicator).
10. **Non-Interactive Script Mode & Flags**: Support `./build/shell script.sh [args...]`, `./build/shell -c "cmd"`, and `set -e` / `set -u` / `set -x` / `set -o pipefail`.

### D. Scripting & Control Flow
11. **Subshells & Command Grouping**: `( cmd1; cmd2 )` running in a forked subshell with isolated directory/variables, and `{ cmd1; cmd2; }` running in the current shell.
12. **Control Flow Keywords**: `if ... then ... elif ... else ... fi`, `while`/`until ... do ... done`, `for var in ...; do ... done`, and `case ... in ... esac`, plus `break` and `continue`.
13. **Shell Functions & `local` Variables**: `fname() { ...; }`, `return [N]`, and `local VAR=val` scoping.
14. **Aliases, Script Sourcing & Extra Built-ins**: `alias`/`unalias`, `source`/`.`, `eval`, `exec` (replacing the shell or modifying permanent fds), `shift`, `readonly`, `read` (with `-r`/`-p`), `trap`, `wait`, `kill`, `umask`, `times`, `true`, `false`, and `test` / `[ ... ]`.

### E. Performance, Safety & Developer Add-Ons
15. **`PATH` Command Hash Cache (`hash`)**: Cache `command -> executable_path` lookups in the parent shell (invalidate on `PATH` change or `hash -r`) so repeated commands skip scanning `PATH` directories.
16. **Streaming Glob Traversal & Zero-Copy Optimization**: Filter directory entries per component during `expandGlobForFilesystem` instead of collecting entire directories into `std::set`, avoid redundant `std::to_string`/`std::stoul` index roundtrips in `main.cpp`, write small heredocs (`<= 4 KiB`) directly into the pipe without forking a writer process, and remove `std::unitbuf` overhead.
17. **Automated POSIX Integration Test Suite (CTest)**: Add an automated test harness (e.g., Python/Bash + CTest) driving `./build/shell` over pipes/PTYs for regressions on pipelines, redirections, heredocs, quoting, and exit codes.
18. **Compiler Sanitizer & Static Analysis Presets**: Add `CMakePresets.json` (Debug+ASan+UBSan, Release, `clang-tidy` / `clang-format`) and a GitHub Actions CI workflow (`.github/workflows/ci.yml`) running Linux builds and tests on every push.

---

## 3. Ready-to-Use Prompts

Copy and send any prompt below whenever you want to add that part:

### 1. Real Command Substitution (`$(...)`)
> `Wire real POSIX command substitution $(...) into src/main.cpp using pipe, fork, and reading child stdout, supporting nested substitutions, quoted parentheses, and stripping all trailing newlines.`

### 2. Real Job Control (`&`, `jobs`, `fg`, `bg`, Signals)
> `Implement real POSIX job control in src/main.cpp: support background execution with &, per-job process groups (setpgid/tcsetpgrp), interactive signal handling (SIGINT/SIGTSTP/SIGTTIN/SIGTTOU/SIGCHLD), and real jobs, fg, and bg built-ins.`

### 3. `export` & Prefix Assignments (`FOO=bar cmd`)
> `Add export, env, and per-command prefix assignments (FOO=bar cmd) to src/main.cpp so exported variables and temporary command overrides propagate to child processes via execvp.`

### 4. Interactive Line Editing, Tab Completion & `HISTFILE`
> `Replace std::getline in src/main.cpp with raw termios line editing (or readline): support arrow keys, Ctrl-A/E/K/U/R, Tab completion for built-ins, PATH executables, and paths, multiline continuation on trailing backslash/open quotes, and persistent HISTFILE.`

### 5. Subshells, Grouping, Aliases & `source`
> `Add ( ... ) subshells, { ...; } command groups, alias/unalias, and source/. script execution to src/main.cpp.`

### 6. Scripting Control Flow (`if`, `while`, `for`, `case`, Functions)
> `Add POSIX control flow (if/elif/else/fi, while/until, for/in, case/esac, break/continue) and shell functions with local variables and return to src/main.cpp.`

### 7. Arithmetic (`$((...))`), Brace Expansion (`{a,b}`), & `test`/`[`
> `Add $((...)) integer arithmetic expansion, {a,b}/{1..10} brace expansion, general ~ tilde expansion, and built-in test / [ ... ] / true / false / read / trap commands.`

### 8. Performance & Efficiency Optimization Pass
> `Optimize src/main.cpp and src/glob.hpp: add a PATH executable hash cache (invalidated when PATH changes plus a hash builtin), filter glob entries component-by-component during directory traversal, write small heredocs directly to the pipe without forking, and eliminate redundant token index conversions and std::unitbuf flushes.`

### 9. Automated Integration Tests & CI Workflow
> `Add a CTest integration test suite testing the compiled POSIX shell binary across quoting, expansion, globbing, pipelines, redirections, heredocs, and built-ins, plus a CMakePresets.json (with ASan/UBSan) and GitHub Actions Linux CI workflow.`
