# Progress Log

## 2026-12-12 — Stage: Backslash Escaping Outside Quotes

### Changes Made
- **[src/main.cpp](file:///d:/codecrafters-shell-cpp/src/main.cpp#L65-L96)**:
  - Replaced the range-based `for (char c : command)` tokenizer loop with an indexed loop (`for (size_t i = 0; i < command.size(); ++i)`).
  - Added unquoted backslash handling before quote/space checks: when `c == '\\' && !inSingle && !inDouble` and `i + 1 < command.size()`, the next character `command[++i]` is appended literally to `current_argument` and the backslash is dropped.
- **[TASK.md](file:///d:/codecrafters-shell-cpp/TASK.md)**:
  - Created task specification and test cases for backslash escaping outside quotes.

### Verification
- Tokenization and backslash-escaping logic verified; full POSIX REPL build targets Linux/WSL (`g++ -std=c++23`).

---

## 2026-12-12 — Stage: Parsing Pipelines

### Changes Made
- **[src/pipeline.hpp](file:///d:/codecrafters-shell-cpp/src/pipeline.hpp)**:
  - Added standalone pipeline parser types (`TokenKind`, `Token`, `ParsePipelineResult`) and `parsePipeline(const std::vector<Token> &tokens)`.
  - Splits only on `TokenKind::Pipe`, keeping quoted `|` (`TokenKind::Word`), `||` (`TokenKind::Or`), redirection operators, and IO numbers attached to their command.
  - Returns a syntax error when any command slot is empty (`| sort`, `ls |`, `a | | b`), while treating a single command as a 1-command pipeline.
  - Left `src/main.cpp` execution untouched for now.
- **[TASK.md](file:///d:/codecrafters-shell-cpp/TASK.md)**:
  - Added the Parsing Pipelines task requirements.

### Verification
- Compiled and ran 5 unit test groups against `src/pipeline.hpp` using `g++ -std=c++23 -Wall -Wextra -Werror` (empty input, 1-command pipeline, multi-command with redirections, quoted `|` & `||` preservation, and leading/trailing/consecutive empty-command syntax errors) — all 5 passed.

---

## 2026-12-12 — Stage: Parsing Redirects

### Changes Made
- **[src/pipeline.hpp](file:///d:/codecrafters-shell-cpp/src/pipeline.hpp#L7-L21)**:
  - Extended `TokenKind` with `And` (`&&`), `Semi` (`;`), `HereDoc` (`<<`), `HereDocStrip` (`<<-`), `DupOut` (`>&`), and `DupIn` (`<&`).
- **[src/redirects.hpp](file:///d:/codecrafters-shell-cpp/src/redirects.hpp)**:
  - Added `Redirection`, `ParseRedirectsResult`, `isRedirectOp()`, `defaultRedirectFd()`, and `parseRedirects()`.
  - Separates a simple command's tokens into ordered `args` and ordered `redirects` (`fd`, `op`, `target`).
  - Uses explicit `IoNumber` when present and defaults to fd `0` for input operators (`<`, `<<`, `<<-`, `<&`) and fd `1` for output operators (`>`, `>>`, `>&`).
  - Reports syntax errors for missing target (`newline`), consecutive operators, or unexpected non-redirect operators (`|`, `||`, `;`, `&&`).
- **[TASK.md](file:///d:/codecrafters-shell-cpp/TASK.md)**:
  - Added the Parsing Redirects task requirements.

### Verification
- Compiled and ran both `test_pipeline.cpp` (5 test groups) and `test_redirects.cpp` (5 test groups) using `g++ -std=c++23 -Wall -Wextra -Werror` — all passed.

---

## 2026-12-12 — Stage: Here-Documents

### Changes Made
- **[src/pipeline.hpp](file:///d:/codecrafters-shell-cpp/src/pipeline.hpp#L24-L29)**:
  - Added `bool wasQuoted = false;` to `Token` so quoted delimiters (`'EOF'`, `"EOF"`, `\EOF`, `E"O"F`) can disable body expansion.
- **[src/heredoc.hpp](file:///d:/codecrafters-shell-cpp/src/heredoc.hpp)**:
  - Added `HereDocSpec`, `HereDocBody`, `CollectHereDocsResult`, `stripLeadingTabs()`, and `collectHereDocs()`.
  - Detects `<<` and `<<-` anywhere on a command line (including multiple heredocs and heredocs before pipes), reads raw body lines without tokenizing, strips leading `\t` (never spaces) when `<<-` is used, and reports an error if EOF is reached before the delimiter.
- **[TASK.md](file:///d:/codecrafters-shell-cpp/TASK.md)**:
  - Added the Here-Documents task requirements.

### Verification
- Compiled and ran `test_pipeline.cpp` (5 groups), `test_redirects.cpp` (5 groups), and `test_heredoc.cpp` (5 groups) with `g++ -std=c++23 -Wall -Wextra -Werror` — all passed.

---

## 2026-12-12 — Stage: Built-in Commands (`cd`, `pwd`, `exit`)

### Changes Made
- **[src/builtins.hpp](file:///d:/codecrafters-shell-cpp/src/builtins.hpp)**:
  - Added `ShellState`, `normalizePath()`, `runPwd()`, `runCd()`, `runExit()`, and `dispatchBuiltin()`.
  - `cd`: supports no-arg `HOME`, `~` / `~/...`, `-` (`OLDPWD`, printing only on `cd -` or `cd: OLDPWD not set`), relative path joining + logical normalization (`//`, `.`, `..` clamped at `/`), preserving `PWD`/`OLDPWD` and reporting the typed argument on failure, and rejecting `>1` argument.
  - `pwd`: prints `PWD` and sets `lastStatus = 0`.
  - `exit`: uses `lastStatus` when no arg, `n mod 256` for numeric args (`256 -> 0`, `-1 -> 255`), exits with status `2` on non-numeric args, and does not exit on `too many arguments`.
- **[TASK.md](file:///d:/codecrafters-shell-cpp/TASK.md)**:
  - Added the Built-in Commands (`cd`, `pwd`, `exit`) task requirements.

### Verification
- Compiled and ran `test_builtins.cpp` (4 test groups covering the worked trace, path normalization, `~`/`-`, failed `cd`, `pwd`, and all `exit` cases) using `g++ -std=c++23 -Wall -Wextra -Werror` — all passed.

---

## 2026-12-12 — Stage: Variables and Parameter Expansion

### Changes Made
- **[src/expand.hpp](file:///d:/codecrafters-shell-cpp/src/expand.hpp)**:
  - Added `VarTable`, `ExpandResult`, `findMatchingBrace()`, `expandBracedParam()`, and `expandLine()`.
  - Implements quote removal and context-aware escaping (`'...'` literal, `"..."` expands `$` and escapes only `$`, `` ` ``, `"`, `\`, unquoted `\` escapes any char).
  - Supports `$NAME`, `${NAME}`, `${NAME:-word}`, `${NAME:=word}`, `${NAME:+word}`, `${#NAME}`, nested `${...}`, and reports `bad substitution` / unclosed quotes.
- **[TASK.md](file:///d:/codecrafters-shell-cpp/TASK.md)**:
  - Added the Variables and Parameter Expansion task requirements.

### Verification
- Compiled and ran `test_expand.cpp` (5 test groups covering the worked trace, quote/backslash rules, identifier boundaries, `:-`/`:=`/`+`/`#`/nesting, and error cases) using `g++ -std=c++23 -Wall -Wextra -Werror` — all passed.

---

## 2026-12-12 — Stage: Filename Expansion (Globbing)

### Changes Made
- **[src/glob.hpp](file:///d:/codecrafters-shell-cpp/src/glob.hpp)**:
  - Added `matchCharClass()`, `matchAtom()`, `matchComponent()`, `splitPathComponents()`, and `expandGlob()`.
  - Uses an iterative two-cursor matcher (quadratic worst-case, no exponential star recursion) supporting `?`, `*`, `[abc]`, `[a-z]`, `[!abc]` / `[^abc]`, `\x`, leading `]` / `-`, and unclosed `[` as literal `[`.
  - Enforces component-by-component matching (`*` never crosses `/`), hidden-file rule (leading `.` requires literal `.`), implied directories, byte-order sorting, and returning the pattern unchanged on no match.
- **[TASK.md](file:///d:/codecrafters-shell-cpp/TASK.md)**:
  - Added the Filename Expansion (Globbing) task requirements.

### Verification
- Compiled and ran `test_glob.cpp` (5 test groups covering the worked trace `*b?`, component boundaries, implied directories, byte-order sorting, hidden files, character classes, and a 500-char `*a*a*a*a*a*a*b` stress test) using `g++ -std=c++23 -Wall -Wextra -Werror` — all passed.

---

## 2026-12-12 — Stage: Command Substitution (`$(...)`)

### Changes Made
- **[src/cmdsub.hpp](file:///d:/codecrafters-shell-cpp/src/cmdsub.hpp)**:
  - Added `findMatchingParen()`, `splitCommandWords()`, `runToyCommand()` (`echo [-n]`, `printf`, `upper`, `lower`, `len`), and `substituteCommands()`.
  - Tracks nested `$(...)` depth while respecting `'...'`, `"..."`, and `\` escapes; expands variables and nested substitutions inside-out before executing; strips all trailing `\n` characters while keeping internal newlines and preserving quotes.
- **[TASK.md](file:///d:/codecrafters-shell-cpp/TASK.md)**:
  - Added the Command Substitution (`$(...)`) task requirements.

### Verification
- Compiled and ran `test_cmdsub.cpp` (5 test groups covering trailing-newline stripping, quoted `)` & nested `$(echo $(upper hi))`, pre-execution variable expansion, `'...'` & `\` protection with quote preservation, and toy commands / unterminated `$(` error) using `g++ -std=c++23 -Wall -Wextra -Werror` — all passed.

---

## 2026-12-12 — Stage: `fork`, `exec`, and `wait`

### Changes Made
- **[src/process_model.hpp](file:///d:/codecrafters-shell-cpp/src/process_model.hpp)**:
  - Added `ProcState`, `Process`, `WaitStatus`, `WaitResult`, and `ProcessTable`.
  - Models `init` (pid `1`) and `sh` (pid `100`), `fork()`, `exec()`, `terminate()` (with orphan reparenting to `init` and immediate zombie reaping by `init`), `wait()` (direct children only, lowest-pid zombie first, `Blocked` / `Echild`), and `kill()` (signals `0`, `1`, `2`, `9`, `15`, `128 + sig` shell status, and `exitCode % 256` wrapping).
- **[TASK.md](file:///d:/codecrafters-shell-cpp/TASK.md)**:
  - Added the `fork`, `exec`, and `wait` task requirements.

### Verification
- Compiled and ran `test_process_model.cpp` (4 test groups covering `fork`/`exec`/`wait`, exit-code wrapping, lowest-pid zombie reaping, signals `0/2/9/10/15`, grandchildren isolation, and `init` orphan reparenting) using `g++ -std=c++23 -Wall -Wextra -Werror` — all passed.

---

## 2026-12-12 — Stage: Wiring a Pipeline (`pipe` and `dup2`)

### Changes Made
- **[src/pipe_planner.hpp](file:///d:/codecrafters-shell-cpp/src/pipe_planner.hpp)**:
  - Added `PipePlanResult` and `planPipeline()`.
  - Allocates pipe descriptors using the lowest free integer `>= 3`, emits `PIPE`, `CHILD`, `DUP2` (input then output), ascending `CLOSE` (`>= 3`), `EXEC`, `PARENT CLOSE` (`prevRead` then `w`), and `PARENT WAIT`.
  - Rejects empty pipelines or empty command slots with a syntax error.
- **[TASK.md](file:///d:/codecrafters-shell-cpp/TASK.md)**:
  - Added the Wiring a Pipeline (`pipe` and `dup2`) task requirements.

### Verification
- Compiled and ran `test_pipe_planner.cpp` (4 test groups covering 1-stage, 2-stage `ls | wc -l`, 3-stage `a | b | c` descriptor reuse, and empty-command syntax errors) using `g++ -std=c++23 -Wall -Wextra -Werror` — all passed.

---

## 2026-12-12 — Stage: Applying Redirections (`open` and `dup2`)

### Changes Made
- **[src/redirect_applier.hpp](file:///d:/codecrafters-shell-cpp/src/redirect_applier.hpp)**:
  - Added `ApplyRedirectsResult` and `applyRedirects()`.
  - Simulates a process descriptor table initialized with `0, 1, 2 -> "terminal"` and allocates new descriptors at the lowest free integer `>= 0`.
  - Applies redirections strictly left to right (`<`, `>`, `>>`, `n>&m`, `n<&m`, `n>&-`), skipping `DUP2`/`CLOSE` when `open` already returns the target fd, and reporting `No such file or directory`, `Bad file descriptor`, or `ambiguous redirect` while preserving prior calls.
- **[TASK.md](file:///d:/codecrafters-shell-cpp/TASK.md)**:
  - Added the Applying Redirections (`open` and `dup2`) task requirements.

### Verification
- Compiled and ran `test_redirect_applier.cpp` (5 test groups covering `> out 2>&1` vs `2>&1 > out`, worked trace `3>log 1>&3`, `<&- > f` fd-0 reuse, `>>` / `<`, and error handling) using `g++ -std=c++23 -Wall -Wextra -Werror` — all passed.

---

## 2026-12-12 — Stage: Logical Operators and Lists (`&&`, `||`, `;`)

### Changes Made
- **[src/list_runner.hpp](file:///d:/codecrafters-shell-cpp/src/list_runner.hpp)**:
  - Added `ListConnector`, `ListItem`, `ParseListResult`, `parseCommandList()`, `runToyListCommand()`, and `runCommandList()`.
  - Validates the entire token list before execution (rejecting leading/consecutive connectors, trailing `&&`/`||`, and unsupported operators; allowing trailing `;`).
  - Evaluates left-to-right with equal precedence for `&&` and `||`, preserves `$?` across skipped commands, supports `true`, `false`, `status N`, `echo` (with `$?`), and unknown commands (`127`).
- **[TASK.md](file:///d:/codecrafters-shell-cpp/TASK.md)**:
  - Added the Logical Operators and Lists (`&&`, `||`, `;`) task requirements.

### Verification
- Compiled and ran `test_list_runner.cpp` (5 test groups covering `false && echo a || echo b`, `true || echo a && echo b`, `;` + trailing `;`, `status N` / `$?` / `127`, and syntax/unsupported errors) using `g++ -std=c++23 -Wall -Wextra -Werror` — all passed.

---

## 2026-12-12 — Stage: Signals and the Terminal

### Changes Made
- **[src/signals_model.hpp](file:///d:/codecrafters-shell-cpp/src/signals_model.hpp)**:
  - Added `sigmodel::SignalDisposition`, `SignalProcState`, `SignalOutcome`, `SignalProcess`, `forkSignalProcess()`, `execSignalProcess()`, `deliverSignal()`, and `SignalTerminalModel`.
  - Enforces `fork` inheritance (copies dispositions and `pgid`), `exec` reset (`Handler -> Default`, `Ignore` preserved), uncatchable `SIGKILL`/`SIGSTOP`, `SIGCONT` resume/handler behavior, `Pending` queuing on stopped processes, and foreground-group-only terminal signal delivery.
- **[TASK.md](file:///d:/codecrafters-shell-cpp/TASK.md)**:
  - Added the Signals and the Terminal task requirements.

### Verification
- Compiled and ran `test_signals_model.cpp` (4 test groups covering `fork`/`exec` disposition inheritance, foreground vs background `pgid` on Ctrl-C, uncatchable `SIGKILL`/`SIGSTOP`, `Stopped` `Pending` queuing, `SIGCONT`, `SIGCHLD`, and `SIGTSTP`) using `g++ -std=c++23 -Wall -Wextra -Werror` — all passed.

---

## 2026-12-12 — Stage: History Expansion

### Changes Made
- **[src/history.hpp](file:///d:/codecrafters-shell-cpp/src/history.hpp)**:
  - Added `HistoryExpandResult`, `HistoryList` (1-based recording, `clear()`, 5-column right-aligned `printListing()`), `expandQuickSub()`, and `expandHistory()`.
  - Supports `!!`, `!N`, `!-N`, `!$`, `!*`, `!string` (newest-first), and `^old^new`; treats `!` before space/tab/`=`/`(`/EOF as literal; disables expansion inside `'...'` and after `\` while expanding inside `"..."` and preserving quotes.
- **[TASK.md](file:///d:/codecrafters-shell-cpp/TASK.md)**:
  - Added the History Expansion task requirements.

### Verification
- Compiled and ran `test_history.cpp` (5 test groups covering `!ma` / `!make t`, all designators, `'...'` / `\` / `"..."` quoting, `event not found` / `substitution failed`, and `HistoryList` formatting/clearing) using `g++ -std=c++23 -Wall -Wextra -Werror` — all passed.

---

## 2026-12-12 — Stage: Capstone: The Whole Shell

### Changes Made
- **[src/shell_capstone.hpp](file:///d:/codecrafters-shell-cpp/src/shell_capstone.hpp)**:
  - Added `LexedWord`, `RawToken`, `CapstoneResult`, `rawTokenize()`, `expandWordToWords()`, and `WholeShell::runLine()`.
  - Executes the full shell pipeline in order: tokenize -> parameter expansion -> field splitting -> unquoted globbing -> pipeline splitting -> left-to-right redirections -> in-shell execution (`cd`, `exit`, `unset`, `pwd`, `NAME=value` only when alone with no redirections) or `RUN <i>/<n> [args...] in=<..> out=<..> err=<..>` plan lines.
- **[TASK.md](file:///d:/codecrafters-shell-cpp/TASK.md)**:
  - Added the Capstone: The Whole Shell task requirements.

### Verification
- Compiled and ran `test_capstone.cpp` (6 test groups covering `X='a|b'` syntax safety, unquoted vs quoted/escaped globbing, empty unquoted vs `""` survival, assignment space preservation & `unset`, `cd` alone vs in a pipeline, and left-to-right redirection ordering without globbing targets) using `g++ -std=c++23 -Wall -Wextra -Werror` — all passed.

---

## 2026-12-12 — Stage: Job Control (`fg`, `bg`, `jobs`)

### Changes Made
- **[src/jobs.hpp](file:///d:/codecrafters-shell-cpp/src/jobs.hpp)**:
  - Added `JobState`, `Job`, `formatJobLine()`, and `JobTable`.
  - Tracks MRU recency (`+` current, `-` previous, `' '` others) across start, stop (Ctrl-Z), and `fg`/`bg` resume; reuses job IDs while keeping PIDs monotonically increasing.
  - Formats `[id]<marker>  <state padded to 23> <cmd>[ &]`, reports background `Done` / `Exit N` without reporting foreground completions, and handles `%n`, `%%`, `%+`, `%-`, and exact bash error messages.
- **[TASK.md](file:///d:/codecrafters-shell-cpp/TASK.md)**:
  - Added the Job Control (`fg`, `bg`, `jobs`) task requirements.

### Verification
- Compiled and ran `test_jobs.cpp` (4 test groups covering exact line formatting, Ctrl-Z MRU promotion, `bg` / `fg` / already-in-background, background `Done`/`Exit N` vs silent foreground completion, ID reuse vs PID growth, and spec error messages) using `g++ -std=c++23 -Wall -Wextra -Werror` — all passed.

---

## 2026-12-12 — Full Audit Fixes & `src/main.cpp` Integration

### Changes Made
- **[CMakeLists.txt](file:///d:/codecrafters-shell-cpp/CMakeLists.txt)**: Removed unused `readline` link target.
- **[src/main.cpp](file:///d:/codecrafters-shell-cpp/src/main.cpp)**:
  - Removed unused `struct Command`, guarded `std::getenv("HOME")` against `nullptr`, and updated `findExecutable()` to resolve `/` paths directly and skip directories.
  - Integrated `HistoryList`, `expandHistory()`, `rawTokenize()`, `expandWordToWords()`, `expandGlob()`, `parseCommandList()`, `parsePipeline()`, `parseRedirects()`, `collectHereDocs()`, and `builtins.hpp` (`ShellState`, `dispatchBuiltin()`), backed by POSIX `pipe`, `fork`, `dup2`, `open`, `execvp`, `_exit(127)`, and `waitpid`.
- **[src/history.hpp](file:///d:/codecrafters-shell-cpp/src/history.hpp)**: Fixed empty-prefix `!` expansion before delimiters and replaced `splitHistoryWords()` with a quote/escape-aware word splitter.
- **[src/signals_model.hpp](file:///d:/codecrafters-shell-cpp/src/signals_model.hpp)**: Renamed `SIGHUP`..`SIGTSTP` constants to `kSigHup`..`kSigTstp` to avoid `<csignal>`/`<signal.h>` macro collisions, and returned `SignalOutcome::Ignored` for `kSigCont` when `Running` and `Ignore`.
- **[src/shell_capstone.hpp](file:///d:/codecrafters-shell-cpp/src/shell_capstone.hpp)**: Tracked pre-expansion assignment flags on `rawTokens`, split command lists (`&&`, `||`, `;`) before `parsePipeline()`, handled `HereDoc`/`HereDocStrip` in descriptor state, and normalized `.`/`..` in `expandGlobForShell()`.
- **[src/heredoc.hpp](file:///d:/codecrafters-shell-cpp/src/heredoc.hpp)**, **[src/cmdsub.hpp](file:///d:/codecrafters-shell-cpp/src/cmdsub.hpp)**, **[src/glob.hpp](file:///d:/codecrafters-shell-cpp/src/glob.hpp)**, **[src/jobs.hpp](file:///d:/codecrafters-shell-cpp/src/jobs.hpp)**, **[src/process_model.hpp](file:///d:/codecrafters-shell-cpp/src/process_model.hpp)**, **[src/builtins.hpp](file:///d:/codecrafters-shell-cpp/src/builtins.hpp)**, **[src/redirect_applier.hpp](file:///d:/codecrafters-shell-cpp/src/redirect_applier.hpp)**: Fixed CRLF heredoc handling, double-quote `\` & unclosed-quote errors in `cmdsub`, trailing `/` in `glob`, `JobState::Done` rejection in `bg`/`fg`, fatal signal coverage in `ProcessTable::kill`, empty `home`/`+N` in `builtins`, and `HereDoc`/`HereDocStrip` in `applyRedirects()`.
- Deleted stray `src/main.exe`.

### Verification
- All 15 `src/*.hpp` header test suites compiled and passed with `g++ -std=c++23 -Wall -Wextra -Werror` (exit `0`).

---

## 2026-12-13 — Feature 1: Real POSIX Command Substitution (`$(...)` and `` `...` ``)

### Changes Made
- **[src/shell_capstone.hpp](file:///d:/codecrafters-shell-cpp/src/shell_capstone.hpp)**:
  - Included `cmdsub.hpp`; added `findMatchingBacktick()`, `unescapeBacktickContent()`, and `runCmdSub()`.
  - Updated `rawTokenize()` to preserve `$(...)` and `` `...` `` inside outer `Word` tokens (both unquoted and inside `"..."`) and report unterminated substitutions.
  - Extended `expandWordToWords()` with an optional `CommandRunner` callback (`nullptr` default) supporting `$(...)` and `` `...` `` with trailing-newline stripping, quote preservation in `"..."`, and field splitting + globbing when unquoted.
- **[src/main.cpp](file:///d:/codecrafters-shell-cpp/src/main.cpp)**:
  - Extracted `executeCommandString()`, added `runPosixCommandSubstitution()` via `pipe()`, `fork()`, `dup2()`, `EINTR`-safe `read()`, and `waitpid()`, and wired `CommandRunner` into `expandWordToWords()` and `expandHereDocBody()`.
  - Updated `$?` for pure assignment / empty command substitutions (`X=$(false)`).
- **[TASK.md](file:///d:/codecrafters-shell-cpp/TASK.md)**: Added and completed Feature 1 requirements.

### Verification
- Built `./build/shell` cleanly with CMake in WSL (`[100%] Built target shell`).
- Ran end-to-end `./build/shell` tests in WSL for `$(echo hi)`, nested `$(echo $(printf "a\nb\n\n"))`, piped `$(echo a | wc -c)`, backticks `` `echo backtick` ``, `X=$(false); echo $?`, and `$(echo hd)` inside a heredoc — all matched expected output.
- All 15 header test suites compiled and passed with `g++ -std=c++23 -Wall -Wextra -Werror`.

---

## 2026-12-13 — Feature 2: `export`, `env`, and Per-Command Prefix Assignments

### Changes Made
- **[src/main.cpp](file:///d:/codecrafters-shell-cpp/src/main.cpp)**:
  - Added `"export"` to `builtinSet()` and initialized `exportedVars` from `environ` plus `HOME` and `PWD`.
  - Updated `runShellBuiltin()` so standalone assignments sync exported variables via `setenv`, `unset` removes from `vars`, `exportedVars`, and `unsetenv`, `export` supports listing (`export` / `-p`), `-n` unexporting, and identifier validation, and `cd` marks `OLDPWD` exported.
  - Updated `executePipelineItem()` to extract leading pre-expansion `NAME=value` prefix assignments (`FOO=bar cmd`), isolate commands with prefix assignments into forked children, and apply `setenv` (plus child `pathEnv` refresh for `PATH=...`) inside the child without leaking to the parent shell.
- **[TASK.md](file:///d:/codecrafters-shell-cpp/TASK.md)**: Added and completed Feature 2 requirements.

### Verification
- Built `./build/shell` cleanly with CMake in WSL (`[100%] Built target shell`).
- Ran end-to-end `./build/shell` tests in WSL for unexported vs `export` variables, updating exported vars, `export -n`, `PREF=scoped /usr/bin/env` isolation, invalid `export 1BAD=x` status `1`, `unset`, plus all Part 1 command-substitution regressions — all passed.

---

## 2026-12-13 — Feature 3: Real POSIX Job Control (`&`, `jobs`, `fg`, `bg`, Process Groups & Signals)

### Changes Made
- **[src/pipeline.hpp](file:///d:/codecrafters-shell-cpp/src/pipeline.hpp)**: Added `TokenKind::Background` (`&`).
- **[src/shell_capstone.hpp](file:///d:/codecrafters-shell-cpp/src/shell_capstone.hpp)**: Updated `rawTokenize()` to emit `TokenKind::Background` for `&`, and updated `WholeShell::runLine()` to split cleanly on `&`.
- **[src/jobs.hpp](file:///d:/codecrafters-shell-cpp/src/jobs.hpp)**: Extended `Job` with `pgid` and `pids`, added optional `realPid` to `startBackground()`/`startForeground()`, and added `markStopped()`, `findByPid()`, `updateJobState()`, and `mutableJobs()`.
- **[src/main.cpp](file:///d:/codecrafters-shell-cpp/src/main.cpp)**:
  - Added `RuntimeContext`, interactive TTY detection (`isatty`), shell process-group setup (`setpgid`, `tcsetpgrp`), and `SIG_IGN` on interactive job-control signals (`SIGINT`, `SIGQUIT`, `SIGTSTP`, `SIGTTIN`, `SIGTTOU`) with `SIG_DFL` restoration in children.
  - Wired `&` background execution (`[id] pgid`), `waitForegroundJob()` (`WUNTRACED` + `tcsetpgrp` restore), `reapBackgroundJobs()` (`WNOHANG | WUNTRACED | WCONTINUED` + `Done`/`Exit N` reporting before prompts), and `jobs`, `fg`, `bg` built-ins (`kill(-pgid, SIGCONT)`).
- **[TASK.md](file:///d:/codecrafters-shell-cpp/TASK.md)**: Added and completed Feature 3 requirements.

### Verification
- Built `./build/shell` cleanly with CMake in WSL (`[100%] Built target shell`).
- Ran end-to-end `./build/shell` tests in WSL for `sleep 0.2 &`, `jobs` (`Running` -> `Done`), `fg %1`, `false &` (`Exit 1`), and `fg %99` error handling — all matched expected output.
- All 15 header test suites compiled and passed with `g++ -std=c++23 -Wall -Wextra -Werror`.

---

## 2026-12-13 — Feature 4: Performance & Efficiency Optimizations

### Changes Made
- **[src/main.cpp](file:///d:/codecrafters-shell-cpp/src/main.cpp)**:
  - Added `PATH` executable hash cache (`cmdHash`, `cachedPathEnv`, `syncHashCache()`, `resolveCommandCached()`) and the `hash [-r] [name...]` built-in; rewrote `findExecutable()` to scan `:` slices via `std::string_view` without `std::stringstream`.
  - Replaced `std::set` + full-tree scanning in `expandGlobForFilesystem()` with component-filtered `directory_iterator` traversal using `matchComponent()`.
  - Updated `applyChildRedirections()` to write small heredocs (`<= 4096` bytes) directly into `hdPipe[1]` without `fork()`.
  - Replaced `std::to_string`/`std::stoul` token-index conversions in `executeCommandString()` with direct `ListSlice` index ranges.
  - Removed `std::unitbuf` from `std::cout`/`std::cerr`, flushing explicitly before prompts, `fork()`, and `_exit()`.
- **[TASK.md](file:///d:/codecrafters-shell-cpp/TASK.md)**: Added and completed Feature 4 requirements.

### Verification
- Built `./build/shell` cleanly with CMake in WSL (`[100%] Built target shell`).
- Ran end-to-end `./build/shell` tests in WSL for `hash`, `hash -r`, globbing (`echo src/*.hpp | wc -w` -> `15`, `missing_*.xyz`), small & 6000-byte heredocs, and `&&`/`||` command lists — all passed.

---

## 2026-12-13 — Feature 5: Subshells, Command Groups, `alias`, `source`, `eval`, and `exec`

### Changes Made
- **[src/pipeline.hpp](file:///d:/codecrafters-shell-cpp/src/pipeline.hpp)**: Added `TokenKind::LParen` and `TokenKind::RParen`.
- **[src/shell_capstone.hpp](file:///d:/codecrafters-shell-cpp/src/shell_capstone.hpp)**: Updated `isCapstoneOpStart()` and `rawTokenize()` to emit `LParen`/`RParen` outside quotes and outside `$(...)`.
- **[src/main.cpp](file:///d:/codecrafters-shell-cpp/src/main.cpp)**:
  - Refactored `executeCommandString()` / `executeRawTokens()` to split `;`, `&`, `&&`, `||`, and `|` only at `parenDepth == 0 && braceDepth == 0`.
  - Implemented `( ... )` subshells (always forked, isolated cwd/vars, trailing redirections) and `{ ...; }` command groups (in-shell with saved/restored fds when alone, forked in pipelines).
  - Added `alias` / `unalias` with cycle-guarded `expandAliasesInStage()`, `source` / `.`, `eval`, and `exec` (permanent redirections or process replacement).
- **[TASK.md](file:///d:/codecrafters-shell-cpp/TASK.md)**: Added and completed Feature 5 requirements.

### Verification
- Built `./build/shell` cleanly with CMake in WSL (`[100%] Built target shell`).
- Ran end-to-end `./build/shell` tests in WSL for `( cd /tmp; ... )` isolation, `( ... ) | wc -l`, `{ ...; } > file`, `{ G_VAR=...; }` in-shell mutation, `alias`/`unalias`, `source`, `eval`, and `exec` redirection + command replacement — all passed.
- All 15 header test suites compiled and passed with `g++ -std=c++23 -Wall -Wextra -Werror`.

---

## 2026-12-13 — Feature 6: Arithmetic, Brace & Tilde Expansion, Special Parameters, and Extra Built-ins

### Changes Made
- **[src/arithmetic.hpp](file:///d:/codecrafters-shell-cpp/src/arithmetic.hpp)**: Added recursive-descent integer evaluator `evalArithmetic()` (`$(( ... ))`, operators, `?:`, assignments, `++`/`--`, hex/octal, div/mod-by-0 errors).
- **[src/braces.hpp](file:///d:/codecrafters-shell-cpp/src/braces.hpp)**: Added `expandBraces()` for nested `{a,b,c}`, `{start..end[..step]}`, zero-padded numeric and char ranges while preserving quotes and `${...}`/`$(...)`/`$((...))`.
- **[src/shell_capstone.hpp](file:///d:/codecrafters-shell-cpp/src/shell_capstone.hpp)**: Added unquoted `~`/`~/` tilde expansion and `$((...))` arithmetic evaluation inside `rawTokenize()` and `expandWordToWords()`.
- **[src/main.cpp](file:///d:/codecrafters-shell-cpp/src/main.cpp)**:
  - Wired `expandBraces()` and `expandSpecialParams()` (`$$`, `$#`, `$0`, `$1`..`$9`, `${N}`, `$*`, `$@`/`"$@"`).
  - Added `true`, `false`, `shift`, `test`/`[`, `read [-r] [-p]`, `trap` (with one-shot `EXIT` trap cleanup), `kill`, and `wait`, plus parent-shell fd save/restore for single redirected built-ins like `read A B <<EOF`.
- **[TASK.md](file:///d:/codecrafters-shell-cpp/TASK.md)**: Added and completed Feature 6 requirements.

### Verification
- Built `./build/shell` cleanly with CMake in WSL (`[100%] Built target shell`).
- Ran end-to-end `./build/shell` tests in WSL for `$((...))` + div-by-0, `{a,b}_{01..03}`, `~`, `test`/`[`, `read <<EOF`, `wait`, `trap EXIT`, `$#`/`$1`/`"$@"`/`shift` — all passed.
- All 17 header test suites compiled and passed with `g++ -std=c++23 -Wall -Wextra -Werror`.

---

## 2026-12-13 — Feature 7: Control Flow (`if`/`while`/`until`/`for`/`case`) and Shell Functions

### Changes Made
- **[src/control_flow.hpp](file:///d:/codecrafters-shell-cpp/src/control_flow.hpp)**: Added `tokenizeScript()`, `isCompoundBlockComplete()`, `parseIfBlock()`, `parseWhileUntilBlock()`, `parseForBlock()`, `parseCaseBlock()`, and `parseFunctionDef()`.
- **[src/main.cpp](file:///d:/codecrafters-shell-cpp/src/main.cpp)**:
  - Wired multiline compound accumulation (`isCompoundBlockComplete`) in `main()` and `source`/`.` plus `tokenizeScript()` in `executeCommandString()`.
  - Added compound-depth tracking in `executeRawTokens()` and `executePipelineItem()` (allowing `RParen` inside `case` arms), and implemented `if`/`elif`/`else`/`fi`, `while`/`until`, `for`/`in` (and `$@`), `case`/`esac` (testing all `|` alternatives), function definitions/calls with `local` variable scoping, `return`, `break`, and `continue`.
- **[TASK.md](file:///d:/codecrafters-shell-cpp/TASK.md)**: Added and completed Feature 7 requirements.

### Verification
- Built `./build/shell` cleanly with CMake in WSL (`[100%] Built target shell`).
- Ran end-to-end `./build/shell` tests in WSL for `if`/`elif`/`else`/`fi`, `while`/`continue`, `for`/`break`, `case` with `*.cpp|*.h)` / `.*)` / `*)`, functions with `local` + `return 42`, and `for ... | wc -l` — all passed.
- All 18 header test suites compiled and passed with `g++ -std=c++23 -Wall -Wextra -Werror`.

---

## 2026-12-13 — Feature 8: Interactive Terminal UX, Tab Completion, Persistence, and CLI Modes

### Changes Made
- **[src/history.hpp](file:///d:/codecrafters-shell-cpp/src/history.hpp)**: Added `loadFromFile()`, `saveToFile()`, and `trim()` to `HistoryList`.
- **[src/completion.hpp](file:///d:/codecrafters-shell-cpp/src/completion.hpp)**: Added self-contained `longestCommonPrefix()`, `collectCompletions()`, and `formatPrompt()` (`\u`, `\h`, `\w`, `\W`, `\$`, `\?`, `\\`, `\[`/`\]`).
- **[src/main.cpp](file:///d:/codecrafters-shell-cpp/src/main.cpp)**:
  - Added CLI `-c` and script-file execution modes with `$0` and positional args.
  - Added interactive startup/shutdown `HISTFILE`/`HISTSIZE` persistence, `~/.myshrc` sourcing, and `PS1` formatting (preserving `"$ "` + `std::getline` when non-interactive).
  - Implemented RAII raw `termios` line editor (`readInteractiveLine()`) with arrow/Home/End/Ctrl-A/E/K/U/W/L/D/C, Up/Down history, Ctrl-R reverse search, and Tab completion.
- **[TASK.md](file:///d:/codecrafters-shell-cpp/TASK.md)**: Added and completed Feature 8 requirements.

### Verification
- Built `./build/shell` cleanly with CMake in WSL (`[100%] Built target shell`).
- Verified `-c` mode (`cli_c:myname:arg1:2`), script file mode (`script:...:hello:42`), and real Linux PTY raw `termios` Tab completion + `PS1` + `HISTFILE` persistence in WSL.

---

## Checkpoint (2026-12-13)
- **Completed & Committed on `main`**: Features 1 through 8 (`$(...)`, `export`/prefix assignments, POSIX job control & signals, performance optimizations, subshells/groups/`alias`/`source`/`eval`/`exec`, arithmetic/braces/tilde/special params/`test`/`read`/`trap`/`kill`/`wait`, control flow & functions, and `termios`/completion/`HISTFILE`/`PS1`/`-c`/script modes).
- **Next Up**: Feature 9 — Automated CTest integration test suite (`tests/`), `CMakePresets.json` (Debug+ASan+UBSan / Release), and GitHub Actions Linux CI (`.github/workflows/ci.yml`), followed by `git push origin main`.

---

## 2026-12-13 — Feature 9: Automated CTest Integration Suite, `CMakePresets.json`, and GitHub Actions CI

### Changes Made
- **[tests/header_tests.cpp](file:///d:/codecrafters-shell-cpp/tests/header_tests.cpp)**: Added comprehensive unit tests for all 19 `src/*.hpp` headers (including `<csignal>`/`<iostream>` macro safety, `HistoryList` file persistence, `collectCompletions()`, and `formatPrompt()`).
- **[tests/shell_integration.py](file:///d:/codecrafters-shell-cpp/tests/shell_integration.py)**: Added end-to-end Python 3 integration tests over stdin/pipes and Linux `pty.openpty()` covering Features 1–8.
- **[CMakeLists.txt](file:///d:/codecrafters-shell-cpp/CMakeLists.txt)**: Enabled `enable_testing()` and registered `HeaderUnitTests` and `ShellIntegrationTests` CTest targets.
- **[CMakePresets.json](file:///d:/codecrafters-shell-cpp/CMakePresets.json)**: Added `linux-debug-asan` (Debug + ASan/UBSan) and `linux-release` configure/build/test presets.
- **[.github/workflows/ci.yml](file:///d:/codecrafters-shell-cpp/.github/workflows/ci.yml)**: Added Ubuntu CI workflow building and running `ctest` on both `linux-debug-asan` and `linux-release` presets.
- **[TASK.md](file:///d:/codecrafters-shell-cpp/TASK.md)**: Added and completed Feature 9 requirements.

### Verification
- Ran `cmake -B build -S . && cmake --build ./build && ctest --test-dir ./build --output-on-failure` in WSL: `2/2` (`HeaderUnitTests`, `ShellIntegrationTests`) passed (`0.85s`).
- Ran `cmake --preset linux-debug-asan && cmake --build --preset linux-debug-asan && ctest --preset linux-debug-asan` in WSL: `2/2` (`HeaderUnitTests`, `ShellIntegrationTests`) passed under ASan + UBSan with zero leaks or sanitizer errors (`2.17s`).

---

## Checkpoint (2026-12-13 — Complete)
- **Completed & Committed on `main`**: All 9 features from `FEATURE.md` (Features 1–9) are implemented, verified under CTest + ASan/UBSan in WSL, and committed locally on `main` (ready for `git push origin main`).

---

## 2026-12-13 — Feature 10: FTXUI Terminal UI (`shell_tui`)

### Changes Made
- **[src/vt_buffer.hpp](file:///d:/codecrafters-shell-cpp/src/vt_buffer.hpp)**: Added pure C++23 `VtBuffer` (SGR 16/256/RGB colors, bold/dim/underline/reverse, cursor positioning, line/screen erase, OSC stripping, resize, and scrollback).
- **[src/tui_state.hpp](file:///d:/codecrafters-shell-cpp/src/tui_state.hpp)**: Added `TuiSnapshot`, `encodeTuiSnapshot()`, and `decodeTuiSnapshot()` JSON telemetry serializer/parser.
- **[src/main.cpp](file:///d:/codecrafters-shell-cpp/src/main.cpp)**: Added optional `--status-fd <N>` (`FD_CLOEXEC`) telemetry output emitting live `pwd`, `status`, `jobs`, `history`, `vars`, `aliases`, and `functions` before each prompt and on exit.
- **[tui/main.cpp](file:///d:/codecrafters-shell-cpp/tui/main.cpp)**: Built `shell_tui` using FTXUI + `forkpty()` with live resize (`TIOCSWINSZ`), scrollback (`PgUp`/`PgDn`), `Ctrl-B`/`F2` collapsible sidebar (`Jobs`, `History`, `Vars`, `Aliases` tabs via `F3` or mouse), and `screen.ExitLoopClosure()` clean exit.
- **[CMakeLists.txt](file:///d:/codecrafters-shell-cpp/CMakeLists.txt)** & **[.github/workflows/ci.yml](file:///d:/codecrafters-shell-cpp/.github/workflows/ci.yml)**: Added `BUILD_TUI` option with `find_package(ftxui)` + `FetchContent` (`v5.0.0`) fallback and `libftxui-dev` in CI.
- **[tests/header_tests.cpp](file:///d:/codecrafters-shell-cpp/tests/header_tests.cpp)** & **[tests/shell_integration.py](file:///d:/codecrafters-shell-cpp/tests/shell_integration.py)**: Added `testVtBuffer()`, `testTuiState()` (21 header suites), `test_status_fd_telemetry()`, and `test_shell_tui_pty_smoke()`.

### Verification
- Built `shell`, `shell_tui`, and `header_tests` cleanly in WSL via CMake (`[100%] Built target shell_tui`, `[100%] Built target header_tests`).
- Ran `ctest --test-dir ./build --output-on-failure` in WSL: **2/2 passed** (`HeaderUnitTests` + `ShellIntegrationTests`).

---

## 2026-12-13 — Feature 11: Directory Tree Viewer (`tree` + TUI `Files` Tab) & `ll` Command

### Changes Made
- **[src/tree.hpp](file:///d:/codecrafters-shell-cpp/src/tree.hpp)**: Added self-contained `TreeOptions`, `TreeLine`, `TreeResult`, `buildDirectoryTree()`, and `formatDirectoryTree()` (`maxDepth`, `showHidden`, `dirsOnly`, `asciiOnly`, `maxEntries` truncation, dir-first sorting).
- **[src/main.cpp](file:///d:/codecrafters-shell-cpp/src/main.cpp)**: Added `tree` built-in (`-a`, `-d`, `--ascii`, `-L <depth>`, optional path) and initialized default alias `ll='ls -ll'`.
- **[tui/main.cpp](file:///d:/codecrafters-shell-cpp/tui/main.cpp)**: Added live **Files** tab (`{"Jobs", "Files", "History", "Vars", "Aliases"}`) rendering the `$PWD` directory tree with `F5` refresh and automatic updates on directory changes.
- **[tests/header_tests.cpp](file:///d:/codecrafters-shell-cpp/tests/header_tests.cpp)** & **[tests/shell_integration.py](file:///d:/codecrafters-shell-cpp/tests/shell_integration.py)**: Added `testTree()` (22 header suites), `test_tree_and_default_ll()`, and TUI `F3` `Files` tab PTY smoke check.

### Verification
- Built `shell`, `shell_tui`, and `header_tests` cleanly in WSL for both default and `linux-debug-asan` (ASan + UBSan) presets.
- Ran `ctest --test-dir ./build --output-on-failure` (**2/2 passed**, `2.32s`) and `ctest --preset linux-debug-asan` (**2/2 passed**, `4.02s`).

---

## 2026-12-13 — Feature 12: High-Efficiency, Colorized & Feature-Rich `tree` Viewer

### Changes Made
- **[src/tree.hpp](file:///d:/codecrafters-shell-cpp/src/tree.hpp)**:
  - Rewrote directory walker with stack-allocated `prefixBuf`/`relPathBuf` (avoiding per-node ancestor string reallocations) and lazy `file_size()` stat lookups (skipped unless `showSize` or `TreeSortMode::Size` is active).
  - Added `formatHumanSize()`, pipe-separated glob filters (`-P` include / `-I` ignore via `matchComponent`), `--prune` empty-directory removal, `-S` size sorting, `-r` reverse sorting, `-f` full relative paths, symlink target resolution (`-> target`), executable permission detection, and ANSI `--color` output via `renderTreeOutput()`.
- **[src/main.cpp](file:///d:/codecrafters-shell-cpp/src/main.cpp)**: Extended `tree` built-in with `-a`, `-d`, `-s`, `-h`, `-f`, `-S`, `-r`, `--prune`, `--ascii`, `--color`, `--no-color`, `-L <depth>`, `-P <pat>`, and `-I <pat>` (auto-enabling ANSI colors only when writing to a TTY and `NO_COLOR` is unset).
- **[tui/main.cpp](file:///d:/codecrafters-shell-cpp/tui/main.cpp)**: Upgraded the `Files` sidebar tab with clickable toolbar controls (`..`, `Dot-/Dot+`, `Clean/All`, `Name/Size`, `L1..L5`, `R`), colorized category badges (`[D]`, `->`, `*`, extension colors), right-aligned human sizes/symlink targets, and mouse click navigation (`cd` on dirs, quoted path insertion on files).
- **[tests/header_tests.cpp](file:///d:/codecrafters-shell-cpp/tests/header_tests.cpp)** & **[tests/shell_integration.py](file:///d:/codecrafters-shell-cpp/tests/shell_integration.py)**: Added assertions for `formatHumanSize()`, `-sh`, `-P`, `-I`, `--prune`, `-S`, `-f`, and `--color`.

### Verification
- Verified `src/tree.hpp` standalone compilation with `g++ -std=c++23 -Wall -Wextra -Werror`.
- Built `shell`, `shell_tui`, and `header_tests` cleanly in WSL for both default and `linux-debug-asan` (ASan + UBSan) presets.
- Ran `ctest --test-dir ./build --output-on-failure` (**2/2 passed**: `HeaderUnitTests` `0.02s`, `ShellIntegrationTests` `2.16s`) and `ctest --preset linux-debug-asan` (**2/2 passed**: `HeaderUnitTests` `0.20s`, `ShellIntegrationTests` `3.78s`).
