#pragma once
#include <string>
#include <vector>

namespace skulpit {

// skulpit-cli の本体。args は argv[1] 以降。成功で 0。
int runCli(const std::vector<std::string>& args);

} // namespace skulpit
