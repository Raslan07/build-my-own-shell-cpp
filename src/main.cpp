#include <iostream>
#include <string>
using namespace std;
int main()
{
  // Flush after every std::cout / std:cerr
  cout << std::unitbuf;
  cerr << std::unitbuf;

  // TODO: Uncomment the code below to pass the first stage
  cout << "$ ";
  string command;
  cin >> command;
  if(command =="xyz"){
    cout << command << ": command not found" <<endl;
  }
}
