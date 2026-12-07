#pragma once

#include <string>

namespace fileio {

struct LoadedFile {
    bool ok = false;
    std::string text;  // normalized to LF
    std::string eol = "\r\n";
};

LoadedFile load(const std::string& path);

// Writes atomically: data goes to a temp file in the same directory, then is
// renamed over the destination.
bool save(const std::string& path, const std::string& text, const std::string& eol);

}  // namespace fileio
