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

int main()
{
  // Flush after every std::cout / std:cerr
  cout << std::unitbuf;
  cerr << std::unitbuf;

  unordered_set<string> builtins = {
      "echo",
      "exit",
      "type",
      "pwd"
  };

  while (true)
  {
    cout << "$ ";
    string command;
    if (!getline(cin, command))
    {
      break;
    }

    // NEW: split the entire input into tokens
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

    // NEW: executable name only
    string cmd = tokens[0];

    if (cmd == "exit")
    {
      break;
    }

    else if (cmd == "echo")
    {
      string target = command.substr(5);
      cout << target << endl;
    }
    else if(cmd == "pwd"){
      try
      {
        // Query the OS for the current working directory
        std::filesystem::path current_dir = std::filesystem::current_path();

        std::cout <<current_dir << std::endl;
      }
      catch (const std::filesystem::filesystem_error &e)
      {
        std::cerr << "OS Error: " << e.what() << std::endl;
      }
    }

    else if (cmd == "type")
    {
      string target = command.substr(5);
      if (builtins.contains(target))
      {
        cout << target << " is a shell builtin" << endl;
      }

      else
      {
        bool found = false;
        char *path = getenv("PATH");
        if (path == nullptr)
        {
          cout << target << ": not found" << endl;
          continue;
        }
        string dir_stream = path;
        stringstream ss(dir_stream);
        string token;
        while (getline(ss, token, ':'))

        {
          filesystem::path executablePath = filesystem::path(token) / target;
          if (filesystem::exists(executablePath) && access(executablePath.string().c_str(), X_OK) == 0)
          {
            cout << target << " is " << executablePath.string() << endl;
            found = true;
            break;
          }
        }
        if (!found)
        {
          cout << target << ": not found" << endl;
        }
      }
    }

    else if (!builtins.contains(cmd))
    {
      bool found = false;

      char *path = getenv("PATH");

      if (path == nullptr)
      {
        cout << cmd << ": not found" << endl;
        continue;
      }

      string dir_stream = path;
      stringstream ss(dir_stream);

      string token;

      while (getline(ss, token, ':'))
      {
        // OLD:
        // filesystem::path(token) / command

        // NEW:
        filesystem::path executablePath =
            filesystem::path(token) / cmd;

        string fullPath = executablePath.string();

        if (filesystem::exists(executablePath) &&
            access(fullPath.c_str(), X_OK) == 0)
        {
          pid_t pid = fork();

          if (pid < 0)
          {
            cerr << "Failed to fork process" << endl;
            exit(EXIT_FAILURE);
          }

          else if (pid == 0)
          {
            // OLD:
            // vector<string> args;
            //
            // char *args[] = {
            //     const_cast<char *>(args.c_str()),
            //     nullptr
            // };

            // NEW:
            vector<char *> argv;

            for (string &arg : tokens)
            {
              argv.push_back(
                  const_cast<char *>(arg.c_str()));
            }

            argv.push_back(nullptr);

            execvp(fullPath.c_str(), argv.data());

            cerr << "Failed to execute command" << endl;
            exit(EXIT_FAILURE);
          }
          else
          {
            int status;
            waitpid(pid, &status, 0);
          }

          found = true;
          break;
        }
      }

      if (!found)
      {
        cout << cmd << ": command not found" << endl;
      }
    }
    else
    {
      cout << cmd << ": command not found" << endl;
    }
  }
}
