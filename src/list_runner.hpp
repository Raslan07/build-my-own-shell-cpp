#pragma once

#include "pipeline.hpp"
#include <charconv>
#include <ostream>
#include <string>
#include <utility>
#include <vector>

enum class ListConnector
{
  None,
  And,
  Or,
  Semi
};

struct ListItem
{
  std::vector<std::string> words;
  ListConnector nextConnector = ListConnector::None;
};

struct ParseListResult
{
  bool ok = true;
  std::vector<ListItem> items;
  std::string error;
};

inline bool isListConnector(TokenKind kind)
{
  return kind == TokenKind::And || kind == TokenKind::Or || kind == TokenKind::Semi;
}

inline ListConnector toListConnector(TokenKind kind)
{
  switch (kind)
  {
  case TokenKind::And:
    return ListConnector::And;
  case TokenKind::Or:
    return ListConnector::Or;
  case TokenKind::Semi:
    return ListConnector::Semi;
  default:
    return ListConnector::None;
  }
}

// Parses a token stream into a validated command list connected by &&, ||, and ;.
inline ParseListResult parseCommandList(const std::vector<Token> &tokens)
{
  if (tokens.empty())
  {
    return {true, {}, ""};
  }

  std::vector<ListItem> items;
  std::vector<std::string> currentWords;
  bool expectCommand = true;

  for (const Token &tok : tokens)
  {
    if (tok.kind == TokenKind::Word)
    {
      currentWords.push_back(tok.text);
      expectCommand = false;
      continue;
    }

    if (!isListConnector(tok.kind))
    {
      return {false, {}, "unsupported operator `" + tok.text + "'"};
    }

    if (expectCommand || currentWords.empty())
    {
      return {false, {}, "syntax error near unexpected token `" + tok.text + "'"};
    }

    items.push_back({std::move(currentWords), toListConnector(tok.kind)});
    currentWords.clear();
    expectCommand = true;
  }

  if (!currentWords.empty())
  {
    items.push_back({std::move(currentWords), ListConnector::None});
  }
  else if (!items.empty() && items.back().nextConnector != ListConnector::Semi)
  {
    return {false, {}, "syntax error near unexpected token `newline'"};
  }

  return {true, std::move(items), ""};
}

inline int runToyListCommand(const std::vector<std::string> &words, int currentStatus, std::ostream &out, std::ostream &err)
{
  const std::string &cmd = words[0];
  if (cmd == "true")
  {
    return 0;
  }
  if (cmd == "false")
  {
    return 1;
  }
  if (cmd == "status")
  {
    if (words.size() < 2)
    {
      return 2;
    }
    long long val = 0;
    const char *begin = words[1].data();
    const char *end = begin + words[1].size();
    auto [ptr, ec] = std::from_chars(begin, end, val);
    if (ec != std::errc{} || ptr != end)
    {
      return 2;
    }
    return static_cast<int>(((val % 256) + 256) % 256);
  }
  if (cmd == "echo")
  {
    for (size_t i = 1; i < words.size(); ++i)
    {
      if (i > 1)
      {
        out << ' ';
      }
      out << (words[i] == "$?" ? std::to_string(currentStatus) : words[i]);
    }
    out << '\n';
    return 0;
  }

  err << cmd << ": command not found\n";
  return 127;
}

// Executes a validated command list left-to-right, returning the final $?.
inline int runCommandList(const std::vector<ListItem> &items, std::ostream &out, std::ostream &err, int initialStatus = 0)
{
  int status = initialStatus;
  ListConnector prev = ListConnector::Semi;

  for (size_t i = 0; i < items.size(); ++i)
  {
    bool shouldRun = (i == 0) ||
                     (prev == ListConnector::Semi) ||
                     (prev == ListConnector::And && status == 0) ||
                     (prev == ListConnector::Or && status != 0);

    if (shouldRun)
    {
      out << '+';
      for (const std::string &w : items[i].words)
      {
        out << ' ' << w;
      }
      out << '\n';
      status = runToyListCommand(items[i].words, status, out, err);
    }

    prev = items[i].nextConnector;
  }

  out << "status " << status << '\n';
  return status;
}
