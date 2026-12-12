#pragma once

#include <charconv>
#include <functional>
#include <optional>
#include <ostream>
#include <string>
#include <string_view>
#include <vector>

struct ShellState
{
  std::string pwd = "/";
  std::optional<std::string> oldpwd;
  std::string home = "/";
  int lastStatus = 0;
  bool shouldExit = false;
  int exitCode = 0;
  std::function<bool(const std::string &)> isDirectory;
};

// Textually normalizes an absolute path (logical `cd -L` behavior).
inline std::string normalizePath(std::string_view path)
{
  std::vector<std::string_view> parts;
  size_t i = 0;

  while (i < path.size())
  {
    while (i < path.size() && path[i] == '/')
    {
      ++i;
    }
    if (i >= path.size())
    {
      break;
    }

    size_t end = path.find('/', i);
    if (end == std::string_view::npos)
    {
      end = path.size();
    }

    std::string_view seg = path.substr(i, end - i);
    if (seg == "..")
    {
      if (!parts.empty())
      {
        parts.pop_back();
      }
    }
    else if (seg != ".")
    {
      parts.push_back(seg);
    }

    i = end;
  }

  if (parts.empty())
  {
    return "/";
  }

  std::string out;
  for (std::string_view seg : parts)
  {
    out += '/';
    out += seg;
  }
  return out;
}

inline void runPwd(ShellState &state, std::ostream &out)
{
  out << state.pwd << '\n';
  state.lastStatus = 0;
}

inline void runCd(const std::vector<std::string> &args, ShellState &state, std::ostream &out, std::ostream &err)
{
  if (args.size() > 2)
  {
    err << "cd: too many arguments\n";
    state.lastStatus = 1;
    return;
  }

  std::string rawTarget;
  std::string typedArg;
  bool printNewDir = false;

  if (args.size() == 1)
  {
    if (state.home.empty())
    {
      err << "cd: HOME not set\n";
      state.lastStatus = 1;
      return;
    }
    rawTarget = state.home;
    typedArg = state.home;
  }
  else if (args[1] == "-")
  {
    if (!state.oldpwd.has_value())
    {
      err << "cd: OLDPWD not set\n";
      state.lastStatus = 1;
      return;
    }
    rawTarget = *state.oldpwd;
    typedArg = *state.oldpwd;
    printNewDir = true;
  }
  else if (args[1] == "~")
  {
    if (state.home.empty())
    {
      err << "cd: HOME not set\n";
      state.lastStatus = 1;
      return;
    }
    rawTarget = state.home;
    typedArg = args[1];
  }
  else if (args[1].starts_with("~/"))
  {
    if (state.home.empty())
    {
      err << "cd: HOME not set\n";
      state.lastStatus = 1;
      return;
    }
    rawTarget = state.home + args[1].substr(1);
    typedArg = args[1];
  }
  else
  {
    rawTarget = args[1];
    typedArg = args[1];
  }

  std::string joined = rawTarget.starts_with('/')
                           ? rawTarget
                           : (state.pwd == "/" ? "/" : state.pwd + "/") + rawTarget;
  std::string normalized = normalizePath(joined);

  if (!state.isDirectory || !state.isDirectory(normalized))
  {
    err << "cd: " << typedArg << ": No such file or directory\n";
    state.lastStatus = 1;
    return;
  }

  state.oldpwd = state.pwd;
  state.pwd = normalized;
  state.lastStatus = 0;

  if (printNewDir)
  {
    out << state.pwd << '\n';
  }
}

inline void runExit(const std::vector<std::string> &args, ShellState &state, std::ostream &err)
{
  if (args.size() == 1)
  {
    state.exitCode = ((state.lastStatus % 256) + 256) % 256;
    state.lastStatus = state.exitCode;
    state.shouldExit = true;
    return;
  }

  if (args.size() > 2)
  {
    err << "exit: too many arguments\n";
    state.lastStatus = 1;
    return;
  }

  const std::string &arg = args[1];
  long long value = 0;
  const char *begin = arg.data();
  const char *end = begin + arg.size();
  bool invalidLeadingPlus = false;
  if (begin < end && *begin == '+')
  {
    ++begin;
    if (begin == end || *begin < '0' || *begin > '9')
    {
      invalidLeadingPlus = true;
    }
  }
  auto [ptr, ec] = std::from_chars(begin, end, value);

  if (invalidLeadingPlus || ec != std::errc{} || ptr != end)
  {
    err << "exit: " << arg << ": numeric argument required\n";
    state.lastStatus = 2;
    state.exitCode = 2;
    state.shouldExit = true;
    return;
  }

  int mod = static_cast<int>(((value % 256) + 256) % 256);
  state.exitCode = mod;
  state.lastStatus = mod;
  state.shouldExit = true;
}

// Dispatches cd, pwd, and exit built-ins. Returns true if handled.
inline bool dispatchBuiltin(const std::vector<std::string> &args, ShellState &state, std::ostream &out, std::ostream &err)
{
  if (args.empty())
  {
    return false;
  }

  if (args[0] == "pwd")
  {
    runPwd(state, out);
    return true;
  }
  if (args[0] == "cd")
  {
    runCd(args, state, out, err);
    return true;
  }
  if (args[0] == "exit")
  {
    runExit(args, state, err);
    return true;
  }
  return false;
}
