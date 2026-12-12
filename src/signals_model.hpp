#pragma once

#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <utility>
#include <vector>

namespace sigmodel
{

constexpr int kSigHup = 1;
constexpr int kSigInt = 2;
constexpr int kSigQuit = 3;
constexpr int kSigKill = 9;
constexpr int kSigUsr1 = 10;
constexpr int kSigPipe = 13;
constexpr int kSigTerm = 15;
constexpr int kSigChld = 17;
constexpr int kSigCont = 18;
constexpr int kSigStop = 19;
constexpr int kSigTstp = 20;

enum class SignalDisposition
{
  Default,
  Ignore,
  Handler
};

enum class SignalProcState
{
  Running,
  Stopped,
  Terminated
};

enum class SignalOutcome
{
  Terminated,
  Stopped,
  Continued,
  Caught,
  Ignored,
  Pending,
  NoEffect
};

struct SignalProcess
{
  int pid;
  int pgid;
  std::string name;
  SignalProcState state = SignalProcState::Running;
  int termSignal = 0;
  std::unordered_map<int, SignalDisposition> dispositions;

  bool setDisposition(int sig, SignalDisposition disp)
  {
    if (sig == kSigKill || sig == kSigStop)
    {
      return false;
    }
    dispositions[sig] = disp;
    return true;
  }

  SignalDisposition getDisposition(int sig) const
  {
    if (sig == kSigKill || sig == kSigStop)
    {
      return SignalDisposition::Default;
    }
    auto it = dispositions.find(sig);
    return (it != dispositions.end()) ? it->second : SignalDisposition::Default;
  }

  int shellStatus() const
  {
    return (termSignal != 0) ? (128 + termSignal) : 0;
  }
};

// Rule 1: fork copies all dispositions and pgid.
inline SignalProcess forkSignalProcess(const SignalProcess &parent, int childPid)
{
  SignalProcess child;
  child.pid = childPid;
  child.pgid = parent.pgid;
  child.name = parent.name;
  child.state = SignalProcState::Running;
  child.termSignal = 0;
  child.dispositions = parent.dispositions;
  return child;
}

// Rule 2: exec resets Handler to Default, but keeps Ignore as Ignore.
inline void execSignalProcess(SignalProcess &proc, std::string_view program)
{
  proc.name = std::string(program);
  for (auto &[_, disp] : proc.dispositions)
  {
    if (disp == SignalDisposition::Handler)
    {
      disp = SignalDisposition::Default;
    }
  }
}

// Rule 3: deliver a signal according to state and disposition.
inline SignalOutcome deliverSignal(SignalProcess &proc, int sig)
{
  if (proc.state == SignalProcState::Terminated)
  {
    return SignalOutcome::NoEffect;
  }

  if (sig == kSigKill)
  {
    proc.state = SignalProcState::Terminated;
    proc.termSignal = kSigKill;
    return SignalOutcome::Terminated;
  }

  if (sig == kSigStop)
  {
    proc.state = SignalProcState::Stopped;
    return SignalOutcome::Stopped;
  }

  if (sig == kSigCont)
  {
    if (proc.state == SignalProcState::Stopped)
    {
      proc.state = SignalProcState::Running;
      return SignalOutcome::Continued;
    }
    SignalDisposition contDisp = proc.getDisposition(kSigCont);
    if (contDisp == SignalDisposition::Ignore)
    {
      return SignalOutcome::Ignored;
    }
    if (contDisp == SignalDisposition::Handler)
    {
      return SignalOutcome::Caught;
    }
    return SignalOutcome::NoEffect;
  }

  if (proc.state == SignalProcState::Stopped)
  {
    return SignalOutcome::Pending;
  }

  SignalDisposition disp = proc.getDisposition(sig);
  if (disp == SignalDisposition::Ignore)
  {
    return SignalOutcome::Ignored;
  }
  if (disp == SignalDisposition::Handler)
  {
    return SignalOutcome::Caught;
  }

  if (sig == kSigChld)
  {
    return SignalOutcome::Ignored;
  }
  if (sig == kSigTstp)
  {
    proc.state = SignalProcState::Stopped;
    return SignalOutcome::Stopped;
  }

  proc.state = SignalProcState::Terminated;
  proc.termSignal = sig;
  return SignalOutcome::Terminated;
}

class SignalTerminalModel
{
public:
  SignalTerminalModel()
  {
    procs_.emplace(100, SignalProcess{100, 100, "sh", SignalProcState::Running, 0, {}});
    foregroundPgid_ = 100;
  }

  int fork(int parentPid)
  {
    auto it = procs_.find(parentPid);
    if (it == procs_.end() || it->second.state == SignalProcState::Terminated)
    {
      return -1;
    }
    int childPid = nextPid_++;
    procs_.emplace(childPid, forkSignalProcess(it->second, childPid));
    return childPid;
  }

  bool exec(int pid, std::string_view program)
  {
    auto it = procs_.find(pid);
    if (it == procs_.end() || it->second.state == SignalProcState::Terminated)
    {
      return false;
    }
    execSignalProcess(it->second, program);
    return true;
  }

  bool setPgid(int pid, int pgid)
  {
    auto it = procs_.find(pid);
    if (it == procs_.end() || it->second.state == SignalProcState::Terminated)
    {
      return false;
    }
    it->second.pgid = pgid;
    return true;
  }

  void setForegroundPgid(int pgid)
  {
    foregroundPgid_ = pgid;
  }

  int foregroundPgid() const
  {
    return foregroundPgid_;
  }

  bool setDisposition(int pid, int sig, SignalDisposition disp)
  {
    auto it = procs_.find(pid);
    if (it == procs_.end() || it->second.state == SignalProcState::Terminated)
    {
      return false;
    }
    return it->second.setDisposition(sig, disp);
  }

  SignalOutcome killProcess(int pid, int sig)
  {
    auto it = procs_.find(pid);
    if (it == procs_.end())
    {
      return SignalOutcome::NoEffect;
    }
    return deliverSignal(it->second, sig);
  }

  // Delivers a terminal keystroke signal only to live processes in foregroundPgid_.
  std::vector<std::pair<int, SignalOutcome>> sendTerminalSignal(int sig)
  {
    std::vector<std::pair<int, SignalOutcome>> results;
    for (auto &[pid, proc] : procs_)
    {
      if (proc.pgid == foregroundPgid_ && proc.state != SignalProcState::Terminated)
      {
        results.emplace_back(pid, deliverSignal(proc, sig));
      }
    }
    return results;
  }

  std::optional<SignalProcess> get(int pid) const
  {
    auto it = procs_.find(pid);
    return (it != procs_.end()) ? std::optional<SignalProcess>(it->second) : std::nullopt;
  }

private:
  std::map<int, SignalProcess> procs_;
  int nextPid_ = 101;
  int foregroundPgid_ = 100;
};

} // namespace sigmodel
