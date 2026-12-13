#pragma once

#include <cctype>
#include <charconv>
#include <fstream>
#include <iomanip>
#include <ostream>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

struct HistoryExpandResult
{
  bool ok = true;
  std::string expanded;
  std::string error;
};

class HistoryList
{
public:
  void record(std::string_view line)
  {
    bool hasNonSpace = false;
    for (char c : line)
    {
      if (!std::isspace(static_cast<unsigned char>(c)))
      {
        hasNonSpace = true;
        break;
      }
    }
    if (hasNonSpace)
    {
      entries_.emplace_back(line);
    }
  }

  void clear()
  {
    entries_.clear();
  }

  const std::vector<std::string> &entries() const
  {
    return entries_;
  }

  void printListing(std::ostream &out) const
  {
    for (size_t i = 0; i < entries_.size(); ++i)
    {
      out << std::setw(5) << (i + 1) << "  " << entries_[i] << '\n';
    }
  }

  bool loadFromFile(const std::string &path)
  {
    std::ifstream in(path);
    if (!in.is_open())
    {
      return false;
    }
    std::string line;
    while (std::getline(in, line))
    {
      if (!line.empty() && line.back() == '\r')
      {
        line.pop_back();
      }
      record(line);
    }
    return true;
  }

  bool saveToFile(const std::string &path, size_t maxEntries = 1000) const
  {
    std::ofstream out(path, std::ios::trunc);
    if (!out.is_open())
    {
      return false;
    }
    size_t start = (entries_.size() > maxEntries) ? (entries_.size() - maxEntries) : 0;
    for (size_t i = start; i < entries_.size(); ++i)
    {
      out << entries_[i] << '\n';
    }
    return out.good();
  }

  void trim(size_t maxEntries)
  {
    if (entries_.size() > maxEntries)
    {
      entries_.erase(entries_.begin(), entries_.begin() + static_cast<std::ptrdiff_t>(entries_.size() - maxEntries));
    }
  }

private:
  std::vector<std::string> entries_;
};

inline bool isHistoryStringDelimiter(char c)
{
  switch (c)
  {
  case ' ':
  case '\t':
  case ';':
  case '&':
  case '|':
  case '(':
  case ')':
  case '<':
  case '>':
  case '\'':
  case '"':
    return true;
  default:
    return false;
  }
}

inline std::vector<std::string> splitHistoryWords(std::string_view line)
{
  std::vector<std::string> words;
  std::string current;
  bool inWord = false;
  bool inSingle = false;
  bool inDouble = false;

  for (size_t i = 0; i < line.size(); ++i)
  {
    char c = line[i];

    if (inSingle)
    {
      current += c;
      if (c == '\'')
      {
        inSingle = false;
      }
      continue;
    }

    if (inDouble)
    {
      current += c;
      if (c == '\\' && i + 1 < line.size())
      {
        current += line[++i];
      }
      else if (c == '"')
      {
        inDouble = false;
      }
      continue;
    }

    if (c == '\\' && i + 1 < line.size())
    {
      inWord = true;
      current += c;
      current += line[++i];
      continue;
    }

    if (std::isspace(static_cast<unsigned char>(c)))
    {
      if (inWord)
      {
        words.push_back(std::move(current));
        current.clear();
        inWord = false;
      }
      continue;
    }

    inWord = true;
    current += c;
    if (c == '\'')
    {
      inSingle = true;
    }
    else if (c == '"')
    {
      inDouble = true;
    }
  }

  if (inWord)
  {
    words.push_back(std::move(current));
  }
  return words;
}

inline HistoryExpandResult expandQuickSub(std::string_view line, const std::vector<std::string> &entries)
{
  size_t second = line.find('^', 1);
  if (second == std::string_view::npos)
  {
    return {false, "", "bash: " + std::string(line) + ": substitution failed"};
  }

  std::string_view oldStr = line.substr(1, second - 1);
  size_t third = line.find('^', second + 1);
  std::string_view newStr = (third == std::string_view::npos)
                                ? line.substr(second + 1)
                                : line.substr(second + 1, third - second - 1);
  std::string_view tail = (third == std::string_view::npos)
                              ? std::string_view{}
                              : line.substr(third + 1);

  if (entries.empty() || oldStr.empty())
  {
    return {false, "", "bash: " + std::string(line) + ": substitution failed"};
  }

  const std::string &prev = entries.back();
  size_t pos = prev.find(oldStr);
  if (pos == std::string::npos)
  {
    return {false, "", "bash: " + std::string(line) + ": substitution failed"};
  }

  std::string out = prev.substr(0, pos);
  out += newStr;
  out += prev.substr(pos + oldStr.size());
  out += tail;
  return {true, std::move(out), ""};
}

// Performs raw-line history expansion (!!, !N, !-N, !$, !*, !string, ^old^new) before tokenizing.
inline HistoryExpandResult expandHistory(std::string_view line, const std::vector<std::string> &entries)
{
  if (!line.empty() && line[0] == '^')
  {
    return expandQuickSub(line, entries);
  }

  std::string out;
  bool inSingle = false;
  bool inDouble = false;

  for (size_t i = 0; i < line.size(); ++i)
  {
    char c = line[i];

    if (inSingle)
    {
      out += c;
      if (c == '\'')
      {
        inSingle = false;
      }
      continue;
    }

    if (c == '\\' && i + 1 < line.size())
    {
      out += c;
      out += line[++i];
      continue;
    }

    if (c == '\'' && !inDouble)
    {
      out += c;
      inSingle = true;
      continue;
    }

    if (c == '"')
    {
      out += c;
      inDouble = !inDouble;
      continue;
    }

    if (c == '!')
    {
      if (i + 1 >= line.size() || line[i + 1] == ' ' || line[i + 1] == '\t' ||
          line[i + 1] == '=' || line[i + 1] == '(')
      {
        out += '!';
        continue;
      }

      char next = line[i + 1];
      if (next == '!')
      {
        if (entries.empty())
        {
          return {false, "", "bash: !!: event not found"};
        }
        out += entries.back();
        ++i;
        continue;
      }

      if (next == '$')
      {
        if (entries.empty())
        {
          return {false, "", "bash: !$: event not found"};
        }
        auto words = splitHistoryWords(entries.back());
        if (!words.empty())
        {
          out += words.back();
        }
        ++i;
        continue;
      }

      if (next == '*')
      {
        if (entries.empty())
        {
          return {false, "", "bash: !*: event not found"};
        }
        auto words = splitHistoryWords(entries.back());
        for (size_t w = 1; w < words.size(); ++w)
        {
          if (w > 1)
          {
            out += ' ';
          }
          out += words[w];
        }
        ++i;
        continue;
      }

      if (std::isdigit(static_cast<unsigned char>(next)) ||
          (next == '-' && i + 2 < line.size() && std::isdigit(static_cast<unsigned char>(line[i + 2]))))
      {
        size_t start = i + 1;
        size_t end = (next == '-') ? start + 1 : start;
        while (end < line.size() && std::isdigit(static_cast<unsigned char>(line[end])))
        {
          ++end;
        }
        std::string designator(line.substr(i, end - i));
        long long n = 0;
        const char *numBegin = line.data() + ((next == '-') ? start + 1 : start);
        const char *numEnd = line.data() + end;
        auto [ptr, ec] = std::from_chars(numBegin, numEnd, n);

        if (ec != std::errc{} || ptr != numEnd || n <= 0)
        {
          return {false, "", "bash: " + designator + ": event not found"};
        }

        long long idx = (next == '-')
                            ? static_cast<long long>(entries.size()) - n
                            : n - 1;
        if (idx < 0 || idx >= static_cast<long long>(entries.size()))
        {
          return {false, "", "bash: " + designator + ": event not found"};
        }

        out += entries[static_cast<size_t>(idx)];
        i = end - 1;
        continue;
      }

      size_t end = i + 1;
      while (end < line.size() && !isHistoryStringDelimiter(line[end]))
      {
        ++end;
      }
      if (end == i + 1)
      {
        out += '!';
        continue;
      }
      std::string_view prefix = line.substr(i + 1, end - (i + 1));
      std::string designator(line.substr(i, end - i));

      bool found = false;
      for (auto it = entries.rbegin(); it != entries.rend(); ++it)
      {
        if (it->starts_with(prefix))
        {
          out += *it;
          found = true;
          break;
        }
      }
      if (!found)
      {
        return {false, "", "bash: " + designator + ": event not found"};
      }
      i = end - 1;
      continue;
    }

    out += c;
  }

  return {true, std::move(out), ""};
}
