#include <string>
#include <vector>

#include "CliApp.h"

int main(int argc, char** argv) {
  return skulpit::runCli(std::vector<std::string>(argv + 1, argv + argc));
}
