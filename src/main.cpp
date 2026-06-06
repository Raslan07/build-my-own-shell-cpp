#include <iostream>
#include <string>
#include <cstdlib>
#include <sstream>
#include <unistd.h>
#include <filesystem>
#include <unordered_set>
using namespace std;


int main()
{
  // Flush after every std::cout / std:cerr
  cout << std::unitbuf;
  cerr << std::unitbuf;

  unordered_set<string> builtins = {
      "echo",
      "exit",
      "type"};

  while(true){
    cout << "$ ";
    string command;
    if (!getline(cin, command))
    {
      break;
    }

    if(command == "exit"){
      break;
    }

    else if (command.rfind("echo ", 0) == 0)
    {
      string target = command.substr(5);
      cout << target << endl;
    }

    else if (command.rfind("type ", 0) == 0)
    {
      string target = command.substr(5);
      if (builtins.contains(target))
      {
        cout << target << " is a shell builtin" << endl;
        
      }
      
      else{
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
            break;}
        }
        if (!found)
        {
          cout << target << ": not found" << endl;
        }
      

      
        }

      
      }

    else{
      cout << command << ": command not found" << endl;
    }
}
}

