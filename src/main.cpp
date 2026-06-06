#include <iostream>
#include <string>
#include <cstdlib>
#include <sstream>
#include <unistd.h>
#include <sys/wait.h>
#include <filesystem>
#include <unordered_set>
#include <vector>

using namespace std;

string findExecutable(const string &command)
{
  char *path = getenv("PATH");

  if (path == nullptr)
  {
    return "";
  }

  stringstream ss(path);
  string token;

  while (getline(ss, token, ':'))
  {
    filesystem::path executablePath =
        filesystem::path(token) / command;

    if (filesystem::exists(executablePath) &&
        access(executablePath.string().c_str(), X_OK) == 0)
    {
      return executablePath.string();
    }
  }

  return "";
}

bool isBuiltin(
    const string &command,
    const unordered_set<string> &builtins)
{
  return builtins.contains(command);
}

int main()
{
  cout << unitbuf;
  cerr << unitbuf;

  unordered_set<string> builtins = {
      "echo",
      "exit",
      "type",
      "pwd"};

  while (true)
  {
    cout << "$ ";

    string command;

    if (!getline(cin, command))
    {
      break;
    }

    vector<string> tokens;

    stringstream inputStream(command);
    string word;

    while (inputStream >> word)
    {
      tokens.push_back(word);
    }

    if (tokens.empty())
    {
      continue;
    }

    string cmd = tokens[0];

    if (cmd == "exit")
    {
      break;
    }

    else if (cmd == "echo")
    {
      string target = command;
      string current_argument = "";

      bool insideQuote = false;
      vector<string> arg;

      for (char c : target)
      {
        if (c == '\'')
        {
          insideQuote = !insideQuote;
        }
        else if (c == ' ' && !insideQuote)
        {
          arg.push_back(current_argument);
          current_argument.clear();
        }
        else
        {
          current_argument += c;
        }
      }

      if (!current_argument.empty())
      {
        arg.push_back(current_argument);
      }
    }

    else if (cmd == "pwd")
    {
      cout << filesystem::current_path().string() << endl;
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
        cout << target
             << " is a shell builtin"
             << endl;
      }
      else
      {
        string executable =
            findExecutable(target);

        if (executable.empty())
        {
          cout << target
               << ": not found"
               << endl;
        }
        else
        {
          cout << target
               << " is "
               << executable
               << endl;
        }
      }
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
        target = tokens[1];
      try
      {
        filesystem::current_path(target);
      }
      catch (const filesystem::filesystem_error &)
      {
        cout << "cd: "
             << target
             << ": No such file or directory"
             << endl;
      }
    }

    else
    {
      string executable =
          findExecutable(cmd);

      if (executable.empty())
      {
        cout << cmd
             << ": command not found"
             << endl;

        continue;
      }

      pid_t pid = fork();

      if (pid < 0)
      {
        cerr << "Failed to fork process"
             << endl;

        continue;
      }

      if (pid == 0)
      {
        vector<char *> argv;

        for (string &arg : tokens)
        {
          argv.push_back(
              const_cast<char *>(arg.c_str()));
        }

        argv.push_back(nullptr);

        execvp(
            executable.c_str(),
            argv.data());

        cerr << "Failed to execute command"
             << endl;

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