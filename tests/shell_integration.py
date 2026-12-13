#!/usr/bin/env python3
import fcntl
import json
import os
import pty
import select
import struct
import subprocess
import sys
import tempfile
import termios
import time
from pathlib import Path


def run_shell(shell_bin: str, script: str, env_extra: dict | None = None, cwd: str | None = None) -> subprocess.CompletedProcess:
    env = os.environ.copy()
    if env_extra:
        env.update(env_extra)
    return subprocess.run(
        [shell_bin],
        input=script,
        text=True,
        capture_output=True,
        env=env,
        cwd=cwd,
        timeout=15,
    )


def run_cli(shell_bin: str, args: list[str], env_extra: dict | None = None, cwd: str | None = None) -> subprocess.CompletedProcess:
    env = os.environ.copy()
    if env_extra:
        env.update(env_extra)
    return subprocess.run(
        [shell_bin, *args],
        text=True,
        capture_output=True,
        env=env,
        cwd=cwd,
        timeout=15,
    )


def strip_prompts(stdout: str) -> str:
    lines = []
    for line in stdout.splitlines():
        while line.startswith("$ ") or line.startswith("> "):
            line = line[2:]
        if line in ("$", ">"):
            continue
        lines.append(line)
    return "\n".join(lines)


def test_quoting_pipelines_redirections_heredocs(shell_bin: str, tmp: Path) -> None:
    out_file = tmp / "redir.txt"
    err_file = tmp / "err.txt"
    script = (
        f"echo 'a  b' \"c\\\"d\" e\\ f\n"
        f"printf '3\\n1\\n2\\n' | sort | tr '\\n' ',' ; echo ''\n"
        f"echo first > {out_file}\n"
        f"echo second >> {out_file}\n"
        f"cat < {out_file}\n"
        f"sh -c 'echo out; echo err >&2' > {err_file} 2>&1\n"
        f"cat {err_file}\n"
        "cat <<EOF\n"
        "hello $(echo world)\n"
        "EOF\n"
        "cat <<-'END'\n"
        "\t\tindented $(echo no)\n"
        "\tEND\n"
        "exit 0\n"
    )
    res = run_shell(shell_bin, script)
    assert res.returncode == 0, res.stderr
    cleaned = strip_prompts(res.stdout)
    assert "a  b c\"d e f" in cleaned
    assert "1,2,3," in cleaned
    assert "first\nsecond" in cleaned
    assert "out\nerr" in cleaned
    assert "hello world" in cleaned
    assert "indented $(echo no)" in cleaned


def test_cmdsub_and_env(shell_bin: str) -> None:
    script = (
        "echo $(echo nested $(echo ok))\n"
        "echo `echo backtick_ok`\n"
        "export MY_EXP=abc\n"
        "sh -c 'echo exp=$MY_EXP'\n"
        "export -n MY_EXP\n"
        "sh -c 'echo unexp=${MY_EXP:-gone}'\n"
        "export TEMP_VAR=keep\n"
        "unset TEMP_VAR\n"
        "sh -c 'echo unset=${TEMP_VAR:-gone}'\n"
        "FOO=prefixed sh -c 'echo pfx=$FOO'\n"
        "echo after=${FOO:-none}\n"
        "exit 0\n"
    )
    res = run_shell(shell_bin, script)
    assert res.returncode == 0, res.stderr
    cleaned = strip_prompts(res.stdout)
    assert "nested ok" in cleaned
    assert "backtick_ok" in cleaned
    assert "exp=abc" in cleaned
    assert "unexp=gone" in cleaned
    assert "unset=gone" in cleaned
    assert "pfx=prefixed" in cleaned
    assert "after=none" in cleaned


def test_jobs_hash_glob(shell_bin: str, tmp: Path) -> None:
    (tmp / "alpha.hpp").write_text("// a\n")
    (tmp / "beta.hpp").write_text("// b\n")
    script = (
        "sleep 0.1 &\n"
        "jobs\n"
        "wait\n"
        "sh -c 'exit 7' &\n"
        "wait\n"
        "jobs\n"
        "hash echo\n"
        "hash -r\n"
        "hash\n"
        f"echo {tmp}/*.hpp\n"
        "exit 0\n"
    )
    res = run_shell(shell_bin, script)
    assert res.returncode == 0, res.stderr
    cleaned = strip_prompts(res.stdout)
    assert "[1]" in cleaned
    assert "Exit 7" in cleaned
    assert "hash: hash table empty" in cleaned
    assert f"{tmp}/alpha.hpp {tmp}/beta.hpp" in cleaned


def test_subshells_groups_aliases_source_eval_exec(shell_bin: str, tmp: Path) -> None:
    src_file = tmp / "sourced.sh"
    src_file.write_text("SOURCED_VAR=from_source\n")
    script = (
        "X=outer\n"
        "( X=inner; echo sub=$X )\n"
        "echo after_sub=$X\n"
        "{ Y=group; echo grp=$Y; }\n"
        "echo after_grp=$Y\n"
        "alias greet='echo hello'\n"
        "greet world\n"
        "unalias greet\n"
        f". {src_file}\n"
        "echo $SOURCED_VAR\n"
        "eval 'echo eval_ok'\n"
        "exec sh -c 'echo exec_ok; exit 9'\n"
    )
    res = run_shell(shell_bin, script)
    assert res.returncode == 9, f"expected 9, got {res.returncode}: {res.stderr}"
    cleaned = strip_prompts(res.stdout)
    assert "sub=inner" in cleaned
    assert "after_sub=outer" in cleaned
    assert "grp=group" in cleaned
    assert "after_grp=group" in cleaned
    assert "hello world" in cleaned
    assert "from_source" in cleaned
    assert "eval_ok" in cleaned
    assert "exec_ok" in cleaned


def test_arith_braces_tilde_test_read_trap_cli(shell_bin: str, tmp: Path) -> None:
    script_file = tmp / "args.sh"
    script_file.write_text(
        "echo count=$# first=$1\n"
        "shift\n"
        "echo rest=$#\n"
        "for a in \"$@\"; do echo arg=$a; done\n"
    )
    res_c = run_cli(shell_bin, ["-c", "echo c_arg=$1 count=$#", "mysh", "one", "two"])
    assert res_c.returncode == 0
    assert "c_arg=one count=2" in res_c.stdout

    res_f = run_cli(shell_bin, [str(script_file), "p1", "p2", "p3"])
    assert res_f.returncode == 0
    assert "count=3 first=p1" in res_f.stdout
    assert "rest=2" in res_f.stdout
    assert "arg=p2\narg=p3" in res_f.stdout

    script = (
        "x=4; echo $((x += 3, x * 2))\n"
        "echo $((1 / 0))\n"
        "echo div_err=$?\n"
        "echo {a,b}_{01..03}\n"
        "echo ~\n"
        "if [ 5 -gt 3 ] && test -d .; then echo test_ok; fi\n"
        "read A B <<EOF\n"
        "hello world\n"
        "EOF\n"
        "echo read=$A/$B\n"
        "trap 'echo exit_trap_ran' EXIT\n"
        "exit 0\n"
    )
    res = run_shell(shell_bin, script, env_extra={"HOME": str(tmp)})
    assert res.returncode == 0, res.stderr
    cleaned = strip_prompts(res.stdout)
    assert "14" in cleaned
    assert "div_err=" in cleaned and "div_err=0" not in cleaned
    assert "a_01 a_02 a_03 b_01 b_02 b_03" in cleaned
    assert str(tmp) in cleaned
    assert "test_ok" in cleaned
    assert "read=hello/world" in cleaned
    assert "exit_trap_ran" in cleaned


def test_control_flow_and_functions(shell_bin: str) -> None:
    script = (
        "if false; then echo no; elif true; then echo elif_ok; else echo no2; fi\n"
        "i=0\n"
        "while [ $i -lt 3 ]; do\n"
        "  i=$((i + 1))\n"
        "  if [ $i -eq 2 ]; then continue; fi\n"
        "  echo w=$i\n"
        "done\n"
        "for X in foo.cpp .hidden bar.h; do\n"
        "  case $X in\n"
        "    *.cpp|*.h) echo src=$X;;\n"
        "    *) echo other=$X; break;;\n"
        "  esac\n"
        "done\n"
        "G=global\n"
        "fn() {\n"
        "  local G=local_val\n"
        "  echo in_fn=$G:$1\n"
        "  return 5\n"
        "}\n"
        "fn arg1\n"
        "echo fn_rc=$? after_fn=$G\n"
        "exit 0\n"
    )
    res = run_shell(shell_bin, script)
    assert res.returncode == 0, res.stderr
    cleaned = strip_prompts(res.stdout)
    assert "elif_ok" in cleaned
    assert "w=1\nw=3" in cleaned and "w=2" not in cleaned
    assert "src=foo.cpp" in cleaned
    assert "other=.hidden" in cleaned
    assert "src=bar.h" not in cleaned
    assert "in_fn=local_val:arg1" in cleaned
    assert "fn_rc=5 after_fn=global" in cleaned


def test_pty_tab_ps1_histfile(shell_bin: str, tmp: Path) -> None:
    hist_file = tmp / "pty_hist.txt"
    master_fd, slave_fd = pty.openpty()
    env = os.environ.copy()
    env["HOME"] = str(tmp)
    env["HISTFILE"] = str(hist_file)
    env["PS1"] = "MYSH:\\W\\$ "
    env["PATH"] = "/usr/bin:/bin"

    proc = subprocess.Popen(
        [shell_bin],
        stdin=slave_fd,
        stdout=slave_fd,
        stderr=slave_fd,
        env=env,
        cwd=str(tmp),
        close_fds=True,
    )
    os.close(slave_fd)

    output = bytearray()
    try:
        time.sleep(0.15)
        os.write(master_fd, b"ec\tho pty_tab\r")
        time.sleep(0.15)
        os.write(master_fd, b"exit 0\r")

        deadline = time.time() + 5.0
        while time.time() < deadline:
            r, _, _ = select.select([master_fd], [], [], 0.2)
            if r:
                try:
                    chunk = os.read(master_fd, 4096)
                except OSError:
                    break
                if not chunk:
                    break
                output.extend(chunk)
            elif proc.poll() is not None:
                break
        proc.wait(timeout=5)
    finally:
        os.close(master_fd)

    text = output.decode("utf-8", errors="replace")
    assert proc.returncode == 0
    assert "MYSH:" in text
    assert "pty_tab" in text
    assert hist_file.exists()
    assert "echo pty_tab" in hist_file.read_text()


def test_tree_and_default_ll(shell_bin: str, tmp: Path) -> None:
    tree_dir = tmp / "tree_root"
    (tree_dir / "sub").mkdir(parents=True)
    (tree_dir / ".git").mkdir()
    (tree_dir / "file.txt").write_text("hi\n")
    (tree_dir / "sub" / "deep.txt").write_text("deep\n")

    script = (
        "alias ll\n"
        f"cd {tree_dir}\n"
        "mkdir -p empty_dir\n"
        "printf '%01536d' 0 > big.log\n"
        "ll\n"
        "alias ll='echo custom_ll'\n"
        "ll\n"
        f"tree --ascii {tree_dir}\n"
        f"tree --ascii -sh {tree_dir}\n"
        f"tree --ascii -P '*.txt' --prune -f {tree_dir}\n"
        f"tree --ascii -I 'sub|empty_dir|big.log' {tree_dir}\n"
        f"tree --ascii -S {tree_dir}\n"
        f"tree --ascii --color {tree_dir}\n"
        f"tree --ascii -d -L 1 {tree_dir}\n"
        f"tree --ascii -a -L 1 {tree_dir}\n"
        f"tree {tmp}/no_such_dir\n"
        "echo tree_missing=$?\n"
        "tree -L bad\n"
        "echo tree_bad_l=$?\n"
        "tree -P\n"
        "echo tree_bad_p=$?\n"
        "exit 0\n"
    )
    res = run_shell(shell_bin, script)
    assert res.returncode == 0, res.stderr
    cleaned = strip_prompts(res.stdout)
    assert "alias ll='ls -ll'" in cleaned
    assert "file.txt" in cleaned
    assert "custom_ll" in cleaned
    assert "|-- empty_dir/" in cleaned
    assert "|-- sub/" in cleaned
    assert "`-- file.txt" in cleaned
    assert "1.5K" in cleaned
    assert "total" in cleaned
    assert "sub/deep.txt" in cleaned
    assert "0 directories, 1 files" in cleaned
    assert "1 directories, 2 files" in cleaned
    assert "2 directories, 0 files" in cleaned
    assert ".git/" in cleaned
    assert "\x1b[" in cleaned
    assert "tree_missing=1" in cleaned
    assert "tree_bad_l=2" in cleaned
    assert "tree_bad_p=2" in cleaned


def test_status_fd_telemetry(shell_bin: str, tmp: Path) -> None:
    r_fd, w_fd = os.pipe()
    os.set_inheritable(w_fd, True)
    try:
        proc = subprocess.run(
            [shell_bin, "--status-fd", str(w_fd)],
            input="export TUI_VAR=hello\nalias ll='ls -la'\ncd /tmp\nfalse\nexit 0\n",
            text=True,
            capture_output=True,
            cwd=str(tmp),
            pass_fds=(w_fd,),
            timeout=10,
        )
    finally:
        os.close(w_fd)

    chunks = []
    while True:
        data = os.read(r_fd, 4096)
        if not data:
            break
        chunks.append(data)
    os.close(r_fd)

    assert proc.returncode == 0, proc.stderr
    lines = [ln for ln in b"".join(chunks).decode("utf-8").splitlines() if ln.strip()]
    assert len(lines) >= 5, lines
    after_false = json.loads(lines[-2])
    last = json.loads(lines[-1])
    assert after_false["status"] == 1, after_false
    assert last["pwd"] == "/tmp", last
    assert last["status"] == 0, last
    assert any(v["name"] == "TUI_VAR" and v["value"] == "hello" and v["exported"] for v in last["vars"]), last
    assert any(a["name"] == "ll" and a["value"] == "ls -la" for a in last["aliases"]), last


def test_shell_tui_pty_smoke(shell_bin: str, tmp: Path) -> None:
    tui_bin = Path(shell_bin).with_name("shell_tui")
    if not tui_bin.exists():
        return
    (tmp / "tui_tree_file.txt").write_text("hi\n")
    master_fd, slave_fd = pty.openpty()
    fcntl.ioctl(slave_fd, termios.TIOCSWINSZ, struct.pack("HHHH", 30, 100, 0, 0))
    env = os.environ.copy()
    env["TERM"] = "xterm-256color"
    env["PATH"] = "/usr/bin:/bin"
    env["HOME"] = str(tmp)
    proc = subprocess.Popen(
        [str(tui_bin), "--shell", shell_bin],
        stdin=slave_fd,
        stdout=slave_fd,
        stderr=slave_fd,
        env=env,
        cwd=str(tmp),
        close_fds=True,
    )
    os.close(slave_fd)

    out = bytearray()
    def drain(dur: float) -> None:
        end = time.time() + dur
        while time.time() < end:
            r, _, _ = select.select([master_fd], [], [], 0.05)
            if r:
                try:
                    chunk = os.read(master_fd, 8192)
                    if not chunk:
                        break
                    out.extend(chunk)
                except OSError:
                    break

    try:
        drain(0.4)
        os.write(master_fd, b"echo tui_ctest_ok\r")
        drain(0.4)
        os.write(master_fd, b"\x1bOR")  # F3 -> Files tab
        drain(0.4)
        os.write(master_fd, b"exit\r")
        drain(0.5)
        proc.wait(timeout=5)
    finally:
        os.close(master_fd)

    txt = out.decode("utf-8", errors="replace")
    assert proc.returncode == 0, f"shell_tui rc={proc.returncode}"
    assert "POSIX Shell TUI" in txt
    assert "tui_ctest_ok" in txt
    assert "tui_tree_file.txt" in txt


def main() -> int:
    if len(sys.argv) < 2:
        print(f"Usage: {sys.argv[0]} <path-to-shell>", file=sys.stderr)
        return 2
    shell_bin = sys.argv[1]
    with tempfile.TemporaryDirectory() as td:
        tmp = Path(td)
        test_quoting_pipelines_redirections_heredocs(shell_bin, tmp)
        test_cmdsub_and_env(shell_bin)
        test_jobs_hash_glob(shell_bin, tmp)
        test_subshells_groups_aliases_source_eval_exec(shell_bin, tmp)
        test_arith_braces_tilde_test_read_trap_cli(shell_bin, tmp)
        test_control_flow_and_functions(shell_bin)
        test_pty_tab_ps1_histfile(shell_bin, tmp)
        test_tree_and_default_ll(shell_bin, tmp)
        test_status_fd_telemetry(shell_bin, tmp)
        test_shell_tui_pty_smoke(shell_bin, tmp)
    print("ALL SHELL INTEGRATION TESTS PASSED")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
