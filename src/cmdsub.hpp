#pragma once

#include "expand.hpp"
#include <cctype>
#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

using CommandRunner = std::function<std::string(std::string_view)>;

inline std::optional<size_t> findMatchingParen(std::string_view s, size_t openParenPos)
{
  int depth = 1;
  bool inSingle = false;
  bool inDouble = false;

  for (size_t i = openParenPos + 1; i < s.size(); ++i)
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
    else if (c == '(')
    {
      ++depth;
    }
    else if (c == ')')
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

inline std::vector<std::string> splitCommandWords(std::string_view cmdLine)
{
  std::vector<std::string> words;
  std::string cur;
  bool hasWord = false;
  bool inSingle = false;
  bool inDouble = false;

  for (size_t i = 0; i < cmdLine.size(); ++i)
  {
    char c = cmdLine[i];
    if (inSingle)
    {
      if (c == '\'')
      {
        inSingle = false;
      }
      else
      {
        cur += c;
      }
      hasWord = true;
      continue;
    }

    if (inDouble)
    {
      if (c == '"')
      {
        inDouble = false;
      }
      else if (c == '\\' && i + 1 < cmdLine.size())
      {
        char next = cmdLine[i + 1];
        if (next == '$' || next == '`' || next == '"' || next == '\\')
        {
          cur += next;
          ++i;
        }
        else
        {
          cur += '\\';
        }
      }
      else
      {
        cur += c;
      }
      hasWord = true;
      continue;
    }

    if (c == ' ' || c == '\t' || c == '\n')
    {
      if (hasWord)
      {
        words.push_back(std::move(cur));
        cur.clear();
        hasWord = false;
      }
    }
    else if (c == '\'')
    {
      inSingle = true;
      hasWord = true;
    }
    else if (c == '"')
    {
      inDouble = true;
      hasWord = true;
    }
    else if (c == '\\' && i + 1 < cmdLine.size())
    {
      cur += cmdLine[++i];
      hasWord = true;
    }
    else
    {
      cur += c;
      hasWord = true;
    }
  }

  if (hasWord)
  {
    words.push_back(std::move(cur));
  }
  return words;
}

inline std::string joinWords(const std::vector<std::string> &words, size_t startIdx)
{
  std::string joined;
  for (size_t i = startIdx; i < words.size(); ++i)
  {
    if (i > startIdx)
    {
      joined += ' ';
    }
    joined += words[i];
  }
  return joined;
}

inline std::string runToyCommand(std::string_view cmdLine)
{
  auto words = splitCommandWords(cmdLine);
  if (words.empty())
  {
    return "";
  }

  const std::string &cmd = words[0];
  if (cmd == "echo")
  {
    bool noNewline = (words.size() > 1 && words[1] == "-n");
    std::string out = joinWords(words, noNewline ? 2 : 1);
    if (!noNewline)
    {
      out += '\n';
    }
    return out;
  }

  if (cmd == "printf")
  {
    if (words.size() < 2)
    {
      return "";
    }
    const std::string &fmt = words[1];
    std::string out;
    for (size_t i = 0; i < fmt.size(); ++i)
    {
      if (fmt[i] == '\\' && i + 1 < fmt.size())
      {
        char next = fmt[i + 1];
        if (next == 'n')
        {
          out += '\n';
          ++i;
          continue;
        }
        if (next == 't')
        {
          out += '\t';
          ++i;
          continue;
        }
        if (next == '\\')
        {
          out += '\\';
          ++i;
          continue;
        }
      }
      out += fmt[i];
    }
    return out;
  }

  if (cmd == "upper")
  {
    std::string out = joinWords(words, 1);
    for (char &ch : out)
    {
      ch = static_cast<char>(std::toupper(static_cast<unsigned char>(ch)));
    }
    return out;
  }

  if (cmd == "lower")
  {
    std::string out = joinWords(words, 1);
    for (char &ch : out)
    {
      ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
    }
    return out;
  }

  if (cmd == "len")
  {
    return std::to_string(joinWords(words, 1).size());
  }

  return "";
}

// Expands $(...) and variables while preserving quotes in the output text.
inline ExpandResult substituteCommands(std::string_view input, VarTable &vars, const CommandRunner &runner = runToyCommand)
{
  std::string out;
  bool inSingle = false;
  bool inDouble = false;

  for (size_t i = 0; i < input.size(); ++i)
  {
    char c = input[i];

    if (inSingle)
    {
      out += c;
      if (c == '\'')
      {
        inSingle = false;
      }
      continue;
    }

    if (c == '\\' && i + 1 < input.size())
    {
      out += c;
      out += input[++i];
      continue;
    }

    if (inDouble)
    {
      if (c == '"')
      {
        out += c;
        inDouble = false;
        continue;
      }
    }
    else
    {
      if (c == '\'')
      {
        out += c;
        inSingle = true;
        continue;
      }
      if (c == '"')
      {
        out += c;
        inDouble = true;
        continue;
      }
    }

    if (c == '$' && i + 1 < input.size())
    {
      if (input[i + 1] == '(')
      {
        auto closePos = findMatchingParen(input, i + 1);
        if (!closePos.has_value())
        {
          return {false, "", "unterminated command substitution"};
        }
        std::string_view inner = input.substr(i + 2, *closePos - (i + 2));
        ExpandResult innerRes = substituteCommands(inner, vars, runner);
        if (!innerRes.ok)
        {
          return innerRes;
        }
        std::string captured = runner ? runner(innerRes.output) : "";
        while (!captured.empty() && captured.back() == '\n')
        {
          captured.pop_back();
        }
        out += captured;
        i = *closePos;
        continue;
      }

      if (input[i + 1] == '{')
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
