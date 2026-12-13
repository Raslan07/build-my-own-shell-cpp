#pragma once

#include "expand.hpp"
#include <cctype>
#include <charconv>
#include <string>
#include <string_view>

struct ArithResult
{
  bool ok = true;
  long long value = 0;
  std::string error;
};

class ArithParser
{
public:
  ArithParser(std::string_view expr, VarTable &vars)
      : src_(expr), vars_(vars) {}

  ArithResult evaluate()
  {
    skipWs();
    if (pos_ >= src_.size())
    {
      return {true, 0, ""};
    }
    long long val = parseComma(true);
    if (!ok_)
    {
      return {false, 0, error_};
    }
    skipWs();
    if (pos_ < src_.size())
    {
      return {false, 0, "syntax error in expression (error token is \"" + std::string(src_.substr(pos_)) + "\")"};
    }
    return {true, val, ""};
  }

private:
  void skipWs()
  {
    while (pos_ < src_.size() && std::isspace(static_cast<unsigned char>(src_[pos_])))
    {
      ++pos_;
    }
  }

  bool match(std::string_view tok)
  {
    skipWs();
    if (src_.substr(pos_).starts_with(tok))
    {
      pos_ += tok.size();
      return true;
    }
    return false;
  }

  long long fail(std::string msg)
  {
    if (ok_)
    {
      ok_ = false;
      error_ = std::move(msg);
    }
    return 0;
  }

  long long readVarValue(std::string_view name) const
  {
    auto it = vars_.find(std::string(name));
    if (it == vars_.end() || it->second.empty())
    {
      return 0;
    }
    long long val = 0;
    const char *b = it->second.data();
    const char *e = b + it->second.size();
    while (b < e && std::isspace(static_cast<unsigned char>(*b)))
    {
      ++b;
    }
    auto [ptr, ec] = std::from_chars(b, e, val);
    if (ec == std::errc{})
    {
      return val;
    }
    return 0;
  }

  long long parseComma(bool eval)
  {
    long long val = parseAssign(eval);
    while (ok_ && match(","))
    {
      val = parseAssign(eval);
    }
    return val;
  }

  long long parseAssign(bool eval)
  {
    skipWs();
    if (pos_ < src_.size() && isVarNameStart(src_[pos_]))
    {
      size_t saved = pos_;
      size_t nameLen = readVarNameLen(src_.substr(pos_));
      std::string_view name = src_.substr(pos_, nameLen);
      pos_ += nameLen;
      skipWs();

      std::string_view op;
      if (src_.substr(pos_).starts_with("=") && !src_.substr(pos_).starts_with("=="))
      {
        op = "=";
      }
      else if (src_.substr(pos_).starts_with("+="))
      {
        op = "+=";
      }
      else if (src_.substr(pos_).starts_with("-="))
      {
        op = "-=";
      }
      else if (src_.substr(pos_).starts_with("*="))
      {
        op = "*=";
      }
      else if (src_.substr(pos_).starts_with("/="))
      {
        op = "/=";
      }
      else if (src_.substr(pos_).starts_with("%="))
      {
        op = "%=";
      }

      if (!op.empty())
      {
        pos_ += op.size();
        long long rhs = parseAssign(eval);
        if (!ok_ || !eval)
        {
          return 0;
        }
        long long lhs = (op == "=") ? 0 : readVarValue(name);
        long long res = rhs;
        if (op == "+=")
        {
          res = lhs + rhs;
        }
        else if (op == "-=")
        {
          res = lhs - rhs;
        }
        else if (op == "*=")
        {
          res = lhs * rhs;
        }
        else if (op == "/=")
        {
          if (rhs == 0)
          {
            return fail("division by 0");
          }
          res = lhs / rhs;
        }
        else if (op == "%=")
        {
          if (rhs == 0)
          {
            return fail("division by 0");
          }
          res = lhs % rhs;
        }
        vars_[std::string(name)] = std::to_string(res);
        return res;
      }

      pos_ = saved;
    }

    return parseTernary(eval);
  }

  long long parseTernary(bool eval)
  {
    long long cond = parseLogOr(eval);
    if (ok_ && match("?"))
    {
      long long thenVal = parseComma(eval && (cond != 0));
      if (!ok_)
      {
        return 0;
      }
      if (!match(":"))
      {
        return fail("expected ':' in ternary expression");
      }
      long long elseVal = parseTernary(eval && (cond == 0));
      return (cond != 0) ? thenVal : elseVal;
    }
    return cond;
  }

  long long parseLogOr(bool eval)
  {
    long long val = parseLogAnd(eval);
    while (ok_ && match("||"))
    {
      long long rhs = parseLogAnd(eval && (val == 0));
      val = (val != 0 || rhs != 0) ? 1 : 0;
    }
    return val;
  }

  long long parseLogAnd(bool eval)
  {
    long long val = parseBitOr(eval);
    while (ok_ && match("&&"))
    {
      long long rhs = parseBitOr(eval && (val != 0));
      val = (val != 0 && rhs != 0) ? 1 : 0;
    }
    return val;
  }

  long long parseBitOr(bool eval)
  {
    long long val = parseBitXor(eval);
    while (ok_)
    {
      skipWs();
      if (pos_ < src_.size() && src_[pos_] == '|' &&
          (pos_ + 1 >= src_.size() || (src_[pos_ + 1] != '|' && src_[pos_ + 1] != '=')))
      {
        ++pos_;
        val = val | parseBitXor(eval);
      }
      else
      {
        break;
      }
    }
    return val;
  }

  long long parseBitXor(bool eval)
  {
    long long val = parseBitAnd(eval);
    while (ok_)
    {
      skipWs();
      if (pos_ < src_.size() && src_[pos_] == '^' &&
          (pos_ + 1 >= src_.size() || src_[pos_ + 1] != '='))
      {
        ++pos_;
        val = val ^ parseBitAnd(eval);
      }
      else
      {
        break;
      }
    }
    return val;
  }

  long long parseBitAnd(bool eval)
  {
    long long val = parseEquality(eval);
    while (ok_)
    {
      skipWs();
      if (pos_ < src_.size() && src_[pos_] == '&' &&
          (pos_ + 1 >= src_.size() || (src_[pos_ + 1] != '&' && src_[pos_ + 1] != '=')))
      {
        ++pos_;
        val = val & parseEquality(eval);
      }
      else
      {
        break;
      }
    }
    return val;
  }

  long long parseEquality(bool eval)
  {
    long long val = parseRelational(eval);
    while (ok_)
    {
      if (match("=="))
      {
        val = (val == parseRelational(eval)) ? 1 : 0;
      }
      else if (match("!="))
      {
        val = (val != parseRelational(eval)) ? 1 : 0;
      }
      else
      {
        break;
      }
    }
    return val;
  }

  long long parseRelational(bool eval)
  {
    long long val = parseShift(eval);
    while (ok_)
    {
      if (match("<="))
      {
        val = (val <= parseShift(eval)) ? 1 : 0;
      }
      else if (match(">="))
      {
        val = (val >= parseShift(eval)) ? 1 : 0;
      }
      else if (pos_ < src_.size() && src_[pos_] == '<' &&
               (pos_ + 1 >= src_.size() || src_[pos_ + 1] != '<'))
      {
        ++pos_;
        val = (val < parseShift(eval)) ? 1 : 0;
      }
      else if (pos_ < src_.size() && src_[pos_] == '>' &&
               (pos_ + 1 >= src_.size() || src_[pos_ + 1] != '>'))
      {
        ++pos_;
        val = (val > parseShift(eval)) ? 1 : 0;
      }
      else
      {
        break;
      }
    }
    return val;
  }

  long long parseShift(bool eval)
  {
    long long val = parseAdd(eval);
    while (ok_)
    {
      if (match("<<"))
      {
        long long rhs = parseAdd(eval);
        val = (eval && rhs >= 0 && rhs < 64) ? (val << rhs) : 0;
      }
      else if (match(">>"))
      {
        long long rhs = parseAdd(eval);
        val = (eval && rhs >= 0 && rhs < 64) ? (val >> rhs) : 0;
      }
      else
      {
        break;
      }
    }
    return val;
  }

  long long parseAdd(bool eval)
  {
    long long val = parseMul(eval);
    while (ok_)
    {
      skipWs();
      if (pos_ < src_.size() && src_[pos_] == '+' &&
          (pos_ + 1 >= src_.size() || (src_[pos_ + 1] != '+' && src_[pos_ + 1] != '=')))
      {
        ++pos_;
        val += parseMul(eval);
      }
      else if (pos_ < src_.size() && src_[pos_] == '-' &&
               (pos_ + 1 >= src_.size() || (src_[pos_ + 1] != '-' && src_[pos_ + 1] != '=')))
      {
        ++pos_;
        val -= parseMul(eval);
      }
      else
      {
        break;
      }
    }
    return val;
  }

  long long parseMul(bool eval)
  {
    long long val = parseUnary(eval);
    while (ok_)
    {
      skipWs();
      if (pos_ < src_.size() && src_[pos_] == '*' &&
          (pos_ + 1 >= src_.size() || src_[pos_ + 1] != '='))
      {
        ++pos_;
        val *= parseUnary(eval);
      }
      else if (pos_ < src_.size() && src_[pos_] == '/' &&
               (pos_ + 1 >= src_.size() || src_[pos_ + 1] != '='))
      {
        ++pos_;
        long long rhs = parseUnary(eval);
        if (eval && rhs == 0)
        {
          return fail("division by 0");
        }
        val = (eval && rhs != 0) ? (val / rhs) : 0;
      }
      else if (pos_ < src_.size() && src_[pos_] == '%' &&
               (pos_ + 1 >= src_.size() || src_[pos_ + 1] != '='))
      {
        ++pos_;
        long long rhs = parseUnary(eval);
        if (eval && rhs == 0)
        {
          return fail("division by 0");
        }
        val = (eval && rhs != 0) ? (val % rhs) : 0;
      }
      else
      {
        break;
      }
    }
    return val;
  }

  long long parseUnary(bool eval)
  {
    skipWs();
    if (match("++"))
    {
      skipWs();
      size_t nLen = readVarNameLen(src_.substr(pos_));
      if (nLen == 0)
      {
        return fail("expected variable after '++'");
      }
      std::string name(src_.substr(pos_, nLen));
      pos_ += nLen;
      if (!eval)
      {
        return 0;
      }
      long long v = readVarValue(name) + 1;
      vars_[name] = std::to_string(v);
      return v;
    }
    if (match("--"))
    {
      skipWs();
      size_t nLen = readVarNameLen(src_.substr(pos_));
      if (nLen == 0)
      {
        return fail("expected variable after '--'");
      }
      std::string name(src_.substr(pos_, nLen));
      pos_ += nLen;
      if (!eval)
      {
        return 0;
      }
      long long v = readVarValue(name) - 1;
      vars_[name] = std::to_string(v);
      return v;
    }
    if (pos_ < src_.size() && src_[pos_] == '+')
    {
      ++pos_;
      return parseUnary(eval);
    }
    if (pos_ < src_.size() && src_[pos_] == '-')
    {
      ++pos_;
      return -parseUnary(eval);
    }
    if (pos_ < src_.size() && src_[pos_] == '!')
    {
      ++pos_;
      return parseUnary(eval) == 0 ? 1 : 0;
    }
    if (pos_ < src_.size() && src_[pos_] == '~')
    {
      ++pos_;
      return ~parseUnary(eval);
    }
    return parsePrimary(eval);
  }

  long long parsePrimary(bool eval)
  {
    skipWs();
    if (pos_ >= src_.size())
    {
      return fail("unexpected end of arithmetic expression");
    }

    if (src_[pos_] == '(')
    {
      ++pos_;
      long long val = parseComma(eval);
      if (!ok_)
      {
        return 0;
      }
      if (!match(")"))
      {
        return fail("missing ')' in arithmetic expression");
      }
      return val;
    }

    if (std::isdigit(static_cast<unsigned char>(src_[pos_])))
    {
      int base = 10;
      if (src_[pos_] == '0' && pos_ + 1 < src_.size() && (src_[pos_ + 1] == 'x' || src_[pos_ + 1] == 'X'))
      {
        base = 16;
        pos_ += 2;
      }
      else if (src_[pos_] == '0' && pos_ + 1 < src_.size() && std::isdigit(static_cast<unsigned char>(src_[pos_ + 1])))
      {
        base = 8;
        ++pos_;
      }

      size_t start = pos_;
      while (pos_ < src_.size() && std::isalnum(static_cast<unsigned char>(src_[pos_])))
      {
        ++pos_;
      }
      long long val = 0;
      const char *b = src_.data() + start;
      const char *e = src_.data() + pos_;
      auto [ptr, ec] = std::from_chars(b, e, val, base);
      if (start == pos_ || ec != std::errc{} || ptr != e)
      {
        return fail("invalid integer constant");
      }
      return val;
    }

    if (isVarNameStart(src_[pos_]))
    {
      size_t nLen = readVarNameLen(src_.substr(pos_));
      std::string name(src_.substr(pos_, nLen));
      pos_ += nLen;
      long long val = eval ? readVarValue(name) : 0;

      if (match("++"))
      {
        if (eval)
        {
          vars_[name] = std::to_string(val + 1);
        }
        return val;
      }
      if (match("--"))
      {
        if (eval)
        {
          vars_[name] = std::to_string(val - 1);
        }
        return val;
      }
      return val;
    }

    return fail(std::string("unexpected token '") + src_[pos_] + "'");
  }

  std::string_view src_;
  VarTable &vars_;
  size_t pos_ = 0;
  bool ok_ = true;
  std::string error_;
};

inline ArithResult evalArithmetic(std::string_view expr, VarTable &vars)
{
  ArithParser parser(expr, vars);
  return parser.evaluate();
}
