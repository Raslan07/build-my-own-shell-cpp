#include "builtins.hpp"
#include "expand.hpp"
#include "glob.hpp"
#include "heredoc.hpp"
#include "history.hpp"
#include "jobs.hpp"
#include "list_runner.hpp"
#include "pipeline.hpp"
#include "redirects.hpp"
#include "shell_capstone.hpp"

#include <algorithm>
#include <array>
#include <cerrno>
#include <charconv>
#include <csignal>
#include <cstdlib>
#include <cstring>
#include <fcntl.h>
#include <filesystem>
#include <iostream>
#include <sstream>
#include <string>
#include <string_view>
#include <sys/wait.h>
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
      "echo", "exit", "type", "pwd", "cd", "unset", "history", "export", "jobs", "fg", "bg", "hash"};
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

int executeCommandString(
    std::string_view input,
    RuntimeContext &ctx,
    std::istream *heredocStream);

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
        subState, subVars, subExported, ctx.history, subJobs, false, getpid(), ctx.cmdHash, ctx.cachedPathEnv};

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

  std::vector<Token> tokens;
  std::vector<bool> tokenAssignFlags;
  bool nextIsRedirTarget = false;

  for (const RawToken &rt : rawTokens)
  {
    if (rt.kind != TokenKind::Word)
    {
      tokens.push_back({rt.kind, rt.raw, false});
      tokenAssignFlags.push_back(false);
      nextIsRedirTarget = isRedirectOp(rt.kind);
      continue;
    }

    std::string assignName;
    std::string_view assignRhs;
    bool isAssign = !nextIsRedirTarget && isAssignmentWord(rt.raw, assignName, assignRhs);

    std::vector<LexedWord> expanded;
    std::string expErr;
    if (!expandWordToWords(rt.raw, vars, state.lastStatus, !nextIsRedirTarget && !isAssign, expanded, expErr, cmdRunner))
    {
      std::cerr << expErr << '\n';
      return 1;
    }

    for (LexedWord &w : expanded)
    {
      if (!nextIsRedirTarget && !isAssign && w.hasUnquotedGlob)
      {
        auto matches = expandGlobForFilesystem(w.globPattern);
        for (std::string &m : matches)
        {
          tokens.push_back({TokenKind::Word, std::move(m), w.hadQuotes});
          tokenAssignFlags.push_back(false);
        }
      }
      else
      {
        tokens.push_back({TokenKind::Word, std::move(w.text), w.hadQuotes});
        tokenAssignFlags.push_back(isAssign);
      }
    }
    nextIsRedirTarget = false;
  }

  auto pipeRes = parsePipeline(tokens);
  if (!pipeRes.ok)
  {
    std::cerr << pipeRes.error << '\n';
    return 2;
  }
  if (pipeRes.commands.empty())
  {
    return state.lastStatus;
  }

  const size_t n = pipeRes.commands.size();
  std::vector<ParseRedirectsResult> stages;
  std::vector<std::vector<bool>> stageAssignFlags;
  std::vector<std::vector<std::string>> stageHereDocs(n);
  stages.reserve(n);
  stageAssignFlags.reserve(n);

  size_t tokPos = 0;
  for (size_t i = 0; i < n; ++i)
  {
    const auto &cmdTokens = pipeRes.commands[i];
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
          argAssigns.push_back(tokenAssignFlags[tokPos + k]);
        }
        skipRedirTarget = false;
      }
      else
      {
        skipRedirTarget = isRedirectOp(t.kind);
      }
    }
    tokPos += cmdTokens.size() + 1; // +1 skips the '|' token

    for (const Redirection &r : redirRes.redirects)
    {
      if (r.op == TokenKind::HereDoc || r.op == TokenKind::HereDocStrip)
      {
        if (hereDocCursor < allHereDocs.size())
        {
          const HereDocBody &hd = allHereDocs[hereDocCursor++];
          stageHereDocs[i].push_back(
              hd.expand ? expandHereDocBody(hd.body, vars, state.lastStatus, cmdRunner) : hd.body);
        }
      }
    }

    stages.push_back(std::move(redirRes));
    stageAssignFlags.push_back(std::move(argAssigns));
  }

  std::vector<std::vector<std::pair<std::string, std::string>>> stagePrefixAssigns(n);
  for (size_t i = 0; i < n; ++i)
  {
    if (!allPreExpansionAssignments(stages[i].args, stageAssignFlags[i]))
    {
      size_t prefixCount = 0;
      while (prefixCount < stages[i].args.size() && stageAssignFlags[i][prefixCount])
      {
        std::string varName;
        std::string_view rhs;
        if (isAssignmentWord(stages[i].args[prefixCount], varName, rhs))
        {
          stagePrefixAssigns[i].emplace_back(std::move(varName), std::string(rhs));
        }
        ++prefixCount;
      }
      if (prefixCount > 0)
      {
        stages[i].args.erase(
            stages[i].args.begin(),
            stages[i].args.begin() + static_cast<std::vector<std::string>::difference_type>(prefixCount));
        stageAssignFlags[i].erase(
            stageAssignFlags[i].begin(),
            stageAssignFlags[i].begin() + static_cast<std::vector<bool>::difference_type>(prefixCount));
      }
    }
  }

  // Builtins and assignments run in-shell ONLY when alone, without redirections, without prefix assignments, and in foreground.
  if (n == 1 && stages[0].redirects.empty() && stagePrefixAssigns[0].empty() && !isBackground)
  {
    if (stages[0].args.empty())
    {
      return hasCmdSubStatus ? cmdSubStatus : state.lastStatus;
    }
    bool pureAssign = allPreExpansionAssignments(stages[0].args, stageAssignFlags[0]);
    if (runShellBuiltin(stages[0].args, stageAssignFlags[0], ctx, std::cout, std::cerr, true))
    {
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

  std::vector<std::string> stageResolvedExecs(n);
  std::vector<bool> stageHasPathPrefix(n, false);
  for (size_t i = 0; i < n; ++i)
  {
    for (const auto &[k, _] : stagePrefixAssigns[i])
    {
      if (k == "PATH")
      {
        stageHasPathPrefix[i] = true;
        break;
      }
    }
    if (!stages[i].args.empty() &&
        !isBuiltin(stages[i].args[0]) &&
        !allPreExpansionAssignments(stages[i].args, stageAssignFlags[i]) &&
        !stageHasPathPrefix[i])
    {
      stageResolvedExecs[i] = resolveCommandCached(stages[i].args[0], ctx);
    }
  }

  std::vector<pid_t> pids;
  pids.reserve(n);
  pid_t pgid = 0;

  std::cout.flush();
  std::cerr.flush();

  for (size_t i = 0; i < n; ++i)
  {
    std::cout.flush();
  std::cerr.flush();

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

      if (!applyChildRedirections(stages[i].redirects, stageHereDocs[i]))
      {
        _exit(1);
      }

      for (const auto &[k, v] : stagePrefixAssigns[i])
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

      if (runShellBuiltin(args, stageAssignFlags[i], ctx, std::cout, std::cerr, false))
      {
        std::cout.flush();
        std::cerr.flush();
        _exit(state.shouldExit ? state.exitCode : state.lastStatus);
      }

      std::string executable = stageHasPathPrefix[i]
                                   ? findExecutable(args[0], pathEnv)
                                   : stageResolvedExecs[i];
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

int executeCommandString(
    std::string_view input,
    RuntimeContext &ctx,
    std::istream *heredocStream)
{
  ShellState &state = ctx.state;
  std::string lexErr;
  auto rawTokens = rawTokenize(input, lexErr);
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

  // Split rawTokens on '&' (TokenKind::Background) into segments, then parse each segment with parseCommandList.
  struct BgSegment
  {
    std::vector<RawToken> tokens;
    bool isBackground = false;
  };
  std::vector<BgSegment> segments;
  std::vector<RawToken> curSeg;

  for (const RawToken &rt : rawTokens)
  {
    if (rt.kind == TokenKind::Background)
    {
      if (curSeg.empty())
      {
        std::cerr << "syntax error near unexpected token `&'\n";
        state.lastStatus = 2;
        return 2;
      }
      segments.push_back({std::move(curSeg), true});
      curSeg.clear();
    }
    else
    {
      curSeg.push_back(rt);
    }
  }
  if (!curSeg.empty())
  {
    segments.push_back({std::move(curSeg), false});
  }

  size_t hereDocCursor = 0;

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
    for (size_t i = 0; i < seg.tokens.size(); ++i)
    {
      if (isListConnector(seg.tokens[i].kind))
      {
        if (i == curBegin)
        {
          std::cerr << "syntax error near unexpected token `" << seg.tokens[i].raw << "'\n";
          state.lastStatus = 2;
          return 2;
        }
        slices.push_back({curBegin, i, toListConnector(seg.tokens[i].kind)});
        curBegin = i + 1;
      }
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
            itemRaw, hdRes.heredocs, hereDocCursor, ctx, seg.isBackground);
        if (state.shouldExit)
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

    if (state.shouldExit)
    {
      break;
    }
  }

  return state.shouldExit ? state.exitCode : state.lastStatus;
}

} // namespace

int main()
{
  bool isInteractive = (isatty(STDIN_FILENO) == 1);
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
  RuntimeContext ctx{state, vars, exportedVars, history, jobs, isInteractive, shellPgid, {}, std::move(initialPath)};

  while (!state.shouldExit)
  {
    reapBackgroundJobs(jobs);
    jobs.reportDone(std::cout);
    std::cout << "$ ";
    std::cout.flush();
    std::cerr.flush();

    std::string line;
    if (!std::getline(std::cin, line))
    {
      break;
    }

    auto histRes = expandHistory(line, history.entries());
    if (!histRes.ok)
    {
      std::cerr << histRes.error << '\n';
      state.lastStatus = 1;
      continue;
    }
    if (histRes.expanded != line)
    {
      std::cout << histRes.expanded << '\n';
    }
    history.record(histRes.expanded);

    executeCommandString(histRes.expanded, ctx, &std::cin);
  }

  return state.shouldExit ? state.exitCode : state.lastStatus;
}
