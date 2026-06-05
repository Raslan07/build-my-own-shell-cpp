#include <iostream>
#include <string>

using namespace std;
int main()
{
  // Flush after every std::cout / std:cerr
  cout << std::unitbuf;
  cerr << std::unitbuf;



  while(true){
    cout << "$ ";
    string command;
    getline(cin, command);
    if(command == "exit"){
      break;
    }
    else if(command.substr(0,5) == "echo "){
      cout << command.substr(5) << endl;
    }
    else if (command.substr(0, 5) == "type ")
    {
      if(command.substr(5) == "echo"){
        cout << command.substr(5) << "  is a shell builtin" << endl;
      }
      else if(command.substr(5) == "exit"){
        cout << command.substr(5) << " is a shell builtin" << endl;
      }
      else if (command.substr(5) == "type")
      {
        cout << command.substr(5) << " is a shell builtin" << endl;
      }
      else{
        cout << command.substr(5) << ": command not found" << endl;
      }
    }
    else{
      cout << command << ": command not found" << endl;
    }
  }
}
