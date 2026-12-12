# Tasks

## Stage: Backslash Escaping Outside Quotes (`yt5`)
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
