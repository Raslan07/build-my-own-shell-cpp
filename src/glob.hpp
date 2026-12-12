#pragma once

#include <algorithm>
#include <set>
#include <string>
#include <string_view>
#include <vector>

inline bool matchCharClass(std::string_view pattern, size_t &pi, char ch)
{
  size_t j = pi + 1;
  bool negate = false;
  if (j < pattern.size() && (pattern[j] == '!' || pattern[j] == '^'))
  {
    negate = true;
    ++j;
  }

  size_t classStart = j;
  if (j < pattern.size() && pattern[j] == ']')
  {
    ++j;
  }

  while (j < pattern.size() && pattern[j] != ']')
  {
    ++j;
  }

  if (j >= pattern.size())
  {
    if (ch == '[')
    {
      ++pi;
      return true;
    }
    return false;
  }

  unsigned char uch = static_cast<unsigned char>(ch);
  bool inSet = false;
  for (size_t k = classStart; k < j;)
  {
    if (k + 2 < j && pattern[k + 1] == '-')
    {
      unsigned char lo = static_cast<unsigned char>(pattern[k]);
      unsigned char hi = static_cast<unsigned char>(pattern[k + 2]);
      if (lo <= uch && uch <= hi)
      {
        inSet = true;
      }
      k += 3;
    }
    else
    {
      if (pattern[k] == ch)
      {
        inSet = true;
      }
      ++k;
    }
  }

  if (negate ? !inSet : inSet)
  {
    pi = j + 1;
    return true;
  }
  return false;
}

inline bool matchAtom(std::string_view pattern, size_t &pi, char ch)
{
  char p = pattern[pi];
  if (p == '?')
  {
    ++pi;
    return true;
  }
  if (p == '\\')
  {
    if (pi + 1 < pattern.size())
    {
      if (ch == pattern[pi + 1])
      {
        pi += 2;
        return true;
      }
      return false;
    }
    if (ch == '\\')
    {
      ++pi;
      return true;
    }
    return false;
  }
  if (p == '[')
  {
    return matchCharClass(pattern, pi, ch);
  }
  if (ch == p)
  {
    ++pi;
    return true;
  }
  return false;
}

// Iteratively matches one path component against a glob pattern (no exponential recursion).
inline bool matchComponent(std::string_view pattern, std::string_view name)
{
  if (!name.empty() && name[0] == '.')
  {
    if (pattern.empty() || pattern[0] != '.')
    {
      return false;
    }
  }

  size_t pi = 0;
  size_t ni = 0;
  size_t starPi = std::string_view::npos;
  size_t starNi = 0;

  while (ni < name.size())
  {
    if (pi < pattern.size() && pattern[pi] == '*')
    {
      starPi = pi++;
      starNi = ni;
    }
    else if (pi < pattern.size() && matchAtom(pattern, pi, name[ni]))
    {
      ++ni;
    }
    else if (starPi != std::string_view::npos)
    {
      pi = starPi + 1;
      ni = ++starNi;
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

inline std::vector<std::string_view> splitPathComponents(std::string_view path)
{
  std::vector<std::string_view> parts;
  size_t i = 0;
  while (i < path.size())
  {
    size_t slash = path.find('/', i);
    if (slash == std::string_view::npos)
    {
      parts.push_back(path.substr(i));
      break;
    }
    parts.push_back(path.substr(i, slash - i));
    i = slash + 1;
  }
  if (!path.empty() && path.back() == '/')
  {
    parts.push_back(std::string_view{});
  }
  return parts;
}

// Expands a glob pattern against a list of declared file paths (including implied directories).
inline std::vector<std::string> expandGlob(std::string_view pattern, const std::vector<std::string> &declaredFiles)
{
  std::set<std::string> allPaths;
  for (const std::string &file : declaredFiles)
  {
    allPaths.insert(file);
    for (size_t pos = file.find('/'); pos != std::string::npos; pos = file.find('/', pos + 1))
    {
      if (pos > 0)
      {
        allPaths.insert(file.substr(0, pos));
      }
    }
  }

  auto patParts = splitPathComponents(pattern);
  std::vector<std::string> matches;

  for (const std::string &candidate : allPaths)
  {
    auto candParts = splitPathComponents(candidate);
    if (candParts.size() != patParts.size())
    {
      continue;
    }

    bool allMatch = true;
    for (size_t i = 0; i < patParts.size(); ++i)
    {
      if (!matchComponent(patParts[i], candParts[i]))
      {
        allMatch = false;
        break;
      }
    }
    if (allMatch)
    {
      matches.push_back(candidate);
    }
  }

  if (matches.empty())
  {
    return {std::string(pattern)};
  }

  std::sort(matches.begin(), matches.end(), [](const std::string &a, const std::string &b) {
    return std::lexicographical_compare(
        a.begin(), a.end(), b.begin(), b.end(),
        [](unsigned char ca, unsigned char cb) { return ca < cb; });
  });
  return matches;
}
