#pragma once

#include <string>

namespace clipboard {

bool setText(const std::string& utf8);
std::string getText();

}  // namespace clipboard
