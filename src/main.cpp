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
      "pwd" , 
      "cd"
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
        cout << filesystem::current_path().string() << endl;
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
    else if (cmd == "cd")
    {
      string target;

      if (tokens.size() == 1)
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
      catch (...)
      {
        cout << "cd: "
             << target
             << ": No such file or directory"
             << endl;
      }
    }
    else
    {
      cout << cmd << ": command not found" << endl;
    }
  }
}
