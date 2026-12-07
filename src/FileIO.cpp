#include "FileIO.hpp"

#include "LineEndings.hpp"

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include <fstream>
#include <ios>
#include <sstream>
#include <string>

namespace fileio {

LoadedFile load(const std::string& path) {
    std::ifstream in(path, std::ios::binary);
    if (!in) {
        return {};
    }
    std::ostringstream contents;
    contents << in.rdbuf();
    const std::string raw = contents.str();

    LoadedFile result;
    result.ok = true;
    result.eol = lineending::detect(raw);
    if (result.eol.empty()) {
        result.eol = "\r\n";
    }
    result.text = lineending::normalize(raw);
    return result;
}

bool save(const std::string& path, const std::string& text, const std::string& eol) {
    const std::string data = lineending::serialize(text, eol);
    const std::string temp = path + ".panetmp";

    {
        std::ofstream out(temp, std::ios::binary | std::ios::trunc);
        if (!out) {
            return false;
        }
        out.write(data.data(), static_cast<std::streamsize>(data.size()));
        out.flush();
        if (!out) {
            out.close();
            DeleteFileA(temp.c_str());
            return false;
        }
    }

    if (!MoveFileExA(temp.c_str(), path.c_str(),
                     MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
        DeleteFileA(temp.c_str());
        return false;
    }
    return true;
}

}  // namespace fileio
