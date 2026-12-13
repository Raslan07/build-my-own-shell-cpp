#include <cassert>
#include <csignal>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <sstream>
#include <string>
#include <vector>

#include "signals_model.hpp"

#include "arithmetic.hpp"
#include "braces.hpp"
#include "builtins.hpp"
#include "control_flow.hpp"
#include "cmdsub.hpp"
#include "completion.hpp"
#include "expand.hpp"
#include "glob.hpp"
#include "heredoc.hpp"
#include "history.hpp"
#include "jobs.hpp"
#include "list_runner.hpp"
#include "pipe_planner.hpp"
#include "pipeline.hpp"
#include "process_model.hpp"
#include "redirect_applier.hpp"
#include "redirects.hpp"
#include "shell_capstone.hpp"
#include "tree.hpp"
#include "tui_state.hpp"
#include "vt_buffer.hpp"

static void testPipeline()
{
  // Empty
  {
    auto r = parsePipeline({});
    assert(r.ok && r.commands.empty());
  }
  // Single command
  {
    auto r = parsePipeline({{TokenKind::Word, "echo"}, {TokenKind::Word, "hi"}});
    assert(r.ok && r.commands.size() == 1 && r.commands[0].size() == 2);
  }
  // Multi-stage pipeline
  {
    auto r = parsePipeline({
        {TokenKind::Word, "ls"},
        {TokenKind::Pipe, "|"},
        {TokenKind::Word, "grep"},
        {TokenKind::Word, "foo"},
        {TokenKind::Pipe, "|"},
        {TokenKind::Word, "wc"},
    });
    assert(r.ok && r.commands.size() == 3);
    assert(r.commands[0][0].text == "ls");
    assert(r.commands[1].size() == 2 && r.commands[1][1].text == "foo");
    assert(r.commands[2][0].text == "wc");
  }
  // Leading, trailing, consecutive pipes
  {
    auto r1 = parsePipeline({{TokenKind::Pipe, "|"}, {TokenKind::Word, "ls"}});
    assert(!r1.ok);
    auto r2 = parsePipeline({{TokenKind::Word, "ls"}, {TokenKind::Pipe, "|"}});
    assert(!r2.ok);
    auto r3 = parsePipeline({{TokenKind::Word, "ls"}, {TokenKind::Pipe, "|"}, {TokenKind::Pipe, "|"}, {TokenKind::Word, "wc"}});
    assert(!r3.ok);
  }
}

static void testRedirects()
{
  // Default fds and explicit IoNumber
  {
    auto r = parseRedirects({
        {TokenKind::Word, "cat"},
        {TokenKind::RedirectIn, "<"},
        {TokenKind::Word, "in.txt"},
        {TokenKind::IoNumber, "2"},
        {TokenKind::RedirectAppend, ">>"},
        {TokenKind::Word, "err.log"},
        {TokenKind::IoNumber, "2"},
        {TokenKind::DupOut, ">&"},
        {TokenKind::Word, "1"},
    });
    assert(r.ok);
    assert(r.args == std::vector<std::string>{"cat"});
    assert(r.redirects.size() == 3);
    assert(r.redirects[0].fd == 0 && r.redirects[0].op == TokenKind::RedirectIn && r.redirects[0].target == "in.txt");
    assert(r.redirects[1].fd == 2 && r.redirects[1].op == TokenKind::RedirectAppend && r.redirects[1].target == "err.log");
    assert(r.redirects[2].fd == 2 && r.redirects[2].op == TokenKind::DupOut && r.redirects[2].target == "1");
  }
  // Error cases
  {
    auto r1 = parseRedirects({{TokenKind::IoNumber, "2"}});
    assert(!r1.ok);
    auto r2 = parseRedirects({{TokenKind::IoNumber, "2"}, {TokenKind::Word, "foo"}});
    assert(!r2.ok);
    auto r3 = parseRedirects({{TokenKind::IoNumber, "99999999999999999999999"}, {TokenKind::RedirectOut, ">"}, {TokenKind::Word, "f"}});
    assert(!r3.ok);
    auto r4 = parseRedirects({{TokenKind::RedirectOut, ">"}});
    assert(!r4.ok);
    auto r5 = parseRedirects({{TokenKind::RedirectOut, ">"}, {TokenKind::RedirectIn, "<"}});
    assert(!r5.ok);
    auto r6 = parseRedirects({{TokenKind::Pipe, "|"}});
    assert(!r6.ok);
  }
}

static void testRedirectApplier()
{
  // Close stdin then open input -> tempFd is 0, no DUP2/CLOSE needed
  {
    auto res = applyRedirects({
        {0, TokenKind::DupIn, "-"},
        {0, TokenKind::RedirectIn, "in.txt"},
    });
    assert(res.ok);
    assert(res.calls.size() == 2);
    assert(res.calls[0] == "CLOSE 0");
    assert(res.calls[1] == "OPEN in.txt O_RDONLY -> 0");
    assert(res.fdTable.at(0) == "in.txt");
  }
  // Redirect stdout and 2>&1
  {
    auto res = applyRedirects({
        {1, TokenKind::RedirectOut, "out.txt"},
        {2, TokenKind::DupOut, "1"},
    });
    assert(res.ok);
    assert(res.fdTable.at(1) == "out.txt");
    assert(res.fdTable.at(2) == "out.txt");
  }
  // Missing input file via callback
  {
    auto res = applyRedirects({{0, TokenKind::RedirectIn, "missing.txt"}}, [](const std::string &) { return false; });
    assert(!res.ok);
  }
  // Ambiguous / bad fd / heredoc
  {
    auto r1 = applyRedirects({{1, TokenKind::DupOut, "abc"}});
    assert(!r1.ok);
    auto r2 = applyRedirects({{1, TokenKind::DupOut, "9"}});
    assert(!r2.ok);
    auto r3 = applyRedirects({{0, TokenKind::HereDoc, "EOF"}});
    assert(r3.ok && r3.fdTable.at(0) == "heredoc");
  }
}

static void testHeredoc()
{
  {
    std::istringstream in("hello $USER\n\t\tindented\nEOF\n\t\tline1\n\t  line2\n\tEND\n");
    auto res = collectHereDocs({
        {TokenKind::Word, "cat"},
        {TokenKind::HereDoc, "<<"},
        {TokenKind::Word, "EOF", false},
        {TokenKind::HereDocStrip, "<<-"},
        {TokenKind::Word, "END", true},
    }, in);
    assert(res.ok);
    assert(res.heredocs.size() == 2);
    assert(res.heredocs[0].expand == true && res.heredocs[0].stripTabs == false);
    assert(res.heredocs[0].body == "hello $USER\n\t\tindented\n");
    assert(res.heredocs[1].expand == false && res.heredocs[1].stripTabs == true);
    assert(res.heredocs[1].body == "line1\n  line2\n");
  }
  // Unterminated heredoc
  {
    std::istringstream in("no end\n");
    auto res = collectHereDocs({{TokenKind::HereDoc, "<<"}, {TokenKind::Word, "EOF"}}, in);
    assert(!res.ok);
  }
  // Missing delimiter token
  {
    std::istringstream in("");
    auto r1 = collectHereDocs({{TokenKind::HereDoc, "<<"}}, in);
    assert(!r1.ok);
    auto r2 = collectHereDocs({{TokenKind::HereDoc, "<<"}, {TokenKind::Pipe, "|"}}, in);
    assert(!r2.ok);
  }
  // CRLF heredoc
  {
    std::istringstream in("hello\r\nEOF\r\n");
    auto r = collectHereDocs({{TokenKind::HereDoc, "<<"}, {TokenKind::Word, "EOF"}}, in);
    assert(r.ok && r.heredocs.size() == 1 && r.heredocs[0].body == "hello\n");
  }
}

static void testBuiltins()
{
  assert(normalizePath("/") == "/");
  assert(normalizePath("/a/b/../c/./d//") == "/a/c/d");
  assert(normalizePath("/../../x") == "/x");

  ShellState st;
  st.pwd = "/home/user";
  st.home = "/home/user";
  st.isDirectory = [](const std::string &p) {
    return p == "/" || p == "/home" || p == "/home/user" || p == "/home/user/docs" || p == "/tmp";
  };

  std::ostringstream out, err;
  assert(dispatchBuiltin({"pwd"}, st, out, err));
  assert(out.str() == "/home/user\n");
  out.str("");

  // cd - before OLDPWD set
  assert(dispatchBuiltin({"cd", "-"}, st, out, err));
  assert(st.lastStatus == 1);
  err.str("");

  // cd ~/docs
  assert(dispatchBuiltin({"cd", "~/docs"}, st, out, err));
  assert(st.lastStatus == 0 && st.pwd == "/home/user/docs" && st.oldpwd == "/home/user");

  // cd -
  assert(dispatchBuiltin({"cd", "-"}, st, out, err));
  assert(st.lastStatus == 0 && st.pwd == "/home/user" && out.str() == "/home/user\n");
  out.str("");

  // cd too many args
  assert(dispatchBuiltin({"cd", "a", "b"}, st, out, err));
  assert(st.lastStatus == 1);
  err.str("");

  // exit too many args does not set shouldExit
  assert(dispatchBuiltin({"exit", "1", "2"}, st, out, err));
  assert(!st.shouldExit && st.lastStatus == 1);
  err.str("");

  // exit non-numeric -> exitCode 2, shouldExit true
  assert(dispatchBuiltin({"exit", "abc"}, st, out, err));
  assert(st.shouldExit && st.exitCode == 2 && st.lastStatus == 2);
  err.str("");

  // exit modulo 256 & leading '+'
  st.shouldExit = false;
  assert(dispatchBuiltin({"exit", "-1"}, st, out, err));
  assert(st.shouldExit && st.exitCode == 255);
  st.shouldExit = false;
  assert(dispatchBuiltin({"exit", "+5"}, st, out, err));
  assert(st.shouldExit && st.exitCode == 5);
  st.shouldExit = false;
  assert(dispatchBuiltin({"exit", "+"}, st, out, err));
  assert(st.shouldExit && st.exitCode == 2);

  // cd with empty home errors
  st.home = "";
  assert(dispatchBuiltin({"cd"}, st, out, err));
  assert(st.lastStatus == 1);
  err.str("");
}

static void testExpand()
{
  VarTable vars = {{"A", "hello"}, {"EMPTY", ""}};
  assert(expandLine("'$A' \"$A\" $A", vars).output == "$A hello hello");
  assert(expandLine("${#A} ${#MISSING}", vars).output == "5 0");
  assert(expandLine("${MISSING:-def} ${EMPTY:-def} ${A:-def}", vars).output == "def def hello");
  assert(expandLine("${SETME:=val}", vars).output == "val");
  assert(vars.at("SETME") == "val");
  assert(expandLine("${A:+alt} ${EMPTY:+alt}", vars).output == "alt ");
  assert(expandLine("${MISSING:-${A}_x}", vars).output == "hello_x");
  assert(expandLine("\"\\$A \\\" \\\\ \\n\"", vars).output == "$A \" \\ \\n");

  assert(!expandLine("'unclosed", vars).ok);
  assert(!expandLine("\"unclosed", vars).ok);
  assert(!expandLine("${}", vars).ok);
  assert(!expandLine("${#1bad}", vars).ok);
  assert(!expandLine("${A", vars).ok);
  assert(!expandLine("${A:?err}", vars).ok);
}

static void testGlob()
{
  std::vector<std::string> files = {
      "a.txt", "b.txt", ".hidden", "src/main.cpp", "src/util.hpp", "src/.dot", "z1.txt", "z2.txt", "z9.txt"
  };

  auto m1 = expandGlob("*.txt", files);
  assert((m1 == std::vector<std::string>{"a.txt", "b.txt", "z1.txt", "z2.txt", "z9.txt"}));

  auto m2 = expandGlob(".*", files);
  assert((m2 == std::vector<std::string>{".hidden"}));

  auto m3 = expandGlob("z[1-2].txt", files);
  assert((m3 == std::vector<std::string>{"z1.txt", "z2.txt"}));

  auto m4 = expandGlob("z[!1-2].txt", files);
  assert((m4 == std::vector<std::string>{"z9.txt"}));

  // Implied directory 'src'
  auto m5 = expandGlob("*", files);
  assert((m5 == std::vector<std::string>{"a.txt", "b.txt", "src", "z1.txt", "z2.txt", "z9.txt"}));

  // No match returns pattern
  auto m6 = expandGlob("*.rs", files);
  assert((m6 == std::vector<std::string>{"*.rs"}));

  // Component with '?' and escaped '\*'
  assert(matchComponent("a\\*b", "a*b"));
  assert(!matchComponent("a\\*b", "axb"));
  assert(matchComponent("a?b", "axb"));

  // Trailing slash must not match regular file
  auto m7 = expandGlob("a/", {"a", "b/c"});
  assert((m7 == std::vector<std::string>{"a/"}));
}

static void testCmdsub()
{
  VarTable vars = {{"X", "world"}};
  auto r1 = substituteCommands("echo $(upper $(echo hello $X))", vars);
  assert(r1.ok && r1.output == "echo HELLO WORLD");

  auto r2 = substituteCommands("'$(echo no)' \"$(echo yes)\"", vars);
  assert(r2.ok && r2.output == "'$(echo no)' \"yes\"");

  auto r3 = substituteCommands("$(printf 'a\\nb\\n\\n')", vars);
  assert(r3.ok && r3.output == "a\nb");

  assert(!substituteCommands("$(echo unclosed", vars).ok);
  assert(!substituteCommands("echo 'unclosed", vars).ok);
  assert(!substituteCommands("echo \"unclosed", vars).ok);
  auto r4 = substituteCommands("$(echo \"a\\)b\")", vars);
  assert(r4.ok && r4.output == "a\\)b");
}

static void testListRunner()
{
  // Empty
  {
    auto p = parseCommandList({});
    assert(p.ok && p.items.empty());
  }
  // Trailing semicolon allowed, trailing &&/|| invalid
  {
    auto r1 = parseCommandList({{TokenKind::Word, "true"}, {TokenKind::Semi, ";"}});
    assert(r1.ok);
    auto r2 = parseCommandList({{TokenKind::Word, "true"}, {TokenKind::And, "&&"}});
    assert(!r2.ok);
    auto r3 = parseCommandList({{TokenKind::Word, "true"}, {TokenKind::Or, "||"}});
    assert(!r3.ok);
    auto r4 = parseCommandList({{TokenKind::Semi, ";"}, {TokenKind::Word, "true"}});
    assert(!r4.ok);
  }
  // Short-circuiting and $?
  {
    auto p = parseCommandList({
        {TokenKind::Word, "false"},
        {TokenKind::And, "&&"},
        {TokenKind::Word, "echo"},
        {TokenKind::Word, "skip"},
        {TokenKind::Or, "||"},
        {TokenKind::Word, "echo"},
        {TokenKind::Word, "$?"},
        {TokenKind::Semi, ";"},
        {TokenKind::Word, "status"},
        {TokenKind::Word, "257"},
    });
    assert(p.ok);
    std::ostringstream out, err;
    int st = runCommandList(p.items, out, err);
    assert(st == 1);
    assert(out.str().find("skip") == std::string::npos);
    assert(out.str().find("\n1\n") != std::string::npos);
  }
}

static void testProcessModel()
{
  ProcessTable pt;
  int c1 = pt.fork(100);
  assert(c1 == 101);
  assert(pt.exec(c1, "sleep"));
  assert(pt.wait(100).status == WaitStatus::Blocked);
  assert(pt.terminate(c1, 258)); // 258 % 256 == 2
  auto wr = pt.wait(100);
  assert(wr.status == WaitStatus::Reaped && wr.childPid == c1 && wr.shellStatus == 2);
  assert(pt.wait(100).status == WaitStatus::Echild);

  // Reparenting + init reaping zombie
  int p = pt.fork(100);
  int gc = pt.fork(p);
  assert(pt.terminate(gc, 0, 9)); // gc becomes zombie under p
  assert(pt.terminate(p, 0));     // p terminates -> gc reparented to init and reaped (Gone)
  assert(pt.get(gc)->state == ProcState::Gone);
  assert(pt.wait(100).status == WaitStatus::Reaped);

  // Cannot terminate init
  assert(!pt.terminate(1, 0));

  // Fatal signal 13 (SIGPIPE) terminates, non-fatal 17 (SIGCHLD) does not
  int c2 = pt.fork(100);
  assert(pt.kill(c2, 17));
  assert(pt.get(c2)->state == ProcState::Running);
  assert(pt.kill(c2, 13));
  auto wr2 = pt.wait(100);
  assert(wr2.status == WaitStatus::Reaped && wr2.shellStatus == 128 + 13);
}

static void testPipePlanner()
{
  assert(!planPipeline({}).ok);
  assert(!planPipeline({{"ls"}, {}}).ok);

  auto p1 = planPipeline({{"ls"}});
  assert(p1.ok);
  assert(p1.lines == (std::vector<std::string>{"CHILD 0 ls", "EXEC ls", "PARENT WAIT 1"}));

  auto p3 = planPipeline({{"a"}, {"b"}, {"c"}});
  assert(p3.ok);
  assert(p3.lines.front() == "PIPE 3 4");
  assert(p3.lines.back() == "PARENT WAIT 3");
}

static void testSignalsModel()
{
  using namespace sigmodel;
  SignalTerminalModel stm;
  assert(stm.setDisposition(100, kSigInt, SignalDisposition::Ignore));
  assert(stm.setDisposition(100, kSigTerm, SignalDisposition::Handler));
  assert(!stm.setDisposition(100, kSigKill, SignalDisposition::Ignore));

  int child = stm.fork(100);
  assert(stm.get(child)->getDisposition(kSigInt) == SignalDisposition::Ignore);
  assert(stm.get(child)->getDisposition(kSigTerm) == SignalDisposition::Handler);

  assert(stm.exec(child, "worker"));
  assert(stm.get(child)->getDisposition(kSigInt) == SignalDisposition::Ignore);
  assert(stm.get(child)->getDisposition(kSigTerm) == SignalDisposition::Default);

  assert(stm.setPgid(child, child));
  stm.setForegroundPgid(child);
  auto res = stm.sendTerminalSignal(kSigTstp);
  assert(res.size() == 1 && res[0].second == SignalOutcome::Stopped);
  assert(stm.killProcess(child, kSigTerm) == SignalOutcome::Pending);
  assert(stm.killProcess(child, kSigCont) == SignalOutcome::Continued);
  assert(stm.killProcess(child, kSigTerm) == SignalOutcome::Terminated);
  assert(stm.get(child)->shellStatus() == 128 + kSigTerm);

  // Running process with kSigCont set to Ignore -> Ignored
  int c2 = stm.fork(100);
  assert(stm.setDisposition(c2, kSigCont, SignalDisposition::Ignore));
  assert(stm.killProcess(c2, kSigCont) == SignalOutcome::Ignored);
}

static void testHistory()
{
  HistoryList hl;
  hl.record("   ");
  assert(hl.entries().empty());
  hl.record("echo alpha beta");
  hl.record("ls -la");

  assert(expandHistory("!!", hl.entries()).expanded == "ls -la");
  assert(expandHistory("!1", hl.entries()).expanded == "echo alpha beta");
  assert(expandHistory("!-2", hl.entries()).expanded == "echo alpha beta");
  assert(expandHistory("!$", hl.entries()).expanded == "-la");
  assert(expandHistory("!*", hl.entries()).expanded == "-la");
  assert(expandHistory("!echo", hl.entries()).expanded == "echo alpha beta");
  assert(expandHistory("^la^lh^ /tmp", hl.entries()).expanded == "ls -lh /tmp");
  assert(expandHistory("'!!' \\!! ! =", hl.entries()).expanded == "'!!' \\!! ! =");
  assert(!expandHistory("!99", hl.entries()).ok);
  assert(!expandHistory("^missing^x", hl.entries()).ok);

  // Fix 1: delimiter immediately following '!' emits literal '!'
  assert(expandHistory("echo \"hello!\"", hl.entries()).expanded == "echo \"hello!\"");
  assert(expandHistory("echo !;", hl.entries()).expanded == "echo !;");

  // Fix 2: quote-aware splitHistoryWords for !$ and !*
  hl.record("echo \"hello world\" 'a b'");
  assert(expandHistory("!! !$", hl.entries()).expanded.ends_with(" 'a b'"));
  assert(expandHistory("!*", hl.entries()).expanded == "\"hello world\" 'a b'");

  // Persistence: saveToFile, loadFromFile, trim
  {
    auto tmpPath = std::filesystem::temp_directory_path() / "posix_shell_cpp_hist_test.txt";
    std::filesystem::remove(tmpPath);
    hl.trim(2);
    assert(hl.entries().size() == 2);
    assert(hl.saveToFile(tmpPath.string(), 2));

    HistoryList hl2;
    assert(hl2.loadFromFile(tmpPath.string()));
    assert(hl2.entries() == hl.entries());
    std::filesystem::remove(tmpPath);
  }
}

static void testJobs()
{
  JobTable jt;
  std::ostringstream out, err;
  int j1 = jt.startBackground("sleep 10", out);
  int j2 = jt.startForeground("vim");
  assert(jt.stopForeground(out) == j2);
  assert(jt.markerFor(j2) == '+' && jt.markerFor(j1) == '-');

  assert(jt.bg("%1", out, err) == false); // j1 already running
  assert(jt.bg("%%", out, err) == true);  // j2 resumed in bg
  assert(jt.finishJob(j1, 3));
  assert(!jt.bg("%1", out, err));
  assert(!jt.fg("%1", out, err));
  out.str("");
  jt.reportDone(out);
  assert(out.str().find("Exit 3") != std::string::npos);
  assert(!jt.get(j1).has_value());

  // Feature 3 additions: realPid, markStopped, findByPid, updateJobState
  int j3 = jt.startBackground("tail -f log", out, 4242);
  assert(jt.get(j3)->pid == 4242 && jt.get(j3)->pgid == 4242);
  jt.mutableJobs().at(j3).pids = {4242, 4243};
  assert(jt.findByPid(4243) == j3);
  assert(!jt.findByPid(9999).has_value());
  jt.markStopped(j3, out);
  assert(jt.get(j3)->state == JobState::Stopped);
  jt.updateJobState(j3, JobState::Running, 0);
  assert(jt.get(j3)->state == JobState::Running);
}

static void testShellCapstone()
{
  WholeShell sh;
  sh.addFile("a.txt");
  sh.addFile("b.txt");
  sh.addDirectory("/tmp");

  std::ostringstream out, err;
  // Assignment + expansion + field splitting
  assert(sh.runLine("MSG='one two'", out, err).ok);
  auto r1 = sh.runLine("echo $MSG \"$MSG\" ${UNSET:-fallback} $?", out, err);
  assert(r1.ok && r1.planLines.size() == 1);
  assert(r1.planLines[0] == "RUN 1/1 [echo] [one] [two] [one two] [fallback] [0] in=- out=- err=-");

  // Globbing in args vs not in redirect target
  auto r2 = sh.runLine("cat *.txt > '*.out'", out, err);
  assert(r2.ok && r2.planLines[0] == "RUN 1/1 [cat] [a.txt] [b.txt] in=- out=file:*.out err=-");

  // Builtin cd updates PWD/OLDPWD
  assert(sh.runLine("cd /tmp", out, err).ok);
  assert(sh.vars().at("PWD") == "/tmp" && sh.vars().at("OLDPWD") == "/home/user");

  // Pipeline with 2>&1
  auto r3 = sh.runLine("cmd1 2>&1 | cmd2", out, err);
  assert(r3.ok && r3.planLines.size() == 2);
  assert(r3.planLines[0] == "RUN 1/2 [cmd1] in=- out=pipe err=pipe");
  assert(r3.planLines[1] == "RUN 2/2 [cmd2] in=pipe out=- err=-");

  // Error cases
  assert(!sh.runLine("echo 'unclosed", out, err).ok);
  assert(!sh.runLine("echo >&9", out, err).ok);
  assert(!sh.runLine("echo >&bad", out, err).ok);

  // Fix 3: post-expansion assignment must NOT trigger assignment
  assert(sh.runLine("X='a=b'", out, err).ok);
  auto r4 = sh.runLine("$X", out, err);
  assert(r4.ok && r4.planLines.size() == 1 && r4.planLines[0] == "RUN 1/1 [a=b] in=- out=- err=-");
  assert(!sh.vars().contains("a"));

  // Command lists (&&, ||, ;) + heredoc in WholeShell
  auto r5 = sh.runLine("echo ok && cat <<EOF; echo done", out, err);
  assert(r5.ok && r5.planLines.size() == 3);
  assert(r5.planLines[0] == "RUN 1/1 [echo] [ok] in=- out=- err=-");
  assert(r5.planLines[1] == "RUN 1/1 [cat] in=heredoc out=- err=-");
  assert(r5.planLines[2] == "RUN 1/1 [echo] [done] in=- out=- err=-");

  // Relative glob with .. normalization
  sh.addDirectory("/home/user/sub");
  assert(sh.runLine("cd /home/user/sub", out, err).ok);
  auto r6 = sh.runLine("cat ../*.txt", out, err);
  assert(r6.ok && r6.planLines[0] == "RUN 1/1 [cat] [/home/user/a.txt] [/home/user/b.txt] in=- out=- err=-");

  // Feature 1: rawTokenize + expandWordToWords with CommandRunner
  {
    std::string lerr;
    auto rt1 = rawTokenize("echo $(a | b) \"`c d`\"", lerr);
    assert(lerr.empty() && rt1.size() == 3);
    assert(rt1[1].raw == "$(a | b)");
    assert(rt1[2].raw == "\"`c d`\"");

    auto rtErr1 = rawTokenize("echo $(unclosed", lerr);
    assert(!lerr.empty());
    lerr.clear();
    auto rtErr2 = rawTokenize("echo `unclosed", lerr);
    assert(!lerr.empty());

    VarTable v;
    CommandRunner mockRunner = [](std::string_view cmd) -> std::string {
      if (cmd == "sp") return "one  two\n\n";
      if (cmd == "echo a | wc -c") return "2\n";
      if (cmd == "echo \"hi\"") return "hi\n";
      return std::string(cmd);
    };
    std::vector<LexedWord> w1, w2, w3, w4;
    std::string e;
    assert(expandWordToWords("$(sp)", v, 0, true, w1, e, mockRunner));
    assert(w1.size() == 2 && w1[0].text == "one" && w1[1].text == "two");

    assert(expandWordToWords("$(echo a | wc -c)", v, 0, true, w4, e, mockRunner));
    assert(w4.size() == 1 && w4[0].text == "2");

    assert(expandWordToWords("\"$(sp)\"", v, 0, true, w2, e, mockRunner));
    assert(w2.size() == 1 && w2[0].text == "one  two" && w2[0].hadQuotes);

    assert(expandWordToWords("\"`echo \\\"hi\\\"`\"", v, 0, true, w3, e, mockRunner));
    assert(w3.size() == 1 && w3[0].text == "hi" && w3[0].hadQuotes);

    std::vector<LexedWord> wErr;
    assert(!expandWordToWords("$(bad", v, 0, true, wErr, e, mockRunner));

    // Feature 3: '&' emits TokenKind::Background and WholeShell splits on '&'
    lerr.clear();
    auto rtBg = rawTokenize("sleep 1 & echo hi", lerr);
    assert(lerr.empty() && rtBg.size() == 5 && rtBg[2].kind == TokenKind::Background);
    auto rBg = sh.runLine("sleep 1 & echo hi", out, err);
    assert(rBg.ok && rBg.planLines.size() == 2);
    assert(rBg.planLines[0] == "RUN 1/1 [sleep] [1] in=- out=- err=-");
    assert(rBg.planLines[1] == "RUN 1/1 [echo] [hi] in=- out=- err=-");

  // Feature 5: LParen / RParen in rawTokenize while keeping $(...) intact
  lerr.clear();
  auto rtParen = rawTokenize("(echo $(a | b); echo \"(c)\")", lerr);
  assert(lerr.empty() && rtParen.size() == 7);
  assert(rtParen[0].kind == TokenKind::LParen && rtParen[0].raw == "(");
  assert(rtParen[1].kind == TokenKind::Word && rtParen[1].raw == "echo");
  assert(rtParen[2].kind == TokenKind::Word && rtParen[2].raw == "$(a | b)");
  assert(rtParen[3].kind == TokenKind::Semi);
  assert(rtParen[4].kind == TokenKind::Word && rtParen[4].raw == "echo");
  assert(rtParen[5].kind == TokenKind::Word && rtParen[5].raw == "\"(c)\"");
  assert(rtParen[6].kind == TokenKind::RParen && rtParen[6].raw == ")");

  // Feature 6 in shell_capstone: $((...)) and ~ / ~/
  lerr.clear();
  auto rtArith = rawTokenize("echo $(( 1 < 2 ))", lerr);
  assert(lerr.empty() && rtArith.size() == 2 && rtArith[1].raw == "$(( 1 < 2 ))");

  std::vector<LexedWord> wArith, wTilde1, wTilde2, wTildeQ;
  VarTable vt6 = {{"HOME", "/home/alice"}, {"x", "4"}};
  assert(expandWordToWords("$((x += 3, x * 2))", vt6, 0, true, wArith, e));
  assert(wArith.size() == 1 && wArith[0].text == "14" && vt6["x"] == "7");
  assert(expandWordToWords("~", vt6, 0, true, wTilde1, e));
  assert(wTilde1.size() == 1 && wTilde1[0].text == "/home/alice");
  assert(expandWordToWords("~/docs", vt6, 0, true, wTilde2, e));
  assert(wTilde2.size() == 1 && wTilde2[0].text == "/home/alice/docs");
  assert(expandWordToWords("'~'", vt6, 0, true, wTildeQ, e));
  assert(wTildeQ.size() == 1 && wTildeQ[0].text == "~");
  }
}

static void testArithmetic()
{
  VarTable vars = {{"a", "10"}, {"b", "3"}};
  assert(evalArithmetic("1 + 2 * 3", vars).value == 7);
  assert(evalArithmetic("(1 + 2) * 3", vars).value == 9);
  assert(evalArithmetic("0x10 + 010", vars).value == 24);
  assert(evalArithmetic("unset_var + a / b + a % b", vars).value == 4);
  assert(evalArithmetic("a > b ? (1 << 3) : 0", vars).value == 8);
  assert(evalArithmetic("!0 && ~0 == -1 && (5 ^ 3) == 6 && (5 & 3) == 1 && (5 | 2) == 7", vars).value == 1);
  assert(evalArithmetic("++a + b++", vars).value == 14);
  assert(vars["a"] == "11" && vars["b"] == "4");
  assert(evalArithmetic("x = 5, x += 2, x *= 3", vars).value == 21);
  assert(vars["x"] == "21");

  // Short-circuit & errors
  assert(evalArithmetic("0 && (1 / 0)", vars).value == 0);
  assert(evalArithmetic("1 || (1 % 0)", vars).value == 1);
  assert(!evalArithmetic("1 / 0", vars).ok);
  assert(!evalArithmetic("1 % 0", vars).ok);
  assert(!evalArithmetic("1 +", vars).ok);
}

static void testBraces()
{
  assert((expandBraces("{a,b,c}") == std::vector<std::string>{"a", "b", "c"}));
  assert((expandBraces("pre{a,b{1,2}}post") == std::vector<std::string>{"preapost", "preb1post", "preb2post"}));
  assert((expandBraces("{01..03}") == std::vector<std::string>{"01", "02", "03"}));
  assert((expandBraces("{5..1..2}") == std::vector<std::string>{"5", "3", "1"}));
  assert((expandBraces("{a..e..2}") == std::vector<std::string>{"a", "c", "e"}));
  assert((expandBraces("{c..a}") == std::vector<std::string>{"c", "b", "a"}));
  assert((expandBraces("'{a,b}'") == std::vector<std::string>{"'{a,b}'"}));
  assert((expandBraces("\"{a,b}\"") == std::vector<std::string>{"\"{a,b}\""}));
  assert((expandBraces("${a,b}") == std::vector<std::string>{"${a,b}"}));
  assert((expandBraces("$(echo {a,b})") == std::vector<std::string>{"$(echo {a,b})"}));
  assert((expandBraces("$((1+2))") == std::vector<std::string>{"$((1+2))"}));
  assert((expandBraces("plain") == std::vector<std::string>{"plain"}));
}

static void testControlFlow()
{
  // isCompoundBlockComplete
  assert(isCompoundBlockComplete("echo hi"));
  assert(!isCompoundBlockComplete("if true; then\n  echo hi"));
  assert(isCompoundBlockComplete("if true; then\n  echo hi\nfi"));
  assert(!isCompoundBlockComplete("while true; do"));
  assert(isCompoundBlockComplete("while true; do echo 1; done"));
  assert(!isCompoundBlockComplete("case $x in a) echo 1;;"));
  assert(isCompoundBlockComplete("case $x in a) echo 1;; esac"));
  assert(!isCompoundBlockComplete("echo hello |"));
  assert(!isCompoundBlockComplete("echo 'unclosed"));
  assert(!isCompoundBlockComplete("fn() {\n  echo 1"));
  assert(isCompoundBlockComplete("fn() {\n  echo 1\n}"));

  // tokenizeScript with #\n comment, \\\n continuation, multiline
  {
    std::string err;
    auto toks = tokenizeScript("echo a \\\n b # comment\necho c", err);
    assert(err.empty());
    assert(toks.size() == 6);
    assert(toks[0].raw == "echo" && toks[1].raw == "a" && toks[2].raw == "b");
    assert(toks[3].kind == TokenKind::Semi);
    assert(toks[4].raw == "echo" && toks[5].raw == "c");
  }

  // parseIfBlock (if/elif/else/fi + nested if)
  {
    std::string err;
    auto toks = tokenizeScript("if a; then if x; then y; fi; elif b; then c; else d; fi", err);
    assert(err.empty());
    auto p = parseIfBlock(toks, 0, toks.size());
    assert(p.error.empty() && p.branches.size() == 2 && !p.elseBody.empty() && p.afterEnd == toks.size());
  }

  // parseWhileUntilBlock
  {
    std::string err;
    auto toks = tokenizeScript("until false; do echo loop; done", err);
    assert(err.empty());
    auto p = parseWhileUntilBlock(toks, 0, toks.size());
    assert(p.error.empty() && p.isUntil && !p.cond.empty() && !p.body.empty() && p.afterEnd == toks.size());
  }

  // parseForBlock (with 'in' and without 'in')
  {
    std::string err;
    auto t1 = tokenizeScript("for x in 1 2 3; do echo $x; done", err);
    assert(err.empty());
    auto p1 = parseForBlock(t1, 0, t1.size());
    assert(p1.error.empty() && p1.varName == "x" && p1.hasIn && p1.wordList.size() == 3 && p1.afterEnd == t1.size());

    auto t2 = tokenizeScript("for y; do echo $y; done", err);
    assert(err.empty());
    auto p2 = parseForBlock(t2, 0, t2.size());
    assert(p2.error.empty() && p2.varName == "y" && !p2.hasIn && p2.wordList.empty() && p2.afterEnd == t2.size());
  }

  // parseCaseBlock
  {
    std::string err;
    auto toks = tokenizeScript("case $v in (a|b) echo ab;; *) echo other;; esac", err);
    assert(err.empty());
    auto p = parseCaseBlock(toks, 0, toks.size());
    assert(p.error.empty() && p.word.size() == 1 && p.arms.size() == 2 && p.afterEnd == toks.size());
  }

  // parseFunctionDef
  {
    std::string err;
    auto t1 = tokenizeScript("foo() { echo hi; }", err);
    assert(err.empty());
    auto p1 = parseFunctionDef(t1, 0, t1.size());
    assert(p1.error.empty() && p1.name == "foo" && !p1.body.empty() && p1.afterEnd == t1.size());

    auto t2 = tokenizeScript("function bar { echo yo; }", err);
    assert(err.empty());
    auto p2 = parseFunctionDef(t2, 0, t2.size());
    assert(p2.error.empty() && p2.name == "bar" && !p2.body.empty() && p2.afterEnd == t2.size());
  }
}

static void testCompletion()
{
  assert(longestCommonPrefix({"echo", "ec"}) == "ec");
  assert(longestCommonPrefix({"alpha", "beta"}) == "");

  CompletionSources src;
  src.builtins = {"echo", "exit", "export"};
  src.aliases = {"ec"};
  src.functions = {"edit"};
  src.varNames = {"HOME", "HOST", "PATH"};
  src.listPathExecutables = [](std::string_view prefix) {
    std::vector<std::string> out;
    for (const char *c : {"env", "expr"})
    {
      if (std::string_view(c).starts_with(prefix))
      {
        out.emplace_back(c);
      }
    }
    return out;
  };
  src.listPathEntries = [](std::string_view prefix, bool) {
    std::vector<std::string> out;
    for (const char *c : {"src/main.cpp", "src/main.hpp"})
    {
      if (std::string_view(c).starts_with(prefix))
      {
        out.emplace_back(c);
      }
    }
    return out;
  };

  // Command position completion
  auto c1 = collectCompletions("ec", 2, src);
  assert(c1.tokenStart == 0);
  assert((c1.candidates == std::vector<std::string>{"ec", "echo"}));
  assert(c1.lcp == "ec");

  // Variable completion ($H and ${H)
  auto c2 = collectCompletions("echo $HO", 8, src);
  assert((c2.candidates == std::vector<std::string>{"$HOME", "$HOST"}));
  assert(c2.lcp == "$HO");

  auto c3 = collectCompletions("echo ${HO", 9, src);
  assert((c3.candidates == std::vector<std::string>{"${HOME", "${HOST"}));

  // Path completion (non-command position)
  auto c4 = collectCompletions("cat src/main.", 13, src);
  assert((c4.candidates == std::vector<std::string>{"src/main.cpp", "src/main.hpp"}));
  assert(c4.lcp == "src/main.");

  // formatPrompt
  PromptVars pv;
  pv.user = "alice";
  pv.host = "box";
  pv.home = "/home/alice";
  pv.pwd = "/home/alice/proj";
  pv.lastStatus = 42;
  pv.isRoot = false;
  assert(formatPrompt("\\[\\e[32m\\]\\u@\\h:\\w (\\W) [\\?]\\$ \\\\", pv) ==
         "\\e[32malice@box:~/proj (proj) [42]$ \\");
}

static void testVtBuffer()
{
  VtBuffer vt(4, 10, 50);
  vt.feed("hello");
  assert(vt.plainRowText(0) == "hello");
  assert(vt.cursorRow() == 0 && vt.cursorCol() == 5);

  vt.feed("\r\x1b[1;32mhi\x1b[0m\x1b[K");
  assert(vt.plainRowText(0) == "hi");
  assert(vt.row(0)[0].bold && vt.row(0)[0].fg.kind == VtColor::Kind::Palette16 && vt.row(0)[0].fg.idx == 2);
  assert(!vt.row(0)[2].bold && vt.row(0)[2].fg.kind == VtColor::Kind::Default);

  vt.feed("\x1b]0;Title\x07\r\nL1\r\nL2\r\nL3\r\nL4");
  assert(vt.scrollbackSize() >= 1);
  assert(vt.plainRowText(3) == "L4");

  vt.feed("\r\n\x1b[38;5;202;48;2;10;20;30mX\x1b[0m");
  const VtCell &cx = vt.row(3)[0];
  assert(cx.ch == 'X');
  assert(cx.fg.kind == VtColor::Kind::Palette256 && cx.fg.idx == 202);
  assert(cx.bg.kind == VtColor::Kind::Rgb && cx.bg.r == 10 && cx.bg.g == 20 && cx.bg.b == 30);

  vt.resize(2, 10);
  assert(vt.rows() == 2 && vt.plainRowText(1) == "X");
}

static void testTuiState()
{
  TuiSnapshot in;
  in.pwd = "/home/user/proj\"1";
  in.lastStatus = 127;
  in.jobs.push_back({1, 4321, "Running", "sleep 10"});
  in.history = {"echo \"hi\"", "ls -la"};
  in.vars = {{"HOME", "/home/user", true}, {"LOCAL", "v\\1", false}};
  in.aliases = {{"ll", "ls -la"}};
  in.functions = {"greet"};

  std::string json = encodeTuiSnapshot(in);
  TuiSnapshot out;
  assert(decodeTuiSnapshot(json, out));
  assert(out.pwd == in.pwd);
  assert(out.lastStatus == 127);
  assert(out.jobs.size() == 1 && out.jobs[0].id == 1 && out.jobs[0].pid == 4321 && out.jobs[0].state == "Running" && out.jobs[0].command == "sleep 10");
  assert(out.history == in.history);
  assert(out.vars.size() == 2 && out.vars[0].exported && !out.vars[1].exported && out.vars[1].value == "v\\1");
  assert(out.aliases.size() == 1 && out.aliases[0].first == "ll" && out.aliases[0].second == "ls -la");
  assert(out.functions == in.functions);
}

static void testTree()
{
  auto tmpRoot = std::filesystem::temp_directory_path() / "posix_shell_cpp_tree_test";
  std::filesystem::remove_all(tmpRoot);
  std::filesystem::create_directories(tmpRoot / "sub");
  std::filesystem::create_directories(tmpRoot / ".hidden_dir");
  {
    std::ofstream(tmpRoot / "a.txt") << "hello";
    std::ofstream(tmpRoot / ".dotfile") << "secret";
    std::ofstream(tmpRoot / "sub" / "nested.cpp") << "int x;";
  }

  TreeOptions opts;
  opts.asciiOnly = true;
  auto r1 = buildDirectoryTree(tmpRoot, opts);
  assert(r1.ok && !r1.truncated);
  assert(r1.dirCount == 1 && r1.fileCount == 2);
  assert(r1.lines.size() == 3);
  assert(r1.lines[0].isDir && r1.lines[0].name == "sub" && r1.lines[0].prefix == "|-- ");
  assert(!r1.lines[1].isDir && r1.lines[1].name == "nested.cpp" && r1.lines[1].prefix == "|   `-- ");
  assert(!r1.lines[2].isDir && r1.lines[2].name == "a.txt" && r1.lines[2].prefix == "`-- ");

  TreeOptions opts2;
  opts2.showHidden = true;
  opts2.dirsOnly = true;
  opts2.maxDepth = 1;
  auto r2 = buildDirectoryTree(tmpRoot, opts2);
  assert(r2.ok && r2.dirCount == 2 && r2.fileCount == 0);

  TreeOptions opts3;
  opts3.maxEntries = 2;
  auto r3 = buildDirectoryTree(tmpRoot, opts3);
  assert(r3.ok && r3.truncated && r3.lines.size() == 2);

  std::string fmt = formatDirectoryTree(tmpRoot, opts);
  assert(fmt.find("1 directories, 2 files") != std::string::npos);

  TreeOptions uniOpts;
  std::string fmtUni = formatDirectoryTree(tmpRoot, uniOpts);
  assert(fmtUni.find("├── sub/") != std::string::npos);
  assert(fmtUni.find("└── a.txt") != std::string::npos);

  assert(formatHumanSize(512) == "512B");
  assert(formatHumanSize(1536) == "1.5K");
  assert(formatHumanSize(1024ULL * 1024) == "1.0M");

  std::filesystem::create_directories(tmpRoot / "empty_dir");
  {
    std::ofstream(tmpRoot / "big.log") << std::string(1536, 'z');
  }

  TreeOptions sizeOpts;
  sizeOpts.asciiOnly = true;
  sizeOpts.showSize = true;
  sizeOpts.humanSize = true;
  sizeOpts.sortBy = TreeSortMode::Size;
  auto rSize = buildDirectoryTree(tmpRoot, sizeOpts);
  assert(rSize.ok && rSize.totalBytes == 1547);
  std::string fmtSize = renderTreeOutput(rSize, sizeOpts);
  assert(fmtSize.find("1.5K") != std::string::npos);
  assert(fmtSize.find("big.log") != std::string::npos);

  TreeOptions pruneOpts;
  pruneOpts.asciiOnly = true;
  pruneOpts.includePattern = "*.cpp";
  pruneOpts.pruneEmpty = true;
  pruneOpts.fullPath = true;
  std::string fmtPrune = formatDirectoryTree(tmpRoot, pruneOpts);
  assert(fmtPrune.find("sub/nested.cpp") != std::string::npos);
  assert(fmtPrune.find("empty_dir") == std::string::npos);
  assert(fmtPrune.find("a.txt") == std::string::npos);

  TreeOptions ignOpts;
  ignOpts.asciiOnly = true;
  ignOpts.ignorePattern = "sub|empty_dir|*.log";
  auto rIgn = buildDirectoryTree(tmpRoot, ignOpts);
  assert(rIgn.ok && rIgn.dirCount == 0 && rIgn.fileCount == 1);
  assert(rIgn.lines.size() == 1 && rIgn.lines[0].name == "a.txt");

  TreeOptions colorOpts;
  colorOpts.color = true;
  std::string fmtColor = formatDirectoryTree(tmpRoot, colorOpts);
  assert(fmtColor.find("\x1b[") != std::string::npos);

  auto rErr = buildDirectoryTree(tmpRoot / "does_not_exist");
  assert(!rErr.ok && rErr.error == "cannot open directory");

  std::filesystem::remove_all(tmpRoot);
}

int main()
{
  testPipeline();
  testRedirects();
  testRedirectApplier();
  testHeredoc();
  testBuiltins();
  testExpand();
  testGlob();
  testCmdsub();
  testListRunner();
  testProcessModel();
  testPipePlanner();
  testSignalsModel();
  testHistory();
  testJobs();
  testShellCapstone();
  testArithmetic();
  testBraces();
  testControlFlow();
  testCompletion();
  testVtBuffer();
  testTuiState();
  testTree();
  std::cout << "ALL 22 HEADER TEST SUITES PASSED\n";
  return 0;
}
