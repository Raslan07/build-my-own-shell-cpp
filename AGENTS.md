# posix-shell-cpp

## Stack

- **Language / Runtime**: C++23 (`CMAKE_CXX_STANDARD 23`), targeting POSIX environments (Linux, macOS, WSL)
- **Build system**: CMake (`>= 3.13`) with `file(GLOB_RECURSE SOURCE_FILES src/*.cpp src/*.hpp)`
- **Key dependencies**: POSIX system headers (`<unistd.h>`, `<sys/wait.h>`, `<fcntl.h>`) and standard library only (`vcpkg.json` has no external dependencies)
- **Package manager**: vcpkg manifest mode (`vcpkg.json`)

## Build approach

`<TBD, set by /scope>`

## Commands

```bash
# Configure and build (inside WSL or Linux)
cmake -B build -S .
cmake --build ./build

# Run the shell
./build/shell

# Compile check any standalone header on Windows or Linux
g++ -std=c++23 -Wall -Wextra -Werror -fsyntax-only -Isrc src/pipeline.hpp
```

## Specs

Stored in `docs/specs/`. Format: `docs/specs/NNNN-title.md`.

## Rules

- Keep `src/*.hpp` headers self contained and compilable independently with `-std=c++23 -Wall -Wextra -Werror` (no POSIX headers inside standalone parser/model headers so they test cleanly on Windows too).
- Detect variable assignments (`NAME=value`) and redirection targets on pre expansion raw tokens, never on post expansion strings.
- Guard `std::getenv` results against `nullptr` before constructing `std::string`, and skip directories in `findExecutable`.
- Use `_exit(127)` in forked children after `execvp` failure so parent stdio buffers are not flushed twice.
- Do not commit compiled binaries (such as `src/main.exe`) or `build/` outputs.
- Update `TASK.md` and `PROGRESS.md` as features are added.

## Context files

<!-- Nested AGENTS.md files are listed here as they are created -->

_Drafted by /audit from the repo, worth a quick human pass. Edit freely: once a line stops matching this draft, later runs treat it as curated and will flag rather than overwrite it._
