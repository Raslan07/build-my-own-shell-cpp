#pragma once

#include <algorithm>
#include <cctype>
#include <cstdint>
#include <filesystem>
#include <sstream>
#include <string>
#include <vector>

struct TreeOptions
{
  int maxDepth = -1;
  bool showHidden = false;
  bool dirsOnly = false;
  bool asciiOnly = false;
  size_t maxEntries = 500;
};

struct TreeLine
{
  std::string prefix;
  std::string name;
  bool isDir = false;
  bool isSymlink = false;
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
  bool truncated = false;
  std::string error;
};

namespace tree_detail
{

struct DirEntryInfo
{
  std::filesystem::path path;
  std::string name;
  bool isDir = false;
  bool isSymlink = false;
  uintmax_t size = 0;
};

inline bool caseInsensitiveLess(const std::string &a, const std::string &b)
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

inline void walkTree(
    const std::filesystem::path &dir,
    const std::string &ancestorPrefix,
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
  for (const auto &entry : std::filesystem::directory_iterator(
           dir, std::filesystem::directory_options::skip_permission_denied, ec))
  {
    std::string name = entry.path().filename().string();
    if (!opts.showHidden && !name.empty() && name[0] == '.')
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
    uintmax_t sz = 0;
    if (!isDir && !isSymlink)
    {
      std::error_code szEc;
      uintmax_t rawSz = entry.file_size(szEc);
      if (!szEc)
      {
        sz = rawSz;
      }
    }
    entries.push_back({entry.path(), std::move(name), isDir, isSymlink, sz});
  }

  std::sort(entries.begin(), entries.end(), [](const DirEntryInfo &a, const DirEntryInfo &b) {
    if (a.isDir != b.isDir)
    {
      return a.isDir > b.isDir;
    }
    return caseInsensitiveLess(a.name, b.name);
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
    std::string connector = opts.asciiOnly
                                ? (isLast ? "`-- " : "|-- ")
                                : (isLast ? "\u2514\u2500\u2500 " : "\u251c\u2500\u2500 ");

    res.lines.push_back({ancestorPrefix + connector, e.name, e.isDir, e.isSymlink, depth, e.size});
    if (e.isDir)
    {
      ++res.dirCount;
      if (opts.maxDepth < 0 || depth < opts.maxDepth)
      {
        std::string nextPrefix = ancestorPrefix +
                                 (opts.asciiOnly
                                      ? (isLast ? "    " : "|   ")
                                      : (isLast ? "    " : "\u2502   "));
        walkTree(e.path, nextPrefix, depth + 1, opts, res);
        if (res.truncated)
        {
          return;
        }
      }
    }
    else
    {
      ++res.fileCount;
    }
  }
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

  tree_detail::walkTree(rootPath, "", 1, opts, res);
  return res;
}

inline std::string formatDirectoryTree(const std::filesystem::path &rootPath, const TreeOptions &opts = {})
{
  TreeResult res = buildDirectoryTree(rootPath, opts);
  if (!res.ok)
  {
    return res.rootLabel + " [error opening dir]\n";
  }

  std::ostringstream out;
  out << res.rootLabel << '\n';
  for (const TreeLine &line : res.lines)
  {
    out << line.prefix << line.name << (line.isDir ? "/" : "") << '\n';
  }
  out << '\n' << res.dirCount << " directories, " << res.fileCount << " files\n";
  if (res.truncated)
  {
    out << "... (truncated)\n";
  }
  return out.str();
}
