#pragma once

#include <map>
#include <optional>
#include <string>
#include <string_view>

enum class ProcState
{
  Running,
  Zombie,
  Gone
};

struct Process
{
  int pid;
  int ppid;
  std::string name;
  ProcState state = ProcState::Running;
  int exitCode = 0;
  int termSignal = 0;

  int shellStatus() const
  {
    return (termSignal != 0) ? (128 + termSignal) : exitCode;
  }
};

enum class WaitStatus
{
  Reaped,
  Blocked,
  Echild
};

struct WaitResult
{
  WaitStatus status;
  int childPid = -1;
  int shellStatus = 0;
};

class ProcessTable
{
public:
  ProcessTable()
  {
    procs_.emplace(1, Process{1, 0, "init", ProcState::Running, 0, 0});
    procs_.emplace(100, Process{100, 1, "sh", ProcState::Running, 0, 0});
  }

  int fork(int parentPid)
  {
    auto it = procs_.find(parentPid);
    if (it == procs_.end() || it->second.state != ProcState::Running)
    {
      return -1;
    }

    int childPid = nextPid_++;
    procs_.emplace(childPid, Process{childPid, parentPid, it->second.name, ProcState::Running, 0, 0});
    return childPid;
  }

  bool exec(int pid, std::string_view program)
  {
    auto it = procs_.find(pid);
    if (it == procs_.end() || it->second.state != ProcState::Running)
    {
      return false;
    }

    it->second.name = std::string(program);
    return true;
  }

  bool terminate(int pid, int code, int sig = 0)
  {
    auto it = procs_.find(pid);
    if (it == procs_.end() || it->second.state != ProcState::Running || pid == 1)
    {
      return false;
    }

    // Reparent all non-Gone children to init (pid 1); init immediately reaps zombies.
    for (auto &[_, child] : procs_)
    {
      if (child.ppid == pid && child.state != ProcState::Gone)
      {
        child.ppid = 1;
        if (child.state == ProcState::Zombie)
        {
          child.state = ProcState::Gone;
        }
      }
    }

    Process &proc = it->second;
    if (sig != 0)
    {
      proc.termSignal = sig;
      proc.exitCode = 0;
    }
    else
    {
      proc.termSignal = 0;
      proc.exitCode = ((code % 256) + 256) % 256;
    }

    proc.state = (proc.ppid == 1) ? ProcState::Gone : ProcState::Zombie;
    return true;
  }

  WaitResult wait(int parentPid)
  {
    bool hasDirectChild = false;

    for (auto &[pid, proc] : procs_)
    {
      if (proc.ppid == parentPid && proc.state != ProcState::Gone)
      {
        hasDirectChild = true;
        if (proc.state == ProcState::Zombie)
        {
          int st = proc.shellStatus();
          proc.state = ProcState::Gone;
          return {WaitStatus::Reaped, pid, st};
        }
      }
    }

    return {hasDirectChild ? WaitStatus::Blocked : WaitStatus::Echild, -1, 0};
  }

  bool kill(int pid, int sig)
  {
    auto it = procs_.find(pid);
    if (it == procs_.end() || it->second.state == ProcState::Gone)
    {
      return false;
    }

    if (sig == 0 || it->second.state == ProcState::Zombie)
    {
      return true;
    }

    if (sig < 0)
    {
      return false;
    }

    if (sig == 17 || sig == 18 || sig == 19 || sig == 20)
    {
      return true;
    }

    return terminate(pid, 0, sig);
  }

  std::optional<Process> get(int pid) const
  {
    auto it = procs_.find(pid);
    if (it == procs_.end())
    {
      return std::nullopt;
    }
    return it->second;
  }

private:
  std::map<int, Process> procs_;
  int nextPid_ = 101;
};
