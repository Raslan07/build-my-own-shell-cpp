#pragma once

#include <cstddef>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>

using VarTable = std::unordered_map<std::string, std::string>;

struct ExpandResult
{
  bool ok = true;
  std::string output;
  std::string error;
};

inline bool isVarNameStart(char c)
{
  return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '_';
}

inline bool isVarNameChar(char c)
{
  return isVarNameStart(c) || (c >= '0' && c <= '9');
}

inline size_t readVarNameLen(std::string_view s)
{
  if (s.empty() || !isVarNameStart(s[0]))
  {
    return 0;
  }
  size_t len = 1;
  while (len < s.size() && isVarNameChar(s[len]))
  {
    ++len;
  }
  return len;
}

inline std::optional<size_t> findMatchingBrace(std::string_view s, size_t openPos)
{
  int depth = 1;
  bool inSingle = false;
  bool inDouble = false;

  for (size_t i = openPos + 1; i < s.size(); ++i)
  {
    char c = s[i];
    if (inSingle)
    {
      if (c == '\'')
      {
        inSingle = false;
      }
      continue;
    }
    if (inDouble)
    {
      if (c == '\\' && i + 1 < s.size())
      {
        char next = s[i + 1];
        if (next == '$' || next == '`' || next == '"' || next == '\\')
        {
          ++i;
        }
      }
      else if (c == '"')
      {
        inDouble = false;
      }
      continue;
    }

    if (c == '\\' && i + 1 < s.size())
    {
      ++i;
    }
    else if (c == '\'')
    {
      inSingle = true;
    }
    else if (c == '"')
    {
      inDouble = true;
    }
    else if (c == '$' && i + 1 < s.size() && s[i + 1] == '{')
    {
      ++depth;
      ++i;
    }
    else if (c == '}')
    {
      --depth;
      if (depth == 0)
      {
        return i;
      }
    }
  }
  return std::nullopt;
}

inline ExpandResult expandLine(std::string_view input, VarTable &vars);

inline ExpandResult expandBracedParam(std::string_view inner, VarTable &vars)
{
  if (inner.empty())
  {
    return {false, "", "bad substitution"};
  }

  if (inner[0] == '#')
  {
    std::string_view name = inner.substr(1);
    if (name.empty() || readVarNameLen(name) != name.size())
    {
      return {false, "", "bad substitution"};
    }
    auto it = vars.find(std::string(name));
    size_t len = (it != vars.end()) ? it->second.size() : 0;
    return {true, std::to_string(len), ""};
  }

  size_t nameLen = readVarNameLen(inner);
  if (nameLen == 0)
  {
    return {false, "", "bad substitution"};
  }

  std::string name(inner.substr(0, nameLen));
  if (nameLen == inner.size())
  {
    auto it = vars.find(name);
    return {true, (it != vars.end()) ? it->second : "", ""};
  }

  if (inner.size() - nameLen < 2 || inner[nameLen] != ':')
  {
    return {false, "", "bad substitution"};
  }

  char op = inner[nameLen + 1];
  if (op != '-' && op != '=' && op != '+')
  {
    return {false, "", "bad substitution"};
  }

  std::string_view wordRaw = inner.substr(nameLen + 2);
  auto it = vars.find(name);
  bool isSetNonEmpty = (it != vars.end() && !it->second.empty());

  if (op == '+')
  {
    if (!isSetNonEmpty)
    {
      return {true, "", ""};
    }
    return expandLine(wordRaw, vars);
  }

  if (isSetNonEmpty)
  {
    return {true, it->second, ""};
  }

  ExpandResult wordRes = expandLine(wordRaw, vars);
  if (!wordRes.ok)
  {
    return wordRes;
  }
  if (op == '=')
  {
    vars[name] = wordRes.output;
  }
  return wordRes;
}

// Expands $NAME, ${NAME}, ${NAME:-/=/+word}, and ${#NAME} while performing quote removal.
inline ExpandResult expandLine(std::string_view input, VarTable &vars)
{
  std::string out;
  bool inSingle = false;
  bool inDouble = false;

  for (size_t i = 0; i < input.size(); ++i)
  {
    char c = input[i];

    if (inSingle)
    {
      if (c == '\'')
      {
        inSingle = false;
      }
      else
      {
        out += c;
      }
      continue;
    }

    if (inDouble)
    {
      if (c == '"')
      {
        inDouble = false;
        continue;
      }
      if (c == '\\')
      {
        if (i + 1 < input.size())
        {
          char next = input[i + 1];
          if (next == '$' || next == '`' || next == '"' || next == '\\')
          {
            out += next;
            ++i;
            continue;
          }
        }
        out += '\\';
        continue;
      }
    }
    else
    {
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
      if (c == '\\')
      {
        if (i + 1 < input.size())
        {
          out += input[++i];
        }
        else
        {
          out += '\\';
        }
        continue;
      }
    }

    if (c == '$')
    {
      if (i + 1 < input.size() && input[i + 1] == '{')
      {
        auto closePos = findMatchingBrace(input, i + 1);
        if (!closePos.has_value())
        {
          return {false, "", "bad substitution"};
        }
        std::string_view inner = input.substr(i + 2, *closePos - (i + 2));
        ExpandResult res = expandBracedParam(inner, vars);
        if (!res.ok)
        {
          return res;
        }
        out += res.output;
        i = *closePos;
        continue;
      }

      size_t nameLen = readVarNameLen(input.substr(i + 1));
      if (nameLen > 0)
      {
        std::string name(input.substr(i + 1, nameLen));
        auto it = vars.find(name);
        if (it != vars.end())
        {
          out += it->second;
        }
        i += nameLen;
        continue;
      }

      out += '$';
      continue;
    }

    out += c;
  }

  if (inSingle)
  {
    return {false, "", "unclosed single quote"};
  }
  if (inDouble)
  {
    return {false, "", "unclosed double quote"};
  }

  return {true, std::move(out), ""};
}
