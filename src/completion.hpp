#pragma once

#include <algorithm>
#include <functional>
#include <set>
#include <string>
#include <string_view>
#include <vector>

struct CompletionRequest
{
  std::string_view buffer;
  size_t cursor = 0;
};

struct CompletionResult
{
  size_t tokenStart = 0;
  std::vector<std::string> candidates;
  std::string lcp;
};

struct CompletionSources
{
  std::vector<std::string> builtins;
  std::vector<std::string> aliases;
  std::vector<std::string> functions;
  std::vector<std::string> varNames;
  std::function<std::vector<std::string>(std::string_view dirPrefix, bool onlyExecutable)> listPathEntries;
  std::function<std::vector<std::string>(std::string_view prefix)> listPathExecutables;
};

inline std::string longestCommonPrefix(const std::vector<std::string> &items)
{
  if (items.empty())
  {
    return "";
  }
  size_t len = items[0].size();
  for (size_t i = 1; i < items.size(); ++i)
  {
    len = std::min(len, items[i].size());
    for (size_t j = 0; j < len; ++j)
    {
      if (items[i][j] != items[0][j])
      {
        len = j;
        break;
      }
    }
  }
  return items[0].substr(0, len);
}

namespace comp_detail
{

inline bool isTokenDelimiter(char c)
{
  return c == ' ' || c == '\t' || c == '|' || c == '&' || c == ';' ||
         c == '(' || c == ')' || c == '{' || c == '}' || c == '<' || c == '>';
}

inline bool isCommandSeparator(char c)
{
  return c == '|' || c == '&' || c == ';' || c == '(' || c == '{';
}

inline bool isCommandPosition(std::string_view buffer, size_t tokenStart)
{
  size_t i = tokenStart;
  while (i > 0 && (buffer[i - 1] == ' ' || buffer[i - 1] == '\t'))
  {
    --i;
  }
  if (i == 0)
  {
    return true;
  }
  if (isCommandSeparator(buffer[i - 1]))
  {
    return true;
  }

  size_t wordEnd = i;
  while (i > 0 && !isTokenDelimiter(buffer[i - 1]))
  {
    --i;
  }
  std::string_view prevWord = buffer.substr(i, wordEnd - i);
  return prevWord == "then" || prevWord == "do" || prevWord == "else" || prevWord == "elif";
}

} // namespace comp_detail

inline CompletionResult collectCompletions(
    std::string_view buffer,
    size_t cursor,
    const CompletionSources &src)
{
  cursor = std::min(cursor, buffer.size());
  size_t tokenStart = cursor;
  while (tokenStart > 0)
  {
    char prev = buffer[tokenStart - 1];
    if (prev == '{' && tokenStart >= 2 && buffer[tokenStart - 2] == '$')
    {
      tokenStart -= 2;
      break;
    }
    if (comp_detail::isTokenDelimiter(prev))
    {
      break;
    }
    --tokenStart;
  }

  std::string_view token = buffer.substr(tokenStart, cursor - tokenStart);
  bool cmdPos = comp_detail::isCommandPosition(buffer, tokenStart);

  std::set<std::string> unique;

  if (token.starts_with('$'))
  {
    bool braced = token.starts_with("${");
    std::string_view varPrefix = token.substr(braced ? 2 : 1);
    std::string prefixStr = braced ? "${" : "$";
    for (const std::string &v : src.varNames)
    {
      if (v.starts_with(varPrefix))
      {
        unique.insert(prefixStr + v);
      }
    }
  }
  else if (cmdPos && token.find('/') == std::string_view::npos)
  {
    auto addMatching = [&](const std::vector<std::string> &pool) {
      for (const std::string &item : pool)
      {
        if (item.starts_with(token))
        {
          unique.insert(item);
        }
      }
    };
    addMatching(src.builtins);
    addMatching(src.aliases);
    addMatching(src.functions);
    if (src.listPathExecutables)
    {
      for (const std::string &exe : src.listPathExecutables(token))
      {
        unique.insert(exe);
      }
    }
  }
  else if (src.listPathEntries)
  {
    for (const std::string &entry : src.listPathEntries(token, cmdPos))
    {
      unique.insert(entry);
    }
  }

  CompletionResult res;
  res.tokenStart = tokenStart;
  res.candidates.assign(unique.begin(), unique.end());
  res.lcp = longestCommonPrefix(res.candidates);
  return res;
}

struct PromptVars
{
  std::string user = "user";
  std::string host = "localhost";
  std::string pwd = "/";
  std::string home = "/";
  int lastStatus = 0;
  bool isRoot = false;
};

inline std::string formatPrompt(std::string_view ps1, const PromptVars &pv)
{
  auto shortenHome = [&](std::string_view pwd) -> std::string {
    if (pv.home.empty())
    {
      return std::string(pwd);
    }
    if (pwd == pv.home)
    {
      return "~";
    }
    if (pv.home != "/" && pwd.starts_with(pv.home) &&
        pwd.size() > pv.home.size() && pwd[pv.home.size()] == '/')
    {
      return "~" + std::string(pwd.substr(pv.home.size()));
    }
    return std::string(pwd);
  };

  std::string out;
  out.reserve(ps1.size());

  for (size_t i = 0; i < ps1.size(); ++i)
  {
    if (ps1[i] == '\\' && i + 1 < ps1.size())
    {
      char next = ps1[++i];
      switch (next)
      {
      case 'u':
        out += pv.user;
        break;
      case 'h':
        out += pv.host;
        break;
      case 'w':
        out += shortenHome(pv.pwd);
        break;
      case 'W':
      {
        std::string shortPwd = shortenHome(pv.pwd);
        if (shortPwd == "~" || shortPwd == "/")
        {
          out += shortPwd;
        }
        else
        {
          size_t slash = shortPwd.rfind('/');
          out += (slash == std::string::npos) ? shortPwd : shortPwd.substr(slash + 1);
        }
        break;
      }
      case '$':
        out += (pv.isRoot ? '#' : '$');
        break;
      case '?':
        out += std::to_string(pv.lastStatus);
        break;
      case '\\':
        out += '\\';
        break;
      case '[':
      case ']':
        break;
      default:
        out += '\\';
        out += next;
        break;
      }
    }
    else
    {
      out += ps1[i];
    }
  }

  return out;
}
