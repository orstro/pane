#pragma once

#include <string>

namespace cli {

bool isCommand(const std::string& name);
int run(int argc, char** argv);

}  // namespace cli
