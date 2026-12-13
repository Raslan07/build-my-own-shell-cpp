#pragma once

#include "arithmetic.hpp"
#include "builtins.hpp"
#include "cmdsub.hpp"
#include "expand.hpp"
#include "glob.hpp"
#include "pipeline.hpp"
#include "redirects.hpp"
#include <cctype>
#include <charconv>
#include <map>
#include <ostream>
#include <sstream>
#include <string>
#include <string_view>
#include <unordered_set>
#include <utility>
#include <vector>

struct LexedWord
{
  std::string text;
  std::string globPattern; // unquoted glob chars kept unescaped; quoted/escaped chars escaped with '\'
  bool hadQuotes = false;
  bool hasUnquotedGlob = false;
  bool isRedirectTarget = false;
};

struct RawToken
{
  TokenKind kind;
  std::string raw;
};

struct CapstoneResult
{
  bool ok = true;
  std::vector<std::string> planLines;
  std::string error;
};

inline bool isCapstoneOpStart(char c)
{
  return c == '|' || c == '&' || c == ';' || c == '<' || c == '>' || c == '(' || c == ')';
}

inline bool isAllDigits(std::string_view s)
{
  if (s.empty())
  {
    return false;
  }
  for (char c : s)
  {
    if (!std::isdigit(static_cast<unsigned char>(c)))
    {
      return false;
    }
  }
  return true;
}

inline std::optional<size_t> findMatchingBacktick(std::string_view s, size_t openPos)
{
  for (size_t i = openPos + 1; i < s.size(); ++i)
  {
    if (s[i] == '\\' && i + 1 < s.size())
    {
      ++i;
      continue;
    }
    if (s[i] == '`')
    {
      return i;
    }
  }
  return std::nullopt;
}

inline std::string unescapeBacktickContent(std::string_view rawInner, bool inDouble)
{
  std::string inner;
  inner.reserve(rawInner.size());
  for (size_t i = 0; i < rawInner.size(); ++i)
  {
    if (rawInner[i] == '\\' && i + 1 < rawInner.size())
    {
      char next = rawInner[i + 1];
      if (next == '$' || next == '`' || next == '\\' || (inDouble && next == '"'))
      {
        inner += next;
        ++i;
        continue;
      }
    }
    inner += rawInner[i];
  }
  return inner;
}

inline std::string runCmdSub(std::string_view inner, const CommandRunner &cmdRunner)
{
  std::string val = cmdRunner ? cmdRunner(inner) : "";
  while (!val.empty() && val.back() == '\n')
  {
    val.pop_back();
  }
  return val;
}

inline std::vector<RawToken> rawTokenize(std::string_view line, std::string &err)
{
  std::vector<RawToken> tokens;
  size_t i = 0;

  while (i < line.size())
  {
    while (i < line.size() && (line[i] == ' ' || line[i] == '\t'))
    {
      ++i;
    }
    if (i >= line.size() || line[i] == '#')
    {
      break;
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
      if (c == ' ' || c == '\t' || isCapstoneOpStart(c)) break;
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

inline void appendLiteralToWord(LexedWord &w, std::string_view s)
{
  for (char c : s)
  {
    w.text += c;
    if (c == '*' || c == '?' || c == '[' || c == ']' || c == '\\')
    {
      w.globPattern += '\\';
    }
    w.globPattern += c;
  }
}

inline void appendUnquotedExpandedToWord(LexedWord &w, std::string_view s)
{
  for (char c : s)
  {
    w.text += c;
    w.globPattern += c;
    if (c == '*' || c == '?' || c == '[')
    {
      w.hasUnquotedGlob = true;
    }
  }
}

inline bool isAssignmentWord(std::string_view raw, std::string &nameOut, std::string_view &rhsOut)
{
  size_t eq = raw.find('=');
  if (eq == std::string_view::npos || eq == 0)
  {
    return false;
  }
  std::string_view lhs = raw.substr(0, eq);
  if (readVarNameLen(lhs) != lhs.size())
  {
    return false;
  }
  nameOut = std::string(lhs);
  rhsOut = raw.substr(eq + 1);
  return true;
}

inline bool expandWordToWords(
    std::string_view raw,
    VarTable &vars,
    int lastStatus,
    bool allowFieldSplit,
    std::vector<LexedWord> &outWords,
    std::string &err,
    const CommandRunner &cmdRunner = nullptr)
{
  std::vector<LexedWord> result;
  LexedWord cur;
  bool hasAny = false;
  bool inSingle = false;
  bool inDouble = false;

  auto flushWord = [&]() {
    if (hasAny && (!cur.text.empty() || cur.hadQuotes))
    {
      result.push_back(std::move(cur));
    }
    cur = LexedWord{};
    hasAny = false;
  };

  auto appendUnquotedVal = [&](std::string_view val) {
    if (!allowFieldSplit)
    {
      appendUnquotedExpandedToWord(cur, val);
      hasAny = true;
      return;
    }
    for (char vc : val)
    {
      if (vc == ' ' || vc == '\t')
      {
        flushWord();
      }
      else
      {
        appendUnquotedExpandedToWord(cur, std::string_view(&vc, 1));
        hasAny = true;
      }
    }
  };

  auto evalArithSub = [&](std::string_view rawExpr, std::string &valOut) -> bool {
    std::vector<LexedWord> exprWords;
    if (!expandWordToWords(rawExpr, vars, lastStatus, false, exprWords, err, cmdRunner))
    {
      return false;
    }
    std::string expandedExpr;
    for (size_t k = 0; k < exprWords.size(); ++k)
    {
      if (k > 0) expandedExpr += ' ';
      expandedExpr += exprWords[k].text;
    }
    ArithResult ares = evalArithmetic(expandedExpr, vars);
    if (!ares.ok)
    {
      err = ares.error;
      return false;
    }
    valOut = std::to_string(ares.value);
    return true;
  };

  for (size_t i = 0; i < raw.size(); ++i)
  {
    char c = raw[i];
    if (i == 0 && c == '~' && (raw.size() == 1 || raw[1] == '/'))
    {
      auto homeIt = vars.find("HOME");
      if (homeIt != vars.end())
      {
        appendLiteralToWord(cur, homeIt->second);
        hasAny = true;
        continue;
      }
    }
    if (inSingle)
    {
      if (c == '\'') { inSingle = false; }
      else { appendLiteralToWord(cur, std::string_view(&c, 1)); }
      cur.hadQuotes = true;
      hasAny = true;
      continue;
    }

    if (inDouble)
    {
      if (c == '"') { inDouble = false; cur.hadQuotes = true; hasAny = true; continue; }
      if (c == '\\' && i + 1 < raw.size())
      {
        char next = raw[i + 1];
        if (next == '$' || next == '`' || next == '"' || next == '\\')
        {
          appendLiteralToWord(cur, std::string_view(&next, 1));
          ++i;
          hasAny = true;
          continue;
        }
      }
      if (c == '$')
      {
        std::string val;
        if (i + 1 < raw.size() && raw[i + 1] == '?')
        {
          val = std::to_string(lastStatus);
          ++i;
        }
        else if (i + 1 < raw.size() && raw[i + 1] == '(')
        {
          if (i + 2 < raw.size() && raw[i + 2] == '(')
          {
            auto innerClose = findMatchingParen(raw, i + 2);
            if (innerClose.has_value() && *innerClose + 1 < raw.size() && raw[*innerClose + 1] == ')')
            {
              if (!evalArithSub(raw.substr(i + 3, *innerClose - (i + 3)), val))
              {
                return false;
              }
              i = *innerClose + 1;
              appendLiteralToWord(cur, val);
              cur.hadQuotes = true;
              hasAny = true;
              continue;
            }
          }
          auto closePos = findMatchingParen(raw, i + 1);
          if (!closePos.has_value()) { err = "unterminated command substitution"; return false; }
          val = runCmdSub(raw.substr(i + 2, *closePos - (i + 2)), cmdRunner);
          i = *closePos;
        }
        else if (i + 1 < raw.size() && raw[i + 1] == '{')
        {
          auto closePos = findMatchingBrace(raw, i + 1);
          if (!closePos.has_value()) { err = "bad substitution"; return false; }
          ExpandResult res = expandBracedParam(raw.substr(i + 2, *closePos - (i + 2)), vars);
          if (!res.ok) { err = res.error; return false; }
          val = std::move(res.output);
          i = *closePos;
        }
        else
        {
          size_t nLen = readVarNameLen(raw.substr(i + 1));
          if (nLen > 0)
          {
            auto it = vars.find(std::string(raw.substr(i + 1, nLen)));
            if (it != vars.end()) val = it->second;
            i += nLen;
          }
          else
          {
            val = "$";
          }
        }
        appendLiteralToWord(cur, val);
        cur.hadQuotes = true;
        hasAny = true;
        continue;
      }
      if (c == '`')
      {
        auto closePos = findMatchingBacktick(raw, i);
        if (!closePos.has_value()) { err = "unterminated command substitution"; return false; }
        std::string inner = unescapeBacktickContent(raw.substr(i + 1, *closePos - (i + 1)), true);
        std::string val = runCmdSub(inner, cmdRunner);
        appendLiteralToWord(cur, val);
        cur.hadQuotes = true;
        hasAny = true;
        i = *closePos;
        continue;
      }
      appendLiteralToWord(cur, std::string_view(&c, 1));
      cur.hadQuotes = true;
      hasAny = true;
      continue;
    }

    if (c == '\'') { inSingle = true; cur.hadQuotes = true; hasAny = true; continue; }
    if (c == '"') { inDouble = true; cur.hadQuotes = true; hasAny = true; continue; }
    if (c == '\\' && i + 1 < raw.size())
    {
      appendLiteralToWord(cur, std::string_view(&raw[++i], 1));
      hasAny = true;
      continue;
    }

    if (c == '$')
    {
      std::string val;
      if (i + 1 < raw.size() && raw[i + 1] == '?')
      {
        val = std::to_string(lastStatus);
        ++i;
      }
      else if (i + 1 < raw.size() && raw[i + 1] == '(')
      {
        if (i + 2 < raw.size() && raw[i + 2] == '(')
        {
          auto innerClose = findMatchingParen(raw, i + 2);
          if (innerClose.has_value() && *innerClose + 1 < raw.size() && raw[*innerClose + 1] == ')')
          {
            if (!evalArithSub(raw.substr(i + 3, *innerClose - (i + 3)), val))
            {
              return false;
            }
            i = *innerClose + 1;
            appendUnquotedVal(val);
            continue;
          }
        }
        auto closePos = findMatchingParen(raw, i + 1);
        if (!closePos.has_value()) { err = "unterminated command substitution"; return false; }
        val = runCmdSub(raw.substr(i + 2, *closePos - (i + 2)), cmdRunner);
        i = *closePos;
      }
      else if (i + 1 < raw.size() && raw[i + 1] == '{')
      {
        auto closePos = findMatchingBrace(raw, i + 1);
        if (!closePos.has_value()) { err = "bad substitution"; return false; }
        ExpandResult res = expandBracedParam(raw.substr(i + 2, *closePos - (i + 2)), vars);
        if (!res.ok) { err = res.error; return false; }
        val = std::move(res.output);
        i = *closePos;
      }
      else
      {
        size_t nLen = readVarNameLen(raw.substr(i + 1));
        if (nLen > 0)
        {
          auto it = vars.find(std::string(raw.substr(i + 1, nLen)));
          if (it != vars.end()) val = it->second;
          i += nLen;
        }
        else
        {
          val = "$";
        }
      }

      appendUnquotedVal(val);
      continue;
    }

    if (c == '`')
    {
      auto closePos = findMatchingBacktick(raw, i);
      if (!closePos.has_value()) { err = "unterminated command substitution"; return false; }
      std::string inner = unescapeBacktickContent(raw.substr(i + 1, *closePos - (i + 1)), false);
      std::string val = runCmdSub(inner, cmdRunner);
      appendUnquotedVal(val);
      i = *closePos;
      continue;
    }

    appendUnquotedExpandedToWord(cur, std::string_view(&c, 1));
    hasAny = true;
  }

  flushWord();
  for (auto &w : result)
  {
    outWords.push_back(std::move(w));
  }
  return true;
}

class WholeShell
{
public:
  WholeShell()
  {
    state_.pwd = "/home/user";
    state_.home = "/home/user";
    vars_["HOME"] = "/home/user";
    vars_["PWD"] = "/home/user";
    state_.isDirectory = [this](const std::string &dir) {
      if (dir == "/" || dir == "/home" || dir == "/home/user")
      {
        return true;
      }
      if (extraDirs_.contains(dir))
      {
        return true;
      }
      std::string prefix = (dir == "/") ? "/" : dir + "/";
      for (const std::string &f : files_)
      {
        if (f.starts_with(prefix))
        {
          return true;
        }
      }
      return false;
    };
  }

  void addFile(std::string_view relPath)
  {
    std::string full = relPath.starts_with('/')
                           ? normalizePath(relPath)
                           : normalizePath(state_.home + "/" + std::string(relPath));
    files_.push_back(std::move(full));
  }

  void addDirectory(std::string_view absPath)
  {
    extraDirs_.insert(normalizePath(absPath));
  }

  const ShellState &state() const { return state_; }
  const VarTable &vars() const { return vars_; }

  CapstoneResult runLine(std::string_view line, std::ostream &out, std::ostream &err)
  {
    std::string lexErr;
    auto rawTokens = rawTokenize(line, lexErr);
    if (!lexErr.empty())
    {
      return {false, {}, lexErr};
    }
    if (rawTokens.empty())
    {
      return {true, {}, ""};
    }

    struct RawListSegment
    {
      std::vector<RawToken> tokens;
      TokenKind nextConnector = TokenKind::Semi;
      bool hasNext = false;
    };

    std::vector<RawListSegment> segments;
    std::vector<RawToken> currentSeg;
    for (const RawToken &rt : rawTokens)
    {
      if (rt.kind == TokenKind::And || rt.kind == TokenKind::Or || rt.kind == TokenKind::Semi || rt.kind == TokenKind::Background)
      {
        if (currentSeg.empty())
        {
          return {false, {}, "syntax error near unexpected token `" + rt.raw + "'"};
        }
        segments.push_back({std::move(currentSeg), rt.kind, true});
        currentSeg.clear();
      }
      else
      {
        currentSeg.push_back(rt);
      }
    }
    if (!currentSeg.empty())
    {
      segments.push_back({std::move(currentSeg), TokenKind::Semi, false});
    }
    else if (!segments.empty() && segments.back().hasNext &&
             segments.back().nextConnector != TokenKind::Semi &&
             segments.back().nextConnector != TokenKind::Background)
    {
      return {false, {}, "syntax error near unexpected token `newline'"};
    }

    std::vector<std::string> allPlanLines;
    TokenKind prevConnector = TokenKind::Semi;

    for (size_t segIdx = 0; segIdx < segments.size(); ++segIdx)
    {
      bool shouldRun = (segIdx == 0) ||
                       (prevConnector == TokenKind::Semi) ||
                       (prevConnector == TokenKind::Background) ||
                       (prevConnector == TokenKind::And && state_.lastStatus == 0) ||
                       (prevConnector == TokenKind::Or && state_.lastStatus != 0);
      prevConnector = segments[segIdx].nextConnector;

      if (!shouldRun)
      {
        continue;
      }

      auto segRes = runListSegment(segments[segIdx].tokens, out, err);
      if (!segRes.ok)
      {
        return segRes;
      }
      for (std::string &pl : segRes.planLines)
      {
        allPlanLines.push_back(std::move(pl));
      }
    }

    return {true, std::move(allPlanLines), ""};
  }

private:
  CapstoneResult runListSegment(const std::vector<RawToken> &rawTokens, std::ostream &out, std::ostream &err)
  {
    // Expand each RawToken into typed Tokens (carrying glob metadata per word).
    std::vector<Token> tokens;
    std::vector<LexedWord> wordMeta;
    std::vector<bool> tokenAssignFlags;
    bool nextIsRedirTarget = false;

    for (const RawToken &rt : rawTokens)
    {
      if (rt.kind != TokenKind::Word)
      {
        tokens.push_back({rt.kind, rt.raw, false});
        wordMeta.push_back({});
        tokenAssignFlags.push_back(false);
        nextIsRedirTarget = isRedirectOp(rt.kind);
        continue;
      }

      std::string assignName;
      std::string_view assignRhs;
      bool isAssign = !nextIsRedirTarget && isAssignmentWord(rt.raw, assignName, assignRhs);

      std::vector<LexedWord> expanded;
      std::string expErr;
      if (!expandWordToWords(rt.raw, vars_, state_.lastStatus, !nextIsRedirTarget && !isAssign, expanded, expErr))
      {
        return {false, {}, expErr};
      }

      for (LexedWord &w : expanded)
      {
        if (!nextIsRedirTarget && !isAssign && w.hasUnquotedGlob)
        {
          auto matches = expandGlobForShell(w.globPattern);
          for (std::string &m : matches)
          {
            tokens.push_back({TokenKind::Word, m, w.hadQuotes});
            wordMeta.push_back({m, m, w.hadQuotes, false, false});
            tokenAssignFlags.push_back(false);
          }
        }
        else
        {
          tokens.push_back({TokenKind::Word, w.text, w.hadQuotes});
          wordMeta.push_back(w);
          tokenAssignFlags.push_back(isAssign);
        }
      }
      nextIsRedirTarget = false;
    }

    auto pipeRes = parsePipeline(tokens);
    if (!pipeRes.ok)
    {
      return {false, {}, pipeRes.error};
    }
    if (pipeRes.commands.empty())
    {
      return {true, {}, ""};
    }

    const size_t n = pipeRes.commands.size();
    std::vector<ParseRedirectsResult> stages;
    stages.reserve(n);
    for (const auto &cmdTokens : pipeRes.commands)
    {
      auto redirRes = parseRedirects(cmdTokens);
      if (!redirRes.ok)
      {
        return {false, {}, redirRes.error};
      }
      stages.push_back(std::move(redirRes));
    }

    // Shell-mutating builtins & assignments run in-shell ONLY when alone and without redirections.
    if (n == 1 && stages[0].redirects.empty())
    {
      const auto &args = stages[0].args;
      bool allAssignments = !args.empty() && args.size() == tokenAssignFlags.size();
      for (size_t i = 0; allAssignments && i < args.size(); ++i)
      {
        if (!tokenAssignFlags[i])
        {
          allAssignments = false;
        }
      }
      if (allAssignments)
      {
        for (const std::string &a : args)
        {
          std::string varName;
          std::string_view rhs;
          isAssignmentWord(a, varName, rhs);
          vars_[varName] = std::string(rhs);
        }
        state_.lastStatus = 0;
        return {true, {}, ""};
      }

      if (!args.empty() && args[0] == "unset")
      {
        for (size_t i = 1; i < args.size(); ++i)
        {
          vars_.erase(args[i]);
        }
        state_.lastStatus = 0;
        return {true, {}, ""};
      }

      if (!args.empty() && dispatchBuiltin(args, state_, out, err))
      {
        vars_["PWD"] = state_.pwd;
        if (state_.oldpwd.has_value())
        {
          vars_["OLDPWD"] = *state_.oldpwd;
        }
        return {true, {}, ""};
      }
    }

    // Build RUN <i>/<n> plan lines for every stage.
    std::vector<std::string> plan;
    for (size_t i = 0; i < n; ++i)
    {
      std::map<int, std::string> fds = {
          {0, (i > 0) ? "pipe" : "-"},
          {1, (i + 1 < n) ? "pipe" : "-"},
          {2, "-"},
      };

      for (const Redirection &r : stages[i].redirects)
      {
        if (r.op == TokenKind::RedirectIn)
        {
          fds[r.fd] = "file:" + r.target;
        }
        else if (r.op == TokenKind::RedirectOut)
        {
          fds[r.fd] = "file:" + r.target;
        }
        else if (r.op == TokenKind::RedirectAppend)
        {
          fds[r.fd] = "append:" + r.target;
        }
        else if (r.op == TokenKind::HereDoc || r.op == TokenKind::HereDocStrip)
        {
          fds[r.fd] = "heredoc";
        }
        else if (r.op == TokenKind::DupOut || r.op == TokenKind::DupIn)
        {
          if (r.target == "-")
          {
            fds[r.fd] = "closed";
          }
          else
          {
            int srcFd = -1;
            auto [ptr, ec] = std::from_chars(r.target.data(), r.target.data() + r.target.size(), srcFd);
            if (ec != std::errc{} || ptr != r.target.data() + r.target.size() || srcFd < 0)
            {
              return {false, {}, r.target + ": ambiguous redirect"};
            }
            if (!fds.contains(srcFd) || fds[srcFd] == "closed")
            {
              return {false, {}, std::to_string(srcFd) + ": Bad file descriptor"};
            }
            fds[r.fd] = fds[srcFd];
          }
        }
      }

      std::ostringstream lineOut;
      lineOut << "RUN " << (i + 1) << '/' << n;
      for (const std::string &arg : stages[i].args)
      {
        lineOut << " [" << arg << ']';
      }
      lineOut << " in=" << fds[0] << " out=" << fds[1] << " err=" << fds[2];
      plan.push_back(lineOut.str());
    }

    return {true, std::move(plan), ""};
  }

private:
  std::vector<std::string> expandGlobForShell(std::string_view pattern) const
  {
    bool isAbs = pattern.starts_with('/');
    bool hasTrailingSlash = pattern.size() > 1 && pattern.back() == '/';
    std::string fullPat = isAbs
                              ? std::string(pattern)
                              : (state_.pwd == "/" ? "/" : state_.pwd + "/") + std::string(pattern);
    fullPat = normalizePath(fullPat);
    if (hasTrailingSlash && fullPat != "/")
    {
      fullPat += '/';
    }
    auto matches = expandGlob(fullPat, files_);
    if (matches.size() == 1 && matches[0] == fullPat)
    {
      return {unescapeGlobPattern(pattern)};
    }
    if (!isAbs)
    {
      std::string prefix = (state_.pwd == "/") ? "/" : state_.pwd + "/";
      for (std::string &m : matches)
      {
        if (m.starts_with(prefix))
        {
          m = m.substr(prefix.size());
        }
      }
    }
    return matches;
  }

  static std::string unescapeGlobPattern(std::string_view pat)
  {
    std::string out;
    for (size_t i = 0; i < pat.size(); ++i)
    {
      if (pat[i] == '\\' && i + 1 < pat.size())
      {
        out += pat[++i];
      }
      else
      {
        out += pat[i];
      }
    }
    return out;
  }

  ShellState state_;
  VarTable vars_;
  std::vector<std::string> files_;
  std::unordered_set<std::string> extraDirs_;
};
