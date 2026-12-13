#pragma once

#include <string>
#include <utility>
#include <vector>

enum class TokenKind
{
  Word,
  Pipe,
  Or,
  And,
  Semi,
  Background,
  RedirectIn,
  RedirectOut,
  RedirectAppend,
  HereDoc,
  HereDocStrip,
  DupOut,
  DupIn,
  IoNumber,
  LParen,
  RParen
};

struct Token
{
  TokenKind kind;
  std::string text;
  bool wasQuoted = false;
};

struct ParsePipelineResult
{
  bool ok = true;
  std::vector<std::vector<Token>> commands;
  std::string error;
};

// Splits a token stream into pipeline commands on unquoted `|` operators.
inline ParsePipelineResult parsePipeline(const std::vector<Token> &tokens)
{
  if (tokens.empty())
  {
    return {true, {}, ""};
  }

  std::vector<std::vector<Token>> commands;
  std::vector<Token> current;

  for (const Token &tok : tokens)
  {
    if (tok.kind == TokenKind::Pipe)
    {
      if (current.empty())
      {
        return {false, {}, "syntax error near unexpected token `|'"};
      }
      commands.push_back(std::move(current));
      current.clear();
    }
    else
    {
      current.push_back(tok);
    }
  }

  if (current.empty())
  {
    return {false, {}, "syntax error near unexpected token `|'"};
  }
  commands.push_back(std::move(current));

  return {true, std::move(commands), ""};
}
