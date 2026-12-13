#pragma once

#include <algorithm>
#include <charconv>
#include <iomanip>
#include <map>
#include <optional>
#include <ostream>
#include <sstream>
#include <string>
#include <string_view>
#include <vector>

enum class JobState
{
  Foreground,
  Running,
  Stopped,
  Done
};

struct Job
{
  int id;
  int pid;
  std::string command;
  JobState state = JobState::Running;
  int exitCode = 0;
  int pgid = 0;
  std::vector<int> pids;
};

inline std::string formatJobLine(int id, char marker, std::string_view stateText, std::string_view cmd, bool trailingAmp)
{
  std::ostringstream oss;
  oss << '[' << id << ']' << marker << "  "
      << std::left << std::setw(23) << stateText
      << ' ' << cmd;
  if (trailingAmp)
  {
    oss << " &";
  }
  return oss.str();
}

class JobTable
{
public:
  int startBackground(std::string_view command, std::ostream &out, int realPid = -1)
  {
    int id = allocJobId();
    int pid = (realPid > 0) ? realPid : nextPid_++;
    jobs_.emplace(id, Job{id, pid, std::string(command), JobState::Running, 0, pid, {}});
    touch(id);
    out << '[' << id << "] " << pid << '\n';
    return id;
  }

  int startForeground(std::string_view command, int realPid = -1)
  {
    int id = allocJobId();
    int pid = (realPid > 0) ? realPid : nextPid_++;
    jobs_.emplace(id, Job{id, pid, std::string(command), JobState::Foreground, 0, pid, {}});
    touch(id);
    return id;
  }

  bool markStopped(int id, std::ostream &out)
  {
    auto it = jobs_.find(id);
    if (it == jobs_.end())
    {
      return false;
    }
    it->second.state = JobState::Stopped;
    touch(id);
    out << formatJobLine(id, markerFor(id), "Stopped", it->second.command, false) << '\n';
    return true;
  }

  std::optional<int> findByPid(int pid) const
  {
    for (const auto &[id, job] : jobs_)
    {
      if (job.pid == pid || std::find(job.pids.begin(), job.pids.end(), pid) != job.pids.end())
      {
        return id;
      }
    }
    return std::nullopt;
  }

  bool updateJobState(int id, JobState st, int code = 0)
  {
    auto it = jobs_.find(id);
    if (it == jobs_.end())
    {
      return false;
    }
    it->second.state = st;
    it->second.exitCode = code;
    return true;
  }

  std::map<int, Job> &mutableJobs() { return jobs_; }
  const std::map<int, Job> &jobs() const { return jobs_; }

  std::optional<int> stopForeground(std::ostream &out)
  {
    for (auto &[id, job] : jobs_)
    {
      if (job.state == JobState::Foreground)
      {
        job.state = JobState::Stopped;
        touch(id);
        out << formatJobLine(id, markerFor(id), "Stopped", job.command, false) << '\n';
        return id;
      }
    }
    return std::nullopt;
  }

  bool finishJob(int id, int exitStatus)
  {
    auto it = jobs_.find(id);
    if (it == jobs_.end())
    {
      return false;
    }

    if (it->second.state == JobState::Foreground)
    {
      removeJob(id);
      return true;
    }

    it->second.state = JobState::Done;
    it->second.exitCode = exitStatus;
    return true;
  }

  void reportDone(std::ostream &out)
  {
    std::vector<int> toRemove;
    for (const auto &[id, job] : jobs_)
    {
      if (job.state == JobState::Done)
      {
        std::string stateText = (job.exitCode == 0)
                                    ? "Done"
                                    : ("Exit " + std::to_string(job.exitCode));
        out << formatJobLine(id, markerFor(id), stateText, job.command, false) << '\n';
        toRemove.push_back(id);
      }
    }
    for (int id : toRemove)
    {
      removeJob(id);
    }
  }

  bool bg(std::string_view spec, std::ostream &out, std::ostream &err)
  {
    auto idOpt = resolveSpec(spec, "bg", err);
    if (!idOpt.has_value())
    {
      return false;
    }

    Job &job = jobs_.at(*idOpt);
    if (job.state == JobState::Done)
    {
      err << "bash: bg: job has terminated\n";
      return false;
    }
    if (job.state == JobState::Running)
    {
      err << "bash: bg: job " << job.id << " already in background\n";
      return false;
    }

    job.state = JobState::Running;
    touch(job.id);
    out << '[' << job.id << ']' << markerFor(job.id) << ' ' << job.command << " &\n";
    return true;
  }

  bool fg(std::string_view spec, std::ostream &out, std::ostream &err)
  {
    auto idOpt = resolveSpec(spec, "fg", err);
    if (!idOpt.has_value())
    {
      return false;
    }

    Job &job = jobs_.at(*idOpt);
    if (job.state == JobState::Done)
    {
      err << "bash: fg: job has terminated\n";
      return false;
    }
    job.state = JobState::Foreground;
    touch(job.id);
    out << job.command << '\n';
    return true;
  }

  void listJobs(std::ostream &out) const
  {
    for (const auto &[id, job] : jobs_)
    {
      if (job.state == JobState::Running)
      {
        out << formatJobLine(id, markerFor(id), "Running", job.command, true) << '\n';
      }
      else if (job.state == JobState::Stopped)
      {
        out << formatJobLine(id, markerFor(id), "Stopped", job.command, false) << '\n';
      }
    }
  }

  std::optional<Job> get(int id) const
  {
    auto it = jobs_.find(id);
    return (it != jobs_.end()) ? std::optional<Job>(it->second) : std::nullopt;
  }

  char markerFor(int id) const
  {
    if (!mru_.empty() && mru_.back() == id)
    {
      return '+';
    }
    if (mru_.size() >= 2 && mru_[mru_.size() - 2] == id)
    {
      return '-';
    }
    return ' ';
  }

private:
  int allocJobId() const
  {
    return jobs_.empty() ? 1 : (jobs_.rbegin()->first + 1);
  }

  void touch(int id)
  {
    mru_.erase(std::remove(mru_.begin(), mru_.end(), id), mru_.end());
    mru_.push_back(id);
  }

  void removeJob(int id)
  {
    jobs_.erase(id);
    mru_.erase(std::remove(mru_.begin(), mru_.end(), id), mru_.end());
  }

  std::optional<int> resolveSpec(std::string_view spec, std::string_view builtinName, std::ostream &err) const
  {
    if (spec.empty() || spec == "%%" || spec == "%+")
    {
      if (mru_.empty())
      {
        err << "bash: " << builtinName << ": current: no such job\n";
        return std::nullopt;
      }
      return mru_.back();
    }

    if (spec == "%-")
    {
      if (mru_.size() < 2)
      {
        err << "bash: " << builtinName << ": %-: no such job\n";
        return std::nullopt;
      }
      return mru_[mru_.size() - 2];
    }

    if (spec.size() >= 2 && spec[0] == '%')
    {
      int id = 0;
      const char *begin = spec.data() + 1;
      const char *end = spec.data() + spec.size();
      auto [ptr, ec] = std::from_chars(begin, end, id);
      if (ec == std::errc{} && ptr == end && jobs_.contains(id))
      {
        return id;
      }
    }

    err << "bash: " << builtinName << ": " << spec << ": no such job\n";
    return std::nullopt;
  }

  std::map<int, Job> jobs_;
  std::vector<int> mru_;
  int nextPid_ = 5001;
};
