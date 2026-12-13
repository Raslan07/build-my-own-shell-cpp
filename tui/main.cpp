#include "tree.hpp"
#include "tui_state.hpp"
#include "vt_buffer.hpp"

#include <ftxui/component/component.hpp>
#include <ftxui/component/event.hpp>
#include <ftxui/component/screen_interactive.hpp>
#include <ftxui/dom/elements.hpp>

#include <algorithm>
#include <atomic>
#include <cerrno>
#include <cstring>
#include <fcntl.h>
#include <filesystem>
#include <iostream>
#include <mutex>
#include <poll.h>
#include <pty.h>
#include <string>
#include <string_view>
#include <sys/ioctl.h>
#include <sys/wait.h>
#include <thread>
#include <unistd.h>
#include <vector>

namespace
{

ftxui::Color toFtxuiColor(const VtColor &c)
{
  switch (c.kind)
  {
  case VtColor::Kind::Palette16:
    return ftxui::Color(static_cast<ftxui::Color::Palette16>(c.idx));
  case VtColor::Kind::Palette256:
    return ftxui::Color(static_cast<ftxui::Color::Palette256>(c.idx));
  case VtColor::Kind::Rgb:
    return ftxui::Color::RGB(c.r, c.g, c.b);
  case VtColor::Kind::Default:
  default:
    return ftxui::Color::Default;
  }
}

bool writeAllFd(int fd, std::string_view data)
{
  size_t off = 0;
  while (off < data.size())
  {
    ssize_t n = write(fd, data.data() + off, data.size() - off);
    if (n < 0)
    {
      if (errno == EINTR || errno == EAGAIN)
      {
        continue;
      }
      return false;
    }
    off += static_cast<size_t>(n);
  }
  return true;
}

std::string resolveShellBinary(const std::string &explicitPath)
{
  if (!explicitPath.empty())
  {
    return explicitPath;
  }
  char exeBuf[4096];
  ssize_t len = readlink("/proc/self/exe", exeBuf, sizeof(exeBuf) - 1);
  if (len > 0)
  {
    exeBuf[len] = '\0';
    std::filesystem::path candidate = std::filesystem::path(exeBuf).parent_path() / "shell";
    std::error_code ec;
    if (std::filesystem::is_regular_file(candidate, ec) && access(candidate.c_str(), X_OK) == 0)
    {
      return candidate.string();
    }
  }
  if (access("./build/shell", X_OK) == 0)
  {
    return "./build/shell";
  }
  return "shell";
}

std::string mapEventToPtyBytes(const ftxui::Event &ev)
{
  if (ev == ftxui::Event::Return) return "\r";
  if (ev == ftxui::Event::Backspace) return "\x7f";
  if (ev == ftxui::Event::Tab) return "\t";
  if (ev == ftxui::Event::Escape) return "\x1b";
  if (ev == ftxui::Event::ArrowUp) return "\x1b[A";
  if (ev == ftxui::Event::ArrowDown) return "\x1b[B";
  if (ev == ftxui::Event::ArrowRight) return "\x1b[C";
  if (ev == ftxui::Event::ArrowLeft) return "\x1b[D";
  if (ev == ftxui::Event::Home) return "\x1b[H";
  if (ev == ftxui::Event::End) return "\x1b[F";
  if (ev == ftxui::Event::Delete) return "\x1b[3~";
  if (ev.is_character())
  {
    return ev.character();
  }
  const std::string &raw = ev.input();
  if (!raw.empty())
  {
    unsigned char ch = static_cast<unsigned char>(raw[0]);
    if (raw.size() == 1 && ch < 0x20)
    {
      return raw;
    }
    if (raw.size() >= 2 && raw[0] == '\x1b')
    {
      return raw;
    }
  }
  return {};
}

struct SpanStyle
{
  VtColor fg;
  VtColor bg;
  bool bold = false;
  bool dim = false;
  bool underline = false;
  bool reverse = false;
  bool cursor = false;

  bool operator==(const SpanStyle &) const = default;
};

ftxui::Element renderVtRow(const std::vector<VtCell> &cells, int cols, int cursorColForRow)
{
  using namespace ftxui;
  Elements spans;
  int limit = std::min(cols, static_cast<int>(cells.size()));

  int c = 0;
  while (c < limit)
  {
    SpanStyle style{
        cells[static_cast<size_t>(c)].fg,
        cells[static_cast<size_t>(c)].bg,
        cells[static_cast<size_t>(c)].bold,
        cells[static_cast<size_t>(c)].dim,
        cells[static_cast<size_t>(c)].underline,
        cells[static_cast<size_t>(c)].reverse,
        c == cursorColForRow,
    };
    std::string run;
    while (c < limit)
    {
      const VtCell &cell = cells[static_cast<size_t>(c)];
      SpanStyle cur{cell.fg, cell.bg, cell.bold, cell.dim, cell.underline, cell.reverse, c == cursorColForRow};
      if (!(cur == style))
      {
        break;
      }
      run += cell.ch;
      ++c;
    }

    Element el = text(std::move(run));
    if (style.fg.kind != VtColor::Kind::Default) el = el | color(toFtxuiColor(style.fg));
    if (style.bg.kind != VtColor::Kind::Default) el = el | bgcolor(toFtxuiColor(style.bg));
    if (style.bold) el = el | bold;
    if (style.dim) el = el | dim;
    if (style.underline) el = el | underlined;
    if (style.reverse || style.cursor) el = el | inverted;
    spans.push_back(std::move(el));
  }

  return hbox(std::move(spans));
}

} // namespace

int main(int argc, char **argv)
{
  std::string explicitShell;
  for (int i = 1; i < argc; ++i)
  {
    if (std::string_view(argv[i]) == "--shell" && i + 1 < argc)
    {
      explicitShell = argv[++i];
    }
    else if (std::string_view(argv[i]) == "--help" || std::string_view(argv[i]) == "-h")
    {
      std::cout << "Usage: shell_tui [--shell <path>]\n"
                << "Shortcuts: Ctrl-B / F2 toggle sidebar | F3 next tab | PgUp/PgDn scroll | F10 quit\n";
      return 0;
    }
  }

  std::string shellBin = resolveShellBinary(explicitShell);

  int statusPipe[2];
  if (pipe(statusPipe) < 0)
  {
    std::cerr << "pipe failed: " << std::strerror(errno) << '\n';
    return 1;
  }
  int wakePipe[2];
  if (pipe(wakePipe) < 0)
  {
    std::cerr << "pipe failed: " << std::strerror(errno) << '\n';
    close(statusPipe[0]);
    close(statusPipe[1]);
    return 1;
  }

  fcntl(statusPipe[0], F_SETFL, O_NONBLOCK);
  fcntl(statusPipe[0], F_SETFD, FD_CLOEXEC);
  fcntl(wakePipe[0], F_SETFD, FD_CLOEXEC);
  fcntl(wakePipe[1], F_SETFD, FD_CLOEXEC);

  struct winsize initWs{};
  initWs.ws_row = 24;
  initWs.ws_col = 80;

  int masterFd = -1;
  pid_t childPid = forkpty(&masterFd, nullptr, nullptr, &initWs);
  if (childPid < 0)
  {
    std::cerr << "forkpty failed: " << std::strerror(errno) << '\n';
    return 1;
  }

  if (childPid == 0)
  {
    close(statusPipe[0]);
    close(wakePipe[0]);
    close(wakePipe[1]);
    setenv("TERM", "xterm-256color", 1);
    std::string fdArg = std::to_string(statusPipe[1]);
    execlp(shellBin.c_str(), shellBin.c_str(), "--status-fd", fdArg.c_str(), nullptr);
    _exit(127);
  }

  close(statusPipe[1]);
  fcntl(masterFd, F_SETFL, O_NONBLOCK);
  fcntl(masterFd, F_SETFD, FD_CLOEXEC);

  std::mutex stateMu;
  VtBuffer vt(24, 80, 2000);
  TuiSnapshot snapshot;
  snapshot.pwd = std::filesystem::current_path().string();
  int scrollOffset = 0;
  std::atomic<bool> childExited{false};
  std::atomic<bool> stopReader{false};

  auto screen = ftxui::ScreenInteractive::Fullscreen();

  std::thread readerThread([&]() {
    std::string statusAccum;
    bool ptyOpen = true;
    bool statusOpen = true;

    while (!stopReader.load())
    {
      std::vector<pollfd> fds;
      fds.push_back({wakePipe[0], POLLIN, 0});
      if (ptyOpen) fds.push_back({masterFd, POLLIN, 0});
      if (statusOpen) fds.push_back({statusPipe[0], POLLIN, 0});

      int rc = poll(fds.data(), static_cast<nfds_t>(fds.size()), 100);
      if (rc < 0)
      {
        if (errno == EINTR) continue;
        break;
      }

      if (fds[0].revents & POLLIN)
      {
        break;
      }

      size_t idx = 1;
      if (ptyOpen)
      {
        short rev = fds[idx++].revents;
        if (rev & (POLLIN | POLLHUP | POLLERR))
        {
          char buf[4096];
          bool gotData = false;
          while (true)
          {
            ssize_t n = read(masterFd, buf, sizeof(buf));
            if (n > 0)
            {
              std::lock_guard<std::mutex> lock(stateMu);
              vt.feed(std::string_view(buf, static_cast<size_t>(n)));
              scrollOffset = 0;
              gotData = true;
            }
            else if (n == 0)
            {
              ptyOpen = false;
              break;
            }
            else
            {
              if (errno == EAGAIN || errno == EWOULDBLOCK) break;
              ptyOpen = false;
              break;
            }
          }
          if (gotData)
          {
            screen.PostEvent(ftxui::Event::Custom);
          }
          if (!ptyOpen)
          {
            childExited.store(true);
            screen.Post(screen.ExitLoopClosure());
            break;
          }
        }
      }

      if (statusOpen)
      {
        short rev = fds[idx++].revents;
        if (rev & (POLLIN | POLLHUP | POLLERR))
        {
          char buf[4096];
          bool gotSnap = false;
          while (true)
          {
            ssize_t n = read(statusPipe[0], buf, sizeof(buf));
            if (n > 0)
            {
              statusAccum.append(buf, static_cast<size_t>(n));
              size_t nl = 0;
              while ((nl = statusAccum.find('\n')) != std::string::npos)
              {
                std::string_view line(statusAccum.data(), nl);
                TuiSnapshot parsed;
                if (decodeTuiSnapshot(line, parsed))
                {
                  std::lock_guard<std::mutex> lock(stateMu);
                  snapshot = std::move(parsed);
                  gotSnap = true;
                }
                statusAccum.erase(0, nl + 1);
              }
            }
            else if (n == 0)
            {
              statusOpen = false;
              break;
            }
            else
            {
              if (errno == EAGAIN || errno == EWOULDBLOCK) break;
              statusOpen = false;
              break;
            }
          }
          if (gotSnap)
          {
            screen.PostEvent(ftxui::Event::Custom);
          }
        }
      }
    }
  });

  bool showSidebar = true;
  int sidebarTab = 0;
  std::vector<std::string> tabNames = {"Jobs", "Files", "History", "Vars", "Aliases"};
  auto tabToggle = ftxui::Toggle(&tabNames, &sidebarTab);
  TreeResult cachedTree;
  std::string cachedTreePwd;
  bool forceTreeRefresh = true;
  int lastPtyRows = 24;
  int lastPtyCols = 80;

  auto mainRenderer = ftxui::Renderer(tabToggle, [&]() {
    using namespace ftxui;

    TuiSnapshot snap;
    std::vector<Element> termLines;
    int termRows = 24;
    int termCols = 80;
    int curScroll = 0;

    int totalCols = std::max(40, screen.dimx());
    int totalRows = std::max(10, screen.dimy());
    int sidebarWidth = showSidebar ? std::clamp(totalCols / 3, 28, 44) : 0;
    int paneCols = std::max(20, totalCols - sidebarWidth - (showSidebar ? 3 : 2));
    int paneRows = std::max(5, totalRows - 4);

    if (paneRows != lastPtyRows || paneCols != lastPtyCols)
    {
      lastPtyRows = paneRows;
      lastPtyCols = paneCols;
      {
        std::lock_guard<std::mutex> lock(stateMu);
        vt.resize(paneRows, paneCols);
      }
      struct winsize ws{};
      ws.ws_row = static_cast<unsigned short>(paneRows);
      ws.ws_col = static_cast<unsigned short>(paneCols);
      ioctl(masterFd, TIOCSWINSZ, &ws);
    }

    {
      std::lock_guard<std::mutex> lock(stateMu);
      snap = snapshot;
      termRows = vt.rows();
      termCols = vt.cols();
      int maxScroll = static_cast<int>(vt.scrollbackSize());
      scrollOffset = std::clamp(scrollOffset, 0, maxScroll);
      curScroll = scrollOffset;

      int totalLines = maxScroll + termRows;
      int viewStart = std::max(0, totalLines - termRows - curScroll);
      for (int i = 0; i < termRows; ++i)
      {
        int lineIdx = viewStart + i;
        if (lineIdx < maxScroll)
        {
          termLines.push_back(renderVtRow(vt.scrollbackRow(static_cast<size_t>(lineIdx)), termCols, -1));
        }
        else
        {
          int gridRow = lineIdx - maxScroll;
          int curCol = (curScroll == 0 && gridRow == vt.cursorRow()) ? vt.cursorCol() : -1;
          termLines.push_back(renderVtRow(vt.row(gridRow), termCols, curCol));
        }
      }
    }

    auto statusBadge = text(" $?=" + std::to_string(snap.lastStatus) + " ") | bold |
                       bgcolor(snap.lastStatus == 0 ? Color::Green : Color::Red) |
                       color(Color::White);

    auto header = hbox({
        text(" POSIX Shell TUI ") | bold | color(Color::Cyan),
        separator(),
        text(" " + snap.pwd + " ") | flex | bold,
        separator(),
        statusBadge,
        separator(),
        text(" Jobs:" + std::to_string(snap.jobs.size()) + " ") | color(Color::Yellow),
        separator(),
        text(curScroll > 0 ? (" Scroll:-" + std::to_string(curScroll) + " ") : " Ctrl-B:Sidebar F3:Tab F10:Quit ") | dim,
    });

    auto termPane = vbox(std::move(termLines)) | flex | border;

    if (!showSidebar)
    {
      return vbox({header, separator(), termPane}) | flex;
    }

    Elements sideRows;
    if (sidebarTab == 0)
    {
      if (snap.jobs.empty())
      {
        sideRows.push_back(text("No active jobs") | dim);
      }
      else
      {
        for (const auto &j : snap.jobs)
        {
          Color stColor = (j.state == "Running") ? Color::Green : Color::Yellow;
          sideRows.push_back(hbox({
              text("[" + std::to_string(j.id) + "] ") | bold,
              text(j.state) | color(stColor),
              text(" (" + std::to_string(j.pid) + ") ") | dim,
              text(j.command) | flex,
          }));
        }
      }
    }
    else if (sidebarTab == 1)
    {
      if (forceTreeRefresh || snap.pwd != cachedTreePwd)
      {
        cachedTree = buildDirectoryTree(snap.pwd, TreeOptions{3, false, false, false, 200});
        cachedTreePwd = snap.pwd;
        forceTreeRefresh = false;
      }
      if (!cachedTree.ok)
      {
        sideRows.push_back(text("tree: " + cachedTree.error) | color(Color::Red));
      }
      else
      {
        sideRows.push_back(text(cachedTree.rootLabel) | bold | color(Color::Cyan));
        for (const TreeLine &tl : cachedTree.lines)
        {
          auto nameEl = text(tl.name + (tl.isDir ? "/" : ""));
          if (tl.isDir)
          {
            nameEl = nameEl | bold | color(Color::Blue);
          }
          sideRows.push_back(hbox({
              text(tl.prefix) | dim,
              std::move(nameEl),
          }));
        }
        sideRows.push_back(separator());
        sideRows.push_back(text(
            std::to_string(cachedTree.dirCount) + " dirs, " +
            std::to_string(cachedTree.fileCount) + " files" +
            (cachedTree.truncated ? " (truncated)" : "")) | dim);
      }
    }
    else if (sidebarTab == 2)
    {
      if (snap.history.empty())
      {
        sideRows.push_back(text("History is empty") | dim);
      }
      else
      {
        int num = 1;
        for (auto it = snap.history.rbegin(); it != snap.history.rend() && num <= 30; ++it, ++num)
        {
          sideRows.push_back(hbox({
              text(std::to_string(num) + ". ") | dim,
              text(*it) | flex,
          }));
        }
      }
    }
    else if (sidebarTab == 3)
    {
      for (const auto &kv : snap.vars)
      {
        if (kv.name == "LS_COLORS") continue;
        sideRows.push_back(hbox({
            text(kv.exported ? "E " : "  ") | color(Color::Green),
            text(kv.name) | bold | color(Color::Cyan),
            text("=" + kv.value) | flex,
          }));
      }
    }
    else
    {
      sideRows.push_back(text("Aliases:") | bold | underlined);
      if (snap.aliases.empty())
      {
        sideRows.push_back(text("  (none)") | dim);
      }
      else
      {
        for (const auto &[k, v] : snap.aliases)
        {
          sideRows.push_back(text("  " + k + "='" + v + "'"));
        }
      }
      sideRows.push_back(separator());
      sideRows.push_back(text("Functions:") | bold | underlined);
      if (snap.functions.empty())
      {
        sideRows.push_back(text("  (none)") | dim);
      }
      else
      {
        for (const auto &fn : snap.functions)
        {
          sideRows.push_back(text("  " + fn + "()"));
        }
      }
    }

    auto sidebar = vbox({
                       tabToggle->Render(),
                       separator(),
                       vbox(std::move(sideRows)) | yframe | flex,
                   }) |
                   size(WIDTH, EQUAL, sidebarWidth) | border;

    return vbox({
               header,
               separator(),
               hbox({termPane, sidebar}) | flex,
           }) |
           flex;
  });

  auto root = ftxui::CatchEvent(mainRenderer, [&](ftxui::Event ev) {
    if (ev == ftxui::Event::Custom)
    {
      return false;
    }
    if (ev == ftxui::Event::F10)
    {
      screen.Exit();
      return true;
    }
    if (ev == ftxui::Event::F2 || ev.input() == "\x02")
    {
      showSidebar = !showSidebar;
      return true;
    }
    if (ev == ftxui::Event::F3)
    {
      sidebarTab = (sidebarTab + 1) % static_cast<int>(tabNames.size());
      return true;
    }
    if (ev == ftxui::Event::F5)
    {
      forceTreeRefresh = true;
      return true;
    }
    if (ev == ftxui::Event::PageUp)
    {
      std::lock_guard<std::mutex> lock(stateMu);
      int step = std::max(1, vt.rows() / 2);
      scrollOffset = std::min(static_cast<int>(vt.scrollbackSize()), scrollOffset + step);
      return true;
    }
    if (ev == ftxui::Event::PageDown)
    {
      std::lock_guard<std::mutex> lock(stateMu);
      int step = std::max(1, vt.rows() / 2);
      scrollOffset = std::max(0, scrollOffset - step);
      return true;
    }
    if (ev.is_mouse())
    {
      return false;
    }

    std::string bytes = mapEventToPtyBytes(ev);
    if (!bytes.empty())
    {
      writeAllFd(masterFd, bytes);
      return true;
    }
    return false;
  });

  screen.Loop(root);

  stopReader.store(true);
  writeAllFd(wakePipe[1], "x");
  if (readerThread.joinable())
  {
    readerThread.join();
  }

  close(masterFd);
  close(statusPipe[0]);
  close(wakePipe[0]);
  close(wakePipe[1]);

  if (!childExited.load())
  {
    kill(childPid, SIGHUP);
  }
  int status = 0;
  waitpid(childPid, &status, 0);
  if (WIFEXITED(status))
  {
    return WEXITSTATUS(status);
  }
  return 0;
}
