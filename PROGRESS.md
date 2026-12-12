# Progress Log

## 2026-12-12 — Stage: Backslash Escaping Outside Quotes (`yt5`)

### Changes Made
- **[src/main.cpp](file:///d:/codecrafters-shell-cpp/src/main.cpp#L65-L96)**:
  - Replaced the range-based `for (char c : command)` tokenizer loop with an indexed loop (`for (size_t i = 0; i < command.size(); ++i)`).
  - Added unquoted backslash handling before quote/space checks: when `c == '\\' && !inSingle && !inDouble` and `i + 1 < command.size()`, the next character `command[++i]` is appended literally to `current_argument` and the backslash is dropped.
- **[TASK.md](file:///d:/codecrafters-shell-cpp/TASK.md)**:
  - Created task specification and test cases for Stage `yt5`.

### Verification
- Not compiled/executed locally in this Windows sandbox (`src/main.cpp` requires POSIX headers `<sys/wait.h>` and `<unistd.h>`, and `wsl.exe` returned `Wsl/E_ACCESSDENIED` in the sandbox).
- Ready to verify with `./your_program.sh` (in WSL/Linux) or `codecrafters submit`.
