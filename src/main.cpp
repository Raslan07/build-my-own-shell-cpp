#include <cstdlib>
#include <filesystem>
#include <iostream>
#include <sstream>
#include <string>
#include <sys/wait.h>
#include <unistd.h>
#include <unordered_set>
#include <vector>
using namespace std;

struct Command
{
  string name;
  vector<string> arguments;
};

string findExecutable(const string &command)
{
  char *path = getenv("PATH");
  if (path == nullptr)
    return "";

  stringstream ss(path);
  string token;

  while (getline(ss, token, ':'))
  {
    filesystem::path executablePath = filesystem::path(token) / command;

    if (filesystem::exists(executablePath) &&
        access(executablePath.string().c_str(), X_OK) == 0)
    {
      return executablePath.string();
    }
  }

  return "";
}

bool isBuiltin(const string &command, const unordered_set<string> &builtins)
{
  return builtins.contains(command);
}

int main()
{
  cout << unitbuf;
  cerr << unitbuf;

  unordered_set<string> builtins = {"echo", "exit", "type", "pwd", "cd"};

  while (true)
  {
    cout << "$ ";

    string command;

    if (!getline(cin, command))
    {
      break;
    }

    vector<string> tokens;
    string current_argument;

    bool inSingle = false;
    bool inDouble = false;

    for (size_t i = 0; i < command.size(); ++i)
    {
      char c = command[i];

      if (c == '\\' && !inSingle && !inDouble)
      {
        if (i + 1 < command.size())
        {
          current_argument += command[++i];
        }
      }
      else if (c == '\'' && !inDouble)
      {
        inSingle = !inSingle;
      }
      else if (c == '"' && !inSingle)
      {
        inDouble = !inDouble;
      }
      else if (c == ' ' && !inSingle && !inDouble)
      {
        if (!current_argument.empty())
        {
          tokens.push_back(current_argument);
          current_argument.clear();
        }
      }
      else
      {
        current_argument += c;
      }
    }

    if (!current_argument.empty())
    {
      tokens.push_back(current_argument);
    }

    if (tokens.empty())
      continue;

    string cmd = tokens[0];

    if (cmd == "exit")
    {
      break;
    }

    else if (cmd == "echo")
    {
      for (size_t i = 1; i < tokens.size(); i++)
      {
        if (i > 1)
        {
          cout << " ";
        }

        cout << tokens[i];
      }

      cout << endl;
    }
    else if (cmd == "pwd")
    {
      cout << filesystem::current_path().string() << endl;
    }
    else if (cmd == "cd")
    {
      string target;

      if (tokens.size() < 2)
      {
        target = getenv("HOME");
      }
      else if (tokens[1] == "~")
      {
        target = getenv("HOME");
      }
      else
      {
        target = tokens[1];
      }

      try
      {
        filesystem::current_path(target);
      }
      catch (const filesystem::filesystem_error &)
      {
        cout << "cd: " << target << ": No such file or directory" << endl;
      }
    }
    else if (cmd == "type")
    {
      if (tokens.size() < 2)
      {
        continue;
      }

      string target = tokens[1];

      if (isBuiltin(target, builtins))
      {
        cout << target << " is a shell builtin" << endl;
      }
      else
      {
        string executable = findExecutable(target);

        if (executable.empty())
        {
          cout << target << ": not found" << endl;
        }
        else
        {
          cout << target << " is " << executable << endl;
        }
      }
    }

    else
    {
      string executable = findExecutable(cmd);

      if (executable.empty())
      {
        cout << cmd << ": command not found" << endl;

        continue;
      }

      pid_t pid = fork();

      if (pid < 0)
      {
        cerr << "Failed to fork process" << endl;

        continue;
      }

      if (pid == 0)
      {
        vector<char *> argv;

        for (string &arg : tokens)
        {
          argv.push_back(const_cast<char *>(arg.c_str()));
        }

        argv.push_back(nullptr);

        execvp(executable.c_str(), argv.data());

        cerr << "Failed to execute command" << endl;

        exit(EXIT_FAILURE);
      }
      else
      {
        int status;
        waitpid(pid, &status, 0);
      }
    }
  }

  return 0;
}