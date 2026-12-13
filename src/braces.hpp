#pragma once

#include <cctype>
#include <charconv>
#include <cstdlib>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace brace_detail
{

inline size_t skipDollarExpansion(std::string_view s, size_t dollarPos)
{
  if (dollarPos + 1 >= s.size())
  {
    return dollarPos + 1;
  }
  char next = s[dollarPos + 1];
  if (next == '{')
  {
    int depth = 1;
    bool inSingle = false;
    bool inDouble = false;
    for (size_t i = dollarPos + 2; i < s.size(); ++i)
    {
      char c = s[i];
      if (inSingle)
      {
        if (c == '\'') inSingle = false;
      }
      else if (inDouble)
      {
        if (c == '\\' && i + 1 < s.size()) ++i;
        else if (c == '"') inDouble = false;
      }
      else
      {
        if (c == '\\' && i + 1 < s.size()) ++i;
        else if (c == '\'') inSingle = true;
        else if (c == '"') inDouble = true;
        else if (c == '{') ++depth;
        else if (c == '}' && --depth == 0) return i + 1;
      }
    }
    return s.size();
  }
  if (next == '(')
  {
    int depth = 1;
    bool inSingle = false;
    bool inDouble = false;
    for (size_t i = dollarPos + 2; i < s.size(); ++i)
    {
      char c = s[i];
      if (inSingle)
      {
        if (c == '\'') inSingle = false;
      }
      else if (inDouble)
      {
        if (c == '\\' && i + 1 < s.size()) ++i;
        else if (c == '"') inDouble = false;
      }
      else
      {
        if (c == '\\' && i + 1 < s.size()) ++i;
        else if (c == '\'') inSingle = true;
        else if (c == '"') inDouble = true;
        else if (c == '(') ++depth;
        else if (c == ')' && --depth == 0) return i + 1;
      }
    }
    return s.size();
  }
  return dollarPos + 1;
}

inline bool parseSignedInt(std::string_view s, long long &out)
{
  if (s.empty())
  {
    return false;
  }
  const char *b = s.data();
  const char *e = b + s.size();
  if (*b == '+')
  {
    ++b;
    if (b == e || !std::isdigit(static_cast<unsigned char>(*b)))
    {
      return false;
    }
  }
  auto [ptr, ec] = std::from_chars(b, e, out);
  return ec == std::errc{} && ptr == e;
}

inline size_t zeroPadWidth(std::string_view s)
{
  if (!s.empty() && (s[0] == '-' || s[0] == '+'))
  {
    s.remove_prefix(1);
  }
  if (s.size() > 1 && s[0] == '0')
  {
    return s.size();
  }
  return 0;
}

inline std::string formatPaddedInt(long long val, size_t width)
{
  if (width == 0)
  {
    return std::to_string(val);
  }
  bool neg = val < 0;
  unsigned long long absVal = neg ? (0ULL - static_cast<unsigned long long>(val))
                                  : static_cast<unsigned long long>(val);
  std::string digits = std::to_string(absVal);
  if (digits.size() < width)
  {
    digits.insert(0, width - digits.size(), '0');
  }
  if (neg)
  {
    digits.insert(0, 1, '-');
  }
  return digits;
}

inline std::optional<std::vector<std::string>> tryExpandSequence(std::string_view inner)
{
  size_t firstDots = inner.find("..");
  if (firstDots == std::string_view::npos)
  {
    return std::nullopt;
  }
  size_t secondDots = inner.find("..", firstDots + 2);
  std::string_view startStr = inner.substr(0, firstDots);
  std::string_view endStr;
  std::string_view stepStr;
  if (secondDots == std::string_view::npos)
  {
    endStr = inner.substr(firstDots + 2);
  }
  else
  {
    if (inner.find("..", secondDots + 2) != std::string_view::npos)
    {
      return std::nullopt;
    }
    endStr = inner.substr(firstDots + 2, secondDots - (firstDots + 2));
    stepStr = inner.substr(secondDots + 2);
    if (stepStr.empty())
    {
      return std::nullopt;
    }
  }

  long long stepArg = 1;
  if (!stepStr.empty())
  {
    if (!parseSignedInt(stepStr, stepArg) || stepArg == 0)
    {
      return std::nullopt;
    }
  }

  long long startNum = 0;
  long long endNum = 0;
  if (parseSignedInt(startStr, startNum) && parseSignedInt(endStr, endNum))
  {
    size_t width = std::max(zeroPadWidth(startStr), zeroPadWidth(endStr));
    long long stepMag = std::abs(stepArg);
    std::vector<std::string> items;
    if (startNum <= endNum)
    {
      for (long long v = startNum; v <= endNum; v += stepMag)
      {
        items.push_back(formatPaddedInt(v, width));
        if (v > endNum - stepMag)
        {
          break;
        }
      }
    }
    else
    {
      for (long long v = startNum; v >= endNum; v -= stepMag)
      {
        items.push_back(formatPaddedInt(v, width));
        if (v < endNum + stepMag)
        {
          break;
        }
      }
    }
    return items;
  }

  if (startStr.size() == 1 && endStr.size() == 1 &&
      std::isalpha(static_cast<unsigned char>(startStr[0])) &&
      std::isalpha(static_cast<unsigned char>(endStr[0])))
  {
    int a = static_cast<unsigned char>(startStr[0]);
    int b = static_cast<unsigned char>(endStr[0]);
    long long stepMag = std::abs(stepArg);
    std::vector<std::string> items;
    if (a <= b)
    {
      for (int c = a; c <= b; c += static_cast<int>(stepMag))
      {
        items.emplace_back(1, static_cast<char>(c));
      }
    }
    else
    {
      for (int c = a; c >= b; c -= static_cast<int>(stepMag))
      {
        items.emplace_back(1, static_cast<char>(c));
      }
    }
    return items;
  }

  return std::nullopt;
}

} // namespace brace_detail

inline std::vector<std::string> expandBraces(std::string_view rawWord)
{
  bool inSingle = false;
  bool inDouble = false;

  for (size_t i = 0; i < rawWord.size(); ++i)
  {
    char c = rawWord[i];
    if (inSingle)
    {
      if (c == '\'') inSingle = false;
      continue;
    }
    if (inDouble)
    {
      if (c == '\\' && i + 1 < rawWord.size()) ++i;
      else if (c == '"') inDouble = false;
      continue;
    }

    if (c == '\\' && i + 1 < rawWord.size())
    {
      ++i;
      continue;
    }
    if (c == '\'')
    {
      inSingle = true;
      continue;
    }
    if (c == '"')
    {
      inDouble = true;
      continue;
    }
    if (c == '$')
    {
      size_t after = brace_detail::skipDollarExpansion(rawWord, i);
      if (after > i + 1)
      {
        i = after - 1;
      }
      continue;
    }
    if (c != '{')
    {
      continue;
    }

    int depth = 1;
    bool subSingle = false;
    bool subDouble = false;
    std::vector<size_t> commas;
    size_t closePos = std::string_view::npos;

    for (size_t j = i + 1; j < rawWord.size(); ++j)
    {
      char sc = rawWord[j];
      if (subSingle)
      {
        if (sc == '\'') subSingle = false;
        continue;
      }
      if (subDouble)
      {
        if (sc == '\\' && j + 1 < rawWord.size()) ++j;
        else if (sc == '"') subDouble = false;
        continue;
      }
      if (sc == '\\' && j + 1 < rawWord.size())
      {
        ++j;
        continue;
      }
      if (sc == '\'')
      {
        subSingle = true;
        continue;
      }
      if (sc == '"')
      {
        subDouble = true;
        continue;
      }
      if (sc == '$')
      {
        size_t after = brace_detail::skipDollarExpansion(rawWord, j);
        if (after > j + 1)
        {
          j = after - 1;
        }
        continue;
      }
      if (sc == '{')
      {
        ++depth;
      }
      else if (sc == '}')
      {
        --depth;
        if (depth == 0)
        {
          closePos = j;
          break;
        }
      }
      else if (sc == ',' && depth == 1)
      {
        commas.push_back(j);
      }
    }

    if (closePos == std::string_view::npos)
    {
      continue;
    }

    std::vector<std::string> items;
    if (!commas.empty())
    {
      size_t segStart = i + 1;
      for (size_t cp : commas)
      {
        items.emplace_back(rawWord.substr(segStart, cp - segStart));
        segStart = cp + 1;
      }
      items.emplace_back(rawWord.substr(segStart, closePos - segStart));
    }
    else
    {
      std::string_view inner = rawWord.substr(i + 1, closePos - (i + 1));
      auto seqOpt = brace_detail::tryExpandSequence(inner);
      if (!seqOpt.has_value())
      {
        continue;
      }
      items = std::move(*seqOpt);
    }

    std::string_view prefix = rawWord.substr(0, i);
    std::vector<std::string> suffixes = expandBraces(rawWord.substr(closePos + 1));
    std::vector<std::string> out;
    for (const std::string &item : items)
    {
      std::vector<std::string> expandedItems = expandBraces(item);
      for (const std::string &ei : expandedItems)
      {
        for (const std::string &suf : suffixes)
        {
          out.push_back(std::string(prefix) + ei + suf);
        }
      }
    }
    return out;
  }

  return {std::string(rawWord)};
}
