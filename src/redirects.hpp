#pragma once

#include "pipeline.hpp"
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

struct Redirection
{
  int fd;
  TokenKind op;
  std::string target;
};

struct ParseRedirectsResult
{
  bool ok = true;
  std::vector<std::string> args;
  std::vector<Redirection> redirects;
  std::string error;
};

inline bool isRedirectOp(TokenKind kind)
{
  switch (kind)
  {
  case TokenKind::RedirectIn:
  case TokenKind::RedirectOut:
  case TokenKind::RedirectAppend:
  case TokenKind::HereDoc:
  case TokenKind::HereDocStrip:
  case TokenKind::DupOut:
  case TokenKind::DupIn:
    return true;
  default:
    return false;
  }
}

inline int defaultRedirectFd(TokenKind kind)
{
  switch (kind)
  {
  case TokenKind::RedirectIn:
  case TokenKind::HereDoc:
  case TokenKind::HereDocStrip:
  case TokenKind::DupIn:
    return 0;
  default:
    return 1;
  }
}

// Splits one simple command's tokens into ordered arguments and redirections.
inline ParseRedirectsResult parseRedirects(const std::vector<Token> &tokens)
{
  std::vector<std::string> args;
  std::vector<Redirection> redirects;

  for (size_t i = 0; i < tokens.size(); ++i)
  {
    const Token &tok = tokens[i];

    if (tok.kind == TokenKind::Word)
    {
      args.push_back(tok.text);
      continue;
    }

    int fd = -1;
    if (tok.kind == TokenKind::IoNumber)
    {
      if (i + 1 >= tokens.size() || !isRedirectOp(tokens[i + 1].kind))
      {
        const std::string unexpected = (i + 1 >= tokens.size()) ? "newline" : tokens[i + 1].text;
        return {false, {}, {}, "syntax error near unexpected token `" + unexpected + "'"};
      }
      try
      {
        fd = std::stoi(tok.text);
      }
      catch (const std::exception &)
      {
        return {false, {}, {}, "syntax error near unexpected token `" + tok.text + "'"};
      }
      ++i;
    }

    const Token &opTok = tokens[i];
    if (!isRedirectOp(opTok.kind))
    {
      return {false, {}, {}, "syntax error near unexpected token `" + opTok.text + "'"};
    }

    if (fd < 0)
    {
      fd = defaultRedirectFd(opTok.kind);
    }

    if (i + 1 >= tokens.size())
    {
      return {false, {}, {}, "syntax error near unexpected token `newline'"};
    }
    if (tokens[i + 1].kind != TokenKind::Word)
    {
      return {false, {}, {}, "syntax error near unexpected token `" + tokens[i + 1].text + "'"};
    }

    redirects.push_back({fd, opTok.kind, tokens[i + 1].text});
    ++i;
  }

  return {true, std::move(args), std::move(redirects), ""};
}
