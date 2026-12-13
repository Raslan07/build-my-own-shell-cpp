# Tasks

## Stage: Backslash Escaping Outside Quotes
**Status:** Implemented (Ready for Verification)

### Requirements
- When a backslash (`\`) is used **outside of quotes**, it acts as an escape character.
- It removes the special meaning of the next character and treats it as a literal character, removing the backslash itself.
- Works for any character:
  - Characters with special meaning (e.g., space, `'`, `"`, `$`, `*`, `?`, `\`, and other delimiters)
  - Regular letters (e.g., `\n` becomes `n`, `\t` becomes `t`)
- Inside single quotes (`'...'`) or double quotes (`"..."`), this stage only specifies behavior **outside** quotes (keep existing quote behavior intact).

### Examples & Test Cases
| Command | Expected Output |
| :--- | :--- |
| `echo three\ \ \ spaces` | `three   spaces` |
| `echo before\     after` | `before after` |
| `echo test\nexample` | `testnexample` |
| `echo hello\\world` | `hello\world` |
| `echo \'hello\'` | `'hello'` |
| `echo multiple\ \ \ \ spaces` | `multiple    spaces` |
| `echo \'\"literal quotes\"\'` | `'"literal quotes"'` |
| `echo ignore\_backslash` | `ignore_backslash` |
| `cat /tmp/\_ignored_1 /tmp/ignore_\2 /tmp/just_one_\\_3` | `content1 content2 content3` |

---

## Stage: Parsing Pipelines
**Status:** Implemented & Verified

### Requirements
- Add a standalone `parsePipeline()` helper in `src/pipeline.hpp` without changing `main()` execution yet.
- Split a typed token stream into commands on `TokenKind::Pipe` (`|`) only (never on quoted `|` words or `||` `TokenKind::Or`).
- Keep all other tokens (words, redirection operators, IO numbers, `||`) attached to their command.
- Treat a single command as a valid 1-command pipeline.
- Reject pipelines with any empty command (`ls |`, `| sort`, `a | | b`) with a syntax error.

---

## Stage: Parsing Redirects
**Status:** Implemented & Verified

### Requirements
- Add a standalone `parseRedirects()` helper in `src/redirects.hpp` without changing `main()` execution yet.
- Split a single simple command's tokens into ordered `args` and ordered `redirects` (`fd`, `op`, `target`).
- Support optional `IoNumber` before a redirection operator, and use POSIX default descriptors (`0` for `<`, `<<`, `<<-`, `<&`; `1` for `>`, `>>`, `>&`).
- Allow redirections anywhere in the command (`>out echo hi`, `echo >out hi`, `echo hi >out`) while preserving order.
- Keep quoted operators (`">"`) and standalone digits (`echo 2 > f`) as arguments when tokenized as `TokenKind::Word`.
- Report syntax errors for missing targets (`cat >` -> `newline`), consecutive operators (`cat > > x`), or unexpected non-redirect operators (`|`, `;`, `&&`, `||`).

---

## Stage: Here-Documents
**Status:** Implemented & Verified

### Requirements
- Add a standalone `collectHereDocs()` helper in `src/heredoc.hpp` without changing `main()` execution yet.
- Detect `<<` (`TokenKind::HereDoc`) and `<<-` (`TokenKind::HereDocStrip`) anywhere on the command line (including before pipes and multiple heredocs like `diff <<A <<B`).
- Record `expand = !delimiter.wasQuoted` (bare delimiter expands; any quoted form `'EOF'`, `"EOF"`, `\EOF`, `E"O"F` is literal) and `stripTabs = (op == <<-)`.
- Read body lines raw from the input stream without tokenizing them.
- For `<<-`, strip leading `\t` characters (never spaces) from every body line and before comparing against the delimiter.
- Match the delimiter only on exact full-line equality; report an error if EOF is reached before the delimiter.

---

## Stage: Built-in Commands (`cd`, `pwd`, `exit`)
**Status:** Implemented & Verified

### Requirements
- Add a standalone `dispatchBuiltin()` helper in `src/builtins.hpp` without changing `main()` execution yet.
- Track `pwd`, optional `oldpwd` (initially unset), `home`, `lastStatus` (`$?`), `shouldExit`, and `exitCode`.
- `pwd`: print current normalized `PWD` and set status `0`.
- `cd`:
  - No arg -> `HOME`; `~` / `~/...` -> `HOME` / `HOME/...`; `-` -> `OLDPWD` (prints new dir, or `cd: OLDPWD not set` if unset).
  - Join relative paths to `PWD` and normalize textually (`//`, `.`, `..` clamped at `/`).
  - On missing directory: print `cd: <typed arg>: No such file or directory`, status `1`, leave `PWD` and `OLDPWD` unchanged.
  - On >1 arg: print `cd: too many arguments`, status `1`.
- `exit`:
  - No arg -> exit with `lastStatus`.
  - Numeric arg -> exit with `n mod 256` (e.g., `256` -> `0`, `-1` -> `255`).
  - Non-numeric arg -> print `exit: <arg>: numeric argument required`, exit with status `2`.
  - Too many args -> print `exit: too many arguments`, status `1`, do NOT exit.

---

## Stage: Variables and Parameter Expansion
**Status:** Implemented & Verified

### Requirements
- Add a standalone `expandLine()` helper in `src/expand.hpp` without changing `main()` execution yet.
- Maintain a `VarTable` (`std::unordered_map<std::string, std::string>`).
- Handle quoting and escaping during expansion and quote removal:
  - Single quotes `'...'`: everything literal, no expansion.
  - Double quotes `"..."`: expands `$`; `\` only escapes `$`, `` ` ``, `"`, and `\`, otherwise stays literal.
  - Outside quotes: `\` escapes any next character (including `$`, `'`, `"`).
  - Unclosed single or double quote returns an error.
- Support POSIX 2.6.2 forms: `$NAME`, `${NAME}`, `${NAME:-word}`, `${NAME:=word}`, `${NAME:+word}`, `${#NAME}`.
- Recursively expand `word` and track nested `${...}` braces; report `bad substitution` for unclosed `${` or invalid forms.

---

## Stage: Filename Expansion (Globbing)
**Status:** Implemented & Verified

### Requirements
- Add a standalone `matchComponent()` and `expandGlob()` helper in `src/glob.hpp` without changing `main()` execution yet.
- Support POSIX 2.13 pattern syntax: `?`, `*`, `[abc]`, `[a-z]` (by byte value), `[!abc]` / `[^abc]`, `\x`, leading `]` in `[...]`, leading/trailing `-` in `[...]`, and unclosed `[` as literal `[`.
- Enforce component-by-component matching (`*` never crosses `/`), hidden file rule (leading `.` requires literal `.` at start of pattern component), and implied directories.
- Use an iterative two-cursor matcher (no recursion) to avoid exponential blowup on repeated `*`.
- Return matches sorted in byte order, or the original pattern unchanged when nothing matches.

---

## Stage: Command Substitution (`$(...)`)
**Status:** Implemented & Verified

### Requirements
- Add a standalone `substituteCommands()` helper and `runToyCommand()` runner in `src/cmdsub.hpp` without changing `main()` execution yet.
- Find matching `)` for `$(...)` using depth counting while respecting single quotes, double quotes, and backslash escapes; report unterminated `$(` as a syntax error.
- Expand the inner command line (variables and nested `$(...)`) before running it (inside-out evaluation).
- Strip **all** trailing `\n` characters from captured output while preserving internal newlines.
- Do not run substitutions inside `'...'` or after `\` (`\$(...)`), and preserve quotes in the output.
- Support the 5 toy commands (`echo [-n]`, `printf`, `upper`, `lower`, `len`) for standalone testing, plus custom `CommandRunner` callbacks.

---

## Stage: `fork`, `exec`, and `wait`
**Status:** Implemented & Verified

### Requirements
- Add a standalone `ProcessTable` model in `src/process_model.hpp` without changing `main()` execution yet.
- Initialize `init` (pid `1`) and `sh` (pid `100`, `ppid = 1`), with new pids starting at `101`.
- Track process states (`Running`, `Zombie`, `Gone`), exit codes wrapped `0..255`, and signals (`128 + sig` for `$?`).
- `fork(ppid)`: creates child with `Running` state and parent's program name.
- `exec(pid, program)`: replaces program name while preserving `pid` and `ppid`.
- `terminate(pid, code, sig)`: reparents all non-`Gone` children to `init` (`1`, immediately reaping any `Zombie` children), and transitions `pid` to `Gone` if `ppid == 1` or `Zombie` otherwise.
- `wait(ppid)`: inspects only direct non-`Gone` children; returns `Echild` if none, `Blocked` if all `Running`, or reaps the lowest-pid `Zombie` and returns its shell status (`$?`).
- `kill(pid, sig)`: fails on `Gone`/missing; `0` checks existence; `Zombie` succeeds unchanged; `1, 2, 9, 15` terminate `Running` processes; other signals do nothing.

---

## Stage: Wiring a Pipeline (`pipe` and `dup2`)
**Status:** Implemented & Verified

### Requirements
- Add a standalone `planPipeline()` helper in `src/pipe_planner.hpp` without changing `main()` execution yet.
- Allocate pipe file descriptors using the lowest free integer `>= 3` (tracking open descriptors, never a monotonic counter).
- For each stage `k` of `n` commands:
  - Create `PIPE r w` before forking if `k < n - 1`.
  - Emit `CHILD k <words>`, `DUP2` (input `prevRead -> 0` first, then output `w -> 1`), ascending `CLOSE <fd>` for every open descriptor `>= 3` at fork time, and `EXEC <program>`.
  - Parent closes `prevRead` (if any) then `w` (if any) via `PARENT CLOSE <fd>`, keeping only `r` for the next stage.
- Finish with `PARENT WAIT <n>`, and reject any empty command as a syntax error.

---

## Stage: Applying Redirections (`open` and `dup2`)
**Status:** Implemented & Verified

### Requirements
- Add a standalone `applyRedirects()` helper in `src/redirect_applier.hpp` without changing `main()` execution yet.
- Maintain a descriptor table starting with `0, 1, 2 -> "terminal"`, allocating new descriptors at the lowest free integer `>= 0`.
- Apply redirections strictly left to right:
  - `<`, `>`, `>>`: `OPEN` (checking existence for `<`), then `DUP2` + `CLOSE` only when `tempFd != targetFd`.
  - `n>&m` / `n<&m`: `DUP2 m n` (or `ambiguous redirect` if non-numeric, `Bad file descriptor` if `m` is closed).
  - `n>&-` / `n<&-`: `CLOSE n`.
- Preserve calls already applied when a later redirection fails.

---

## Stage: Logical Operators and Lists (`&&`, `||`, `;`)
**Status:** Implemented & Verified

### Requirements
- Add standalone `parseCommandList()` and `runCommandList()` helpers in `src/list_runner.hpp` without changing `main()` execution yet.
- Parse typed tokens (`Word`, `And`, `Or`, `Semi`), rejecting leading connectors, consecutive connectors, trailing `&&`/`||`, and unsupported operators (`|`, redirections, etc.) before running anything. Allow trailing `;`.
- Evaluate left-to-right with equal precedence for `&&` and `||` (`;` ends a list item):
  - `&&`: run next when `status == 0`
  - `||`: run next when `status != 0`
  - `;`: always run next
- Skipped commands do not execute and leave `$?` unchanged.
- Support the 5 toy commands (`true`, `false`, `status N`, `echo` with `$?`, and unknown -> `127` command not found), printing `+ <words>` trace lines and final `status <N>`.

---

## Stage: Signals and the Terminal
**Status:** Implemented & Verified

### Requirements
- Add a standalone `SignalTerminalModel` in `src/signals_model.hpp` without changing `main()` execution yet.
- Implement signal dispositions (`Default`, `Ignore`, `Handler`) where `SIGKILL` (9) and `SIGSTOP` (19) cannot be overridden.
- Implement the three core rules:
  1. `fork`: child copies all dispositions and `pgid` from parent.
  2. `exec`: resets `Handler` dispositions to `Default`, while keeping `Ignore` dispositions as `Ignore`.
  3. `deliverSignal`: handles `SIGKILL`, `SIGSTOP`, `SIGCONT` (continues `Stopped`, `Caught` if `Handler` while `Running`, else `NoEffect`), `Pending` for any other signal on a `Stopped` process, and `Ignored`/`Caught`/default action (`Terminated`, `Stopped`, `Ignored`) on a `Running` process.
- Terminal keystrokes (Ctrl-C `SIGINT`, Ctrl-Z `SIGTSTP`, etc.) deliver only to processes in `foregroundPgid`.

---

## Stage: History Expansion
**Status:** Implemented & Verified

### Requirements
- Add a standalone `HistoryList` and `expandHistory()` helper in `src/history.hpp` without changing `main()` execution yet.
- Support `!!`, `!N` (1-based), `!-N`, `!$`, `!*`, `!string` (newest-first, ending at whitespace or `; & | ( ) < > ' "`), and `^old^new` (optional closing `^`, trailing text appended).
- Treat `!` followed by space, tab, `=`, `(`, or end-of-line as literal `'!'`.
- Disable expansion inside `'...'` and after `\`, while still expanding inside `"..."`, and preserve quote characters in the rewritten line.
- Report `bash: <designator>: event not found` or `bash: <line>: substitution failed` without recording failed lines.
- Support 1-based 5-column right-aligned `history` listing (recording `history` before printing) and `history -c` clearing.

---

## Stage: Capstone: The Whole Shell
**Status:** Implemented & Verified

### Requirements
- Add `WholeShell` and `runLine()` in `src/shell_capstone.hpp` combining all earlier stages in order:
  1. Lex/tokenize (quotes, backslashes, operators, IO numbers, `#` comments)
  2. Parameter expansion (`$NAME`, `${NAME}`, `$?`, `:-`/`:=`/`:+`/`#`)
  3. Field splitting on unquoted expansion results (space/tab); drop empty unquoted words, keep `""`
  4. Pathname expansion (globbing) only on unquoted wildcards (never on redirection targets or assignments)
  5. Pipeline splitting (`parsePipeline`)
  6. Per-stage redirection parsing (`parseRedirects`) and left-to-right descriptor application (`-`, `pipe`, `file:<name>`, `append:<name>`, copy, `closed`)
  7. Execute shell-mutating builtins (`cd`, `exit`, `unset`, `pwd`, `NAME=value` assignments) in the shell **only** when alone with no redirections; otherwise plan `RUN <i>/<n> ... in=<..> out=<..> err=<..>` in a child.

---

## Stage: Job Control (`fg`, `bg`, `jobs`)
**Status:** Implemented & Verified

### Requirements
- Add a standalone `JobTable` in `src/jobs.hpp` without changing `main()` execution yet.
- Track job `id` (1 + highest active id, reused), `pid` (monotonically increasing, never reused), `command`, `state` (`Foreground`, `Running`, `Stopped`, `Done`), and MRU recency list (`+` current, `-` previous, `' '` others).
- `cmd &` (`startBackground`): prints `[id] pid` and marks current.
- Ctrl-Z (`stopForeground`): transitions foreground job to `Stopped`, marks it current (`+`), and prints its formatted job line.
- `bg [spec]`: resumes stopped job in background, marks current, prints `[id]+ cmd &`; errors if already running in background.
- `fg [spec]`: moves job to foreground, marks current, prints `cmd`.
- `jobs`: lists active jobs in `[id]<marker>  <state padded to 23> <cmd>[ &]` format (`Running` has `&`, `Stopped` does not).
- Report background job completion (`Done` or `Exit N`); never report foreground job completion.
- Support `%n`, `%%`, `%+`, `%-`, and bare `fg`/`bg` with exact `bash: <cmd>: <spec>: no such job` errors.

---

## Stage: Feature 1 — Real POSIX Command Substitution (`$(...)` and `` `...` ``)
**Status:** Implemented & Verified

### Requirements
- Scan `$(...)` (with nested/quoted paren depth tracking) and `` `...` `` inside `rawTokenize()` (`src/shell_capstone.hpp`) both unquoted and inside `"..."` so inner pipes, quotes, and operators stay inside the outer word token.
- Extend `expandWordToWords()` (`src/shell_capstone.hpp`) with an optional `CommandRunner` callback (defaulting to `nullptr`) to evaluate `$(...)` and `` `...` `` (honoring `'...'` and `\` protection, double-quote literal retention, and unquoted field splitting + globbing).
- Implement real POSIX `runPosixCommandSubstitution()` in `src/main.cpp` using `pipe()`, `fork()`, `dup2(writeEnd, STDOUT_FILENO)`, recursive `executeLine()`, `read()` loop, and `waitpid()`, stripping all trailing `\n` characters.
- Support `$(...)` and `` `...` `` in unquoted heredoc bodies (`expandHereDocBody()`) as well.
- Build and verify end-to-end in WSL (`cmake --build ./build` + `./build/shell` tests).

---

## Stage: Feature 2 — `export`, `env`, and Per-Command Prefix Assignments
**Status:** Implemented & Verified

### Requirements
- Track `exportedVars` (`std::unordered_set<std::string>`) initialized from `environ` (plus `HOME`, `PWD`, `OLDPWD`).
- Add `export` built-in (`builtinSet()`):
  - `export` / `export -p`: list exported variables sorted (`export NAME="VALUE"`).
  - `export NAME` / `export NAME=value`: mark `NAME` exported (and assign if `=value` given), syncing to process environment via `setenv`.
  - `export -n NAME`: unexport `NAME` (`unsetenv`).
- Sync standalone `NAME=value` assignments via `setenv` whenever `NAME` is already exported; `unset` removes from both `vars` and `exportedVars` and calls `unsetenv`.
- Strip leading pre-expansion `NAME=value` prefix assignments before a command (`FOO=bar cmd args...`), applying them temporarily to the child's environment (`setenv` after `fork` or scoped env for in-shell builtins) without leaking into the parent shell.
- Build and verify end-to-end in WSL (`export`, `unset`, `env`, `FOO=bar env`, `FOO=bar` isolation).

---

## Stage: Feature 3 — Real POSIX Job Control (`&`, `jobs`, `fg`, `bg`, Process Groups & Signals)
**Status:** Implemented & Verified

### Requirements
- Add `TokenKind::Background` (`&`) to `src/pipeline.hpp` and emit it in `rawTokenize()` (`src/shell_capstone.hpp`).
- Allow `JobTable` (`src/jobs.hpp`) to track real OS `pid`/`pgid` alongside MRU `+`/`-` markers and job IDs.
- Implement real POSIX job control in `src/main.cpp`:
  - Ignore interactive job-control signals (`SIGINT`, `SIGQUIT`, `SIGTSTP`, `SIGTTIN`, `SIGTTOU`) in interactive shells while resetting all signal dispositions to `SIG_DFL` in forked children.
  - Put each pipeline/command into its own process group (`setpgid`), manage foreground terminal ownership (`tcsetpgrp` when interactive `isatty`), wait with `WUNTRACED` for foreground jobs (handling Ctrl-Z `WIFSTOPPED`), and start `&` jobs in the background (`[id] pid`) without blocking.
  - Reap background jobs via `waitpid(-1, &status, WNOHANG | WUNTRACED | WCONTINUED)` before each prompt and print `Done` / `Exit N` lines.
  - Wire `jobs`, `fg [spec]`, and `bg [spec]` built-ins using `SIGCONT` and `tcsetpgrp`.
- Build and verify end-to-end in WSL (`cmd &`, `jobs`, `fg`, `bg`, `Ctrl-C` / `SIGTSTP` signal handling, and `Done`/`Exit N` reporting).

---

## Stage: Feature 4 — Performance & Efficiency Optimizations
**Status:** Implemented & Verified

### Requirements
- Add a `PATH` executable hash cache (`cmdHash` + `hash [-r]` built-in) in `src/main.cpp`, automatically invalidated whenever `PATH` changes, and replace `std::stringstream` splitting in `findExecutable` with zero-copy `std::string_view` scanning.
- Replace eager directory-collection + `std::set` double-matching in `expandGlobForFilesystem` with direct component-by-component `matchComponent()` traversal over the filesystem.
- Optimize `applyChildRedirections` heredoc writes: write bodies `<= 4096` bytes directly into `hdPipe[1]` without calling `fork()`, and only fork a writer process for larger bodies.
- Eliminate the `std::to_string` / `std::stoul` index-string roundtrip when splitting `rawTokens` into command list items in `executeCommandString`.
- Remove `std::unitbuf` from `std::cout` / `std::cerr` and flush explicitly before prompts, `fork()`, and `_exit()`.
- Build and verify end-to-end in WSL (`hash`, `hash -r`, globbing, small/large heredocs, and regressions).

---

## Stage: Feature 5 — Subshells, Command Groups, `alias`, `source`, `eval`, and `exec`
**Status:** Implemented & Verified

### Requirements
- Add `TokenKind::LParen` (`(`) and `TokenKind::RParen` (`)`) to `src/pipeline.hpp` and `rawTokenize()` (`src/shell_capstone.hpp`), keeping `$(...)` intact.
- Support `( ... )` subshells in `src/main.cpp` (forked execution with isolated cwd/variables, optional trailing redirections, and pipeline participation like `( echo a; echo b ) | wc -l`).
- Support `{ ...; }` command groups in `src/main.cpp` (executed in the current shell with saved/restored fds when redirected alone, or forked when inside a pipeline).
- Add built-ins `alias` / `unalias` (with recursive/cycle-guarded command-word alias expansion), `source` / `.` (executing script files in-shell), `eval` (re-evaluating joined arguments), and `exec` (replacing the shell or permanently applying redirections when no command is given).
- Build and verify end-to-end in WSL.

---

## Stage: Feature 6 — Arithmetic, Brace & Tilde Expansion, Special Parameters, and Extra Built-ins
**Status:** Implemented & Verified

### Requirements
- Add standalone `src/arithmetic.hpp` supporting `$(( ... ))` integer arithmetic (`+`, `-`, `*`, `/`, `%`, unary `+`/`-`/`!`/`~`, comparisons, `&&`/`||`, bitwise `&`/`|`/`^`/`<<`/`>>`, `?:`, `=`, compound `+=`/`-=`/`*=`/`/=`/`%=`, `++`/`--`, parentheses, variable lookup/mutation, and division/modulo-by-zero errors).
- Add standalone `src/braces.hpp` supporting `{a,b,c}`, `{1..5}`, `{a..e}`, zero-padded `{01..05}`, and nested brace expansion while preserving quoted/escaped braces and `${VAR}`.
- Update `src/shell_capstone.hpp` (`rawTokenize` & `expandWordToWords`) to handle `$((...))` and unquoted leading `~` / `~/...` tilde expansion.
- Wire arithmetic, brace expansion, special/positional parameters (`$$`, `$#`, `$@`, `$*`, `$0`, `$1`..`$9`, `${N}`, `shift`), and built-ins (`true`, `false`, `test` / `[ ... ]`, `read [-r] [-p prompt] [var...]`, `trap`, `kill`, `wait`) into `src/main.cpp`.
- Build and verify with unit tests and WSL end-to-end tests.

---

## Stage: Feature 7 — Control Flow (`if`/`while`/`until`/`for`/`case`) and Shell Functions
**Status:** Implemented & Verified

### Requirements
- Add standalone `src/control_flow.hpp` (no POSIX headers, compiles cleanly with `-std=c++23 -Wall -Wextra -Werror`) providing:
  - `tokenizeScript(std::string_view script, std::string &err)`: multiline tokenization converting unquoted `\n` (and `#` comments to EOL) into `TokenKind::Semi` while respecting quotes, escapes, `$(...)`, `` `...` ``, `$((...))`, and `\<newline>` line continuation.
  - `isCompoundBlockComplete(std::string_view script)`: tracks balanced `if`/`fi`, `while`/`until`/`for`..`done`, `case`..`esac`, `{`..`}`, `(`..`)`, unclosed quotes, and trailing `\` so multiline blocks accumulate cleanly before execution.
  - Compound block parsers over `std::vector<RawToken>` for:
    - `if cond; then body [elif cond; then body]... [else body] fi`
    - `while cond; do body done` and `until cond; do body done`
    - `for var [in words...]; do body done` (with `break [n]` and `continue [n]`)
    - `case word in pat[|pat]...) body ;; ... esac` (glob pattern matching via `matchComponent`!)
    - Function definitions (`fname() body` and `function fname body`)
- Wire control-flow execution, multiline accumulation, functions, `local VAR[=val]`, `return [n]`, `break [n]`, and `continue [n]` into `src/main.cpp`.
- Build and verify end-to-end in WSL.

---

## Stage: Feature 8 — Interactive Terminal UX, Tab Completion, Persistence, and CLI Modes
**Status:** Implemented & Verified

### Requirements
- Add standalone `src/completion.hpp` (no POSIX headers, compiles cleanly with `-std=c++23 -Wall -Wextra -Werror`) providing:
  - `longestCommonPrefix()` and `collectCompletions()` for `$VAR` / `${VAR}`, command-position names (built-ins, aliases, functions, `PATH` executables, `/`/`./` paths), and filename/directory paths.
  - `formatPrompt(ps1, PromptVars)` supporting `\u`, `\h`, `\w` (`~` shorthand), `\W`, `\$`, `\?`, `\\`, and `\[`/`\]`.
- Extend `HistoryList` in `src/history.hpp` with `loadFromFile(path)` and `saveToFile(path, maxEntries)` (plus optional consecutive-duplicate suppression / `HISTSIZE` trimming).
- Wire into `src/main.cpp`:
  - Raw `termios` line editor (`readInteractiveLine`) when `isInteractive` is true: Left/Right/Home/End/Ctrl-A/Ctrl-E, Backspace/Delete, Ctrl-K/U/W/L/D/C, Up/Down history, Ctrl-R reverse search, and Tab completion (single match + LCP + double-Tab column listing).
  - `HISTFILE` / `HISTSIZE` persistence, `~/.myshrc` startup sourcing (when interactive and file exists), and `PS1` prompt formatting (keeping `"$ "` when non-interactive).
  - Non-interactive CLI modes: `shell -c "cmd" [arg0 [args...]]` and `shell script.sh [args...]`.
- Build and verify with unit tests and WSL end-to-end tests.

---

## Stage: Feature 9 — Automated CTest Integration Suite, `CMakePresets.json`, and GitHub Actions CI
**Status:** Implemented & Verified

### Requirements
- Add `tests/header_tests.cpp` covering all standalone `src/*.hpp` modules (`pipeline`, `redirects`, `redirect_applier`, `heredoc`, `builtins`, `expand`, `glob`, `cmdsub`, `list_runner`, `process_model`, `pipe_planner`, `signals_model`, `history`, `jobs`, `shell_capstone`, `arithmetic`, `braces`, `control_flow`, `completion`).
- Add `tests/shell_integration.py` driving the compiled `shell` binary over stdin/pipes and Linux PTYs across Features 1–8.
- Wire `enable_testing()` and CTest targets (`HeaderUnitTests`, `ShellIntegrationTests`) into `CMakeLists.txt`.
- Add `CMakePresets.json` (`linux-debug-asan` with ASan+UBSan and `linux-release`) and `.github/workflows/ci.yml` for automated Ubuntu builds and `ctest` execution.
- Build and run `ctest --output-on-failure` in WSL, update `PROGRESS.md`, and commit locally on `main`.

---

## Stage: Feature 10 — FTXUI Terminal UI (`shell_tui`)
**Status:** Implemented & Verified

### Requirements
- Add standalone `src/vt_buffer.hpp` (pure C++23 VT100/ANSI screen buffer with SGR colors, cursor movement, line/screen erase, OSC stripping, resize, and scrollback).
- Add standalone `src/tui_state.hpp` (JSON telemetry encoder/decoder for `pwd`, `status`, `jobs`, `history`, `vars`, `aliases`, `functions`).
- Add optional `--status-fd <N>` flag to `src/main.cpp` emitting live JSON telemetry snapshots before each prompt without affecting normal stdin/stdout/stderr.
- Create `tui/main.cpp` using **FTXUI** + Linux `forkpty()` to spawn `./build/shell --status-fd <fd>` inside a live PTY, rendering:
  - Header bar with `$PWD`, `$?` status badge, active job count, and shortcut hints.
  - Interactive VT terminal pane forwarding keystrokes (including Tab completion, Ctrl-C/Z/R, arrow keys) and handling terminal resizes (`TIOCSWINSZ`) + scrollback (`PgUp`/`PgDn`).
  - Toggleable (`Ctrl-B`) right sidebar with live tabs for **Jobs**, **History**, **Vars**, and **Aliases/Functions**.
- Wire `shell_tui` into `CMakeLists.txt` (`find_package(ftxui)` with `FetchContent` v5.0.0 fallback) and `.github/workflows/ci.yml` (`libftxui-dev`).
- Add unit tests for `vt_buffer.hpp` & `tui_state.hpp` in `tests/header_tests.cpp` and `--status-fd` tests in `tests/shell_integration.py`, then build and verify in WSL.

---

## Stage: Feature 11 — Directory Tree Viewer (`tree` + TUI `Files` Tab) & `ll` Command
**Status:** Implemented & Verified

### Requirements
- Add standalone `src/tree.hpp` (pure C++23 `<filesystem>`, no POSIX headers) providing:
  - `TreeOptions` (`maxDepth`, `showHidden`, `dirsOnly`, `maxEntries`, `asciiOnly`) and `TreeEntry` (`name`, `relativePath`, `isDir`, `depth`).
  - `buildDirectoryTree(rootPath, opts)` returning sorted entries (directories/files alphabetically, skipping `.git`/`build` unless `-a` or explicit, respecting `maxDepth` and `maxEntries`).
  - `formatDirectoryTree(rootPath, opts)` rendering clean Unicode (`├──`, `└──`, `│   `) or ASCII (`|--`, `` `-- ``) tree lines with directory/file summary counts.
- Wire `tree` built-in command (`tree [dir] [-a] [-d] [-L depth]`) and default `ll` alias (`ll='ls -ll'`) into `src/main.cpp` (and update `FEATURE.md` with the `tree` & `ll` prompt).
- Add a live **Files** tab in `shell_tui` (`tui/main.cpp`) rendering the directory tree of `$PWD` alongside **Jobs**, **History**, **Vars**, and **Aliases** (with `F4` or `r` / auto-refresh on snapshot changes and Up/Down scrolling if needed).
- Add unit tests for `src/tree.hpp` in `tests/header_tests.cpp` and integration tests for `tree` and `ll` in `tests/shell_integration.py`, then build and verify with `ctest` in WSL.

---

## Stage: Feature 12 — High-Efficiency, Colorized & Feature-Rich `tree` Viewer
**Status:** Implemented & Verified

### Requirements
- Upgrade `src/tree.hpp`:
  - Stack-allocated `prefixBuf` during recursion (avoiding repeated ancestor string allocations) and optional `showSize` (skipping `file_size()` syscalls unless needed).
  - Support `-s` / `-h` (human-readable sizes `B`/`K`/`M`/`G` + cumulative `totalBytes`), `-P <pat>` (include glob), `-I <pat>` (ignore glob, supporting `|`-separated patterns via `matchComponent`), `--prune` (hide empty dirs after filtering), `-S` (sort by size), `-r` (reverse sort), `-f` (full relative path), symlink target resolution (`-> target`), executable bit detection, and `--color` ANSI formatting.
- Upgrade `tree` built-in in `src/main.cpp` to parse `-a`, `-d`, `-s`, `-h`, `-f`, `-S`, `-r`, `--prune`, `--ascii`, `--color`, `--no-color`, `-L <depth>`, `-P <pat>`, `-I <pat>` (auto-enabling ANSI color only on TTY stdout).
- Upgrade the `Files` tab in `tui/main.cpp` with clickable `[Hidden]` / `[Clean]` / `[Refresh]` controls, category badges & colors (dirs, symlinks, executables, C++/Python/docs/configs), right-aligned human-readable sizes, and click-to-insert / click-dir-to-`cd` support.
- Update `tests/header_tests.cpp` and `tests/shell_integration.py`, then build and verify via `ctest` (default + ASan/UBSan) in WSL.
