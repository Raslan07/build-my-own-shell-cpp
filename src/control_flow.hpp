#pragma once

#include "glob.hpp"
#include "shell_capstone.hpp"
#include <string>
#include <string_view>
#include <vector>

namespace cf_detail
{

inline bool isCommandStartPrev(const std::vector<RawToken> &tokens)
{
  if (tokens.empty())
  {
    return true;
  }
  const RawToken &last = tokens.back();
  if (last.kind == TokenKind::Semi || last.kind == TokenKind::Pipe ||
      last.kind == TokenKind::And || last.kind == TokenKind::Or ||
      last.kind == TokenKind::Background || last.kind == TokenKind::LParen)
  {
    return true;
  }
  if (last.kind == TokenKind::Word)
  {
    return last.raw == "{" || last.raw == "then" || last.raw == "do" ||
           last.raw == "else" || last.raw == "elif" || last.raw == "if" ||
           last.raw == "while" || last.raw == "until" || last.raw == "in";
  }
  return false;
}

inline std::string stripLineContinuations(std::string_view script, bool &trailingBackslash)
{
  std::string out;
  out.reserve(script.size());
  bool inSingle = false;
  trailingBackslash = false;

  for (size_t i = 0; i < script.size(); ++i)
  {
    char c = script[i];
    if (inSingle)
    {
      out += c;
      if (c == '\'')
      {
        inSingle = false;
      }
      continue;
    }

    if (c == '\\')
    {
      if (i + 1 >= script.size())
      {
        trailingBackslash = true;
        out += c;
        break;
      }
      if (script[i + 1] == '\n')
      {
        ++i;
        continue;
      }
      if (script[i + 1] == '\r' && i + 2 < script.size() && script[i + 2] == '\n')
      {
        i += 2;
        continue;
      }
      out += c;
      out += script[++i];
      continue;
    }

    if (c == '\'')
    {
      inSingle = true;
    }
    out += c;
  }
  return out;
}

inline bool isNextCmdStartAfter(const RawToken &tok)
{
  if (tok.kind == TokenKind::Semi || tok.kind == TokenKind::Pipe ||
      tok.kind == TokenKind::And || tok.kind == TokenKind::Or ||
      tok.kind == TokenKind::Background || tok.kind == TokenKind::LParen ||
      tok.kind == TokenKind::RParen)
  {
    return true;
  }
  if (tok.kind == TokenKind::Word)
  {
    return tok.raw == "{" || tok.raw == "then" || tok.raw == "do" ||
           tok.raw == "else" || tok.raw == "elif" || tok.raw == "if" ||
           tok.raw == "while" || tok.raw == "until";
  }
  return false;
}

struct CompoundDepth
{
  int paren = 0;
  int brace = 0;
  int ifCnt = 0;
  int loopCnt = 0;
  int caseCnt = 0;

  bool isZero() const
  {
    return paren == 0 && brace == 0 && ifCnt == 0 && loopCnt == 0 && caseCnt == 0;
  }

  void update(const RawToken &tok, bool atCmdStart)
  {
    if (tok.kind == TokenKind::LParen)
    {
      ++paren;
      return;
    }
    if (tok.kind == TokenKind::RParen)
    {
      if (paren > 0)
      {
        --paren;
      }
      return;
    }
    if (tok.kind != TokenKind::Word || !atCmdStart)
    {
      return;
    }
    if (tok.raw == "{") ++brace;
    else if (tok.raw == "}" && brace > 0) --brace;
    else if (tok.raw == "if") ++ifCnt;
    else if (tok.raw == "fi" && ifCnt > 0) --ifCnt;
    else if (tok.raw == "while" || tok.raw == "until" || tok.raw == "for") ++loopCnt;
    else if (tok.raw == "done" && loopCnt > 0) --loopCnt;
    else if (tok.raw == "case") ++caseCnt;
    else if (tok.raw == "esac" && caseCnt > 0) --caseCnt;
  }
};

} // namespace cf_detail

inline std::vector<RawToken> tokenizeScript(std::string_view script, std::string &err)
{
  bool trailingBackslash = false;
  std::string cleaned = cf_detail::stripLineContinuations(script, trailingBackslash);
  std::string_view line = cleaned;

  std::vector<RawToken> tokens;
  size_t i = 0;

  while (i < line.size())
  {
    while (i < line.size() && (line[i] == ' ' || line[i] == '\t' || line[i] == '\r'))
    {
      ++i;
    }
    if (i >= line.size())
    {
      break;
    }

    if (line[i] == '#')
    {
      while (i < line.size() && line[i] != '\n')
      {
        ++i;
      }
      continue;
    }

    if (line[i] == '\n')
    {
      if (!cf_detail::isCommandStartPrev(tokens))
      {
        tokens.push_back({TokenKind::Semi, ";"});
      }
      ++i;
      continue;
    }

    if (isCapstoneOpStart(line[i]))
    {
      if (i + 1 < line.size())
      {
        std::string two = std::string(line.substr(i, 2));
        if (two == "||") { tokens.push_back({TokenKind::Or, two}); i += 2; continue; }
        if (two == "&&") { tokens.push_back({TokenKind::And, two}); i += 2; continue; }
        if (two == ">>") { tokens.push_back({TokenKind::RedirectAppend, two}); i += 2; continue; }
        if (two == "<<")
        {
          if (i + 2 < line.size() && line[i + 2] == '-')
          {
            tokens.push_back({TokenKind::HereDocStrip, "<<-"});
            i += 3;
          }
          else
          {
            tokens.push_back({TokenKind::HereDoc, "<<"});
            i += 2;
          }
          continue;
        }
        if (two == ">&") { tokens.push_back({TokenKind::DupOut, two}); i += 2; continue; }
        if (two == "<&") { tokens.push_back({TokenKind::DupIn, two}); i += 2; continue; }
      }
      char op = line[i++];
      if (op == '|') tokens.push_back({TokenKind::Pipe, "|"});
      else if (op == ';') tokens.push_back({TokenKind::Semi, ";"});
      else if (op == '&') tokens.push_back({TokenKind::Background, "&"});
      else if (op == '<') tokens.push_back({TokenKind::RedirectIn, "<"});
      else if (op == '>') tokens.push_back({TokenKind::RedirectOut, ">"});
      else if (op == '(') tokens.push_back({TokenKind::LParen, "("});
      else if (op == ')') tokens.push_back({TokenKind::RParen, ")"});
      continue;
    }

    size_t start = i;
    bool inSingle = false;
    bool inDouble = false;

    while (i < line.size())
    {
      char c = line[i];
      if (inSingle)
      {
        if (c == '\'') inSingle = false;
        ++i;
        continue;
      }
      if (inDouble)
      {
        if (c == '\\' && i + 1 < line.size())
        {
          char next = line[i + 1];
          if (next == '$' || next == '`' || next == '"' || next == '\\')
          {
            i += 2;
          }
          else
          {
            ++i;
          }
          continue;
        }
        if (c == '$' && i + 1 < line.size() && line[i + 1] == '(')
        {
          auto closePos = findMatchingParen(line, i + 1);
          if (!closePos.has_value())
          {
            err = "unterminated command substitution";
            return {};
          }
          i = *closePos + 1;
          continue;
        }
        if (c == '`')
        {
          auto closePos = findMatchingBacktick(line, i);
          if (!closePos.has_value())
          {
            err = "unterminated command substitution";
            return {};
          }
          i = *closePos + 1;
          continue;
        }
        if (c == '"') inDouble = false;
        ++i;
        continue;
      }

      if (c == '\\' && i + 1 < line.size()) { i += 2; continue; }
      if (c == '\'') { inSingle = true; ++i; continue; }
      if (c == '"') { inDouble = true; ++i; continue; }
      if (c == '$' && i + 1 < line.size() && line[i + 1] == '(')
      {
        auto closePos = findMatchingParen(line, i + 1);
        if (!closePos.has_value())
        {
          err = "unterminated command substitution";
          return {};
        }
        i = *closePos + 1;
        continue;
      }
      if (c == '`')
      {
        auto closePos = findMatchingBacktick(line, i);
        if (!closePos.has_value())
        {
          err = "unterminated command substitution";
          return {};
        }
        i = *closePos + 1;
        continue;
      }
      if (c == ' ' || c == '\t' || c == '\r' || c == '\n' || isCapstoneOpStart(c))
      {
        break;
      }
      ++i;
    }

    if (inSingle) { err = "unclosed single quote"; return {}; }
    if (inDouble) { err = "unclosed double quote"; return {}; }

    std::string word(line.substr(start, i - start));
    if (i < line.size() && (line[i] == '<' || line[i] == '>') && isAllDigits(word))
    {
      tokens.push_back({TokenKind::IoNumber, std::move(word)});
    }
    else
    {
      tokens.push_back({TokenKind::Word, std::move(word)});
    }
  }

  return tokens;
}

inline bool isCompoundBlockComplete(std::string_view script)
{
  bool trailingBackslash = false;
  cf_detail::stripLineContinuations(script, trailingBackslash);
  if (trailingBackslash)
  {
    return false;
  }

  std::string err;
  auto tokens = tokenizeScript(script, err);
  if (!err.empty())
  {
    return false;
  }
  if (tokens.empty())
  {
    return true;
  }

  TokenKind lastKind = tokens.back().kind;
  if (lastKind == TokenKind::Pipe || lastKind == TokenKind::And || lastKind == TokenKind::Or)
  {
    return false;
  }

  int parenDepth = 0;
  int braceDepth = 0;
  int ifDepth = 0;
  int loopDepth = 0;
  int caseDepth = 0;
  bool inCaseHeader = false;
  bool inCasePattern = false;
  bool atCmdStart = true;

  for (size_t i = 0; i < tokens.size(); ++i)
  {
    const RawToken &tok = tokens[i];

    if (inCaseHeader)
    {
      if (tok.kind == TokenKind::Word && tok.raw == "in")
      {
        inCaseHeader = false;
        inCasePattern = true;
      }
      atCmdStart = false;
      continue;
    }

    if (inCasePattern)
    {
      if (tok.kind == TokenKind::Word && tok.raw == "esac" && caseDepth > 0)
      {
        --caseDepth;
        inCasePattern = false;
        atCmdStart = false;
      }
      else if (tok.kind == TokenKind::RParen)
      {
        inCasePattern = false;
        atCmdStart = true;
      }
      continue;
    }

    if (caseDepth > 0 && tok.kind == TokenKind::Semi &&
        i + 1 < tokens.size() && tokens[i + 1].kind == TokenKind::Semi &&
        parenDepth == 0 && braceDepth == 0)
    {
      ++i;
      inCasePattern = true;
      atCmdStart = true;
      continue;
    }

    if (tok.kind == TokenKind::LParen)
    {
      ++parenDepth;
      atCmdStart = true;
      continue;
    }
    if (tok.kind == TokenKind::RParen)
    {
      if (parenDepth == 0)
      {
        return true; // syntax error at runtime, don't keep prompting
      }
      --parenDepth;
      atCmdStart = true;
      continue;
    }

    if (tok.kind == TokenKind::Word && tok.raw == "{" &&
        (atCmdStart || (i >= 2 && tokens[i - 2].kind == TokenKind::Word && tokens[i - 2].raw == "function")))
    {
      ++braceDepth;
      atCmdStart = true;
      continue;
    }

    if (tok.kind == TokenKind::Word && atCmdStart)
    {
      if (tok.raw == "}" && braceDepth > 0) --braceDepth;
      else if (tok.raw == "if") ++ifDepth;
      else if (tok.raw == "fi" && ifDepth > 0) --ifDepth;
      else if (tok.raw == "while" || tok.raw == "until" || tok.raw == "for") ++loopDepth;
      else if (tok.raw == "done" && loopDepth > 0) --loopDepth;
      else if (tok.raw == "case")
      {
        ++caseDepth;
        inCaseHeader = true;
      }
      else if (tok.raw == "esac" && caseDepth > 0)
      {
        --caseDepth;
      }
    }

    atCmdStart = cf_detail::isNextCmdStartAfter(tok);
  }

  return parenDepth == 0 && braceDepth == 0 && ifDepth == 0 && loopDepth == 0 && caseDepth == 0;
}

struct IfClause
{
  std::vector<RawToken> cond;
  std::vector<RawToken> body;
};

struct ParsedIf
{
  std::vector<IfClause> branches;
  std::vector<RawToken> elseBody;
  size_t afterEnd = 0;
  std::string error;
};

inline ParsedIf parseIfBlock(const std::vector<RawToken> &tokens, size_t start, size_t end)
{
  ParsedIf res;
  if (start >= end || tokens[start].kind != TokenKind::Word || tokens[start].raw != "if")
  {
    res.error = "expected 'if'";
    return res;
  }

  size_t i = start + 1;
  bool inCond = true;
  bool inElse = false;
  std::vector<RawToken> curCond;
  std::vector<RawToken> curBody;
  cf_detail::CompoundDepth depth;
  bool atCmdStart = true;

  for (; i < end; ++i)
  {
    const RawToken &tok = tokens[i];

    if (depth.isZero() && atCmdStart && tok.kind == TokenKind::Word)
    {
      if (inCond && tok.raw == "then")
      {
        if (curCond.empty())
        {
          res.error = "syntax error near unexpected token `then'";
          return res;
        }
        inCond = false;
        atCmdStart = true;
        continue;
      }
      if (!inCond && !inElse && tok.raw == "elif")
      {
        res.branches.push_back({std::move(curCond), std::move(curBody)});
        curCond.clear();
        curBody.clear();
        inCond = true;
        atCmdStart = true;
        continue;
      }
      if (!inCond && !inElse && tok.raw == "else")
      {
        res.branches.push_back({std::move(curCond), std::move(curBody)});
        curCond.clear();
        curBody.clear();
        inElse = true;
        atCmdStart = true;
        continue;
      }
      if (!inCond && tok.raw == "fi")
      {
        if (inElse)
        {
          res.elseBody = std::move(curBody);
        }
        else
        {
          res.branches.push_back({std::move(curCond), std::move(curBody)});
        }
        res.afterEnd = i + 1;
        return res;
      }
    }

    if (inCond) curCond.push_back(tok);
    else curBody.push_back(tok);

    depth.update(tok, atCmdStart);
    atCmdStart = cf_detail::isNextCmdStartAfter(tok);
  }

  res.error = "syntax error: unexpected end of file (expected `fi')";
  return res;
}

struct ParsedLoop
{
  bool isUntil = false;
  std::vector<RawToken> cond;
  std::vector<RawToken> body;
  size_t afterEnd = 0;
  std::string error;
};

inline ParsedLoop parseWhileUntilBlock(const std::vector<RawToken> &tokens, size_t start, size_t end)
{
  ParsedLoop res;
  if (start >= end || tokens[start].kind != TokenKind::Word ||
      (tokens[start].raw != "while" && tokens[start].raw != "until"))
  {
    res.error = "expected 'while' or 'until'";
    return res;
  }
  res.isUntil = (tokens[start].raw == "until");

  bool inCond = true;
  cf_detail::CompoundDepth depth;
  bool atCmdStart = true;

  for (size_t i = start + 1; i < end; ++i)
  {
    const RawToken &tok = tokens[i];
    if (depth.isZero() && atCmdStart && tok.kind == TokenKind::Word)
    {
      if (inCond && tok.raw == "do")
      {
        if (res.cond.empty())
        {
          res.error = "syntax error near unexpected token `do'";
          return res;
        }
        inCond = false;
        atCmdStart = true;
        continue;
      }
      if (!inCond && tok.raw == "done")
      {
        res.afterEnd = i + 1;
        return res;
      }
    }

    if (inCond) res.cond.push_back(tok);
    else res.body.push_back(tok);

    depth.update(tok, atCmdStart);
    atCmdStart = cf_detail::isNextCmdStartAfter(tok);
  }

  res.error = "syntax error: unexpected end of file (expected `done')";
  return res;
}

struct ParsedFor
{
  std::string varName;
  bool hasIn = false;
  std::vector<RawToken> wordList;
  std::vector<RawToken> body;
  size_t afterEnd = 0;
  std::string error;
};

inline ParsedFor parseForBlock(const std::vector<RawToken> &tokens, size_t start, size_t end)
{
  ParsedFor res;
  if (start >= end || tokens[start].kind != TokenKind::Word || tokens[start].raw != "for")
  {
    res.error = "expected 'for'";
    return res;
  }

  size_t i = start + 1;
  if (i >= end || tokens[i].kind != TokenKind::Word || readVarNameLen(tokens[i].raw) != tokens[i].raw.size())
  {
    res.error = "syntax error: invalid loop variable";
    return res;
  }
  res.varName = tokens[i].raw;
  ++i;

  if (i < end && tokens[i].kind == TokenKind::Semi)
  {
    ++i;
  }
  else if (i < end && tokens[i].kind == TokenKind::Word && tokens[i].raw == "in")
  {
    res.hasIn = true;
    ++i;
    while (i < end && tokens[i].kind != TokenKind::Semi &&
           !(tokens[i].kind == TokenKind::Word && tokens[i].raw == "do"))
    {
      res.wordList.push_back(tokens[i]);
      ++i;
    }
    if (i < end && tokens[i].kind == TokenKind::Semi)
    {
      ++i;
    }
  }

  if (i >= end || tokens[i].kind != TokenKind::Word || tokens[i].raw != "do")
  {
    res.error = "syntax error: expected `do'";
    return res;
  }
  ++i;

  cf_detail::CompoundDepth depth;
  bool atCmdStart = true;
  for (; i < end; ++i)
  {
    const RawToken &tok = tokens[i];
    if (depth.isZero() && atCmdStart && tok.kind == TokenKind::Word && tok.raw == "done")
    {
      res.afterEnd = i + 1;
      return res;
    }
    res.body.push_back(tok);
    depth.update(tok, atCmdStart);
    atCmdStart = cf_detail::isNextCmdStartAfter(tok);
  }

  res.error = "syntax error: unexpected end of file (expected `done')";
  return res;
}

struct CaseArm
{
  std::vector<RawToken> patterns;
  std::vector<RawToken> body;
};

struct ParsedCase
{
  std::vector<RawToken> word;
  std::vector<CaseArm> arms;
  size_t afterEnd = 0;
  std::string error;
};

inline ParsedCase parseCaseBlock(const std::vector<RawToken> &tokens, size_t start, size_t end)
{
  ParsedCase res;
  if (start >= end || tokens[start].kind != TokenKind::Word || tokens[start].raw != "case")
  {
    res.error = "expected 'case'";
    return res;
  }

  size_t i = start + 1;
  while (i < end && !(tokens[i].kind == TokenKind::Word && tokens[i].raw == "in"))
  {
    res.word.push_back(tokens[i]);
    ++i;
  }
  if (i >= end || res.word.empty())
  {
    res.error = "syntax error: expected `in' in case statement";
    return res;
  }
  ++i; // skip 'in'

  while (i < end)
  {
    while (i < end && tokens[i].kind == TokenKind::Semi)
    {
      ++i;
    }
    if (i >= end)
    {
      break;
    }
    if (tokens[i].kind == TokenKind::Word && tokens[i].raw == "esac")
    {
      res.afterEnd = i + 1;
      return res;
    }

    if (tokens[i].kind == TokenKind::LParen)
    {
      ++i;
    }

    CaseArm arm;
    while (i < end && tokens[i].kind != TokenKind::RParen)
    {
      if (tokens[i].kind != TokenKind::Pipe)
      {
        arm.patterns.push_back(tokens[i]);
      }
      ++i;
    }
    if (i >= end || tokens[i].kind != TokenKind::RParen || arm.patterns.empty())
    {
      res.error = "syntax error in case pattern";
      return res;
    }
    ++i; // skip ')'

    cf_detail::CompoundDepth depth;
    bool atCmdStart = true;
    bool foundEnd = false;
    while (i < end)
    {
      if (depth.isZero() && tokens[i].kind == TokenKind::Semi &&
          i + 1 < end && tokens[i + 1].kind == TokenKind::Semi)
      {
        i += 2;
        foundEnd = true;
        break;
      }
      if (depth.isZero() && atCmdStart && tokens[i].kind == TokenKind::Word && tokens[i].raw == "esac")
      {
        foundEnd = true;
        break;
      }
      arm.body.push_back(tokens[i]);
      depth.update(tokens[i], atCmdStart);
      atCmdStart = cf_detail::isNextCmdStartAfter(tokens[i]);
      ++i;
    }
    if (!foundEnd)
    {
      res.error = "syntax error: unexpected end of file (expected `esac')";
      return res;
    }
    res.arms.push_back(std::move(arm));
  }

  res.error = "syntax error: unexpected end of file (expected `esac')";
  return res;
}

struct ParsedFuncDef
{
  std::string name;
  std::vector<RawToken> body;
  size_t afterEnd = 0;
  std::string error;
};

inline ParsedFuncDef parseFunctionDef(const std::vector<RawToken> &tokens, size_t start, size_t end)
{
  ParsedFuncDef res;
  if (start >= end || tokens[start].kind != TokenKind::Word)
  {
    res.error = "not a function definition";
    return res;
  }

  size_t i = start;
  if (tokens[i].raw == "function")
  {
    ++i;
    if (i >= end || tokens[i].kind != TokenKind::Word || readVarNameLen(tokens[i].raw) != tokens[i].raw.size())
    {
      res.error = "syntax error: invalid function name";
      return res;
    }
    res.name = tokens[i].raw;
    ++i;
    if (i + 1 < end && tokens[i].kind == TokenKind::LParen && tokens[i + 1].kind == TokenKind::RParen)
    {
      i += 2;
    }
  }
  else
  {
    if (readVarNameLen(tokens[i].raw) != tokens[i].raw.size() ||
        i + 2 >= end || tokens[i + 1].kind != TokenKind::LParen || tokens[i + 2].kind != TokenKind::RParen)
    {
      res.error = "not a function definition";
      return res;
    }
    res.name = tokens[i].raw;
    i += 3;
  }

  while (i < end && tokens[i].kind == TokenKind::Semi)
  {
    ++i;
  }
  if (i >= end)
  {
    res.error = "syntax error: expected function body";
    return res;
  }

  if (tokens[i].kind == TokenKind::LParen)
  {
    int depth = 0;
    for (size_t j = i; j < end; ++j)
    {
      res.body.push_back(tokens[j]);
      if (tokens[j].kind == TokenKind::LParen) ++depth;
      else if (tokens[j].kind == TokenKind::RParen && --depth == 0)
      {
        res.afterEnd = j + 1;
        return res;
      }
    }
    res.error = "syntax error: unclosed '(' in function body";
    return res;
  }

  if (tokens[i].kind == TokenKind::Word && tokens[i].raw == "{")
  {
    int depth = 0;
    bool atCmdStart = true;
    for (size_t j = i; j < end; ++j)
    {
      res.body.push_back(tokens[j]);
      if (tokens[j].kind == TokenKind::Word && atCmdStart)
      {
        if (tokens[j].raw == "{") ++depth;
        else if (tokens[j].raw == "}" && --depth == 0)
        {
          res.afterEnd = j + 1;
          return res;
        }
      }
      atCmdStart = cf_detail::isNextCmdStartAfter(tokens[j]);
    }
    res.error = "syntax error: unclosed '{' in function body";
    return res;
  }

  res.error = "syntax error: expected '{' or '(' for function body";
  return res;
}
