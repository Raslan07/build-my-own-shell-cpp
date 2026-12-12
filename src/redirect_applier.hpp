#pragma once

#include "redirects.hpp"
#include <charconv>
#include <functional>
#include <map>
#include <string>
#include <utility>
#include <vector>

struct ApplyRedirectsResult
{
  bool ok = true;
  std::vector<std::string> calls;
  std::map<int, std::string> fdTable;
  std::string error;
};

// Applies parsed redirections left-to-right against a simulated fd table.
inline ApplyRedirectsResult applyRedirects(
    const std::vector<Redirection> &redirects,
    const std::function<bool(const std::string &)> &fileExists = nullptr)
{
  std::map<int, std::string> fdTable = {{0, "terminal"}, {1, "terminal"}, {2, "terminal"}};
  std::vector<std::string> calls;

  auto allocLowestFreeFd = [&]() -> int {
    int fd = 0;
    while (fdTable.contains(fd))
    {
      ++fd;
    }
    return fd;
  };

  for (const Redirection &r : redirects)
  {
    if (r.op == TokenKind::DupOut || r.op == TokenKind::DupIn)
    {
      if (r.target == "-")
      {
        calls.push_back("CLOSE " + std::to_string(r.fd));
        fdTable.erase(r.fd);
        continue;
      }

      int srcFd = -1;
      const char *begin = r.target.data();
      const char *end = begin + r.target.size();
      auto [ptr, ec] = std::from_chars(begin, end, srcFd);
      if (ec != std::errc{} || ptr != end || srcFd < 0)
      {
        return {false, std::move(calls), std::move(fdTable), r.target + ": ambiguous redirect"};
      }
      if (!fdTable.contains(srcFd))
      {
        return {false, std::move(calls), std::move(fdTable), std::to_string(srcFd) + ": Bad file descriptor"};
      }

      calls.push_back("DUP2 " + std::to_string(srcFd) + " " + std::to_string(r.fd));
      fdTable[r.fd] = fdTable[srcFd];
      continue;
    }

    if (r.op == TokenKind::RedirectIn)
    {
      if (fileExists && !fileExists(r.target))
      {
        return {false, std::move(calls), std::move(fdTable), r.target + ": No such file or directory"};
      }

      int tempFd = allocLowestFreeFd();
      calls.push_back("OPEN " + r.target + " O_RDONLY -> " + std::to_string(tempFd));
      fdTable[tempFd] = r.target;

      if (tempFd != r.fd)
      {
        calls.push_back("DUP2 " + std::to_string(tempFd) + " " + std::to_string(r.fd));
        fdTable[r.fd] = r.target;
        calls.push_back("CLOSE " + std::to_string(tempFd));
        fdTable.erase(tempFd);
      }
      continue;
    }

    if (r.op == TokenKind::RedirectOut || r.op == TokenKind::RedirectAppend)
    {
      const std::string flags = (r.op == TokenKind::RedirectAppend)
                                    ? "O_WRONLY|O_CREAT|O_APPEND"
                                    : "O_WRONLY|O_CREAT|O_TRUNC";
      int tempFd = allocLowestFreeFd();
      calls.push_back("OPEN " + r.target + " " + flags + " -> " + std::to_string(tempFd));
      fdTable[tempFd] = r.target;

      if (tempFd != r.fd)
      {
        calls.push_back("DUP2 " + std::to_string(tempFd) + " " + std::to_string(r.fd));
        fdTable[r.fd] = r.target;
        calls.push_back("CLOSE " + std::to_string(tempFd));
        fdTable.erase(tempFd);
      }
      continue;
    }

    if (r.op == TokenKind::HereDoc || r.op == TokenKind::HereDocStrip)
    {
      calls.push_back("HEREDOC -> " + std::to_string(r.fd));
      fdTable[r.fd] = "heredoc";
      continue;
    }

    return {false, std::move(calls), std::move(fdTable), "unsupported redirection operator"};
  }

  return {true, std::move(calls), std::move(fdTable), ""};
}
