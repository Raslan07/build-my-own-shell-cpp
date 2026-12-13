#include "arithmetic.hpp"
#include "braces.hpp"
#include "builtins.hpp"
#include "completion.hpp"
#include "tui_state.hpp"
#include "control_flow.hpp"
#include "expand.hpp"
#include "glob.hpp"
#include "heredoc.hpp"
#include "history.hpp"
#include "jobs.hpp"
#include "list_runner.hpp"
#include "pipeline.hpp"
#include "redirects.hpp"
#include "shell_capstone.hpp"
#include "tree.hpp"

#include <algorithm>
#include <array>
#include <cerrno>
#include <charconv>
#include <csignal>
#include <cstdlib>
#include <cstring>
#include <fcntl.h>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <pwd.h>
#include <sstream>
#include <string>
#include <string_view>
#include <sys/ioctl.h>
#include <sys/wait.h>
#include <termios.h>
#include <unistd.h>
#include <unordered_map>
#include <unordered_set>
#include <vector>

extern char **environ;

namespace
{

const std::unordered_set<std::string> &builtinSet()
{
  static const std::unordered_set<std::string> kBuiltins = {
      "echo", "exit", "type", "pwd", "cd", "unset", "history", "export",
      "jobs", "fg", "bg", "hash", "alias", "unalias", "source", ".", "eval", "exec",
      "true", "false", "test", "[", "read", "trap", "shift", "kill", "wait",
      "local", "return", "break", "continue", "tree"};
  return kBuiltins;
}

bool isBuiltin(const std::string &command)
{
  return builtinSet().contains(command);
}

std::string findExecutable(std::string_view command, std::string_view pathEnv)
{
  if (command.empty())
  {
    return "";
  }

  std::error_code ec;
  if (command.find('/') != std::string_view::npos)
  {
    std::string cmdStr(command);
    if (std::filesystem::exists(cmdStr, ec) &&
        !std::filesystem::is_directory(cmdStr, ec) &&
        access(cmdStr.c_str(), X_OK) == 0)
    {
      return cmdStr;
    }
    return "";
  }

  if (pathEnv.empty())
  {
    return "";
  }

  size_t start = 0;
  while (start <= pathEnv.size())
  {
    size_t colon = pathEnv.find(':', start);
    std::string_view seg = (colon == std::string_view::npos)
                               ? pathEnv.substr(start)
                               : pathEnv.substr(start, colon - start);
    std::filesystem::path dir = seg.empty() ? std::filesystem::path(".") : std::filesystem::path(seg);
    std::filesystem::path executablePath = dir / command;

    if (std::filesystem::exists(executablePath, ec) &&
        !std::filesystem::is_directory(executablePath, ec) &&
        access(executablePath.string().c_str(), X_OK) == 0)
    {
      return executablePath.string();
    }

    if (colon == std::string_view::npos)
    {
      break;
    }
    start = colon + 1;
  }

  return "";
}

std::string unescapeGlobPattern(std::string_view pat)
{
  std::string out;
  for (size_t i = 0; i < pat.size(); ++i)
  {
    if (pat[i] == '\\' && i + 1 < pat.size())
    {
      out += pat[++i];
    }
    else
    {
      out += pat[i];
    }
  }
  return out;
}

bool hasGlobMeta(std::string_view s)
{
  for (size_t i = 0; i < s.size(); ++i)
  {
    if (s[i] == '\\' && i + 1 < s.size())
    {
      ++i;
      continue;
    }
    if (s[i] == '*' || s[i] == '?' || s[i] == '[')
    {
      return true;
    }
  }
  return false;
}

std::vector<std::string> expandGlobForFilesystem(std::string_view pattern)
{
  bool isAbs = pattern.starts_with('/');
  bool trailingSlash = pattern.size() > 1 && pattern.ends_with('/');
  std::string_view trimmed = isAbs ? pattern.substr(1) : pattern;
  if (trailingSlash && !trimmed.empty())
  {
    trimmed.remove_suffix(1);
  }

  auto parts = splitPathComponents(trimmed);
  if (parts.empty())
  {
    return {unescapeGlobPattern(pattern)};
  }

  std::vector<std::string> bases = {isAbs ? "/" : ""};
  std::vector<std::string> matches;
  std::error_code ec;

  for (size_t idx = 0; idx < parts.size(); ++idx)
  {
    std::string_view comp = parts[idx];
    bool isLast = (idx + 1 == parts.size());
    std::vector<std::string> nextBases;

    if (!hasGlobMeta(comp))
    {
      std::string literal = unescapeGlobPattern(comp);
      for (const std::string &base : bases)
      {
        std::string next = base.empty() ? literal : (base == "/" ? "/" + literal : base + "/" + literal);
        std::filesystem::path p(next);
        if (std::filesystem::exists(p, ec))
        {
          if (isLast)
          {
            if (!trailingSlash || std::filesystem::is_directory(p, ec))
            {
              matches.push_back(trailingSlash ? (next + "/") : next);
            }
          }
          else if (std::filesystem::is_directory(p, ec))
          {
            nextBases.push_back(next);
          }
        }
      }
    }
    else
    {
      for (const std::string &base : bases)
      {
        std::filesystem::path dirPath = base.empty() ? std::filesystem::path(".") : std::filesystem::path(base);
        if (!std::filesystem::is_directory(dirPath, ec))
        {
          continue;
        }
        for (const auto &entry : std::filesystem::directory_iterator(dirPath, ec))
        {
          std::string name = entry.path().filename().string();
          if (!matchComponent(comp, name))
          {
            continue;
          }
          std::string full = base.empty() ? name : (base == "/" ? "/" + name : base + "/" + name);
          if (isLast)
          {
            if (!trailingSlash || entry.is_directory(ec))
            {
              matches.push_back(trailingSlash ? (full + "/") : full);
            }
          }
          else if (entry.is_directory(ec))
          {
            nextBases.push_back(full);
          }
        }
      }
    }

    bases = std::move(nextBases);
    if (!isLast && bases.empty())
    {
      break;
    }
  }

  if (matches.empty())
  {
    return {unescapeGlobPattern(pattern)};
  }

  std::sort(matches.begin(), matches.end(), [](const std::string &a, const std::string &b) {
    return std::lexicographical_compare(
        a.begin(), a.end(), b.begin(), b.end(),
        [](unsigned char ca, unsigned char cb) { return ca < cb; });
  });
  return matches;
}

std::pair<std::string, bool> unquoteHereDocDelimiter(std::string_view raw)
{
  std::string delim;
  bool quoted = false;
  bool inSingle = false;
  bool inDouble = false;

  for (size_t i = 0; i < raw.size(); ++i)
  {
    char c = raw[i];
    if (inSingle)
    {
      if (c == '\'')
        inSingle = false;
      else
        delim += c;
      quoted = true;
      continue;
    }
    if (inDouble)
    {
      if (c == '"')
      {
        inDouble = false;
      }
      else if (c == '\\' && i + 1 < raw.size())
      {
        char next = raw[i + 1];
        if (next == '$' || next == '`' || next == '"' || next == '\\')
        {
          delim += next;
          ++i;
        }
        else
        {
          delim += c;
        }
      }
      else
      {
        delim += c;
      }
      quoted = true;
      continue;
    }
    if (c == '\'')
    {
      inSingle = true;
      quoted = true;
    }
    else if (c == '"')
    {
      inDouble = true;
      quoted = true;
    }
    else if (c == '\\' && i + 1 < raw.size())
    {
      delim += raw[++i];
      quoted = true;
    }
    else
    {
      delim += c;
    }
  }
  return {delim, quoted};
}

std::string expandHereDocBody(
    std::string_view body,
    VarTable &vars,
    int lastStatus,
    const CommandRunner &cmdRunner)
{
  std::string out;
  for (size_t i = 0; i < body.size(); ++i)
  {
    char c = body[i];
    if (c == '\\' && i + 1 < body.size())
    {
      char next = body[i + 1];
      if (next == '$' || next == '\\' || next == '`')
      {
        out += next;
        ++i;
        continue;
      }
    }
    if (c == '$')
    {
      if (i + 1 < body.size() && body[i + 1] == '?')
      {
        out += std::to_string(lastStatus);
        ++i;
        continue;
      }
      if (i + 1 < body.size() && body[i + 1] == '(')
      {
        auto closePos = findMatchingParen(body, i + 1);
        if (closePos.has_value())
        {
          std::string val = cmdRunner ? cmdRunner(body.substr(i + 2, *closePos - (i + 2))) : "";
          while (!val.empty() && val.back() == '\n')
          {
            val.pop_back();
          }
          out += val;
          i = *closePos;
          continue;
        }
      }
      if (i + 1 < body.size() && body[i + 1] == '{')
      {
        auto closePos = findMatchingBrace(body, i + 1);
        if (closePos.has_value())
        {
          ExpandResult res = expandBracedParam(body.substr(i + 2, *closePos - (i + 2)), vars);
          if (res.ok)
          {
            out += res.output;
            i = *closePos;
            continue;
          }
        }
      }
      size_t nLen = readVarNameLen(body.substr(i + 1));
      if (nLen > 0)
      {
        auto it = vars.find(std::string(body.substr(i + 1, nLen)));
        if (it != vars.end())
        {
          out += it->second;
        }
        i += nLen;
        continue;
      }
    }
    if (c == '`')
    {
      auto closePos = findMatchingBacktick(body, i);
      if (closePos.has_value())
      {
        std::string inner = unescapeBacktickContent(body.substr(i + 1, *closePos - (i + 1)), false);
        std::string val = cmdRunner ? cmdRunner(inner) : "";
        while (!val.empty() && val.back() == '\n')
        {
          val.pop_back();
        }
        out += val;
        i = *closePos;
        continue;
      }
    }
    out += c;
  }
  return out;
}

struct RuntimeContext
{
  ShellState &state;
  VarTable &vars;
  std::unordered_set<std::string> &exportedVars;
  HistoryList &history;
  JobTable &jobs;
  bool isInteractive = false;
  pid_t shellPgid = 0;
  std::unordered_map<std::string, std::string> cmdHash;
  std::string cachedPathEnv;
  std::unordered_map<std::string, std::string> aliases;
  std::string shellName = "shell";
  std::vector<std::string> positionalArgs;
  pid_t shellPid = 0;
  std::unordered_map<int, std::string> traps;
  bool stdinRedirected = false;
  std::unordered_map<std::string, std::vector<RawToken>> functions;
  std::vector<std::unordered_map<std::string, std::optional<std::string>>> localVarScopes;
  int loopDepth = 0;
  int breakCount = 0;
  int continueCount = 0;
  int functionDepth = 0;
  bool returning = false;
  int returnCode = 0;
};

void syncHashCache(RuntimeContext &ctx)
{
  std::string curPath;
  if (auto it = ctx.vars.find("PATH"); it != ctx.vars.end())
  {
    curPath = it->second;
  }
  if (curPath != ctx.cachedPathEnv)
  {
    ctx.cmdHash.clear();
    ctx.cachedPathEnv = std::move(curPath);
  }
}

std::string resolveCommandCached(const std::string &cmd, RuntimeContext &ctx)
{
  if (cmd.find('/') != std::string::npos)
  {
    return findExecutable(cmd, "");
  }
  syncHashCache(ctx);
  if (auto it = ctx.cmdHash.find(cmd); it != ctx.cmdHash.end())
  {
    if (access(it->second.c_str(), X_OK) == 0)
    {
      return it->second;
    }
    ctx.cmdHash.erase(it);
  }
  std::string resolved = findExecutable(cmd, ctx.cachedPathEnv);
  if (!resolved.empty())
  {
    ctx.cmdHash.emplace(cmd, resolved);
  }
  return resolved;
}

std::string formatRawCommand(const std::vector<RawToken> &rawTokens)
{
  std::string out;
  for (size_t i = 0; i < rawTokens.size(); ++i)
  {
    if (i > 0)
    {
      out += ' ';
    }
    out += rawTokens[i].raw;
  }
  return out;
}

void reapBackgroundJobs(JobTable &jobs)
{
  while (true)
  {
    int status = 0;
    pid_t pid = waitpid(-1, &status, WNOHANG | WUNTRACED | WCONTINUED);
    if (pid <= 0)
    {
      break;
    }

    auto jidOpt = jobs.findByPid(static_cast<int>(pid));
    if (!jidOpt.has_value())
    {
      continue;
    }

    int jid = *jidOpt;
    auto it = jobs.mutableJobs().find(jid);
    if (it == jobs.mutableJobs().end())
    {
      continue;
    }

    Job &job = it->second;
    if (WIFSTOPPED(status))
    {
      jobs.markStopped(jid, std::cout);
    }
    else if (WIFCONTINUED(status))
    {
      jobs.updateJobState(jid, JobState::Running, 0);
    }
    else
    {
      int code = 0;
      if (WIFEXITED(status))
      {
        code = WEXITSTATUS(status);
      }
      else if (WIFSIGNALED(status))
      {
        code = 128 + WTERMSIG(status);
      }

      auto &jpids = job.pids;
      bool wasLast = (!jpids.empty() && jpids.back() == static_cast<int>(pid));
      if (wasLast || job.exitCode == 0)
      {
        job.exitCode = code;
      }
      jpids.erase(std::remove(jpids.begin(), jpids.end(), static_cast<int>(pid)), jpids.end());
      if (jpids.empty())
      {
        jobs.finishJob(jid, job.exitCode);
      }
    }
  }
}

int waitForegroundJob(int jid, JobTable &jobs, bool isInteractive, pid_t shellPgid)
{
  auto it = jobs.mutableJobs().find(jid);
  if (it == jobs.mutableJobs().end())
  {
    return 0;
  }

  pid_t pgid = static_cast<pid_t>(it->second.pgid);
  std::vector<int> pids = it->second.pids;

  if (isInteractive && pgid > 0)
  {
    tcsetpgrp(STDIN_FILENO, pgid);
  }

  int lastExit = 0;
  bool stopped = false;
  int stopSig = 0;

  for (size_t i = 0; i < pids.size(); ++i)
  {
    int status = 0;
    pid_t w = -1;
    do
    {
      w = waitpid(static_cast<pid_t>(pids[i]), &status, WUNTRACED);
    } while (w < 0 && errno == EINTR);

    if (w > 0)
    {
      if (WIFSTOPPED(status))
      {
        stopped = true;
        stopSig = WSTOPSIG(status);
        break;
      }
      if (i + 1 == pids.size())
      {
        if (WIFEXITED(status))
        {
          lastExit = WEXITSTATUS(status);
        }
        else if (WIFSIGNALED(status))
        {
          lastExit = 128 + WTERMSIG(status);
        }
      }
    }
  }

  if (isInteractive)
  {
    tcsetpgrp(STDIN_FILENO, shellPgid);
  }

  if (stopped)
  {
    jobs.markStopped(jid, std::cout);
    return 128 + stopSig;
  }

  jobs.finishJob(jid, lastExit);
  return lastExit;
}

bool allPreExpansionAssignments(const std::vector<std::string> &args, const std::vector<bool> &assignFlags)
{
  if (args.empty() || args.size() != assignFlags.size())
  {
    return false;
  }
  for (bool f : assignFlags)
  {
    if (!f)
    {
      return false;
    }
  }
  return true;
}

int executeRawTokens(
    const std::vector<RawToken> &rawTokens,
    const std::vector<HereDocBody> &allHereDocs,
    size_t &hereDocCursor,
    RuntimeContext &ctx);

int executeCommandString(
    std::string_view input,
    RuntimeContext &ctx,
    std::istream *heredocStream);

std::optional<int> parseSignalSpec(std::string_view sig)
{
  if (sig.starts_with("SIG") || sig.starts_with("sig"))
  {
    sig.remove_prefix(3);
  }
  if (sig == "EXIT" || sig == "0") return 0;
  if (sig == "HUP" || sig == "1") return SIGHUP;
  if (sig == "INT" || sig == "2") return SIGINT;
  if (sig == "QUIT" || sig == "3") return SIGQUIT;
  if (sig == "KILL" || sig == "9") return SIGKILL;
  if (sig == "USR1" || sig == "10") return SIGUSR1;
  if (sig == "USR2" || sig == "12") return SIGUSR2;
  if (sig == "PIPE" || sig == "13") return SIGPIPE;
  if (sig == "ALRM" || sig == "14") return SIGALRM;
  if (sig == "TERM" || sig == "15") return SIGTERM;
  if (sig == "CONT" || sig == "18") return SIGCONT;
  if (sig == "STOP" || sig == "19") return SIGSTOP;
  if (sig == "TSTP" || sig == "20") return SIGTSTP;

  int num = -1;
  auto [ptr, ec] = std::from_chars(sig.data(), sig.data() + sig.size(), num);
  if (ec == std::errc{} && ptr == sig.data() + sig.size() && num >= 0)
  {
    return num;
  }
  return std::nullopt;
}

std::string signalNameFor(int sig)
{
  switch (sig)
  {
  case 0: return "EXIT";
  case SIGHUP: return "HUP";
  case SIGINT: return "INT";
  case SIGQUIT: return "QUIT";
  case SIGKILL: return "KILL";
  case SIGUSR1: return "USR1";
  case SIGUSR2: return "USR2";
  case SIGPIPE: return "PIPE";
  case SIGTERM: return "TERM";
  default: return std::to_string(sig);
  }
}

class TestEvaluator
{
public:
  TestEvaluator(const std::vector<std::string> &args, std::ostream &err)
      : args_(args), err_(err) {}

  int run()
  {
    if (args_.empty())
    {
      return 1;
    }
    bool res = parseOr();
    if (syntaxErr_)
    {
      return 2;
    }
    if (pos_ < args_.size())
    {
      err_ << "test: `" << args_[pos_] << "': unexpected argument\n";
      return 2;
    }
    return res ? 0 : 1;
  }

private:
  bool parseOr()
  {
    bool val = parseAnd();
    while (!syntaxErr_ && pos_ < args_.size() && args_[pos_] == "-o")
    {
      ++pos_;
      bool rhs = parseAnd();
      val = val || rhs;
    }
    return val;
  }

  bool parseAnd()
  {
    bool val = parseNot();
    while (!syntaxErr_ && pos_ < args_.size() && args_[pos_] == "-a")
    {
      ++pos_;
      bool rhs = parseNot();
      val = val && rhs;
    }
    return val;
  }

  bool parseNot()
  {
    if (pos_ < args_.size() && args_[pos_] == "!")
    {
      ++pos_;
      return !parseNot();
    }
    return parsePrimary();
  }

  bool parsePrimary()
  {
    if (pos_ >= args_.size())
    {
      err_ << "test: argument expected\n";
      syntaxErr_ = true;
      return false;
    }

    if (args_[pos_] == "(")
    {
      ++pos_;
      bool val = parseOr();
      if (!syntaxErr_)
      {
        if (pos_ >= args_.size() || args_[pos_] != ")")
        {
          err_ << "test: `)' expected\n";
          syntaxErr_ = true;
          return false;
        }
        ++pos_;
      }
      return val;
    }

    // Check binary operators (need at least 3 remaining tokens).
    if (pos_ + 2 < args_.size())
    {
      const std::string &lhs = args_[pos_];
      const std::string &op = args_[pos_ + 1];
      const std::string &rhs = args_[pos_ + 2];

      if (op == "=" || op == "==")
      {
        pos_ += 3;
        return lhs == rhs;
      }
      if (op == "!=")
      {
        pos_ += 3;
        return lhs != rhs;
      }
      if (op == "-eq" || op == "-ne" || op == "-lt" || op == "-le" || op == "-gt" || op == "-ge")
      {
        long long a = 0;
        long long b = 0;
        auto [pa, eca] = std::from_chars(lhs.data(), lhs.data() + lhs.size(), a);
        auto [pb, ecb] = std::from_chars(rhs.data(), rhs.data() + rhs.size(), b);
        if (eca != std::errc{} || pa != lhs.data() + lhs.size())
        {
          err_ << "test: " << lhs << ": integer expression expected\n";
          syntaxErr_ = true;
          return false;
        }
        if (ecb != std::errc{} || pb != rhs.data() + rhs.size())
        {
          err_ << "test: " << rhs << ": integer expression expected\n";
          syntaxErr_ = true;
          return false;
        }
        pos_ += 3;
        if (op == "-eq") return a == b;
        if (op == "-ne") return a != b;
        if (op == "-lt") return a < b;
        if (op == "-le") return a <= b;
        if (op == "-gt") return a > b;
        return a >= b;
      }
    }

    // Check unary operators (need at least 2 remaining tokens).
    const std::string &tok = args_[pos_];
    if (pos_ + 1 < args_.size() &&
        (tok == "-e" || tok == "-f" || tok == "-d" || tok == "-r" ||
         tok == "-w" || tok == "-x" || tok == "-s" || tok == "-z" || tok == "-n"))
    {
      const std::string &val = args_[pos_ + 1];
      pos_ += 2;
      std::error_code ec;
      if (tok == "-z") return val.empty();
      if (tok == "-n") return !val.empty();
      if (tok == "-e") return std::filesystem::exists(val, ec);
      if (tok == "-f") return std::filesystem::is_regular_file(val, ec);
      if (tok == "-d") return std::filesystem::is_directory(val, ec);
      if (tok == "-s") return std::filesystem::exists(val, ec) && !std::filesystem::is_directory(val, ec) && std::filesystem::file_size(val, ec) > 0;
      if (tok == "-r") return access(val.c_str(), R_OK) == 0;
      if (tok == "-w") return access(val.c_str(), W_OK) == 0;
      if (tok == "-x") return access(val.c_str(), X_OK) == 0;
    }

    ++pos_;
    return !tok.empty();
  }

  const std::vector<std::string> &args_;
  std::ostream &err_;
  size_t pos_ = 0;
  bool syntaxErr_ = false;
};

bool runShellBuiltin(
    const std::vector<std::string> &args,
    const std::vector<bool> &assignFlags,
    RuntimeContext &ctx,
    std::ostream &out,
    std::ostream &err,
    bool inParentShell)
{
  ShellState &state = ctx.state;
  VarTable &vars = ctx.vars;
  std::unordered_set<std::string> &exportedVars = ctx.exportedVars;
  HistoryList &history = ctx.history;

  if (args.empty())
  {
    return false;
  }

  if (allPreExpansionAssignments(args, assignFlags))
  {
    for (const std::string &a : args)
    {
      std::string varName;
      std::string_view rhs;
      if (isAssignmentWord(a, varName, rhs))
      {
        vars[varName] = std::string(rhs);
        if (inParentShell && exportedVars.contains(varName))
        {
          setenv(varName.c_str(), vars[varName].c_str(), 1);
        }
      }
    }
    state.lastStatus = 0;
    return true;
  }

  const std::string &cmd = args[0];

  if (cmd == "unset")
  {
    for (size_t i = 1; i < args.size(); ++i)
    {
      vars.erase(args[i]);
      exportedVars.erase(args[i]);
      if (inParentShell)
      {
        unsetenv(args[i].c_str());
      }
    }
    state.lastStatus = 0;
    return true;
  }

  if (cmd == "export")
  {
    if (args.size() == 1 || (args.size() == 2 && args[1] == "-p"))
    {
      std::vector<std::string> names(exportedVars.begin(), exportedVars.end());
      std::sort(names.begin(), names.end());
      for (const std::string &name : names)
      {
        auto it = vars.find(name);
        if (it == vars.end())
        {
          out << "export " << name << '\n';
        }
        else
        {
          out << "export " << name << "=\"";
          for (char c : it->second)
          {
            if (c == '"' || c == '\\' || c == '$')
            {
              out << '\\';
            }
            out << c;
          }
          out << "\"\n";
        }
      }
      state.lastStatus = 0;
      return true;
    }

    int status = 0;
    if (args[1] == "-n")
    {
      for (size_t i = 2; i < args.size(); ++i)
      {
        if (readVarNameLen(args[i]) == args[i].size())
        {
          exportedVars.erase(args[i]);
          if (inParentShell)
          {
            unsetenv(args[i].c_str());
          }
        }
        else
        {
          err << "export: " << args[i] << ": not a valid identifier\n";
          status = 1;
        }
      }
      state.lastStatus = status;
      return true;
    }

    for (size_t i = 1; i < args.size(); ++i)
    {
      std::string name;
      std::string_view rhs;
      if (isAssignmentWord(args[i], name, rhs))
      {
        vars[name] = std::string(rhs);
        exportedVars.insert(name);
        if (inParentShell)
        {
          setenv(name.c_str(), vars[name].c_str(), 1);
        }
      }
      else if (readVarNameLen(args[i]) == args[i].size())
      {
        exportedVars.insert(args[i]);
        if (inParentShell)
        {
          if (auto it = vars.find(args[i]); it != vars.end())
          {
            setenv(args[i].c_str(), it->second.c_str(), 1);
          }
        }
      }
      else
      {
        err << "export: " << args[i] << ": not a valid identifier\n";
        status = 1;
      }
    }
    state.lastStatus = status;
    return true;
  }

  if (cmd == "echo")
  {
    for (size_t i = 1; i < args.size(); ++i)
    {
      if (i > 1)
      {
        out << ' ';
      }
      out << args[i];
    }
    out << '\n';
    state.lastStatus = 0;
    return true;
  }

  if (cmd == "type")
  {
    if (args.size() < 2)
    {
      state.lastStatus = 0;
      return true;
    }
    int status = 0;
    std::string pathEnv;
    if (auto it = vars.find("PATH"); it != vars.end())
    {
      pathEnv = it->second;
    }
    for (size_t i = 1; i < args.size(); ++i)
    {
      const std::string &target = args[i];
      if (isBuiltin(target))
      {
        out << target << " is a shell builtin\n";
      }
      else
      {
        std::string executable = findExecutable(target, pathEnv);
        if (executable.empty())
        {
          out << target << ": not found\n";
          status = 1;
        }
        else
        {
          out << target << " is " << executable << '\n';
        }
      }
    }
    state.lastStatus = status;
    return true;
  }

  if (cmd == "history")
  {
    if (args.size() >= 2 && args[1] == "-c")
    {
      history.clear();
    }
    else
    {
      history.printListing(out);
    }
    state.lastStatus = 0;
    return true;
  }

  if (cmd == "jobs")
  {
    reapBackgroundJobs(ctx.jobs);
    ctx.jobs.reportDone(out);
    ctx.jobs.listJobs(out);
    state.lastStatus = 0;
    return true;
  }

  if (cmd == "bg")
  {
    std::string_view spec = (args.size() >= 2) ? std::string_view(args[1]) : std::string_view{};
    if (!ctx.jobs.bg(spec, out, err))
    {
      state.lastStatus = 1;
      return true;
    }
    for (const auto &[id, job] : ctx.jobs.jobs())
    {
      if (ctx.jobs.markerFor(id) == '+')
      {
        kill(-static_cast<pid_t>(job.pgid), SIGCONT);
        break;
      }
    }
    state.lastStatus = 0;
    return true;
  }

  if (cmd == "hash")
  {
    syncHashCache(ctx);
    if (args.size() == 1)
    {
      if (ctx.cmdHash.empty())
      {
        out << "hash: hash table empty\n";
      }
      else
      {
        std::vector<std::string> keys;
        keys.reserve(ctx.cmdHash.size());
        for (const auto &[k, _] : ctx.cmdHash)
        {
          keys.push_back(k);
        }
        std::sort(keys.begin(), keys.end());
        for (const std::string &k : keys)
        {
          out << k << " -> " << ctx.cmdHash.at(k) << '\n';
        }
      }
      state.lastStatus = 0;
      return true;
    }

    size_t startIdx = 1;
    if (args[1] == "-r")
    {
      ctx.cmdHash.clear();
      if (args.size() == 2)
      {
        state.lastStatus = 0;
        return true;
      }
      startIdx = 2;
    }

    int status = 0;
    for (size_t i = startIdx; i < args.size(); ++i)
    {
      if (isBuiltin(args[i]))
      {
        continue;
      }
      std::string resolved = findExecutable(args[i], ctx.cachedPathEnv);
      if (resolved.empty())
      {
        err << "hash: " << args[i] << ": not found\n";
        status = 1;
      }
      else
      {
        ctx.cmdHash[args[i]] = std::move(resolved);
      }
    }
    state.lastStatus = status;
    return true;
  }

  if (cmd == "alias")
  {
    if (args.size() == 1)
    {
      std::vector<std::string> names;
      names.reserve(ctx.aliases.size());
      for (const auto &[k, _] : ctx.aliases)
      {
        names.push_back(k);
      }
      std::sort(names.begin(), names.end());
      for (const std::string &name : names)
      {
        out << "alias " << name << "='";
        for (char c : ctx.aliases.at(name))
        {
          if (c == '\'')
          {
            out << "'\\''";
          }
          else
          {
            out << c;
          }
        }
        out << "'\n";
      }
      state.lastStatus = 0;
      return true;
    }

    int status = 0;
    for (size_t i = 1; i < args.size(); ++i)
    {
      size_t eq = args[i].find('=');
      if (eq != std::string::npos && eq > 0)
      {
        ctx.aliases[args[i].substr(0, eq)] = args[i].substr(eq + 1);
      }
      else if (auto it = ctx.aliases.find(args[i]); it != ctx.aliases.end())
      {
        out << "alias " << it->first << "='";
        for (char c : it->second)
        {
          if (c == '\'')
          {
            out << "'\\''";
          }
          else
          {
            out << c;
          }
        }
        out << "'\n";
      }
      else
      {
        err << "alias: " << args[i] << ": not found\n";
        status = 1;
      }
    }
    state.lastStatus = status;
    return true;
  }

  if (cmd == "unalias")
  {
    if (args.size() < 2)
    {
      err << "unalias: usage: unalias [-a] name [name ...]\n";
      state.lastStatus = 2;
      return true;
    }
    if (args[1] == "-a")
    {
      ctx.aliases.clear();
      state.lastStatus = 0;
      return true;
    }
    int status = 0;
    for (size_t i = 1; i < args.size(); ++i)
    {
      if (ctx.aliases.erase(args[i]) == 0)
      {
        err << "unalias: " << args[i] << ": not found\n";
        status = 1;
      }
    }
    state.lastStatus = status;
    return true;
  }

  if (cmd == "source" || cmd == ".")
  {
    if (args.size() < 2)
    {
      err << cmd << ": filename argument required\n";
      state.lastStatus = 2;
      return true;
    }

    std::error_code ec;
    std::string target = args[1];
    std::string resolved;
    if (target.find('/') != std::string::npos)
    {
      if (std::filesystem::exists(target, ec) && !std::filesystem::is_directory(target, ec))
      {
        resolved = target;
      }
    }
    else if (std::filesystem::exists(target, ec) && !std::filesystem::is_directory(target, ec))
    {
      resolved = target;
    }
    else if (cmd == ".")
    {
      std::string pathEnv;
      if (auto it = vars.find("PATH"); it != vars.end())
      {
        pathEnv = it->second;
      }
      size_t start = 0;
      while (start <= pathEnv.size())
      {
        size_t colon = pathEnv.find(':', start);
        std::string_view seg = (colon == std::string_view::npos)
                                   ? std::string_view(pathEnv).substr(start)
                                   : std::string_view(pathEnv).substr(start, colon - start);
        std::filesystem::path dir = seg.empty() ? std::filesystem::path(".") : std::filesystem::path(seg);
        std::filesystem::path cand = dir / target;
        if (std::filesystem::exists(cand, ec) && !std::filesystem::is_directory(cand, ec))
        {
          resolved = cand.string();
          break;
        }
        if (colon == std::string_view::npos)
        {
          break;
        }
        start = colon + 1;
      }
    }

    if (resolved.empty())
    {
      err << cmd << ": " << target << ": No such file or directory\n";
      state.lastStatus = 1;
      return true;
    }

    std::ifstream ifs(resolved);
    if (!ifs)
    {
      err << cmd << ": " << resolved << ": " << std::strerror(errno) << '\n';
      state.lastStatus = 1;
      return true;
    }

    std::string scriptContent;
    std::string scriptLine;
    while (!state.shouldExit && std::getline(ifs, scriptLine))
    {
      if (!scriptContent.empty())
      {
        scriptContent += '\n';
      }
      scriptContent += scriptLine;
      if (isCompoundBlockComplete(scriptContent))
      {
        executeCommandString(scriptContent, ctx, &ifs);
        scriptContent.clear();
        if (ctx.returning || ctx.breakCount > 0 || ctx.continueCount > 0)
        {
          break;
        }
      }
    }
    if (!scriptContent.empty() && !state.shouldExit)
    {
      err << cmd << ": syntax error: unexpected end of file\n";
      state.lastStatus = 2;
    }
    return true;
  }

  if (cmd == "eval")
  {
    std::string joined;
    for (size_t i = 1; i < args.size(); ++i)
    {
      if (i > 1)
      {
        joined += ' ';
      }
      joined += args[i];
    }
    if (joined.empty())
    {
      state.lastStatus = 0;
      return true;
    }
    state.lastStatus = executeCommandString(joined, ctx, nullptr);
    return true;
  }

  if (cmd == "exec")
  {
    if (args.size() <= 1)
    {
      state.lastStatus = 0;
      return true;
    }
    std::string executable = resolveCommandCached(args[1], ctx);
    if (executable.empty())
    {
      err << "exec: " << args[1] << ": not found\n";
      state.lastStatus = 127;
      return true;
    }
    std::vector<char *> argv;
    argv.reserve(args.size());
    for (size_t i = 1; i < args.size(); ++i)
    {
      argv.push_back(const_cast<char *>(args[i].c_str()));
    }
    argv.push_back(nullptr);
    out.flush();
    err.flush();
    execvp(executable.c_str(), argv.data());
    err << "exec: " << args[1] << ": " << std::strerror(errno) << '\n';
    state.lastStatus = 127;
    return true;
  }

  if (cmd == "true")
  {
    state.lastStatus = 0;
    return true;
  }

  if (cmd == "false")
  {
    state.lastStatus = 1;
    return true;
  }

  if (cmd == "shift")
  {
    size_t n = 1;
    if (args.size() > 2)
    {
      err << "shift: too many arguments\n";
      state.lastStatus = 1;
      return true;
    }
    if (args.size() == 2)
    {
      long long v = 0;
      auto [ptr, ec] = std::from_chars(args[1].data(), args[1].data() + args[1].size(), v);
      if (ec != std::errc{} || ptr != args[1].data() + args[1].size() || v < 0)
      {
        err << "shift: " << args[1] << ": numeric argument required\n";
        state.lastStatus = 1;
        return true;
      }
      n = static_cast<size_t>(v);
    }
    if (n > ctx.positionalArgs.size())
    {
      err << "shift: shift count out of range\n";
      state.lastStatus = 1;
      return true;
    }
    ctx.positionalArgs.erase(
        ctx.positionalArgs.begin(),
        ctx.positionalArgs.begin() + static_cast<std::vector<std::string>::difference_type>(n));
    state.lastStatus = 0;
    return true;
  }

  if (cmd == "test" || cmd == "[")
  {
    std::vector<std::string> targs;
    if (cmd == "[")
    {
      if (args.size() < 2 || args.back() != "]")
      {
        err << "[: missing `]'\n";
        state.lastStatus = 2;
        return true;
      }
      targs.assign(args.begin() + 1, args.end() - 1);
    }
    else
    {
      targs.assign(args.begin() + 1, args.end());
    }
    TestEvaluator ev(targs, err);
    state.lastStatus = ev.run();
    return true;
  }

  if (cmd == "read")
  {
    bool rawMode = false;
    std::string prompt;
    std::vector<std::string> varNames;
    for (size_t i = 1; i < args.size(); ++i)
    {
      if (args[i] == "-r" && varNames.empty())
      {
        rawMode = true;
      }
      else if (args[i] == "-p" && i + 1 < args.size() && varNames.empty())
      {
        prompt = args[++i];
      }
      else
      {
        varNames.push_back(args[i]);
      }
    }
    if (varNames.empty())
    {
      varNames.push_back("REPLY");
    }
    if (!prompt.empty())
    {
      err << prompt;
      err.flush();
    }

    auto readLineRawOrStdin = [&](std::string &outLine) -> bool {
      if (!ctx.stdinRedirected)
      {
        return static_cast<bool>(std::getline(std::cin, outLine));
      }
      outLine.clear();
      char ch = 0;
      bool gotAny = false;
      while (true)
      {
        ssize_t n = ::read(STDIN_FILENO, &ch, 1);
        if (n > 0)
        {
          gotAny = true;
          if (ch == '\n')
          {
            break;
          }
          outLine += ch;
        }
        else if (n == 0)
        {
          break;
        }
        else if (errno != EINTR)
        {
          break;
        }
      }
      return gotAny;
    };

    std::string line;
    if (!readLineRawOrStdin(line))
    {
      for (const std::string &vn : varNames)
      {
        vars[vn] = "";
      }
      state.lastStatus = 1;
      return true;
    }
    if (!rawMode)
    {
      while (!line.empty() && line.back() == '\\')
      {
        line.pop_back();
        std::string cont;
        if (!readLineRawOrStdin(cont))
        {
          break;
        }
        line += cont;
      }
    }

    size_t pos = 0;
    for (size_t k = 0; k < varNames.size(); ++k)
    {
      while (pos < line.size() && (line[pos] == ' ' || line[pos] == '\t'))
      {
        ++pos;
      }
      if (k + 1 == varNames.size())
      {
        size_t end = line.size();
        while (end > pos && (line[end - 1] == ' ' || line[end - 1] == '\t'))
        {
          --end;
        }
        vars[varNames[k]] = line.substr(pos, end - pos);
      }
      else
      {
        size_t start = pos;
        while (pos < line.size() && line[pos] != ' ' && line[pos] != '\t')
        {
          ++pos;
        }
        vars[varNames[k]] = line.substr(start, pos - start);
      }
    }
    state.lastStatus = 0;
    return true;
  }

  if (cmd == "trap")
  {
    if (args.size() == 1 || (args.size() == 2 && args[1] == "-p"))
    {
      for (const auto &[sig, handler] : ctx.traps)
      {
        out << "trap -- '" << handler << "' " << signalNameFor(sig) << '\n';
      }
      state.lastStatus = 0;
      return true;
    }
    if (args[1] == "-l")
    {
      out << "1) SIGHUP 2) SIGINT 3) SIGQUIT 9) SIGKILL 10) SIGUSR1 12) SIGUSR2 15) SIGTERM\n";
      state.lastStatus = 0;
      return true;
    }

    int status = 0;
    if (args.size() == 2)
    {
      auto sigOpt = parseSignalSpec(args[1]);
      if (!sigOpt.has_value())
      {
        err << "trap: " << args[1] << ": invalid signal specification\n";
        state.lastStatus = 1;
        return true;
      }
      ctx.traps.erase(*sigOpt);
    }
    else
    {
      const std::string &action = args[1];
      for (size_t i = 2; i < args.size(); ++i)
      {
        auto sigOpt = parseSignalSpec(args[i]);
        if (!sigOpt.has_value())
        {
          err << "trap: " << args[i] << ": invalid signal specification\n";
          status = 1;
          continue;
        }
        int sig = *sigOpt;
        if (action == "-")
        {
          ctx.traps.erase(sig);
          if (sig > 0 && inParentShell)
          {
            std::signal(sig, (ctx.isInteractive && (sig == SIGINT || sig == SIGQUIT || sig == SIGTSTP)) ? SIG_IGN : SIG_DFL);
          }
        }
        else
        {
          ctx.traps[sig] = action;
          if (action.empty() && sig > 0 && inParentShell)
          {
            std::signal(sig, SIG_IGN);
          }
        }
      }
    }
    state.lastStatus = status;
    return true;
  }

  if (cmd == "kill")
  {
    int sig = SIGTERM;
    size_t idx = 1;
    if (idx < args.size() && args[idx] == "-s" && idx + 1 < args.size())
    {
      auto sigOpt = parseSignalSpec(args[idx + 1]);
      if (!sigOpt.has_value())
      {
        err << "kill: " << args[idx + 1] << ": invalid signal specification\n";
        state.lastStatus = 1;
        return true;
      }
      sig = *sigOpt;
      idx += 2;
    }
    else if (idx < args.size() && args[idx].size() > 1 && args[idx][0] == '-')
    {
      auto sigOpt = parseSignalSpec(std::string_view(args[idx]).substr(1));
      if (!sigOpt.has_value())
      {
        err << "kill: " << args[idx] << ": invalid signal specification\n";
        state.lastStatus = 1;
        return true;
      }
      sig = *sigOpt;
      ++idx;
    }

    if (idx >= args.size())
    {
      err << "kill: usage: kill [-s sigspec | -sigspec] [pid | jobspec] ...\n";
      state.lastStatus = 1;
      return true;
    }

    int status = 0;
    for (size_t i = idx; i < args.size(); ++i)
    {
      const std::string &target = args[i];
      if (target.starts_with('%'))
      {
        int jid = -1;
        if (target == "%%" || target == "%+")
        {
          for (const auto &[id, _] : ctx.jobs.jobs())
          {
            if (ctx.jobs.markerFor(id) == '+') { jid = id; break; }
          }
        }
        else if (target == "%-")
        {
          for (const auto &[id, _] : ctx.jobs.jobs())
          {
            if (ctx.jobs.markerFor(id) == '-') { jid = id; break; }
          }
        }
        else
        {
          std::from_chars(target.data() + 1, target.data() + target.size(), jid);
        }
        auto jobOpt = (jid > 0) ? ctx.jobs.get(jid) : std::nullopt;
        if (!jobOpt.has_value())
        {
          err << "kill: " << target << ": no such job\n";
          status = 1;
          continue;
        }
        if (::kill(-static_cast<pid_t>(jobOpt->pgid), sig) < 0)
        {
          err << "kill: " << target << ": " << std::strerror(errno) << '\n';
          status = 1;
        }
      }
      else
      {
        long long pidVal = 0;
        auto [ptr, ec] = std::from_chars(target.data(), target.data() + target.size(), pidVal);
        if (ec != std::errc{} || ptr != target.data() + target.size())
        {
          err << "kill: " << target << ": arguments must be process or job IDs\n";
          status = 1;
          continue;
        }
        if (::kill(static_cast<pid_t>(pidVal), sig) < 0)
        {
          err << "kill: (" << pidVal << ") - " << std::strerror(errno) << '\n';
          status = 1;
        }
      }
    }
    state.lastStatus = status;
    return true;
  }

  if (cmd == "wait")
  {
    if (args.size() == 1)
    {
      std::vector<int> jobIds;
      for (const auto &[id, job] : ctx.jobs.jobs())
      {
        if (job.state == JobState::Running)
        {
          jobIds.push_back(id);
        }
      }
      for (int id : jobIds)
      {
        auto it = ctx.jobs.mutableJobs().find(id);
        if (it == ctx.jobs.mutableJobs().end())
          continue;
        int code = 0;
        std::vector<int> pids = it->second.pids;
        for (size_t k = 0; k < pids.size(); ++k)
        {
          int st = 0;
          pid_t w = -1;
          do
          {
            w = waitpid(static_cast<pid_t>(pids[k]), &st, 0);
          } while (w < 0 && errno == EINTR);
          if (w > 0 && k + 1 == pids.size())
          {
            if (WIFEXITED(st)) code = WEXITSTATUS(st);
            else if (WIFSIGNALED(st)) code = 128 + WTERMSIG(st);
          }
        }
        ctx.jobs.finishJob(id, code);
      }
      state.lastStatus = 0;
      return true;
    }

    int lastWaitStatus = 0;
    for (size_t i = 1; i < args.size(); ++i)
    {
      const std::string &target = args[i];
      if (target.starts_with('%'))
      {
        int jid = -1;
        std::from_chars(target.data() + 1, target.data() + target.size(), jid);
        auto it = ctx.jobs.mutableJobs().find(jid);
        if (it == ctx.jobs.mutableJobs().end())
        {
          err << "wait: " << target << ": no such job\n";
          lastWaitStatus = 127;
          continue;
        }
        int code = 0;
        std::vector<int> pids = it->second.pids;
        for (size_t k = 0; k < pids.size(); ++k)
        {
          int st = 0;
          pid_t w = -1;
          do
          {
            w = waitpid(static_cast<pid_t>(pids[k]), &st, 0);
          } while (w < 0 && errno == EINTR);
          if (w > 0 && k + 1 == pids.size())
          {
            if (WIFEXITED(st)) code = WEXITSTATUS(st);
            else if (WIFSIGNALED(st)) code = 128 + WTERMSIG(st);
          }
        }
        ctx.jobs.finishJob(jid, code);
        lastWaitStatus = code;
      }
      else
      {
        long long pidVal = 0;
        auto [ptr, ec] = std::from_chars(target.data(), target.data() + target.size(), pidVal);
        if (ec != std::errc{} || ptr != target.data() + target.size())
        {
          err << "wait: `" << target << "': not a pid or valid job spec\n";
          lastWaitStatus = 2;
          continue;
        }
        int st = 0;
        pid_t w = -1;
        do
        {
          w = waitpid(static_cast<pid_t>(pidVal), &st, 0);
        } while (w < 0 && errno == EINTR);
        if (w < 0)
        {
          lastWaitStatus = 127;
        }
        else
        {
          if (WIFEXITED(st)) lastWaitStatus = WEXITSTATUS(st);
          else if (WIFSIGNALED(st)) lastWaitStatus = 128 + WTERMSIG(st);
          if (auto jidOpt = ctx.jobs.findByPid(static_cast<int>(pidVal)); jidOpt.has_value())
          {
            ctx.jobs.finishJob(*jidOpt, lastWaitStatus);
          }
        }
      }
    }
    state.lastStatus = lastWaitStatus;
    return true;
  }

  if (cmd == "local")
  {
    if (ctx.functionDepth <= 0 || ctx.localVarScopes.empty())
    {
      err << "local: can only be used in a function\n";
      state.lastStatus = 1;
      return true;
    }
    auto &scope = ctx.localVarScopes.back();
    int status = 0;
    for (size_t i = 1; i < args.size(); ++i)
    {
      std::string name;
      std::string_view rhs;
      bool hasEq = isAssignmentWord(args[i], name, rhs);
      if (!hasEq)
      {
        if (readVarNameLen(args[i]) != args[i].size())
        {
          err << "local: `" << args[i] << "': not a valid identifier\n";
          status = 1;
          continue;
        }
        name = args[i];
      }
      if (!scope.contains(name))
      {
        auto it = vars.find(name);
        scope[name] = (it != vars.end()) ? std::optional<std::string>(it->second) : std::nullopt;
      }
      if (hasEq)
      {
        vars[name] = std::string(rhs);
      }
      else if (!vars.contains(name))
      {
        vars[name] = "";
      }
    }
    state.lastStatus = status;
    return true;
  }

  if (cmd == "return")
  {
    int code = state.lastStatus;
    if (args.size() >= 2)
    {
      long long val = 0;
      auto [ptr, ec] = std::from_chars(args[1].data(), args[1].data() + args[1].size(), val);
      if (ec != std::errc{} || ptr != args[1].data() + args[1].size())
      {
        err << "return: " << args[1] << ": numeric argument required\n";
        code = 2;
      }
      else
      {
        code = static_cast<int>(((val % 256) + 256) % 256);
      }
    }
    if (ctx.functionDepth <= 0)
    {
      err << "return: can only `return' from a function or sourced script\n";
      state.lastStatus = 2;
      return true;
    }
    ctx.returning = true;
    ctx.returnCode = code;
    state.lastStatus = code;
    return true;
  }

  if (cmd == "break" || cmd == "continue")
  {
    if (ctx.loopDepth <= 0)
    {
      err << cmd << ": only meaningful in a `for', `while', or `until' loop\n";
      state.lastStatus = 0;
      return true;
    }
    int count = 1;
    if (args.size() >= 2)
    {
      long long val = 0;
      auto [ptr, ec] = std::from_chars(args[1].data(), args[1].data() + args[1].size(), val);
      if (ec != std::errc{} || ptr != args[1].data() + args[1].size() || val <= 0)
      {
        err << cmd << ": " << args[1] << ": numeric argument required\n";
        state.lastStatus = 1;
        return true;
      }
      count = static_cast<int>(std::min<long long>(val, ctx.loopDepth));
    }
    if (cmd == "break")
    {
      ctx.breakCount = count;
    }
    else
    {
      ctx.continueCount = count;
    }
    state.lastStatus = 0;
    return true;
  }

  if (cmd == "tree")
  {
    TreeOptions opts;
    int colorOverride = -1; // -1=auto, 0=off, 1=on
    std::string target = ".";
    bool hasTarget = false;

    for (size_t i = 1; i < args.size(); ++i)
    {
      const std::string &arg = args[i];
      if (arg == "--ascii")
      {
        opts.asciiOnly = true;
      }
      else if (arg == "--prune")
      {
        opts.pruneEmpty = true;
      }
      else if (arg == "--color")
      {
        colorOverride = 1;
      }
      else if (arg == "--no-color")
      {
        colorOverride = 0;
      }
      else if (arg == "-L")
      {
        if (i + 1 >= args.size())
        {
          err << "tree: -L requires a non-negative integer depth\n";
          state.lastStatus = 2;
          return true;
        }
        const std::string &depthStr = args[++i];
        int depth = -1;
        auto [ptr, ec] = std::from_chars(depthStr.data(), depthStr.data() + depthStr.size(), depth);
        if (ec != std::errc{} || ptr != depthStr.data() + depthStr.size() || depth < 0)
        {
          err << "tree: invalid level '" << depthStr << "'\n";
          state.lastStatus = 2;
          return true;
        }
        opts.maxDepth = depth;
      }
      else if (arg == "-P")
      {
        if (i + 1 >= args.size())
        {
          err << "tree: -P requires a pattern\n";
          state.lastStatus = 2;
          return true;
        }
        opts.includePattern = args[++i];
      }
      else if (arg == "-I")
      {
        if (i + 1 >= args.size())
        {
          err << "tree: -I requires a pattern\n";
          state.lastStatus = 2;
          return true;
        }
        opts.ignorePattern = args[++i];
      }
      else if (arg.starts_with('-') && arg.size() > 1 && arg[1] != '-')
      {
        for (size_t k = 1; k < arg.size(); ++k)
        {
          char flag = arg[k];
          if (flag == 'a')
          {
            opts.showHidden = true;
          }
          else if (flag == 'd')
          {
            opts.dirsOnly = true;
          }
          else if (flag == 's')
          {
            opts.showSize = true;
          }
          else if (flag == 'h')
          {
            opts.showSize = true;
            opts.humanSize = true;
          }
          else if (flag == 'f')
          {
            opts.fullPath = true;
          }
          else if (flag == 'S')
          {
            opts.sortBy = TreeSortMode::Size;
          }
          else if (flag == 'r')
          {
            opts.reverseSort = true;
          }
          else
          {
            err << "tree: invalid option '-" << flag << "'\n";
            state.lastStatus = 2;
            return true;
          }
        }
      }
      else if (arg.starts_with('-') && arg.size() > 1)
      {
        err << "tree: invalid option '" << arg << "'\n";
        state.lastStatus = 2;
        return true;
      }
      else if (!hasTarget)
      {
        target = arg;
        hasTarget = true;
      }
      else
      {
        err << "tree: too many arguments\n";
        state.lastStatus = 2;
        return true;
      }
    }

    if (colorOverride == 1)
    {
      opts.color = true;
    }
    else if (colorOverride == 0)
    {
      opts.color = false;
    }
    else
    {
      const char *noColor = std::getenv("NO_COLOR");
      opts.color = (&out == &std::cout && isatty(STDOUT_FILENO) == 1 &&
                    (!noColor || *noColor == '\0'));
    }

    std::filesystem::path targetPath(target);
    if (!targetPath.is_absolute())
    {
      targetPath = std::filesystem::path(state.pwd) / targetPath;
    }

    TreeResult res = buildDirectoryTree(targetPath, opts);
    if (!res.ok)
    {
      err << "tree: " << target << ": " << res.error << '\n';
      state.lastStatus = 1;
      return true;
    }
    res.rootLabel = target;
    out << renderTreeOutput(res, opts);
    state.lastStatus = 0;
    return true;
  }

  if (cmd == "fg")
  {
    std::string_view spec = (args.size() >= 2) ? std::string_view(args[1]) : std::string_view{};
    if (!ctx.jobs.fg(spec, out, err))
    {
      state.lastStatus = 1;
      return true;
    }
    for (const auto &[id, job] : ctx.jobs.jobs())
    {
      if (job.state == JobState::Foreground)
      {
        kill(-static_cast<pid_t>(job.pgid), SIGCONT);
        state.lastStatus = waitForegroundJob(id, ctx.jobs, ctx.isInteractive, ctx.shellPgid);
        break;
      }
    }
    return true;
  }

  if (dispatchBuiltin(args, state, out, err))
  {
    if (cmd == "cd" && state.lastStatus == 0)
    {
      vars["PWD"] = state.pwd;
      if (state.oldpwd.has_value())
      {
        vars["OLDPWD"] = *state.oldpwd;
        exportedVars.insert("OLDPWD");
      }
      if (inParentShell)
      {
        std::error_code ec;
        std::filesystem::current_path(state.pwd, ec);
        setenv("PWD", state.pwd.c_str(), 1);
        if (state.oldpwd.has_value())
        {
          setenv("OLDPWD", state.oldpwd->c_str(), 1);
        }
      }
    }
    return true;
  }

  return false;
}

bool applyChildRedirections(
    const std::vector<Redirection> &redirects,
    const std::vector<std::string> &stageHereDocs)
{
  size_t hdIdx = 0;

  for (const Redirection &r : redirects)
  {
    if (r.op == TokenKind::RedirectIn)
    {
      int fd = open(r.target.c_str(), O_RDONLY);
      if (fd < 0)
      {
        std::cerr << r.target << ": " << std::strerror(errno) << '\n';
        return false;
      }
      if (fd != r.fd)
      {
        if (dup2(fd, r.fd) < 0)
        {
          std::cerr << "dup2: " << std::strerror(errno) << '\n';
          close(fd);
          return false;
        }
        close(fd);
      }
    }
    else if (r.op == TokenKind::RedirectOut || r.op == TokenKind::RedirectAppend)
    {
      int flags = O_WRONLY | O_CREAT | (r.op == TokenKind::RedirectAppend ? O_APPEND : O_TRUNC);
      int fd = open(r.target.c_str(), flags, 0644);
      if (fd < 0)
      {
        std::cerr << r.target << ": " << std::strerror(errno) << '\n';
        return false;
      }
      if (fd != r.fd)
      {
        if (dup2(fd, r.fd) < 0)
        {
          std::cerr << "dup2: " << std::strerror(errno) << '\n';
          close(fd);
          return false;
        }
        close(fd);
      }
    }
    else if (r.op == TokenKind::HereDoc || r.op == TokenKind::HereDocStrip)
    {
      const std::string &body = (hdIdx < stageHereDocs.size()) ? stageHereDocs[hdIdx++] : std::string{};
      int hdPipe[2];
      if (pipe(hdPipe) < 0)
      {
        std::cerr << "pipe: " << std::strerror(errno) << '\n';
        return false;
      }
      if (body.size() <= 4096)
      {
        size_t written = 0;
        while (written < body.size())
        {
          ssize_t n = write(hdPipe[1], body.data() + written, body.size() - written);
          if (n > 0)
          {
            written += static_cast<size_t>(n);
          }
          else if (n < 0 && errno == EINTR)
          {
            continue;
          }
          else
          {
            break;
          }
        }
        close(hdPipe[1]);
      }
      else
      {
        pid_t writerPid = fork();
        if (writerPid < 0)
        {
          std::cerr << "fork: " << std::strerror(errno) << '\n';
          close(hdPipe[0]);
          close(hdPipe[1]);
          return false;
        }
        if (writerPid == 0)
        {
          close(hdPipe[0]);
          size_t written = 0;
          while (written < body.size())
          {
            ssize_t n = write(hdPipe[1], body.data() + written, body.size() - written);
            if (n > 0)
            {
              written += static_cast<size_t>(n);
            }
            else if (n < 0 && errno == EINTR)
            {
              continue;
            }
            else
            {
              break;
            }
          }
          close(hdPipe[1]);
          _exit(0);
        }
        close(hdPipe[1]);
      }
      if (hdPipe[0] != r.fd)
      {
        if (dup2(hdPipe[0], r.fd) < 0)
        {
          std::cerr << "dup2: " << std::strerror(errno) << '\n';
          close(hdPipe[0]);
          return false;
        }
        close(hdPipe[0]);
      }
    }
    else if (r.op == TokenKind::DupOut || r.op == TokenKind::DupIn)
    {
      if (r.target == "-")
      {
        close(r.fd);
      }
      else
      {
        int srcFd = -1;
        auto [ptr, ec] = std::from_chars(r.target.data(), r.target.data() + r.target.size(), srcFd);
        if (ec != std::errc{} || ptr != r.target.data() + r.target.size() || srcFd < 0)
        {
          std::cerr << r.target << ": ambiguous redirect\n";
          return false;
        }
        if (dup2(srcFd, r.fd) < 0)
        {
          std::cerr << srcFd << ": Bad file descriptor\n";
          return false;
        }
      }
    }
  }

  return true;
}

size_t countHereDocsInRaw(const std::vector<RawToken> &rawTokens)
{
  size_t count = 0;
  for (const RawToken &rt : rawTokens)
  {
    if (rt.kind == TokenKind::HereDoc || rt.kind == TokenKind::HereDocStrip)
    {
      ++count;
    }
  }
  return count;
}

std::string runPosixCommandSubstitution(
    std::string_view innerCmd,
    RuntimeContext &ctx,
    int &cmdSubStatus,
    bool &hasCmdSubStatus)
{
  int p[2];
  if (pipe(p) < 0)
  {
    std::cerr << "pipe: " << std::strerror(errno) << '\n';
    return "";
  }

  std::cout.flush();
  std::cerr.flush();

  pid_t pid = fork();
  if (pid < 0)
  {
    std::cerr << "fork: " << std::strerror(errno) << '\n';
    close(p[0]);
    close(p[1]);
    return "";
  }

  if (pid == 0)
  {
    if (dup2(p[1], STDOUT_FILENO) < 0)
    {
      std::cerr << "dup2: " << std::strerror(errno) << '\n';
      _exit(1);
    }
    close(p[0]);
    close(p[1]);

    ShellState subState = ctx.state;
    subState.shouldExit = false;
    VarTable subVars = ctx.vars;
    std::unordered_set<std::string> subExported = ctx.exportedVars;
    JobTable subJobs;
    RuntimeContext subCtx{
        subState, subVars, subExported, ctx.history, subJobs, false, getpid(),
        ctx.cmdHash, ctx.cachedPathEnv, ctx.aliases,
        ctx.shellName, ctx.positionalArgs, ctx.shellPid, {}, false,
        ctx.functions, {}, 0, 0, 0, 0, false, 0};

    int rc = executeCommandString(innerCmd, subCtx, nullptr);
    std::cout.flush();
    std::cerr.flush();
    _exit(subState.shouldExit ? subState.exitCode : rc);
  }

  close(p[1]);
  std::string output;
  char buf[4096];
  while (true)
  {
    ssize_t n = read(p[0], buf, sizeof(buf));
    if (n > 0)
    {
      output.append(buf, static_cast<size_t>(n));
    }
    else if (n == 0)
    {
      break;
    }
    else if (errno != EINTR)
    {
      break;
    }
  }
  close(p[0]);

  int status = 0;
  if (waitpid(pid, &status, 0) >= 0)
  {
    if (WIFEXITED(status))
    {
      cmdSubStatus = WEXITSTATUS(status);
    }
    else if (WIFSIGNALED(status))
    {
      cmdSubStatus = 128 + WTERMSIG(status);
    }
    hasCmdSubStatus = true;
  }

  while (!output.empty() && output.back() == '\n')
  {
    output.pop_back();
  }
  return output;
}

bool isUnquotedPlainWord(std::string_view raw)
{
  for (char c : raw)
  {
    if (c == '\'' || c == '"' || c == '\\')
    {
      return false;
    }
  }
  return true;
}

bool expandAliasesInStage(
    std::vector<RawToken> &stageRaw,
    const std::unordered_map<std::string, std::string> &aliases,
    std::string &errOut)
{
  std::unordered_set<std::string> seen;
  while (!stageRaw.empty() && stageRaw[0].kind == TokenKind::Word)
  {
    const std::string &first = stageRaw[0].raw;
    std::string dummyName;
    std::string_view dummyRhs;
    if (!isUnquotedPlainWord(first) || isAssignmentWord(first, dummyName, dummyRhs) || seen.contains(first))
    {
      break;
    }
    auto it = aliases.find(first);
    if (it == aliases.end())
    {
      break;
    }
    seen.insert(first);
    std::string lexErr;
    auto replacement = rawTokenize(it->second, lexErr);
    if (!lexErr.empty())
    {
      errOut = lexErr;
      return false;
    }
    stageRaw.erase(stageRaw.begin());
    stageRaw.insert(stageRaw.begin(), replacement.begin(), replacement.end());
  }
  return true;
}

std::string escapeExpandedValue(std::string_view val, bool inDouble)
{
  std::string out;
  out.reserve(val.size());
  for (char c : val)
  {
    if (inDouble)
    {
      if (c == '$' || c == '"' || c == '\\' || c == '`')
      {
        out += '\\';
      }
      out += c;
    }
    else
    {
      if (c == '$' || c == '"' || c == '\'' || c == '\\' || c == '`')
      {
        out += '\\';
      }
      out += c;
    }
  }
  return out;
}

void expandSpecialParams(
    std::string_view raw,
    const RuntimeContext &ctx,
    std::vector<std::string> &outExpandedRaw)
{
  if (raw == "\"$@\"")
  {
    for (const std::string &arg : ctx.positionalArgs)
    {
      outExpandedRaw.push_back("\"" + escapeExpandedValue(arg, true) + "\"");
    }
    return;
  }

  std::string cur;
  bool inSingle = false;
  bool inDouble = false;

  for (size_t i = 0; i < raw.size(); ++i)
  {
    char c = raw[i];
    if (inSingle)
    {
      cur += c;
      if (c == '\'')
      {
        inSingle = false;
      }
      continue;
    }

    if (inDouble)
    {
      if (c == '"')
      {
        cur += c;
        inDouble = false;
        continue;
      }
      if (c == '\\' && i + 1 < raw.size())
      {
        cur += c;
        cur += raw[++i];
        continue;
      }
    }
    else
    {
      if (c == '\'')
      {
        cur += c;
        inSingle = true;
        continue;
      }
      if (c == '"')
      {
        cur += c;
        inDouble = true;
        continue;
      }
      if (c == '\\' && i + 1 < raw.size())
      {
        cur += c;
        cur += raw[++i];
        continue;
      }
    }

    if (c == '`')
    {
      auto closePos = findMatchingBacktick(raw, i);
      if (closePos.has_value())
      {
        cur.append(raw.substr(i, *closePos - i + 1));
        i = *closePos;
        continue;
      }
    }

    if (c == '$' && i + 1 < raw.size())
    {
      char next = raw[i + 1];
      if (next == '(')
      {
        auto closePos = findMatchingParen(raw, i + 1);
        if (closePos.has_value())
        {
          cur.append(raw.substr(i, *closePos - i + 1));
          i = *closePos;
          continue;
        }
      }
      if (next == '$')
      {
        cur += std::to_string(ctx.shellPid);
        ++i;
        continue;
      }
      if (next == '#')
      {
        cur += std::to_string(ctx.positionalArgs.size());
        ++i;
        continue;
      }
      if (next == '0')
      {
        cur += escapeExpandedValue(ctx.shellName, inDouble);
        ++i;
        continue;
      }
      if (next >= '1' && next <= '9')
      {
        size_t idx = static_cast<size_t>(next - '1');
        if (idx < ctx.positionalArgs.size())
        {
          cur += escapeExpandedValue(ctx.positionalArgs[idx], inDouble);
        }
        ++i;
        continue;
      }
      if (next == '{')
      {
        auto closePos = findMatchingBrace(raw, i + 1);
        if (closePos.has_value())
        {
          std::string_view inner = raw.substr(i + 2, *closePos - (i + 2));
          if (!inner.empty() && isAllDigits(inner))
          {
            size_t idx = 0;
            auto [ptr, ec] = std::from_chars(inner.data(), inner.data() + inner.size(), idx);
            if (ec == std::errc{} && ptr == inner.data() + inner.size())
            {
              if (idx == 0)
              {
                cur += escapeExpandedValue(ctx.shellName, inDouble);
              }
              else if (idx - 1 < ctx.positionalArgs.size())
              {
                cur += escapeExpandedValue(ctx.positionalArgs[idx - 1], inDouble);
              }
              i = *closePos;
              continue;
            }
          }
        }
      }
      if (next == '*' || (next == '@' && (!inDouble || ctx.positionalArgs.size() <= 1)))
      {
        for (size_t k = 0; k < ctx.positionalArgs.size(); ++k)
        {
          if (k > 0)
          {
            cur += ' ';
          }
          cur += escapeExpandedValue(ctx.positionalArgs[k], inDouble);
        }
        ++i;
        continue;
      }
      if (next == '@' && inDouble && ctx.positionalArgs.size() > 1)
      {
        cur += escapeExpandedValue(ctx.positionalArgs[0], true);
        cur += '"';
        outExpandedRaw.push_back(std::move(cur));
        for (size_t k = 1; k + 1 < ctx.positionalArgs.size(); ++k)
        {
          outExpandedRaw.push_back("\"" + escapeExpandedValue(ctx.positionalArgs[k], true) + "\"");
        }
        cur = "\"" + escapeExpandedValue(ctx.positionalArgs.back(), true);
        ++i;
        continue;
      }
    }

    cur += c;
  }

  outExpandedRaw.push_back(std::move(cur));
}

bool matchCasePattern(std::string_view pattern, std::string_view text)
{
  size_t pi = 0;
  size_t ti = 0;
  size_t starPi = std::string_view::npos;
  size_t starTi = 0;

  while (ti < text.size())
  {
    if (pi < pattern.size() && pattern[pi] == '*')
    {
      starPi = pi++;
      starTi = ti;
    }
    else if (pi < pattern.size() && matchAtom(pattern, pi, text[ti]))
    {
      ++ti;
    }
    else if (starPi != std::string_view::npos)
    {
      pi = starPi + 1;
      ti = ++starTi;
    }
    else
    {
      return false;
    }
  }

  while (pi < pattern.size() && pattern[pi] == '*')
  {
    ++pi;
  }
  return pi == pattern.size();
}

int executePipelineItem(
    const std::vector<RawToken> &rawTokens,
    const std::vector<HereDocBody> &allHereDocs,
    size_t &hereDocCursor,
    RuntimeContext &ctx,
    bool isBackground)
{
  ShellState &state = ctx.state;
  VarTable &vars = ctx.vars;
  std::unordered_set<std::string> &exportedVars = ctx.exportedVars;

  int cmdSubStatus = 0;
  bool hasCmdSubStatus = false;
  CommandRunner cmdRunner = [&](std::string_view inner) {
    return runPosixCommandSubstitution(inner, ctx, cmdSubStatus, hasCmdSubStatus);
  };

  // Split rawTokens into pipeline stages on top-level '|' (CompoundDepth::isZero()).
  std::vector<std::vector<RawToken>> rawStages;
  {
    std::vector<RawToken> cur;
    cf_detail::CompoundDepth depth;
    bool atCmdStart = true;

    for (const RawToken &rt : rawTokens)
    {
      if (rt.kind == TokenKind::Pipe && depth.isZero())
      {
        if (cur.empty())
        {
          std::cerr << "syntax error near unexpected token `|'\n";
          return 2;
        }
        rawStages.push_back(std::move(cur));
        cur.clear();
        atCmdStart = true;
        continue;
      }

      if (rt.kind == TokenKind::RParen && depth.paren == 0 && depth.caseCnt == 0)
      {
        std::cerr << "syntax error near unexpected token `)'\n";
        return 2;
      }
      depth.update(rt, atCmdStart);
      atCmdStart = cf_detail::isNextCmdStartAfter(rt);
      cur.push_back(rt);
    }

    if (cur.empty())
    {
      std::cerr << "syntax error near unexpected token `|'\n";
      return 2;
    }
    rawStages.push_back(std::move(cur));
  }

  enum class StageKind
  {
    Simple,
    Subshell,
    BraceGroup,
    If,
    Loop,
    For,
    Case,
    FuncDef
  };

  struct PreparedStage
  {
    StageKind kind = StageKind::Simple;
    std::vector<RawToken> innerTokens;
    size_t innerHereDocStart = 0;
    ParsedIf ifData;
    ParsedLoop loopData;
    ParsedFor forData;
    ParsedCase caseData;
    ParsedFuncDef funcData;
    std::vector<std::string> args;
    std::vector<bool> assignFlags;
    std::vector<std::pair<std::string, std::string>> prefixAssigns;
    std::vector<Redirection> redirects;
    std::vector<std::string> hereDocs;
    std::string resolvedExec;
    bool hasPathPrefix = false;
  };

  auto expandAndParseTokens = [&](const std::vector<RawToken> &src, std::vector<Token> &outTokens, std::vector<bool> &outAssignFlags) -> bool {
    bool nextIsRedirTarget = false;
    for (const RawToken &rt : src)
    {
      if (rt.kind != TokenKind::Word)
      {
        outTokens.push_back({rt.kind, rt.raw, false});
        outAssignFlags.push_back(false);
        nextIsRedirTarget = isRedirectOp(rt.kind);
        continue;
      }

      std::string assignName;
      std::string_view assignRhs;
      bool isAssign = !nextIsRedirTarget && isAssignmentWord(rt.raw, assignName, assignRhs);

      std::vector<std::string> braceWords =
          (!nextIsRedirTarget && !isAssign) ? expandBraces(rt.raw) : std::vector<std::string>{rt.raw};

      for (const std::string &bw : braceWords)
      {
        std::vector<std::string> specWords;
        expandSpecialParams(bw, ctx, specWords);

        for (const std::string &sw : specWords)
        {
          std::vector<LexedWord> expanded;
          std::string expErr;
          if (!expandWordToWords(sw, vars, state.lastStatus, !nextIsRedirTarget && !isAssign, expanded, expErr, cmdRunner))
          {
            std::cerr << expErr << '\n';
            return false;
          }

          for (LexedWord &w : expanded)
          {
            if (!nextIsRedirTarget && !isAssign && w.hasUnquotedGlob)
            {
              auto matches = expandGlobForFilesystem(w.globPattern);
              for (std::string &m : matches)
              {
                outTokens.push_back({TokenKind::Word, std::move(m), w.hadQuotes});
                outAssignFlags.push_back(false);
              }
            }
            else
            {
              outTokens.push_back({TokenKind::Word, std::move(w.text), w.hadQuotes});
              outAssignFlags.push_back(isAssign);
            }
          }
        }
      }
      nextIsRedirTarget = false;
    }
    return true;
  };

  auto parseTrailingRedirects = [&](const std::vector<RawToken> &rs, size_t afterEnd, std::vector<Redirection> &outRedirs) -> int {
    if (afterEnd >= rs.size())
    {
      return 0;
    }
    std::vector<RawToken> trailRaw(
        rs.begin() + static_cast<std::vector<RawToken>::difference_type>(afterEnd),
        rs.end());
    std::vector<Token> trailTokens;
    std::vector<bool> trailFlags;
    if (!expandAndParseTokens(trailRaw, trailTokens, trailFlags))
    {
      return 1;
    }
    auto redirRes = parseRedirects(trailTokens);
    if (!redirRes.ok)
    {
      std::cerr << redirRes.error << '\n';
      return 2;
    }
    if (!redirRes.args.empty())
    {
      std::cerr << "syntax error near unexpected token `" << redirRes.args[0] << "'\n";
      return 2;
    }
    outRedirs = std::move(redirRes.redirects);
    return 0;
  };

  auto runCompoundStage = [&](PreparedStage &st) -> int {
    if (st.kind == StageKind::BraceGroup || st.kind == StageKind::Subshell)
    {
      size_t innerCursor = st.innerHereDocStart;
      return executeRawTokens(st.innerTokens, allHereDocs, innerCursor, ctx);
    }
    if (st.kind == StageKind::FuncDef)
    {
      ctx.functions[st.funcData.name] = st.funcData.body;
      state.lastStatus = 0;
      return 0;
    }
    if (st.kind == StageKind::If)
    {
      for (const IfClause &br : st.ifData.branches)
      {
        size_t cCursor = st.innerHereDocStart;
        int condRc = executeRawTokens(br.cond, allHereDocs, cCursor, ctx);
        if (state.shouldExit || ctx.returning || ctx.breakCount > 0 || ctx.continueCount > 0)
        {
          return condRc;
        }
        if (condRc == 0)
        {
          size_t bCursor = st.innerHereDocStart;
          int bodyRc = executeRawTokens(br.body, allHereDocs, bCursor, ctx);
          state.lastStatus = bodyRc;
          return bodyRc;
        }
      }
      if (!st.ifData.elseBody.empty())
      {
        size_t eCursor = st.innerHereDocStart;
        int elseRc = executeRawTokens(st.ifData.elseBody, allHereDocs, eCursor, ctx);
        state.lastStatus = elseRc;
        return elseRc;
      }
      state.lastStatus = 0;
      return 0;
    }
    if (st.kind == StageKind::Loop)
    {
      ++ctx.loopDepth;
      int lastBodyStatus = 0;
      while (!state.shouldExit && !ctx.returning)
      {
        size_t cCursor = st.innerHereDocStart;
        int condRc = executeRawTokens(st.loopData.cond, allHereDocs, cCursor, ctx);
        if (state.shouldExit || ctx.returning)
        {
          break;
        }
        if (ctx.breakCount > 0)
        {
          --ctx.breakCount;
          break;
        }
        if (ctx.continueCount > 0)
        {
          --ctx.continueCount;
          if (ctx.continueCount > 0)
            break;
          continue;
        }
        bool condTrue = st.loopData.isUntil ? (condRc != 0) : (condRc == 0);
        if (!condTrue)
        {
          break;
        }
        size_t bCursor = st.innerHereDocStart;
        lastBodyStatus = executeRawTokens(st.loopData.body, allHereDocs, bCursor, ctx);
        if (state.shouldExit || ctx.returning)
        {
          break;
        }
        if (ctx.breakCount > 0)
        {
          --ctx.breakCount;
          break;
        }
        if (ctx.continueCount > 0)
        {
          --ctx.continueCount;
          if (ctx.continueCount > 0)
            break;
        }
      }
      --ctx.loopDepth;
      state.lastStatus = lastBodyStatus;
      return lastBodyStatus;
    }
    if (st.kind == StageKind::For)
    {
      std::vector<std::string> items;
      if (st.forData.hasIn)
      {
        std::vector<Token> wlTokens;
        std::vector<bool> wlFlags;
        if (!expandAndParseTokens(st.forData.wordList, wlTokens, wlFlags))
        {
          return 1;
        }
        for (const Token &wt : wlTokens)
        {
          items.push_back(wt.text);
        }
      }
      else
      {
        items = ctx.positionalArgs;
      }

      ++ctx.loopDepth;
      int lastBodyStatus = 0;
      for (const std::string &item : items)
      {
        if (state.shouldExit || ctx.returning)
        {
          break;
        }
        vars[st.forData.varName] = item;
        size_t bCursor = st.innerHereDocStart;
        lastBodyStatus = executeRawTokens(st.forData.body, allHereDocs, bCursor, ctx);
        if (state.shouldExit || ctx.returning)
        {
          break;
        }
        if (ctx.breakCount > 0)
        {
          --ctx.breakCount;
          break;
        }
        if (ctx.continueCount > 0)
        {
          --ctx.continueCount;
          if (ctx.continueCount > 0)
            break;
        }
      }
      --ctx.loopDepth;
      state.lastStatus = lastBodyStatus;
      return lastBodyStatus;
    }
    if (st.kind == StageKind::Case)
    {
      std::string wordVal;
      if (!st.caseData.word.empty())
      {
        std::vector<std::string> specWords;
        expandSpecialParams(st.caseData.word[0].raw, ctx, specWords);
        if (!specWords.empty())
        {
          std::vector<LexedWord> exp;
          std::string expErr;
          if (!expandWordToWords(specWords[0], vars, state.lastStatus, false, exp, expErr, cmdRunner))
          {
            std::cerr << expErr << '\n';
            return 1;
          }
          if (!exp.empty())
          {
            wordVal = std::move(exp[0].text);
          }
        }
      }

      for (const CaseArm &arm : st.caseData.arms)
      {
        bool matched = false;
        auto testPatToken = [&](const RawToken &pt) -> bool {
          std::vector<std::string> specWords;
          expandSpecialParams(pt.raw, ctx, specWords);
          std::string rawPat = specWords.empty() ? std::string{} : specWords[0];
          std::vector<LexedWord> exp;
          std::string expErr;
          if (!expandWordToWords(rawPat, vars, state.lastStatus, false, exp, expErr, cmdRunner))
          {
            return false;
          }
          std::string globPat = exp.empty() ? std::string{} : exp[0].globPattern;
          return matchCasePattern(globPat, wordVal);
        };

        for (const RawToken &pt : arm.patterns)
        {
          if (pt.kind != TokenKind::Pipe && testPatToken(pt))
          {
            matched = true;
            break;
          }
        }
        if (matched)
        {
          size_t aCursor = st.innerHereDocStart;
          int armRc = executeRawTokens(arm.body, allHereDocs, aCursor, ctx);
          state.lastStatus = armRc;
          return armRc;
        }
      }
      state.lastStatus = 0;
      return 0;
    }
    return 0;
  };

  auto invokeShellFunction = [&](const std::string &funcName, const std::vector<std::string> &args) -> int {
    auto savedPositional = std::move(ctx.positionalArgs);
    ctx.positionalArgs.assign(args.begin() + 1, args.end());
    ctx.localVarScopes.emplace_back();
    ++ctx.functionDepth;

    size_t fnCursor = 0;
    int rc = executeRawTokens(ctx.functions.at(funcName), allHereDocs, fnCursor, ctx);

    auto &scope = ctx.localVarScopes.back();
    for (const auto &[k, optVal] : scope)
    {
      if (optVal.has_value())
      {
        vars[k] = *optVal;
      }
      else
      {
        vars.erase(k);
      }
    }
    ctx.localVarScopes.pop_back();
    ctx.positionalArgs = std::move(savedPositional);
    --ctx.functionDepth;

    if (ctx.returning)
    {
      rc = ctx.returnCode;
      ctx.returning = false;
    }
    state.lastStatus = rc;
    return rc;
  };

  const size_t n = rawStages.size();
  std::vector<PreparedStage> stages(n);

  for (size_t i = 0; i < n; ++i)
  {
    std::vector<RawToken> &rs = rawStages[i];
    if (rs.empty())
    {
      std::cerr << "syntax error near unexpected token `|'\n";
      return 2;
    }

    bool isSubshell = (rs[0].kind == TokenKind::LParen);
    bool isBrace = (!isSubshell && rs[0].kind == TokenKind::Word && rs[0].raw == "{");
    bool isIf = (!isSubshell && rs[0].kind == TokenKind::Word && rs[0].raw == "if");
    bool isLoop = (!isSubshell && rs[0].kind == TokenKind::Word &&
                   (rs[0].raw == "while" || rs[0].raw == "until"));
    bool isFor = (!isSubshell && rs[0].kind == TokenKind::Word && rs[0].raw == "for");
    bool isCase = (!isSubshell && rs[0].kind == TokenKind::Word && rs[0].raw == "case");
    bool isFuncLook = (!isSubshell && rs[0].kind == TokenKind::Word &&
                       ((rs[0].raw == "function") ||
                        (rs.size() >= 3 && rs[1].kind == TokenKind::LParen && rs[2].kind == TokenKind::RParen)));

    if (isSubshell || isBrace)
    {
      size_t closeIdx = rs.size();
      if (isSubshell)
      {
        int depth = 0;
        for (size_t k = 0; k < rs.size(); ++k)
        {
          if (rs[k].kind == TokenKind::LParen)
            ++depth;
          else if (rs[k].kind == TokenKind::RParen)
          {
            --depth;
            if (depth == 0)
            {
              closeIdx = k;
              break;
            }
          }
        }
      }
      else
      {
        int depth = 0;
        bool atCmdStart = true;
        for (size_t k = 0; k < rs.size(); ++k)
        {
          if (rs[k].kind == TokenKind::Word && rs[k].raw == "{" && atCmdStart)
          {
            ++depth;
            atCmdStart = true;
          }
          else if (rs[k].kind == TokenKind::Word && rs[k].raw == "}" && depth > 0)
          {
            --depth;
            atCmdStart = false;
            if (depth == 0)
            {
              closeIdx = k;
              break;
            }
          }
          else
          {
            atCmdStart = cf_detail::isNextCmdStartAfter(rs[k]);
          }
        }
      }

      if (closeIdx >= rs.size() || closeIdx <= 1)
      {
        std::cerr << "syntax error near unexpected token `" << (isSubshell ? "(" : "{") << "'\n";
        return 2;
      }

      stages[i].kind = isSubshell ? StageKind::Subshell : StageKind::BraceGroup;
      stages[i].innerTokens.assign(
          rs.begin() + 1,
          rs.begin() + static_cast<std::vector<RawToken>::difference_type>(closeIdx));
      stages[i].innerHereDocStart = hereDocCursor;
      hereDocCursor += countHereDocsInRaw(stages[i].innerTokens);

      int trRc = parseTrailingRedirects(rs, closeIdx + 1, stages[i].redirects);
      if (trRc != 0)
        return trRc;
    }
    else if (isIf)
    {
      ParsedIf p = parseIfBlock(rs, 0, rs.size());
      if (!p.error.empty())
      {
        std::cerr << p.error << '\n';
        return 2;
      }
      stages[i].kind = StageKind::If;
      stages[i].ifData = std::move(p);
      stages[i].innerHereDocStart = hereDocCursor;
      hereDocCursor += countHereDocsInRaw(rs);
      int trRc = parseTrailingRedirects(rs, stages[i].ifData.afterEnd, stages[i].redirects);
      if (trRc != 0)
        return trRc;
    }
    else if (isLoop)
    {
      ParsedLoop p = parseWhileUntilBlock(rs, 0, rs.size());
      if (!p.error.empty())
      {
        std::cerr << p.error << '\n';
        return 2;
      }
      stages[i].kind = StageKind::Loop;
      stages[i].loopData = std::move(p);
      stages[i].innerHereDocStart = hereDocCursor;
      hereDocCursor += countHereDocsInRaw(rs);
      int trRc = parseTrailingRedirects(rs, stages[i].loopData.afterEnd, stages[i].redirects);
      if (trRc != 0)
        return trRc;
    }
    else if (isFor)
    {
      ParsedFor p = parseForBlock(rs, 0, rs.size());
      if (!p.error.empty())
      {
        std::cerr << p.error << '\n';
        return 2;
      }
      stages[i].kind = StageKind::For;
      stages[i].forData = std::move(p);
      stages[i].innerHereDocStart = hereDocCursor;
      hereDocCursor += countHereDocsInRaw(rs);
      int trRc = parseTrailingRedirects(rs, stages[i].forData.afterEnd, stages[i].redirects);
      if (trRc != 0)
        return trRc;
    }
    else if (isCase)
    {
      ParsedCase p = parseCaseBlock(rs, 0, rs.size());
      if (!p.error.empty())
      {
        std::cerr << p.error << '\n';
        return 2;
      }
      stages[i].kind = StageKind::Case;
      stages[i].caseData = std::move(p);
      stages[i].innerHereDocStart = hereDocCursor;
      hereDocCursor += countHereDocsInRaw(rs);
      int trRc = parseTrailingRedirects(rs, stages[i].caseData.afterEnd, stages[i].redirects);
      if (trRc != 0)
        return trRc;
    }
    else if (isFuncLook)
    {
      ParsedFuncDef p = parseFunctionDef(rs, 0, rs.size());
      if (!p.error.empty())
      {
        std::cerr << p.error << '\n';
        return 2;
      }
      stages[i].kind = StageKind::FuncDef;
      stages[i].funcData = std::move(p);
      int trRc = parseTrailingRedirects(rs, stages[i].funcData.afterEnd, stages[i].redirects);
      if (trRc != 0)
        return trRc;
    }
    else
    {
      std::string aliasErr;
      if (!expandAliasesInStage(rs, ctx.aliases, aliasErr))
      {
        std::cerr << aliasErr << '\n';
        return 2;
      }

      std::vector<Token> cmdTokens;
      std::vector<bool> tokenAssignFlags;
      if (!expandAndParseTokens(rs, cmdTokens, tokenAssignFlags))
      {
        return 1;
      }

      auto redirRes = parseRedirects(cmdTokens);
      if (!redirRes.ok)
      {
        std::cerr << redirRes.error << '\n';
        return 2;
      }

      std::vector<bool> argAssigns;
      bool skipRedirTarget = false;
      for (size_t k = 0; k < cmdTokens.size(); ++k)
      {
        const Token &t = cmdTokens[k];
        if (t.kind == TokenKind::Word)
        {
          if (!skipRedirTarget)
          {
            argAssigns.push_back(tokenAssignFlags[k]);
          }
          skipRedirTarget = false;
        }
        else
        {
          skipRedirTarget = isRedirectOp(t.kind);
        }
      }

      stages[i].args = std::move(redirRes.args);
      stages[i].assignFlags = std::move(argAssigns);
      stages[i].redirects = std::move(redirRes.redirects);

      if (!allPreExpansionAssignments(stages[i].args, stages[i].assignFlags))
      {
        size_t prefixCount = 0;
        while (prefixCount < stages[i].args.size() && stages[i].assignFlags[prefixCount])
        {
          std::string varName;
          std::string_view rhs;
          if (isAssignmentWord(stages[i].args[prefixCount], varName, rhs))
          {
            stages[i].prefixAssigns.emplace_back(std::move(varName), std::string(rhs));
          }
          ++prefixCount;
        }
        if (prefixCount > 0)
        {
          stages[i].args.erase(
              stages[i].args.begin(),
              stages[i].args.begin() + static_cast<std::vector<std::string>::difference_type>(prefixCount));
          stages[i].assignFlags.erase(
              stages[i].assignFlags.begin(),
              stages[i].assignFlags.begin() + static_cast<std::vector<bool>::difference_type>(prefixCount));
        }
      }
    }

    for (const Redirection &r : stages[i].redirects)
    {
      if (r.op == TokenKind::HereDoc || r.op == TokenKind::HereDocStrip)
      {
        if (hereDocCursor < allHereDocs.size())
        {
          const HereDocBody &hd = allHereDocs[hereDocCursor++];
          stages[i].hereDocs.push_back(
              hd.expand ? expandHereDocBody(hd.body, vars, state.lastStatus, cmdRunner) : hd.body);
        }
      }
    }
  }

  // Single non-subshell compound statement in foreground runs in the current shell (preserving/restoring fds if redirected).
  if (n == 1 && !isBackground && stages[0].kind != StageKind::Simple && stages[0].kind != StageKind::Subshell)
  {
    std::vector<std::pair<int, int>> savedFds;
    bool prevStdinRedir = ctx.stdinRedirected;
    if (!stages[0].redirects.empty())
    {
      std::unordered_set<int> fdsToSave = {STDIN_FILENO, STDOUT_FILENO, STDERR_FILENO};
      for (const Redirection &r : stages[0].redirects)
      {
        fdsToSave.insert(r.fd);
        if (r.fd == STDIN_FILENO)
          ctx.stdinRedirected = true;
      }
      for (int fd : fdsToSave)
        savedFds.emplace_back(fd, dup(fd));
      if (!applyChildRedirections(stages[0].redirects, stages[0].hereDocs))
      {
        for (const auto &[fd, sfd] : savedFds)
        {
          if (sfd >= 0) { dup2(sfd, fd); close(sfd); }
          else { close(fd); }
        }
        ctx.stdinRedirected = prevStdinRedir;
        return 1;
      }
    }
    int rc = runCompoundStage(stages[0]);
    std::cout.flush();
    std::cerr.flush();
    for (const auto &[fd, sfd] : savedFds)
    {
      if (sfd >= 0) { dup2(sfd, fd); close(sfd); }
      else { close(fd); }
    }
    ctx.stdinRedirected = prevStdinRedir;
    return rc;
  }

  // `exec` in parent shell applies redirections permanently and optionally replaces the shell process.
  if (n == 1 && !isBackground && stages[0].kind == StageKind::Simple &&
      stages[0].prefixAssigns.empty() && !stages[0].args.empty() && stages[0].args[0] == "exec")
  {
    if (!stages[0].redirects.empty() && !applyChildRedirections(stages[0].redirects, stages[0].hereDocs))
    {
      return 1;
    }
    if (stages[0].args.size() <= 1)
    {
      state.lastStatus = 0;
      return 0;
    }
    runShellBuiltin(stages[0].args, stages[0].assignFlags, ctx, std::cout, std::cerr, true);
    return state.lastStatus;
  }

  // Builtins, functions, and assignments run in-shell ONLY when alone, simple, without prefix assignments, and in foreground.
  if (n == 1 && stages[0].kind == StageKind::Simple &&
      stages[0].prefixAssigns.empty() && !isBackground)
  {
    bool pureAssign = allPreExpansionAssignments(stages[0].args, stages[0].assignFlags);
    bool isFuncCall = !stages[0].args.empty() && !pureAssign && !isBuiltin(stages[0].args[0]) &&
                      ctx.functions.contains(stages[0].args[0]);
    bool isParentBuiltin = !stages[0].args.empty() && (pureAssign || isBuiltin(stages[0].args[0]) || isFuncCall);
    if (stages[0].args.empty() && stages[0].redirects.empty())
    {
      return hasCmdSubStatus ? cmdSubStatus : state.lastStatus;
    }
    if (isParentBuiltin)
    {
      std::vector<std::pair<int, int>> savedFds;
      bool prevStdinRedir = ctx.stdinRedirected;
      if (!stages[0].redirects.empty())
      {
        std::unordered_set<int> fdsToSave = {STDIN_FILENO, STDOUT_FILENO, STDERR_FILENO};
        for (const Redirection &r : stages[0].redirects)
        {
          fdsToSave.insert(r.fd);
          if (r.fd == STDIN_FILENO)
          {
            ctx.stdinRedirected = true;
          }
        }
        for (int fd : fdsToSave)
        {
          savedFds.emplace_back(fd, dup(fd));
        }
        if (!applyChildRedirections(stages[0].redirects, stages[0].hereDocs))
        {
          for (const auto &[fd, sfd] : savedFds)
          {
            if (sfd >= 0)
            {
              dup2(sfd, fd);
              close(sfd);
            }
            else
            {
              close(fd);
            }
          }
          ctx.stdinRedirected = prevStdinRedir;
          return 1;
        }
      }

      if (isFuncCall)
      {
        invokeShellFunction(stages[0].args[0], stages[0].args);
      }
      else
      {
        runShellBuiltin(stages[0].args, stages[0].assignFlags, ctx, std::cout, std::cerr, true);
      }
      std::cout.flush();
      std::cerr.flush();

      for (const auto &[fd, sfd] : savedFds)
      {
        if (sfd >= 0)
        {
          dup2(sfd, fd);
          close(sfd);
        }
        else
        {
          close(fd);
        }
      }
      ctx.stdinRedirected = prevStdinRedir;

      if (pureAssign && hasCmdSubStatus)
      {
        state.lastStatus = cmdSubStatus;
      }
      return state.lastStatus;
    }
  }

  std::vector<std::array<int, 2>> pipes(n > 1 ? n - 1 : 0);
  for (size_t i = 0; i + 1 < n; ++i)
  {
    if (pipe(pipes[i].data()) < 0)
    {
      std::cerr << "pipe: " << std::strerror(errno) << '\n';
      for (size_t j = 0; j < i; ++j)
      {
        close(pipes[j][0]);
        close(pipes[j][1]);
      }
      return 1;
    }
  }

  std::string pathEnv;
  if (auto it = vars.find("PATH"); it != vars.end())
  {
    pathEnv = it->second;
  }

  for (size_t i = 0; i < n; ++i)
  {
    if (stages[i].kind != StageKind::Simple)
    {
      continue;
    }
    for (const auto &[k, _] : stages[i].prefixAssigns)
    {
      if (k == "PATH")
      {
        stages[i].hasPathPrefix = true;
        break;
      }
    }
    if (!stages[i].args.empty() &&
        !isBuiltin(stages[i].args[0]) &&
        !allPreExpansionAssignments(stages[i].args, stages[i].assignFlags) &&
        !ctx.functions.contains(stages[i].args[0]) &&
        !stages[i].hasPathPrefix)
    {
      stages[i].resolvedExec = resolveCommandCached(stages[i].args[0], ctx);
    }
  }

  std::vector<pid_t> pids;
  pids.reserve(n);
  pid_t pgid = 0;

  std::cout.flush();
  std::cerr.flush();

  for (size_t i = 0; i < n; ++i)
  {
    pid_t pid = fork();
    if (pid < 0)
    {
      std::cerr << "fork: " << std::strerror(errno) << '\n';
      for (auto &p : pipes)
      {
        close(p[0]);
        close(p[1]);
      }
      for (pid_t childPid : pids)
      {
        waitpid(childPid, nullptr, 0);
      }
      return 1;
    }

    if (pid == 0)
    {
      pid_t cpgid = (pgid == 0) ? getpid() : pgid;
      setpgid(0, cpgid);
      if (!isBackground && ctx.isInteractive)
      {
        tcsetpgrp(STDIN_FILENO, cpgid);
      }

      std::signal(SIGINT, SIG_DFL);
      std::signal(SIGQUIT, SIG_DFL);
      std::signal(SIGTSTP, SIG_DFL);
      std::signal(SIGTTIN, SIG_DFL);
      std::signal(SIGTTOU, SIG_DFL);
      std::signal(SIGCHLD, SIG_DFL);

      if (i > 0)
      {
        if (dup2(pipes[i - 1][0], STDIN_FILENO) < 0)
        {
          std::cerr << "dup2: " << std::strerror(errno) << '\n';
          _exit(1);
        }
      }
      if (i + 1 < n)
      {
        if (dup2(pipes[i][1], STDOUT_FILENO) < 0)
        {
          std::cerr << "dup2: " << std::strerror(errno) << '\n';
          _exit(1);
        }
      }
      for (auto &p : pipes)
      {
        close(p[0]);
        close(p[1]);
      }

      if (!applyChildRedirections(stages[i].redirects, stages[i].hereDocs))
      {
        _exit(1);
      }

      if (stages[i].kind != StageKind::Simple)
      {
        state.shouldExit = false;
        int rc = runCompoundStage(stages[i]);
        std::cout.flush();
        std::cerr.flush();
        _exit(state.shouldExit ? state.exitCode : rc);
      }

      for (const auto &[k, v] : stages[i].prefixAssigns)
      {
        setenv(k.c_str(), v.c_str(), 1);
        vars[k] = v;
        exportedVars.insert(k);
        if (k == "PATH")
        {
          pathEnv = v;
        }
      }

      const auto &args = stages[i].args;
      if (args.empty())
      {
        _exit(0);
      }

      if (runShellBuiltin(args, stages[i].assignFlags, ctx, std::cout, std::cerr, false))
      {
        std::cout.flush();
        std::cerr.flush();
        _exit(state.shouldExit ? state.exitCode : state.lastStatus);
      }

      if (ctx.functions.contains(args[0]))
      {
        state.shouldExit = false;
        int rc = invokeShellFunction(args[0], args);
        std::cout.flush();
        std::cerr.flush();
        _exit(state.shouldExit ? state.exitCode : rc);
      }

      std::string executable = stages[i].hasPathPrefix
                                   ? findExecutable(args[0], pathEnv)
                                   : stages[i].resolvedExec;
      if (executable.empty())
      {
        std::cerr << args[0] << ": command not found\n";
        std::cerr.flush();
        _exit(127);
      }

      std::vector<char *> argv;
      argv.reserve(args.size() + 1);
      for (const std::string &arg : args)
      {
        argv.push_back(const_cast<char *>(arg.c_str()));
      }
      argv.push_back(nullptr);

      execvp(executable.c_str(), argv.data());
      std::cerr << args[0] << ": " << std::strerror(errno) << '\n';
      std::cerr.flush();
      _exit(127);
    }

    if (pgid == 0)
    {
      pgid = pid;
    }
    setpgid(pid, pgid);
    pids.push_back(pid);
  }

  for (auto &p : pipes)
  {
    close(p[0]);
    close(p[1]);
  }

  std::vector<int> intPids;
  intPids.reserve(pids.size());
  for (pid_t p : pids)
  {
    intPids.push_back(static_cast<int>(p));
  }

  std::string cmdStr = formatRawCommand(rawTokens);
  if (isBackground)
  {
    int jid = ctx.jobs.startBackground(cmdStr, std::cout, static_cast<int>(pgid));
    ctx.jobs.mutableJobs().at(jid).pids = std::move(intPids);
    return 0;
  }

  int jid = ctx.jobs.startForeground(cmdStr, static_cast<int>(pgid));
  ctx.jobs.mutableJobs().at(jid).pids = std::move(intPids);
  return waitForegroundJob(jid, ctx.jobs, ctx.isInteractive, ctx.shellPgid);
}

int executeRawTokens(
    const std::vector<RawToken> &rawTokens,
    const std::vector<HereDocBody> &allHereDocs,
    size_t &hereDocCursor,
    RuntimeContext &ctx)
{
  ShellState &state = ctx.state;

  // Split rawTokens on top-level '&' (CompoundDepth::isZero()).
  struct BgSegment
  {
    std::vector<RawToken> tokens;
    bool isBackground = false;
  };
  std::vector<BgSegment> segments;
  std::vector<RawToken> curSeg;
  cf_detail::CompoundDepth depth;
  bool atCmdStart = true;

  for (const RawToken &rt : rawTokens)
  {
    if (rt.kind == TokenKind::Background && depth.isZero())
    {
      if (curSeg.empty())
      {
        std::cerr << "syntax error near unexpected token `&'\n";
        state.lastStatus = 2;
        return 2;
      }
      segments.push_back({std::move(curSeg), true});
      curSeg.clear();
      atCmdStart = true;
      continue;
    }

    if (rt.kind == TokenKind::RParen && depth.paren == 0 && depth.caseCnt == 0)
    {
      std::cerr << "syntax error near unexpected token `)'\n";
      state.lastStatus = 2;
      return 2;
    }
    depth.update(rt, atCmdStart);
    atCmdStart = cf_detail::isNextCmdStartAfter(rt);
    curSeg.push_back(rt);
  }
  if (depth.paren > 0)
  {
    std::cerr << "syntax error: unclosed `('\n";
    state.lastStatus = 2;
    return 2;
  }
  if (depth.brace > 0)
  {
    std::cerr << "syntax error: unclosed `{'\n";
    state.lastStatus = 2;
    return 2;
  }
  if (!curSeg.empty())
  {
    segments.push_back({std::move(curSeg), false});
  }

  for (const BgSegment &seg : segments)
  {
    struct ListSlice
    {
      size_t begin;
      size_t end;
      ListConnector nextConnector;
    };
    std::vector<ListSlice> slices;
    size_t curBegin = 0;
    cf_detail::CompoundDepth sDepth;
    bool sAtCmdStart = true;

    for (size_t i = 0; i < seg.tokens.size(); ++i)
    {
      const RawToken &rt = seg.tokens[i];
      if (isListConnector(rt.kind) && sDepth.isZero())
      {
        if (i == curBegin)
        {
          std::cerr << "syntax error near unexpected token `" << rt.raw << "'\n";
          state.lastStatus = 2;
          return 2;
        }
        slices.push_back({curBegin, i, toListConnector(rt.kind)});
        curBegin = i + 1;
        sAtCmdStart = true;
        continue;
      }

      sDepth.update(rt, sAtCmdStart);
      sAtCmdStart = cf_detail::isNextCmdStartAfter(rt);
    }

    if (curBegin < seg.tokens.size())
    {
      slices.push_back({curBegin, seg.tokens.size(), ListConnector::None});
    }
    else if (!slices.empty() && slices.back().nextConnector != ListConnector::Semi)
    {
      std::cerr << "syntax error near unexpected token `newline'\n";
      state.lastStatus = 2;
      return 2;
    }

    ListConnector prev = ListConnector::Semi;
    for (const ListSlice &slice : slices)
    {
      std::vector<RawToken> itemRaw(
          seg.tokens.begin() + static_cast<std::vector<RawToken>::difference_type>(slice.begin),
          seg.tokens.begin() + static_cast<std::vector<RawToken>::difference_type>(slice.end));

      bool shouldRun = (prev == ListConnector::Semi) ||
                       (prev == ListConnector::And && state.lastStatus == 0) ||
                       (prev == ListConnector::Or && state.lastStatus != 0);

      if (shouldRun)
      {
        state.lastStatus = executePipelineItem(
            itemRaw, allHereDocs, hereDocCursor, ctx, seg.isBackground);
        if (state.shouldExit || ctx.returning || ctx.breakCount > 0 || ctx.continueCount > 0)
        {
          break;
        }
      }
      else
      {
        hereDocCursor += countHereDocsInRaw(itemRaw);
      }

      prev = slice.nextConnector;
    }

    if (state.shouldExit || ctx.returning || ctx.breakCount > 0 || ctx.continueCount > 0)
    {
      break;
    }
  }

  return state.shouldExit ? state.exitCode : state.lastStatus;
}

int executeCommandString(
    std::string_view input,
    RuntimeContext &ctx,
    std::istream *heredocStream)
{
  ShellState &state = ctx.state;
  std::string lexErr;
  auto rawTokens = tokenizeScript(input, lexErr);
  if (!lexErr.empty())
  {
    std::cerr << lexErr << '\n';
    state.lastStatus = 2;
    return 2;
  }
  if (rawTokens.empty())
  {
    return state.lastStatus;
  }

  // Collect heredocs before executing command list items.
  std::vector<Token> hdTokens;
  hdTokens.reserve(rawTokens.size());
  for (size_t i = 0; i < rawTokens.size(); ++i)
  {
    const RawToken &rt = rawTokens[i];
    if ((rt.kind == TokenKind::HereDoc || rt.kind == TokenKind::HereDocStrip) &&
        i + 1 < rawTokens.size() && rawTokens[i + 1].kind == TokenKind::Word)
    {
      hdTokens.push_back({rt.kind, rt.raw, false});
      auto [delim, quoted] = unquoteHereDocDelimiter(rawTokens[i + 1].raw);
      hdTokens.push_back({TokenKind::Word, std::move(delim), quoted});
      ++i;
    }
    else
    {
      hdTokens.push_back({rt.kind, rt.raw, false});
    }
  }

  std::istringstream emptyStream;
  std::istream &hdIn = (heredocStream != nullptr) ? *heredocStream : emptyStream;
  auto hdRes = collectHereDocs(hdTokens, hdIn);
  if (!hdRes.ok)
  {
    std::cerr << hdRes.error << '\n';
    state.lastStatus = 2;
    return 2;
  }

  size_t hereDocCursor = 0;
  return executeRawTokens(rawTokens, hdRes.heredocs, hereDocCursor, ctx);
}

} // namespace

struct RawTerminalGuard
{
  struct termios orig{};
  bool active = false;

  RawTerminalGuard()
  {
    if (tcgetattr(STDIN_FILENO, &orig) == 0)
    {
      struct termios raw = orig;
      raw.c_iflag &= ~static_cast<tcflag_t>(IXON | ICRNL);
      raw.c_lflag &= ~static_cast<tcflag_t>(ICANON | ECHO | IEXTEN | ISIG);
      raw.c_cc[VMIN] = 1;
      raw.c_cc[VTIME] = 0;
      if (tcsetattr(STDIN_FILENO, TCSANOW, &raw) == 0)
      {
        active = true;
      }
    }
  }

  ~RawTerminalGuard()
  {
    if (active)
    {
      tcsetattr(STDIN_FILENO, TCSANOW, &orig);
    }
  }
};

static CompletionSources buildCompletionSources(const RuntimeContext &ctx)
{
  CompletionSources src;
  for (const std::string &b : builtinSet())
  {
    src.builtins.push_back(b);
  }
  for (const auto &[k, _] : ctx.aliases)
  {
    src.aliases.push_back(k);
  }
  for (const auto &[k, _] : ctx.functions)
  {
    src.functions.push_back(k);
  }
  for (const auto &[k, _] : ctx.vars)
  {
    src.varNames.push_back(k);
  }

  src.listPathEntries = [](std::string_view token, bool onlyExecutable) -> std::vector<std::string> {
    std::vector<std::string> out;
    size_t slash = token.rfind('/');
    std::string dirPart;
    std::string_view namePrefix = token;
    if (slash != std::string_view::npos)
    {
      dirPart = std::string(token.substr(0, slash + 1));
      namePrefix = token.substr(slash + 1);
    }

    std::error_code ec;
    std::filesystem::path dirPath = dirPart.empty() ? std::filesystem::path(".") : std::filesystem::path(dirPart);
    if (!std::filesystem::is_directory(dirPath, ec))
    {
      return out;
    }

    for (const auto &entry : std::filesystem::directory_iterator(dirPath, ec))
    {
      std::string fname = entry.path().filename().string();
      if (!fname.empty() && fname[0] == '.' && !namePrefix.starts_with('.'))
      {
        continue;
      }
      if (!fname.starts_with(namePrefix))
      {
        continue;
      }
      bool isDir = entry.is_directory(ec);
      if (onlyExecutable && !isDir && access(entry.path().c_str(), X_OK) != 0)
      {
        continue;
      }
      out.push_back(dirPart + fname + (isDir ? "/" : ""));
    }
    return out;
  };

  src.listPathExecutables = [&ctx](std::string_view prefix) -> std::vector<std::string> {
    std::vector<std::string> out;
    auto it = ctx.vars.find("PATH");
    if (it == ctx.vars.end() || it->second.empty())
    {
      return out;
    }
    std::string_view pathEnv(it->second);
    std::error_code ec;
    size_t start = 0;
    while (start <= pathEnv.size())
    {
      size_t colon = pathEnv.find(':', start);
      std::string_view seg = (colon == std::string_view::npos)
                                 ? pathEnv.substr(start)
                                 : pathEnv.substr(start, colon - start);
      std::filesystem::path dir = seg.empty() ? std::filesystem::path(".") : std::filesystem::path(seg);
      if (std::filesystem::is_directory(dir, ec))
      {
        for (const auto &entry : std::filesystem::directory_iterator(dir, ec))
        {
          std::string fname = entry.path().filename().string();
          if (fname.starts_with(prefix) &&
              !entry.is_directory(ec) &&
              access(entry.path().c_str(), X_OK) == 0)
          {
            out.push_back(std::move(fname));
          }
        }
      }
      if (colon == std::string_view::npos)
      {
        break;
      }
      start = colon + 1;
    }
    return out;
  };

  return src;
}

static PromptVars buildPromptVars(const RuntimeContext &ctx)
{
  PromptVars pv;
  if (auto it = ctx.vars.find("USER"); it != ctx.vars.end() && !it->second.empty())
  {
    pv.user = it->second;
  }
  else if (struct passwd *pw = getpwuid(getuid()); pw != nullptr && pw->pw_name != nullptr)
  {
    pv.user = pw->pw_name;
  }
  char hostBuf[256] = {};
  if (gethostname(hostBuf, sizeof(hostBuf) - 1) == 0)
  {
    std::string h(hostBuf);
    size_t dot = h.find('.');
    pv.host = (dot != std::string::npos) ? h.substr(0, dot) : h;
  }
  pv.pwd = ctx.state.pwd;
  pv.home = ctx.state.home;
  pv.lastStatus = ctx.state.lastStatus;
  pv.isRoot = (geteuid() == 0);
  return pv;
}

static void writeAllStdout(std::string_view s)
{
  size_t off = 0;
  while (off < s.size())
  {
    ssize_t n = ::write(STDOUT_FILENO, s.data() + off, s.size() - off);
    if (n > 0)
    {
      off += static_cast<size_t>(n);
    }
    else if (n < 0 && errno == EINTR)
    {
      continue;
    }
    else
    {
      break;
    }
  }
}

static bool readInteractiveLine(
    const std::string &prompt,
    const RuntimeContext &ctx,
    std::string &outLine)
{
  RawTerminalGuard guard;
  if (!guard.active)
  {
    writeAllStdout(prompt);
    return static_cast<bool>(std::getline(std::cin, outLine));
  }

  std::string buf;
  size_t cursor = 0;
  const auto &entries = ctx.history.entries();
  size_t histIdx = entries.size();
  std::string savedCurrent;
  int tabCount = 0;

  auto readByte = [](char &ch) -> bool {
    while (true)
    {
      ssize_t n = ::read(STDIN_FILENO, &ch, 1);
      if (n > 0)
        return true;
      if (n == 0)
        return false;
      if (errno != EINTR)
        return false;
    }
  };

  auto redraw = [&](std::string_view p, std::string_view line, size_t cur) {
    std::string seq = "\r";
    seq += p;
    seq += line;
    seq += "\x1b[K";
    if (cur < line.size())
    {
      seq += "\x1b[" + std::to_string(line.size() - cur) + "D";
    }
    writeAllStdout(seq);
  };

  redraw(prompt, buf, cursor);

  char ch = 0;
  while (readByte(ch))
  {
    unsigned char uc = static_cast<unsigned char>(ch);

    if (uc == '\r' || uc == '\n')
    {
      writeAllStdout("\r\n");
      outLine = std::move(buf);
      return true;
    }

    if (uc == 0x03) // Ctrl-C
    {
      writeAllStdout("^C\r\n");
      outLine.clear();
      return true;
    }

    if (uc == 0x04) // Ctrl-D
    {
      if (buf.empty())
      {
        writeAllStdout("\r\n");
        return false;
      }
      if (cursor < buf.size())
      {
        buf.erase(cursor, 1);
        tabCount = 0;
        redraw(prompt, buf, cursor);
      }
      continue;
    }

    if (uc == 0x7f || uc == 0x08) // Backspace
    {
      if (cursor > 0)
      {
        buf.erase(cursor - 1, 1);
        --cursor;
        tabCount = 0;
        redraw(prompt, buf, cursor);
      }
      continue;
    }

    if (uc == 0x01) // Ctrl-A
    {
      cursor = 0;
      tabCount = 0;
      redraw(prompt, buf, cursor);
      continue;
    }

    if (uc == 0x05) // Ctrl-E
    {
      cursor = buf.size();
      tabCount = 0;
      redraw(prompt, buf, cursor);
      continue;
    }

    if (uc == 0x0b) // Ctrl-K
    {
      buf.erase(cursor);
      tabCount = 0;
      redraw(prompt, buf, cursor);
      continue;
    }

    if (uc == 0x15) // Ctrl-U
    {
      buf.erase(0, cursor);
      cursor = 0;
      tabCount = 0;
      redraw(prompt, buf, cursor);
      continue;
    }

    if (uc == 0x17) // Ctrl-W
    {
      size_t end = cursor;
      while (cursor > 0 && (buf[cursor - 1] == ' ' || buf[cursor - 1] == '\t'))
        --cursor;
      while (cursor > 0 && buf[cursor - 1] != ' ' && buf[cursor - 1] != '\t')
        --cursor;
      buf.erase(cursor, end - cursor);
      tabCount = 0;
      redraw(prompt, buf, cursor);
      continue;
    }

    if (uc == 0x0c) // Ctrl-L
    {
      writeAllStdout("\x1b[2J\x1b[H");
      tabCount = 0;
      redraw(prompt, buf, cursor);
      continue;
    }

    if (uc == 0x12) // Ctrl-R incremental reverse history search
    {
      std::string query;
      std::string matched;
      auto findMatch = [&]() {
        matched.clear();
        for (auto it = entries.rbegin(); it != entries.rend(); ++it)
        {
          if (query.empty() || it->find(query) != std::string::npos)
          {
            matched = *it;
            break;
          }
        }
      };
      findMatch();
      auto drawSearch = [&]() {
        std::string sp = "(reverse-i-search)`" + query + "': ";
        redraw(sp, matched, sp.size() + matched.size());
      };
      drawSearch();

      char sch = 0;
      bool accepted = false;
      while (readByte(sch))
      {
        unsigned char suc = static_cast<unsigned char>(sch);
        if (suc == '\r' || suc == '\n')
        {
          if (!matched.empty())
          {
            buf = matched;
            cursor = buf.size();
          }
          writeAllStdout("\r\n");
          outLine = std::move(buf);
          accepted = true;
          break;
        }
        if (suc == 0x07 || suc == 0x1b) // Ctrl-G / Esc
        {
          redraw(prompt, buf, cursor);
          break;
        }
        if (suc == 0x7f || suc == 0x08)
        {
          if (!query.empty())
            query.pop_back();
          findMatch();
          drawSearch();
        }
        else if (suc >= 0x20 && suc <= 0x7e)
        {
          query += sch;
          findMatch();
          drawSearch();
        }
      }
      if (accepted)
        return true;
      continue;
    }

    if (uc == 0x09) // Tab completion
    {
      CompletionSources sources = buildCompletionSources(ctx);
      CompletionResult res = collectCompletions(buf, cursor, sources);
      if (res.candidates.empty())
      {
        continue;
      }
      size_t tokLen = cursor - res.tokenStart;
      if (res.candidates.size() == 1)
      {
        std::string rep = res.candidates[0];
        if (!rep.ends_with('/'))
        {
          rep += ' ';
        }
        buf.replace(res.tokenStart, tokLen, rep);
        cursor = res.tokenStart + rep.size();
        tabCount = 0;
        redraw(prompt, buf, cursor);
      }
      else if (res.lcp.size() > tokLen)
      {
        buf.replace(res.tokenStart, tokLen, res.lcp);
        cursor = res.tokenStart + res.lcp.size();
        tabCount = 0;
        redraw(prompt, buf, cursor);
      }
      else if (++tabCount >= 2)
      {
        struct winsize ws{};
        size_t termCols = 80;
        if (ioctl(STDOUT_FILENO, TIOCGWINSZ, &ws) == 0 && ws.ws_col > 0)
        {
          termCols = ws.ws_col;
        }
        size_t maxLen = 1;
        for (const std::string &c : res.candidates)
        {
          maxLen = std::max(maxLen, c.size());
        }
        size_t colWidth = maxLen + 2;
        size_t numCols = std::max<size_t>(1, termCols / colWidth);
        std::string listing = "\r\n";
        for (size_t i = 0; i < res.candidates.size(); ++i)
        {
          listing += res.candidates[i];
          if ((i + 1) % numCols == 0 || i + 1 == res.candidates.size())
          {
            listing += "\r\n";
          }
          else
          {
            listing.append(colWidth - res.candidates[i].size(), ' ');
          }
        }
        writeAllStdout(listing);
        redraw(prompt, buf, cursor);
      }
      continue;
    }

    if (uc == 0x1b) // Escape sequence
    {
      char seq1 = 0;
      if (!readByte(seq1) || seq1 != '[')
        continue;
      char seq2 = 0;
      if (!readByte(seq2))
        continue;

      if (seq2 == 'A') // Up
      {
        if (histIdx > 0)
        {
          if (histIdx == entries.size())
            savedCurrent = buf;
          --histIdx;
          buf = entries[histIdx];
          cursor = buf.size();
          redraw(prompt, buf, cursor);
        }
      }
      else if (seq2 == 'B') // Down
      {
        if (histIdx < entries.size())
        {
          ++histIdx;
          buf = (histIdx == entries.size()) ? savedCurrent : entries[histIdx];
          cursor = buf.size();
          redraw(prompt, buf, cursor);
        }
      }
      else if (seq2 == 'C') // Right
      {
        if (cursor < buf.size())
        {
          ++cursor;
          redraw(prompt, buf, cursor);
        }
      }
      else if (seq2 == 'D') // Left
      {
        if (cursor > 0)
        {
          --cursor;
          redraw(prompt, buf, cursor);
        }
      }
      else if (seq2 == 'H') // Home
      {
        cursor = 0;
        redraw(prompt, buf, cursor);
      }
      else if (seq2 == 'F') // End
      {
        cursor = buf.size();
        redraw(prompt, buf, cursor);
      }
      else if (seq2 >= '0' && seq2 <= '9')
      {
        char seq3 = 0;
        if (readByte(seq3) && seq3 == '~')
        {
          if (seq2 == '1')
            cursor = 0;
          else if (seq2 == '4')
            cursor = buf.size();
          else if (seq2 == '3' && cursor < buf.size())
            buf.erase(cursor, 1);
          redraw(prompt, buf, cursor);
        }
      }
      tabCount = 0;
      continue;
    }

    if (uc >= 0x20 && uc <= 0x7e)
    {
      buf.insert(cursor, 1, ch);
      ++cursor;
      tabCount = 0;
      redraw(prompt, buf, cursor);
    }
  }

  return false;
}

void emitTuiStatus(int statusFd, const RuntimeContext &ctx)
{
  if (statusFd < 0)
  {
    return;
  }

  TuiSnapshot snap;
  snap.pwd = ctx.state.pwd;
  snap.lastStatus = ctx.state.lastStatus;

  for (const auto &[id, job] : ctx.jobs.jobs())
  {
    std::string st = "Running";
    if (job.state == JobState::Stopped) st = "Stopped";
    else if (job.state == JobState::Foreground) st = "Foreground";
    else if (job.state == JobState::Done) st = "Done";
    snap.jobs.push_back({id, job.pid, std::move(st), job.command});
  }

  const auto &hist = ctx.history.entries();
  size_t histStart = (hist.size() > 50) ? (hist.size() - 50) : 0;
  for (size_t i = histStart; i < hist.size(); ++i)
  {
    snap.history.push_back(hist[i]);
  }

  for (const auto &[k, v] : ctx.vars)
  {
    snap.vars.push_back({k, v, ctx.exportedVars.contains(k)});
  }
  std::sort(snap.vars.begin(), snap.vars.end(), [](const TuiKvEntry &a, const TuiKvEntry &b) {
    return a.name < b.name;
  });

  for (const auto &[k, v] : ctx.aliases)
  {
    snap.aliases.emplace_back(k, v);
  }
  std::sort(snap.aliases.begin(), snap.aliases.end(), [](const auto &a, const auto &b) {
    return a.first < b.first;
  });

  for (const auto &[name, _] : ctx.functions)
  {
    snap.functions.push_back(name);
  }
  std::sort(snap.functions.begin(), snap.functions.end());

  std::string payload = encodeTuiSnapshot(snap);
  size_t written = 0;
  while (written < payload.size())
  {
    ssize_t n = write(statusFd, payload.data() + written, payload.size() - written);
    if (n < 0)
    {
      if (errno == EINTR) continue;
      break;
    }
    if (n == 0) break;
    written += static_cast<size_t>(n);
  }
}

int main(int argc, char **argv)
{
  std::string shellName = (argc > 0 && argv != nullptr && argv[0] != nullptr) ? argv[0] : "shell";
  std::vector<std::string> positionalArgs;
  bool dashCMode = false;
  std::string dashCCmd;
  std::string scriptFile;
  int statusFd = -1;
  int argIdx = 1;

  if (argIdx < argc && argv[argIdx] != nullptr && std::string_view(argv[argIdx]) == "--status-fd")
  {
    if (argIdx + 1 >= argc || argv[argIdx + 1] == nullptr)
    {
      std::cerr << shellName << ": --status-fd: option requires an argument\n";
      return 2;
    }
    int parsedFd = -1;
    std::string_view fdStr(argv[argIdx + 1]);
    auto [ptr, ec] = std::from_chars(fdStr.data(), fdStr.data() + fdStr.size(), parsedFd);
    if (ec != std::errc{} || ptr != fdStr.data() + fdStr.size() || parsedFd < 0)
    {
      std::cerr << shellName << ": invalid --status-fd: " << fdStr << '\n';
      return 2;
    }
    statusFd = parsedFd;
    fcntl(statusFd, F_SETFD, FD_CLOEXEC);
    argIdx += 2;
  }

  if (argIdx < argc && argv[argIdx] != nullptr && std::string_view(argv[argIdx]) == "-c")
  {
    if (argIdx + 1 >= argc || argv[argIdx + 1] == nullptr)
    {
      std::cerr << shellName << ": -c: option requires an argument\n";
      return 2;
    }
    dashCMode = true;
    dashCCmd = argv[argIdx + 1];
    if (argIdx + 2 < argc && argv[argIdx + 2] != nullptr)
    {
      shellName = argv[argIdx + 2];
    }
    for (int i = argIdx + 3; i < argc; ++i)
    {
      if (argv[i] != nullptr)
      {
        positionalArgs.emplace_back(argv[i]);
      }
    }
  }
  else if (argIdx < argc && argv[argIdx] != nullptr)
  {
    scriptFile = argv[argIdx];
    shellName = argv[argIdx];
    for (int i = argIdx + 1; i < argc; ++i)
    {
      if (argv[i] != nullptr)
      {
        positionalArgs.emplace_back(argv[i]);
      }
    }
  }

  pid_t shellPid = getpid();
  bool isInteractive = (!dashCMode && scriptFile.empty() && isatty(STDIN_FILENO) == 1);
  pid_t shellPgid = getpid();
  if (isInteractive)
  {
    setpgid(0, shellPgid);
    tcsetpgrp(STDIN_FILENO, shellPgid);
    std::signal(SIGINT, SIG_IGN);
    std::signal(SIGQUIT, SIG_IGN);
    std::signal(SIGTSTP, SIG_IGN);
    std::signal(SIGTTIN, SIG_IGN);
    std::signal(SIGTTOU, SIG_IGN);
  }

  ShellState state;
  std::error_code cwdEc;
  auto cwd = std::filesystem::current_path(cwdEc);
  state.pwd = cwdEc ? "/" : cwd.string();

  const char *homeEnv = std::getenv("HOME");
  state.home = (homeEnv != nullptr) ? std::string(homeEnv) : state.pwd;
  state.isDirectory = [](const std::string &dir) {
    std::error_code ec;
    return std::filesystem::is_directory(dir, ec);
  };

  VarTable vars;
  std::unordered_set<std::string> exportedVars;
  if (environ != nullptr)
  {
    for (char **env = environ; *env != nullptr; ++env)
    {
      std::string_view entry(*env);
      size_t eq = entry.find('=');
      if (eq != std::string_view::npos && eq > 0)
      {
        std::string key(entry.substr(0, eq));
        vars[key] = std::string(entry.substr(eq + 1));
        exportedVars.insert(std::move(key));
      }
    }
  }
  vars["HOME"] = state.home;
  vars["PWD"] = state.pwd;
  exportedVars.insert("HOME");
  exportedVars.insert("PWD");

  HistoryList history;
  JobTable jobs;
  std::string initialPath;
  if (auto it = vars.find("PATH"); it != vars.end())
  {
    initialPath = it->second;
  }
  RuntimeContext ctx{
      state, vars, exportedVars, history, jobs, isInteractive, shellPgid, {}, std::move(initialPath), {},
      std::move(shellName), std::move(positionalArgs), shellPid, {}, false, {}, {}, 0, 0, 0, 0, false, 0};
  ctx.aliases["ll"] = "ls -ll";

  if (dashCMode)
  {
    executeCommandString(dashCCmd, ctx, nullptr);
  }
  else if (!scriptFile.empty())
  {
    std::ifstream ifs(scriptFile);
    if (!ifs)
    {
      std::cerr << ctx.shellName << ": " << scriptFile << ": " << std::strerror(errno) << '\n';
      return 127;
    }
    std::string scriptContent;
    std::string scriptLine;
    while (!state.shouldExit && std::getline(ifs, scriptLine))
    {
      if (!scriptContent.empty())
      {
        scriptContent += '\n';
      }
      scriptContent += scriptLine;
      if (isCompoundBlockComplete(scriptContent))
      {
        executeCommandString(scriptContent, ctx, &ifs);
        scriptContent.clear();
      }
    }
    if (!scriptContent.empty() && !state.shouldExit)
    {
      std::cerr << ctx.shellName << ": syntax error: unexpected end of file\n";
      state.lastStatus = 2;
    }
  }
  else
  {
    if (isInteractive)
    {
      if (!vars.contains("HISTFILE"))
      {
        vars["HISTFILE"] = state.home + "/.mysh_history";
      }
      if (!vars.contains("HISTSIZE"))
      {
        vars["HISTSIZE"] = "1000";
      }
      if (!vars.contains("PS1"))
      {
        vars["PS1"] = "\\w \\$ ";
      }
      if (!vars["HISTFILE"].empty())
      {
        history.loadFromFile(vars["HISTFILE"]);
      }
      std::string rcPath = state.home + "/.myshrc";
      std::error_code rcEc;
      if (std::filesystem::is_regular_file(rcPath, rcEc))
      {
        std::ifstream rcIfs(rcPath);
        if (rcIfs)
        {
          std::string rcContent;
          std::string rcLine;
          while (!state.shouldExit && std::getline(rcIfs, rcLine))
          {
            if (!rcContent.empty())
            {
              rcContent += '\n';
            }
            rcContent += rcLine;
            if (isCompoundBlockComplete(rcContent))
            {
              executeCommandString(rcContent, ctx, &rcIfs);
              rcContent.clear();
            }
          }
        }
      }
    }

    while (!state.shouldExit)
    {
      reapBackgroundJobs(jobs);
      jobs.reportDone(std::cout);
      emitTuiStatus(statusFd, ctx);

      std::string promptStr = "$ ";
      if (isInteractive)
      {
        std::string ps1 = vars.contains("PS1") ? vars["PS1"] : "\\w \\$ ";
        promptStr = formatPrompt(ps1, buildPromptVars(ctx));
      }
      else
      {
        std::cout << promptStr;
      }
      std::cout.flush();
      std::cerr.flush();

      std::string lineBuffer;
      bool eofIncomplete = false;
      bool gotEof = false;
      while (true)
      {
        std::string nextLine;
        bool ok = isInteractive
                      ? readInteractiveLine(lineBuffer.empty() ? promptStr : "> ", ctx, nextLine)
                      : static_cast<bool>(std::getline(std::cin, nextLine));
        if (!ok)
        {
          gotEof = true;
          if (!lineBuffer.empty())
          {
            std::cerr << "syntax error: unexpected end of file\n";
            state.lastStatus = 2;
            eofIncomplete = true;
          }
          break;
        }
        if (!lineBuffer.empty())
        {
          lineBuffer += '\n';
        }
        lineBuffer += nextLine;
        if (lineBuffer.empty() || isCompoundBlockComplete(lineBuffer))
        {
          break;
        }
        if (!isInteractive)
        {
          // Non-interactive continuation
        }
      }

      if (eofIncomplete)
      {
        break;
      }
      if (lineBuffer.empty() && gotEof)
      {
        break;
      }
      if (lineBuffer.empty())
      {
        continue;
      }

      auto histRes = expandHistory(lineBuffer, history.entries());
      if (!histRes.ok)
      {
        std::cerr << histRes.error << '\n';
        state.lastStatus = 1;
        continue;
      }
      if (histRes.expanded != lineBuffer)
      {
        std::cout << histRes.expanded << '\n';
      }
      history.record(histRes.expanded);

      executeCommandString(histRes.expanded, ctx, &std::cin);
    }
  }

  int finalCode = state.shouldExit ? state.exitCode : state.lastStatus;
  if (auto it = ctx.traps.find(0); it != ctx.traps.end())
  {
    std::string exitTrapCmd = std::move(it->second);
    ctx.traps.erase(it);
    if (!exitTrapCmd.empty())
    {
      state.shouldExit = false;
      executeCommandString(exitTrapCmd, ctx, nullptr);
      if (state.shouldExit)
      {
        finalCode = state.exitCode;
      }
    }
  }

  if (isInteractive)
  {
    size_t maxHist = 1000;
    if (auto it = vars.find("HISTSIZE"); it != vars.end())
    {
      size_t parsed = 0;
      auto [ptr, ec] = std::from_chars(it->second.data(), it->second.data() + it->second.size(), parsed);
      if (ec == std::errc{} && ptr == it->second.data() + it->second.size())
      {
        maxHist = parsed;
      }
    }
    if (auto it = vars.find("HISTFILE"); it != vars.end() && !it->second.empty())
    {
      history.saveToFile(it->second, maxHist);
    }
  }

  emitTuiStatus(statusFd, ctx);
  if (statusFd >= 0)
  {
    close(statusFd);
  }
  return finalCode;
}
