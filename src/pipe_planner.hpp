#pragma once

#include <set>
#include <string>
#include <utility>
#include <vector>

struct PipePlanResult
{
  bool ok = true;
  std::vector<std::string> lines;
  std::string error;
};

// Plans pipe(), fork(), dup2(), close(), exec(), and wait() calls for a pipeline.
inline PipePlanResult planPipeline(const std::vector<std::vector<std::string>> &commands)
{
  if (commands.empty())
  {
    return {false, {}, "syntax error near unexpected token `|'"};
  }
  for (const auto &cmd : commands)
  {
    if (cmd.empty())
    {
      return {false, {}, "syntax error near unexpected token `|'"};
    }
  }

  std::set<int> openFds = {0, 1, 2};
  auto allocFd = [&]() -> int {
    int fd = 3;
    while (openFds.contains(fd))
    {
      ++fd;
    }
    openFds.insert(fd);
    return fd;
  };

  std::vector<std::string> lines;
  int prevRead = -1;
  const size_t n = commands.size();

  for (size_t k = 0; k < n; ++k)
  {
    int r = -1;
    int w = -1;
    if (k + 1 < n)
    {
      r = allocFd();
      w = allocFd();
      lines.push_back("PIPE " + std::to_string(r) + " " + std::to_string(w));
    }

    std::string childLine = "CHILD " + std::to_string(k);
    for (const std::string &word : commands[k])
    {
      childLine += ' ';
      childLine += word;
    }
    lines.push_back(std::move(childLine));

    if (prevRead != -1)
    {
      lines.push_back("DUP2 " + std::to_string(prevRead) + " 0");
    }
    if (k + 1 < n)
    {
      lines.push_back("DUP2 " + std::to_string(w) + " 1");
    }

    for (int fd : openFds)
    {
      if (fd >= 3)
      {
        lines.push_back("CLOSE " + std::to_string(fd));
      }
    }

    lines.push_back("EXEC " + commands[k][0]);

    if (prevRead != -1)
    {
      openFds.erase(prevRead);
      lines.push_back("PARENT CLOSE " + std::to_string(prevRead));
    }
    if (k + 1 < n)
    {
      openFds.erase(w);
      lines.push_back("PARENT CLOSE " + std::to_string(w));
      prevRead = r;
    }
    else
    {
      prevRead = -1;
    }
  }

  lines.push_back("PARENT WAIT " + std::to_string(n));
  return {true, std::move(lines), ""};
}
