#pragma once

#include "pipeline.hpp"
#include <istream>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

struct HereDocSpec
{
  std::string delimiter;
  bool expand;
  bool stripTabs;
};

struct HereDocBody
{
  std::string delimiter;
  bool expand;
  bool stripTabs;
  std::string body;
};

struct CollectHereDocsResult
{
  bool ok = true;
  std::vector<HereDocBody> heredocs;
  std::string error;
};

inline std::string stripLeadingTabs(std::string_view line)
{
  size_t firstNonTab = line.find_first_not_of('\t');
  if (firstNonTab == std::string_view::npos)
  {
    return "";
  }
  return std::string(line.substr(firstNonTab));
}

// Gathers bodies for all << and <<- operators on a command line in order.
inline CollectHereDocsResult collectHereDocs(const std::vector<Token> &tokens, std::istream &input)
{
  std::vector<HereDocSpec> specs;

  for (size_t i = 0; i < tokens.size(); ++i)
  {
    const Token &tok = tokens[i];
    if (tok.kind != TokenKind::HereDoc && tok.kind != TokenKind::HereDocStrip)
    {
      continue;
    }

    if (i + 1 >= tokens.size())
    {
      return {false, {}, "syntax error near unexpected token `newline'"};
    }
    if (tokens[i + 1].kind != TokenKind::Word)
    {
      return {false, {}, "syntax error near unexpected token `" + tokens[i + 1].text + "'"};
    }

    specs.push_back({
        tokens[i + 1].text,
        !tokens[i + 1].wasQuoted,
        tok.kind == TokenKind::HereDocStrip,
    });
    ++i;
  }

  std::vector<HereDocBody> heredocs;
  heredocs.reserve(specs.size());

  for (const HereDocSpec &spec : specs)
  {
    std::string body;
    std::string line;
    bool closed = false;

    while (std::getline(input, line))
    {
      if (!line.empty() && line.back() == '\r')
      {
        line.pop_back();
      }

      if (spec.stripTabs)
      {
        line = stripLeadingTabs(line);
      }

      if (line == spec.delimiter)
      {
        closed = true;
        break;
      }

      body += line;
      body += '\n';
    }

    if (!closed)
    {
      return {false, {}, "here-document delimited by end-of-file (wanted `" + spec.delimiter + "')"};
    }

    heredocs.push_back({spec.delimiter, spec.expand, spec.stripTabs, std::move(body)});
  }

  return {true, std::move(heredocs), ""};
}
