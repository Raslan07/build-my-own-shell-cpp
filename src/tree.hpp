#pragma once

#include "glob.hpp"
#include <algorithm>
#include <cctype>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <sstream>
#include <string>
#include <string_view>
#include <vector>

enum class TreeSortMode
{
  Name,
  Size
};

struct TreeOptions
{
  int maxDepth = -1;
  bool showHidden = false;
  bool dirsOnly = false;
  bool asciiOnly = false;
  bool showSize = false;
  bool humanSize = false;
  bool fullPath = false;
  bool pruneEmpty = false;
  bool reverseSort = false;
  bool color = false;
  TreeSortMode sortBy = TreeSortMode::Name;
  std::string includePattern;
  std::string ignorePattern;
  size_t maxEntries = 500;
};

struct TreeLine
{
  std::string prefix;
  std::string name;
  std::string displayPath;
  std::string symlinkTarget;
  bool isDir = false;
  bool isSymlink = false;
  bool isExecutable = false;
  int depth = 0;
  uintmax_t size = 0;
};

struct TreeResult
{
  bool ok = true;
  std::string rootLabel;
  std::vector<TreeLine> lines;
  size_t dirCount = 0;
  size_t fileCount = 0;
  uintmax_t totalBytes = 0;
  bool truncated = false;
  std::string error;
};

inline std::string formatHumanSize(uintmax_t bytes)
{
  if (bytes < 1024)
  {
    return std::to_string(bytes) + "B";
  }
  static constexpr const char *kUnits[] = {"B", "K", "M", "G", "T"};
  double val = static_cast<double>(bytes);
  int unitIdx = 0;
  while (val >= 1024.0 && unitIdx < 4)
  {
    val /= 1024.0;
    ++unitIdx;
  }
  char buf[32];
  if (val >= 10.0)
  {
    std::snprintf(buf, sizeof(buf), "%.0f%s", val, kUnits[unitIdx]);
  }
  else
  {
    std::snprintf(buf, sizeof(buf), "%.1f%s", val, kUnits[unitIdx]);
  }
  return buf;
}

namespace tree_detail
{

struct DirEntryInfo
{
  std::filesystem::path path;
  std::string name;
  std::string symlinkTarget;
  bool isDir = false;
  bool isSymlink = false;
  bool isExecutable = false;
  uintmax_t size = 0;
};

inline bool caseInsensitiveLess(std::string_view a, std::string_view b)
{
  size_t n = std::min(a.size(), b.size());
  for (size_t i = 0; i < n; ++i)
  {
    unsigned char ca = static_cast<unsigned char>(std::tolower(static_cast<unsigned char>(a[i])));
    unsigned char cb = static_cast<unsigned char>(std::tolower(static_cast<unsigned char>(b[i])));
    if (ca != cb)
    {
      return ca < cb;
    }
  }
  if (a.size() != b.size())
  {
    return a.size() < b.size();
  }
  return a < b;
}

inline bool matchesPipePatterns(std::string_view patterns, std::string_view name)
{
  if (patterns.empty())
  {
    return false;
  }
  size_t start = 0;
  while (start <= patterns.size())
  {
    size_t bar = patterns.find('|', start);
    std::string_view pat = (bar == std::string_view::npos)
                               ? patterns.substr(start)
                               : patterns.substr(start, bar - start);
    if (!pat.empty() && matchComponent(pat, name))
    {
      return true;
    }
    if (bar == std::string_view::npos)
    {
      break;
    }
    start = bar + 1;
  }
  return false;
}

inline bool hasExecPermission(const std::filesystem::directory_entry &entry)
{
  std::error_code ec;
  auto st = entry.symlink_status(ec);
  if (ec)
  {
    return false;
  }
  auto p = st.permissions();
  using std::filesystem::perms;
  return (p & (perms::owner_exec | perms::group_exec | perms::others_exec)) != perms::none;
}

inline void walkTree(
    const std::filesystem::path &dir,
    std::string &prefixBuf,
    std::string &relPathBuf,
    int depth,
    const TreeOptions &opts,
    TreeResult &res)
{
  if (res.truncated || (opts.maxDepth >= 0 && depth > opts.maxDepth))
  {
    return;
  }

  std::error_code ec;
  std::vector<DirEntryInfo> entries;
  bool needSize = opts.showSize || opts.humanSize || opts.sortBy == TreeSortMode::Size;

  for (const auto &entry : std::filesystem::directory_iterator(
           dir, std::filesystem::directory_options::skip_permission_denied, ec))
  {
    std::string name = entry.path().filename().string();
    if (!opts.showHidden && !name.empty() && name[0] == '.')
    {
      continue;
    }
    if (!opts.ignorePattern.empty() && matchesPipePatterns(opts.ignorePattern, name))
    {
      continue;
    }

    std::error_code typeEc;
    bool isSymlink = entry.is_symlink(typeEc);
    bool isDir = !isSymlink && entry.is_directory(typeEc);
    if (opts.dirsOnly && !isDir)
    {
      continue;
    }
    if (!isDir && !opts.includePattern.empty() && !matchesPipePatterns(opts.includePattern, name))
    {
      continue;
    }

    DirEntryInfo info;
    info.path = entry.path();
    info.name = std::move(name);
    info.isDir = isDir;
    info.isSymlink = isSymlink;

    if (isSymlink)
    {
      std::error_code symEc;
      auto target = std::filesystem::read_symlink(entry.path(), symEc);
      if (!symEc)
      {
        info.symlinkTarget = target.string();
      }
    }
    else if (!isDir)
    {
      info.isExecutable = hasExecPermission(entry);
      if (needSize)
      {
        std::error_code szEc;
        uintmax_t rawSz = entry.file_size(szEc);
        if (!szEc)
        {
          info.size = rawSz;
        }
      }
    }

    entries.push_back(std::move(info));
  }

  std::sort(entries.begin(), entries.end(), [&](const DirEntryInfo &a, const DirEntryInfo &b) {
    if (a.isDir != b.isDir)
    {
      return a.isDir > b.isDir;
    }
    bool cmp = false;
    if (opts.sortBy == TreeSortMode::Size && !a.isDir && !b.isDir && a.size != b.size)
    {
      cmp = a.size > b.size;
    }
    else
    {
      cmp = caseInsensitiveLess(a.name, b.name);
    }
    return opts.reverseSort ? !cmp : cmp;
  });

  for (size_t i = 0; i < entries.size(); ++i)
  {
    if (res.lines.size() >= opts.maxEntries)
    {
      res.truncated = true;
      return;
    }

    const DirEntryInfo &e = entries[i];
    bool isLast = (i + 1 == entries.size());
    std::string_view connector = opts.asciiOnly
                                     ? (isLast ? "`-- " : "|-- ")
                                     : (isLast ? "\u2514\u2500\u2500 " : "\u251c\u2500\u2500 ");

    size_t savedRelLen = relPathBuf.size();
    if (!relPathBuf.empty() && relPathBuf.back() != '/')
    {
      relPathBuf += '/';
    }
    relPathBuf += e.name;

    std::string linePrefix = prefixBuf;
    linePrefix.append(connector);

    size_t lineInsertIdx = res.lines.size();
    size_t prevDirCount = res.dirCount;
    size_t prevFileCount = res.fileCount;

    res.lines.push_back({
        std::move(linePrefix),
        e.name,
        relPathBuf,
        e.symlinkTarget,
        e.isDir,
        e.isSymlink,
        e.isExecutable,
        depth,
        e.size,
    });

    if (e.isDir)
    {
      ++res.dirCount;
      if (opts.maxDepth < 0 || depth < opts.maxDepth)
      {
        size_t savedPrefLen = prefixBuf.size();
        prefixBuf.append(opts.asciiOnly
                             ? (isLast ? "    " : "|   ")
                             : (isLast ? "    " : "\u2502   "));
        walkTree(e.path, prefixBuf, relPathBuf, depth + 1, opts, res);
        prefixBuf.resize(savedPrefLen);
      }
      if (opts.pruneEmpty && !opts.dirsOnly && res.fileCount == prevFileCount && !res.truncated)
      {
        res.lines.resize(lineInsertIdx);
        res.dirCount = prevDirCount;
      }
    }
    else
    {
      ++res.fileCount;
      res.totalBytes += e.size;
    }

    relPathBuf.resize(savedRelLen);
    if (res.truncated)
    {
      return;
    }
  }
}

inline std::string_view ansiColorForLine(const TreeLine &line)
{
  if (line.isDir) return "\x1b[1;34m";
  if (line.isSymlink) return "\x1b[1;36m";
  if (line.isExecutable) return "\x1b[1;32m";

  std::string_view name = line.name;
  if (name.ends_with(".cpp") || name.ends_with(".hpp") || name.ends_with(".c") ||
      name.ends_with(".h") || name.ends_with(".py") || name.ends_with(".rs"))
  {
    return "\x1b[33m";
  }
  if (name.ends_with(".md") || name.ends_with(".txt") || name.ends_with(".json") ||
      name.ends_with(".yml") || name.ends_with(".yaml"))
  {
    return "\x1b[35m";
  }
  return "";
}

} // namespace tree_detail

inline TreeResult buildDirectoryTree(const std::filesystem::path &rootPath, const TreeOptions &opts = {})
{
  TreeResult res;
  res.rootLabel = rootPath.string().empty() ? "." : rootPath.string();

  std::error_code ec;
  if (!std::filesystem::exists(rootPath, ec) || !std::filesystem::is_directory(rootPath, ec))
  {
    res.ok = false;
    res.error = "cannot open directory";
    return res;
  }

  std::string prefixBuf;
  std::string relPathBuf = (opts.fullPath && res.rootLabel != ".") ? res.rootLabel : "";
  tree_detail::walkTree(rootPath, prefixBuf, relPathBuf, 1, opts, res);
  return res;
}

inline std::string renderTreeOutput(const TreeResult &res, const TreeOptions &opts = {})
{
  if (!res.ok)
  {
    return res.rootLabel + " [error opening dir]\n";
  }

  std::ostringstream out;
  if (opts.color) out << "\x1b[1;36m";
  out << res.rootLabel;
  if (opts.color) out << "\x1b[0m";
  out << '\n';

  for (const TreeLine &line : res.lines)
  {
    if (opts.color) out << "\x1b[2m";
    out << line.prefix;
    if (opts.color) out << "\x1b[0m";

    if (opts.showSize || opts.humanSize)
    {
      std::string szStr = line.isDir
                              ? "-"
                              : (opts.humanSize ? formatHumanSize(line.size) : std::to_string(line.size));
      if (opts.color) out << "\x1b[2m";
      out << '[';
      if (szStr.size() < 6)
      {
        out.write("      ", static_cast<std::streamsize>(6 - szStr.size()));
      }
      out << szStr << "] ";
      if (opts.color) out << "\x1b[0m";
    }

    std::string_view clr = opts.color ? tree_detail::ansiColorForLine(line) : std::string_view{};
    if (!clr.empty()) out << clr;
    out << (opts.fullPath ? line.displayPath : line.name);
    if (line.isDir)
    {
      out << '/';
    }
    if (!clr.empty()) out << "\x1b[0m";

    if (line.isSymlink && !line.symlinkTarget.empty())
    {
      if (opts.color) out << "\x1b[2m";
      out << " -> " << line.symlinkTarget;
      if (opts.color) out << "\x1b[0m";
    }
    out << '\n';
  }

  out << '\n' << res.dirCount << " directories, " << res.fileCount << " files";
  if (opts.showSize || opts.humanSize)
  {
    out << " (" << (opts.humanSize ? formatHumanSize(res.totalBytes) : (std::to_string(res.totalBytes) + " bytes")) << ')';
  }
  out << '\n';
  if (res.truncated)
  {
    out << "... (truncated)\n";
  }
  return out.str();
}

inline std::string formatDirectoryTree(const std::filesystem::path &rootPath, const TreeOptions &opts = {})
{
  return renderTreeOutput(buildDirectoryTree(rootPath, opts), opts);
}
