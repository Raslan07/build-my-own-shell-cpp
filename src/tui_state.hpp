#pragma once

#include <charconv>
#include <cstdio>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

struct TuiJobEntry
{
  int id = 0;
  int pid = 0;
  std::string state;
  std::string command;
};

struct TuiKvEntry
{
  std::string name;
  std::string value;
  bool exported = false;
};

struct TuiSnapshot
{
  std::string pwd;
  int lastStatus = 0;
  std::vector<TuiJobEntry> jobs;
  std::vector<std::string> history;
  std::vector<TuiKvEntry> vars;
  std::vector<std::pair<std::string, std::string>> aliases;
  std::vector<std::string> functions;
};

namespace tui_json
{

inline std::string escapeJson(std::string_view s)
{
  std::string out;
  out.reserve(s.size() + 4);
  for (unsigned char c : s)
  {
    switch (c)
    {
    case '"':
      out += "\\\"";
      break;
    case '\\':
      out += "\\\\";
      break;
    case '\b':
      out += "\\b";
      break;
    case '\f':
      out += "\\f";
      break;
    case '\n':
      out += "\\n";
      break;
    case '\r':
      out += "\\r";
      break;
    case '\t':
      out += "\\t";
      break;
    default:
      if (c < 0x20)
      {
        char buf[7];
        std::snprintf(buf, sizeof(buf), "\\u%04x", c);
        out += buf;
      }
      else
      {
        out += static_cast<char>(c);
      }
      break;
    }
  }
  return out;
}

inline void skipWs(std::string_view s, size_t &pos)
{
  while (pos < s.size() && (s[pos] == ' ' || s[pos] == '\t' || s[pos] == '\r' || s[pos] == '\n'))
  {
    ++pos;
  }
}

inline bool parseString(std::string_view s, size_t &pos, std::string &out)
{
  skipWs(s, pos);
  if (pos >= s.size() || s[pos] != '"')
  {
    return false;
  }
  ++pos;
  out.clear();
  while (pos < s.size())
  {
    char c = s[pos++];
    if (c == '"')
    {
      return true;
    }
    if (c == '\\' && pos < s.size())
    {
      char esc = s[pos++];
      switch (esc)
      {
      case '"': out += '"'; break;
      case '\\': out += '\\'; break;
      case '/': out += '/'; break;
      case 'b': out += '\b'; break;
      case 'f': out += '\f'; break;
      case 'n': out += '\n'; break;
      case 'r': out += '\r'; break;
      case 't': out += '\t'; break;
      default: out += esc; break;
      }
      continue;
    }
    out += c;
  }
  return false;
}

inline bool parseInt(std::string_view s, size_t &pos, int &out)
{
  skipWs(s, pos);
  size_t start = pos;
  if (pos < s.size() && s[pos] == '-')
  {
    ++pos;
  }
  while (pos < s.size() && s[pos] >= '0' && s[pos] <= '9')
  {
    ++pos;
  }
  if (pos == start)
  {
    return false;
  }
  auto [ptr, ec] = std::from_chars(s.data() + start, s.data() + pos, out);
  return ec == std::errc{} && ptr == s.data() + pos;
}

inline bool parseBool(std::string_view s, size_t &pos, bool &out)
{
  skipWs(s, pos);
  if (s.substr(pos).starts_with("true"))
  {
    pos += 4;
    out = true;
    return true;
  }
  if (s.substr(pos).starts_with("false"))
  {
    pos += 5;
    out = false;
    return true;
  }
  return false;
}

inline bool skipValue(std::string_view s, size_t &pos)
{
  skipWs(s, pos);
  if (pos >= s.size())
  {
    return false;
  }
  if (s[pos] == '"')
  {
    std::string dummy;
    return parseString(s, pos, dummy);
  }
  if (s[pos] == '{' || s[pos] == '[')
  {
    char open = s[pos++];
    char close = (open == '{') ? '}' : ']';
    int depth = 1;
    bool inStr = false;
    while (pos < s.size() && depth > 0)
    {
      char c = s[pos++];
      if (inStr)
      {
        if (c == '\\' && pos < s.size()) ++pos;
        else if (c == '"') inStr = false;
      }
      else
      {
        if (c == '"') inStr = true;
        else if (c == open) ++depth;
        else if (c == close) --depth;
      }
    }
    return depth == 0;
  }
  while (pos < s.size() && s[pos] != ',' && s[pos] != '}' && s[pos] != ']')
  {
    ++pos;
  }
  return true;
}

} // namespace tui_json

inline std::string encodeTuiSnapshot(const TuiSnapshot &snap)
{
  std::string out = "{\"pwd\":\"";
  out += tui_json::escapeJson(snap.pwd);
  out += "\",\"status\":";
  out += std::to_string(snap.lastStatus);

  out += ",\"jobs\":[";
  for (size_t i = 0; i < snap.jobs.size(); ++i)
  {
    if (i > 0) out += ',';
    out += "{\"id\":";
    out += std::to_string(snap.jobs[i].id);
    out += ",\"pid\":";
    out += std::to_string(snap.jobs[i].pid);
    out += ",\"state\":\"";
    out += tui_json::escapeJson(snap.jobs[i].state);
    out += "\",\"command\":\"";
    out += tui_json::escapeJson(snap.jobs[i].command);
    out += "\"}";
  }

  out += "],\"history\":[";
  for (size_t i = 0; i < snap.history.size(); ++i)
  {
    if (i > 0) out += ',';
    out += '"';
    out += tui_json::escapeJson(snap.history[i]);
    out += '"';
  }

  out += "],\"vars\":[";
  for (size_t i = 0; i < snap.vars.size(); ++i)
  {
    if (i > 0) out += ',';
    out += "{\"name\":\"";
    out += tui_json::escapeJson(snap.vars[i].name);
    out += "\",\"value\":\"";
    out += tui_json::escapeJson(snap.vars[i].value);
    out += "\",\"exported\":";
    out += (snap.vars[i].exported ? "true}" : "false}");
  }

  out += "],\"aliases\":[";
  for (size_t i = 0; i < snap.aliases.size(); ++i)
  {
    if (i > 0) out += ',';
    out += "{\"name\":\"";
    out += tui_json::escapeJson(snap.aliases[i].first);
    out += "\",\"value\":\"";
    out += tui_json::escapeJson(snap.aliases[i].second);
    out += "\"}";
  }

  out += "],\"functions\":[";
  for (size_t i = 0; i < snap.functions.size(); ++i)
  {
    if (i > 0) out += ',';
    out += '"';
    out += tui_json::escapeJson(snap.functions[i]);
    out += '"';
  }

  out += "]}\n";
  return out;
}

inline bool decodeTuiSnapshot(std::string_view line, TuiSnapshot &out)
{
  using namespace tui_json;
  out = TuiSnapshot{};
  size_t pos = 0;
  skipWs(line, pos);
  if (pos >= line.size() || line[pos] != '{')
  {
    return false;
  }
  ++pos;

  while (pos < line.size())
  {
    skipWs(line, pos);
    if (pos < line.size() && line[pos] == '}')
    {
      return true;
    }
    std::string key;
    if (!parseString(line, pos, key))
    {
      return false;
    }
    skipWs(line, pos);
    if (pos >= line.size() || line[pos] != ':')
    {
      return false;
    }
    ++pos;
    skipWs(line, pos);

    if (key == "pwd")
    {
      if (!parseString(line, pos, out.pwd)) return false;
    }
    else if (key == "status")
    {
      if (!parseInt(line, pos, out.lastStatus)) return false;
    }
    else if (key == "jobs")
    {
      if (pos >= line.size() || line[pos] != '[') return false;
      ++pos;
      while (pos < line.size())
      {
        skipWs(line, pos);
        if (pos < line.size() && line[pos] == ']') { ++pos; break; }
        if (pos >= line.size() || line[pos] != '{') return false;
        ++pos;
        TuiJobEntry job;
        while (pos < line.size())
        {
          skipWs(line, pos);
          if (pos < line.size() && line[pos] == '}') { ++pos; break; }
          std::string fk;
          if (!parseString(line, pos, fk)) return false;
          skipWs(line, pos);
          if (pos >= line.size() || line[pos] != ':') return false;
          ++pos;
          if (fk == "id") { if (!parseInt(line, pos, job.id)) return false; }
          else if (fk == "pid") { if (!parseInt(line, pos, job.pid)) return false; }
          else if (fk == "state") { if (!parseString(line, pos, job.state)) return false; }
          else if (fk == "command") { if (!parseString(line, pos, job.command)) return false; }
          else { if (!skipValue(line, pos)) return false; }
          skipWs(line, pos);
          if (pos < line.size() && line[pos] == ',') ++pos;
        }
        out.jobs.push_back(std::move(job));
        skipWs(line, pos);
        if (pos < line.size() && line[pos] == ',') ++pos;
      }
    }
    else if (key == "history" || key == "functions")
    {
      if (pos >= line.size() || line[pos] != '[') return false;
      ++pos;
      auto &target = (key == "history") ? out.history : out.functions;
      while (pos < line.size())
      {
        skipWs(line, pos);
        if (pos < line.size() && line[pos] == ']') { ++pos; break; }
        std::string item;
        if (!parseString(line, pos, item)) return false;
        target.push_back(std::move(item));
        skipWs(line, pos);
        if (pos < line.size() && line[pos] == ',') ++pos;
      }
    }
    else if (key == "vars")
    {
      if (pos >= line.size() || line[pos] != '[') return false;
      ++pos;
      while (pos < line.size())
      {
        skipWs(line, pos);
        if (pos < line.size() && line[pos] == ']') { ++pos; break; }
        if (pos >= line.size() || line[pos] != '{') return false;
        ++pos;
        TuiKvEntry kv;
        while (pos < line.size())
        {
          skipWs(line, pos);
          if (pos < line.size() && line[pos] == '}') { ++pos; break; }
          std::string fk;
          if (!parseString(line, pos, fk)) return false;
          skipWs(line, pos);
          if (pos >= line.size() || line[pos] != ':') return false;
          ++pos;
          if (fk == "name") { if (!parseString(line, pos, kv.name)) return false; }
          else if (fk == "value") { if (!parseString(line, pos, kv.value)) return false; }
          else if (fk == "exported") { if (!parseBool(line, pos, kv.exported)) return false; }
          else { if (!skipValue(line, pos)) return false; }
          skipWs(line, pos);
          if (pos < line.size() && line[pos] == ',') ++pos;
        }
        out.vars.push_back(std::move(kv));
        skipWs(line, pos);
        if (pos < line.size() && line[pos] == ',') ++pos;
      }
    }
    else if (key == "aliases")
    {
      if (pos >= line.size() || line[pos] != '[') return false;
      ++pos;
      while (pos < line.size())
      {
        skipWs(line, pos);
        if (pos < line.size() && line[pos] == ']') { ++pos; break; }
        if (pos >= line.size() || line[pos] != '{') return false;
        ++pos;
        std::pair<std::string, std::string> al;
        while (pos < line.size())
        {
          skipWs(line, pos);
          if (pos < line.size() && line[pos] == '}') { ++pos; break; }
          std::string fk;
          if (!parseString(line, pos, fk)) return false;
          skipWs(line, pos);
          if (pos >= line.size() || line[pos] != ':') return false;
          ++pos;
          if (fk == "name") { if (!parseString(line, pos, al.first)) return false; }
          else if (fk == "value") { if (!parseString(line, pos, al.second)) return false; }
          else { if (!skipValue(line, pos)) return false; }
          skipWs(line, pos);
          if (pos < line.size() && line[pos] == ',') ++pos;
        }
        out.aliases.push_back(std::move(al));
        skipWs(line, pos);
        if (pos < line.size() && line[pos] == ',') ++pos;
      }
    }
    else
    {
      if (!skipValue(line, pos)) return false;
    }

    skipWs(line, pos);
    if (pos < line.size() && line[pos] == ',')
    {
      ++pos;
    }
  }
  return false;
}
