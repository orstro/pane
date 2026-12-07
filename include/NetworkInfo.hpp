#pragma once

#include <string>

// Returns the machine's primary non-loopback IPv4 address, or "unavailable".
std::string getLocalIpAddress();
