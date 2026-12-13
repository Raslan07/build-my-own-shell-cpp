#pragma once

#include <algorithm>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

struct VtColor
{
  enum class Kind
  {
    Default,
    Palette16,
    Palette256,
    Rgb
  };

  Kind kind = Kind::Default;
  uint8_t idx = 0;
  uint8_t r = 0;
  uint8_t g = 0;
  uint8_t b = 0;

  bool operator==(const VtColor &) const = default;
};

struct VtCell
{
  char ch = ' ';
  VtColor fg;
  VtColor bg;
  bool bold = false;
  bool dim = false;
  bool underline = false;
  bool reverse = false;
};

class VtBuffer
{
public:
  VtBuffer(int rows = 24, int cols = 80, size_t maxScrollback = 2000)
      : rows_(std::max(1, rows)),
        cols_(std::max(1, cols)),
        maxScrollback_(maxScrollback)
  {
    grid_.assign(static_cast<size_t>(rows_), std::vector<VtCell>(static_cast<size_t>(cols_)));
  }

  void resize(int rows, int cols)
  {
    rows = std::max(1, rows);
    cols = std::max(1, cols);
    if (rows == rows_ && cols == cols_)
    {
      return;
    }

    std::vector<std::vector<VtCell>> newGrid(
        static_cast<size_t>(rows),
        std::vector<VtCell>(static_cast<size_t>(cols)));

    int copyRows = std::min(rows_, rows);
    int copyCols = std::min(cols_, cols);
    int srcStart = (rows_ > rows) ? (rows_ - rows) : 0;

    for (int r = 0; r < srcStart; ++r)
    {
      pushScrollback(grid_[static_cast<size_t>(r)]);
    }
    for (int r = 0; r < copyRows; ++r)
    {
      for (int c = 0; c < copyCols; ++c)
      {
        newGrid[static_cast<size_t>(r)][static_cast<size_t>(c)] =
            grid_[static_cast<size_t>(srcStart + r)][static_cast<size_t>(c)];
      }
    }

    grid_ = std::move(newGrid);
    rows_ = rows;
    cols_ = cols;
    curRow_ = std::clamp(curRow_ - srcStart, 0, rows_ - 1);
    curCol_ = std::clamp(curCol_, 0, cols_ - 1);
    savedRow_ = std::clamp(savedRow_, 0, rows_ - 1);
    savedCol_ = std::clamp(savedCol_, 0, cols_ - 1);
  }

  void feed(std::string_view bytes)
  {
    for (char raw : bytes)
    {
      processChar(raw);
    }
  }

  int rows() const { return rows_; }
  int cols() const { return cols_; }
  int cursorRow() const { return curRow_; }
  int cursorCol() const { return curCol_; }

  const std::vector<VtCell> &row(int r) const
  {
    return grid_[static_cast<size_t>(std::clamp(r, 0, rows_ - 1))];
  }

  size_t scrollbackSize() const { return scrollback_.size(); }

  const std::vector<VtCell> &scrollbackRow(size_t idx) const
  {
    return scrollback_[idx];
  }

  std::string plainRowText(int r) const
  {
    const auto &cells = row(r);
    std::string out;
    out.reserve(cells.size());
    for (const VtCell &cell : cells)
    {
      out += cell.ch;
    }
    while (!out.empty() && out.back() == ' ')
    {
      out.pop_back();
    }
    return out;
  }

private:
  enum class ParseState
  {
    Ground,
    Escape,
    Csi,
    Osc,
    OscEsc
  };

  void pushScrollback(const std::vector<VtCell> &line)
  {
    if (maxScrollback_ == 0)
    {
      return;
    }
    scrollback_.push_back(line);
    if (scrollback_.size() > maxScrollback_)
    {
      scrollback_.erase(scrollback_.begin());
    }
  }

  void scrollUpOne()
  {
    pushScrollback(grid_[0]);
    for (int r = 1; r < rows_; ++r)
    {
      grid_[static_cast<size_t>(r - 1)] = std::move(grid_[static_cast<size_t>(r)]);
    }
    grid_[static_cast<size_t>(rows_ - 1)].assign(static_cast<size_t>(cols_), VtCell{});
  }

  void lineFeed()
  {
    if (curRow_ + 1 < rows_)
    {
      ++curRow_;
    }
    else
    {
      scrollUpOne();
    }
  }

  void putPrintable(char ch)
  {
    if (curCol_ >= cols_)
    {
      curCol_ = 0;
      lineFeed();
    }
    VtCell cell = attr_;
    cell.ch = ch;
    grid_[static_cast<size_t>(curRow_)][static_cast<size_t>(curCol_)] = cell;
    if (curCol_ + 1 < cols_)
    {
      ++curCol_;
    }
    else
    {
      curCol_ = cols_;
    }
  }

  static std::vector<int> parseCsiParams(std::string_view body)
  {
    std::vector<int> params;
    if (body.empty())
    {
      return params;
    }
    size_t i = 0;
    if (body[0] == '?' || body[0] == '>')
    {
      i = 1;
    }
    int val = 0;
    bool hasDigits = false;
    for (; i < body.size(); ++i)
    {
      char c = body[i];
      if (c >= '0' && c <= '9')
      {
        val = val * 10 + (c - '0');
        hasDigits = true;
      }
      else if (c == ';')
      {
        params.push_back(hasDigits ? val : 0);
        val = 0;
        hasDigits = false;
      }
    }
    if (hasDigits || !params.empty())
    {
      params.push_back(hasDigits ? val : 0);
    }
    return params;
  }

  void applySgr(const std::vector<int> &params)
  {
    if (params.empty())
    {
      attr_ = VtCell{};
      return;
    }

    for (size_t i = 0; i < params.size(); ++i)
    {
      int p = params[i];
      if (p == 0)
      {
        attr_ = VtCell{};
      }
      else if (p == 1)
      {
        attr_.bold = true;
      }
      else if (p == 2)
      {
        attr_.dim = true;
      }
      else if (p == 4)
      {
        attr_.underline = true;
      }
      else if (p == 7)
      {
        attr_.reverse = true;
      }
      else if (p == 22)
      {
        attr_.bold = false;
        attr_.dim = false;
      }
      else if (p == 24)
      {
        attr_.underline = false;
      }
      else if (p == 27)
      {
        attr_.reverse = false;
      }
      else if (p >= 30 && p <= 37)
      {
        attr_.fg = {VtColor::Kind::Palette16, static_cast<uint8_t>(p - 30), 0, 0, 0};
      }
      else if (p == 39)
      {
        attr_.fg = VtColor{};
      }
      else if (p >= 40 && p <= 47)
      {
        attr_.bg = {VtColor::Kind::Palette16, static_cast<uint8_t>(p - 40), 0, 0, 0};
      }
      else if (p == 49)
      {
        attr_.bg = VtColor{};
      }
      else if (p >= 90 && p <= 97)
      {
        attr_.fg = {VtColor::Kind::Palette16, static_cast<uint8_t>(8 + (p - 90)), 0, 0, 0};
      }
      else if (p >= 100 && p <= 107)
      {
        attr_.bg = {VtColor::Kind::Palette16, static_cast<uint8_t>(8 + (p - 100)), 0, 0, 0};
      }
      else if ((p == 38 || p == 48) && i + 1 < params.size())
      {
        bool isFg = (p == 38);
        int mode = params[++i];
        if (mode == 5 && i + 1 < params.size())
        {
          uint8_t idx = static_cast<uint8_t>(std::clamp(params[++i], 0, 255));
          VtColor c{VtColor::Kind::Palette256, idx, 0, 0, 0};
          if (isFg) attr_.fg = c;
          else attr_.bg = c;
        }
        else if (mode == 2 && i + 3 < params.size())
        {
          uint8_t r = static_cast<uint8_t>(std::clamp(params[++i], 0, 255));
          uint8_t g = static_cast<uint8_t>(std::clamp(params[++i], 0, 255));
          uint8_t b = static_cast<uint8_t>(std::clamp(params[++i], 0, 255));
          VtColor c{VtColor::Kind::Rgb, 0, r, g, b};
          if (isFg) attr_.fg = c;
          else attr_.bg = c;
        }
      }
    }
  }

  void eraseLine(int mode)
  {
    auto &r = grid_[static_cast<size_t>(curRow_)];
    int col = std::clamp(curCol_, 0, cols_);
    if (mode == 0)
    {
      for (int c = col; c < cols_; ++c) r[static_cast<size_t>(c)] = VtCell{};
    }
    else if (mode == 1)
    {
      for (int c = 0; c <= std::min(col, cols_ - 1); ++c) r[static_cast<size_t>(c)] = VtCell{};
    }
    else if (mode == 2)
    {
      r.assign(static_cast<size_t>(cols_), VtCell{});
    }
  }

  void eraseDisplay(int mode)
  {
    if (mode == 2 || mode == 3)
    {
      for (auto &r : grid_)
      {
        r.assign(static_cast<size_t>(cols_), VtCell{});
      }
      if (mode == 2)
      {
        curRow_ = 0;
        curCol_ = 0;
      }
      return;
    }
    if (mode == 0)
    {
      eraseLine(0);
      for (int r = curRow_ + 1; r < rows_; ++r)
      {
        grid_[static_cast<size_t>(r)].assign(static_cast<size_t>(cols_), VtCell{});
      }
    }
    else if (mode == 1)
    {
      for (int r = 0; r < curRow_; ++r)
      {
        grid_[static_cast<size_t>(r)].assign(static_cast<size_t>(cols_), VtCell{});
      }
      eraseLine(1);
    }
  }

  void executeCsi(char finalChar)
  {
    auto params = parseCsiParams(csiBuf_);
    auto arg = [&](size_t idx, int def) -> int {
      if (idx >= params.size() || params[idx] <= 0)
      {
        return def;
      }
      return params[idx];
    };

    switch (finalChar)
    {
    case 'A':
      curRow_ = std::max(0, curRow_ - arg(0, 1));
      break;
    case 'B':
      curRow_ = std::min(rows_ - 1, curRow_ + arg(0, 1));
      break;
    case 'C':
      curCol_ = std::min(cols_ - 1, curCol_ + arg(0, 1));
      break;
    case 'D':
      curCol_ = std::max(0, curCol_ - arg(0, 1));
      break;
    case 'G':
      curCol_ = std::clamp(arg(0, 1) - 1, 0, cols_ - 1);
      break;
    case 'H':
    case 'f':
      curRow_ = std::clamp(arg(0, 1) - 1, 0, rows_ - 1);
      curCol_ = std::clamp(arg(1, 1) - 1, 0, cols_ - 1);
      break;
    case 'J':
      eraseDisplay(params.empty() ? 0 : params[0]);
      break;
    case 'K':
      eraseLine(params.empty() ? 0 : params[0]);
      break;
    case 'm':
      applySgr(params);
      break;
    case 's':
      savedRow_ = curRow_;
      savedCol_ = curCol_;
      break;
    case 'u':
      curRow_ = std::clamp(savedRow_, 0, rows_ - 1);
      curCol_ = std::clamp(savedCol_, 0, cols_ - 1);
      break;
    default:
      break;
    }
  }

  void processChar(char raw)
  {
    unsigned char uc = static_cast<unsigned char>(raw);

    if (state_ == ParseState::Osc)
    {
      if (raw == '\x07')
      {
        state_ = ParseState::Ground;
      }
      else if (raw == '\x1b')
      {
        state_ = ParseState::OscEsc;
      }
      return;
    }
    if (state_ == ParseState::OscEsc)
    {
      state_ = (raw == '\\') ? ParseState::Ground : ParseState::Osc;
      return;
    }
    if (state_ == ParseState::Escape)
    {
      if (raw == '[')
      {
        state_ = ParseState::Csi;
        csiBuf_.clear();
      }
      else if (raw == ']')
      {
        state_ = ParseState::Osc;
      }
      else if (raw == 'c')
      {
        eraseDisplay(2);
        attr_ = VtCell{};
        state_ = ParseState::Ground;
      }
      else
      {
        state_ = ParseState::Ground;
      }
      return;
    }
    if (state_ == ParseState::Csi)
    {
      if (uc >= 0x40 && uc <= 0x7E)
      {
        executeCsi(raw);
        state_ = ParseState::Ground;
      }
      else if (csiBuf_.size() < 128)
      {
        csiBuf_ += raw;
      }
      return;
    }

    if (raw == '\x1b')
    {
      state_ = ParseState::Escape;
      return;
    }
    if (raw == '\r')
    {
      curCol_ = 0;
      return;
    }
    if (raw == '\n')
    {
      lineFeed();
      return;
    }
    if (raw == '\b')
    {
      if (curCol_ > 0)
      {
        --curCol_;
      }
      return;
    }
    if (raw == '\t')
    {
      int nextStop = ((curCol_ / 8) + 1) * 8;
      int spaces = std::max(1, std::min(nextStop, cols_) - curCol_);
      for (int s = 0; s < spaces; ++s)
      {
        putPrintable(' ');
      }
      return;
    }
    if (uc >= 0x20 && uc != 0x7F)
    {
      putPrintable(raw);
    }
  }

  int rows_;
  int cols_;
  size_t maxScrollback_;
  int curRow_ = 0;
  int curCol_ = 0;
  int savedRow_ = 0;
  int savedCol_ = 0;
  VtCell attr_;
  ParseState state_ = ParseState::Ground;
  std::string csiBuf_;
  std::vector<std::vector<VtCell>> grid_;
  std::vector<std::vector<VtCell>> scrollback_;
};
