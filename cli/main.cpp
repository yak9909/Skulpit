#include <cstdio>
#include <exception>
#include <string>
#include <vector>

#include "CliApp.h"

int main(int argc, char** argv) {
  try {
    return skulpit::runCli(std::vector<std::string>(argv + 1, argv + argc));
  } catch (const std::exception& e) {  // 数でない値が渡されたときなど
    std::fprintf(stderr, "error: %s\n", e.what());
    return 1;
  }
}
