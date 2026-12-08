#include "Cli.hpp"

#include "FileIO.hpp"
#include "LineEndings.hpp"
#include "NetworkInfo.hpp"
#include "Weather.hpp"

#include <algorithm>
#include <chrono>
#include <cctype>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <ctime>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <sstream>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

namespace {

constexpr const char* kVersion = "1.6.0-dev";
constexpr int kSchemaVersion = 1;
constexpr int kOk = 0;
constexpr int kFail = 1;
constexpr int kUsage = 2;
constexpr std::uintmax_t kMaxSearchBytes = 32 * 1024 * 1024;

std::string lowerAscii(std::string text) {
    for (char& c : text) {
        c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    }
    return text;
}

std::string jsonString(std::string_view text) {
    std::string out = "\"";
    for (const unsigned char c : text) {
        switch (c) {
            case '"':
                out += "\\\"";
                break;
            case '\\':
                out += "\\\\";
                break;
            case '\b':
                out += "\\b";
                break;
            case '\f':
                out += "\\f";
                break;
            case '\n':
                out += "\\n";
                break;
            case '\r':
                out += "\\r";
                break;
            case '\t':
                out += "\\t";
                break;
            default:
                if (c < 0x20) {
                    char buffer[8];
                    std::snprintf(buffer, sizeof(buffer), "\\u%04x", c);
                    out += buffer;
                } else {
                    out.push_back(static_cast<char>(c));
                }
                break;
        }
    }
    out += '"';
    return out;
}

std::string jsonReal(double value, int precision) {
    if (!std::isfinite(value)) {
        return "null";
    }
    char buffer[64];
    std::snprintf(buffer, sizeof(buffer), "%.*f", precision, value);
    return buffer;
}

std::string fixed(double value, int precision) {
    char buffer[64];
    std::snprintf(buffer, sizeof(buffer), "%.*f", precision, value);
    return buffer;
}

bool wantsJson(const std::vector<std::string>& args) {
    for (const std::string& arg : args) {
        if (arg == "--json") {
            return true;
        }
    }
    return false;
}

std::string successPrefix() {
    return "{\"ok\":true,\"schema_version\":" + std::to_string(kSchemaVersion) + ",\"data\":";
}

int commandError(const std::vector<std::string>& args, const std::string& code,
                 const std::string& message, int status) {
    if (wantsJson(args)) {
        std::cout << "{\"ok\":false,\"schema_version\":" << kSchemaVersion << ",\"error\":{\"code\":"
                  << jsonString(code) << ",\"message\":" << jsonString(message) << "}}\n";
    } else {
        std::cerr << "pane: " << message << '\n';
    }
    return status;
}

std::string nativePath(std::string path) {
    if (path.empty() || path == "-" || path[0] != '/' || path.rfind("//", 0) == 0) {
        return path;
    }
    if (path.rfind("/mnt/", 0) == 0 && path.size() >= 6 &&
        std::isalpha(static_cast<unsigned char>(path[5])) &&
        (path.size() == 6 || path[6] == '/')) {
        std::string out;
        out.push_back(static_cast<char>(std::toupper(static_cast<unsigned char>(path[5]))));
        out += ":\\";
        for (std::size_t i = 7; i < path.size(); ++i) {
            out.push_back(path[i] == '/' ? '\\' : path[i]);
        }
        return out;
    }
    const char* distro = std::getenv("WSL_DISTRO_NAME");
    if (distro != nullptr && *distro != '\0') {
        std::string out = "\\\\wsl.localhost\\";
        out += distro;
        for (const char c : path) {
            out.push_back(c == '/' ? '\\' : c);
        }
        return out;
    }
    return path;
}

bool readRaw(const std::string& path, std::string& data) {
    std::ifstream in(path, std::ios::binary);
    if (!in) {
        return false;
    }
    std::ostringstream contents;
    contents << in.rdbuf();
    data = contents.str();
    return true;
}

std::string readStdin() {
    std::ostringstream contents;
    contents << std::cin.rdbuf();
    return contents.str();
}

std::vector<std::string> splitLines(const std::string& text) {
    std::vector<std::string> lines;
    if (text.empty()) {
        return lines;
    }
    std::size_t start = 0;
    while (start < text.size()) {
        const std::size_t newline = text.find('\n', start);
        if (newline == std::string::npos) {
            std::string line = text.substr(start);
            if (!line.empty() && line.back() == '\r') {
                line.pop_back();
            }
            lines.push_back(std::move(line));
            return lines;
        }
        std::string line = text.substr(start, newline - start);
        if (!line.empty() && line.back() == '\r') {
            line.pop_back();
        }
        lines.push_back(std::move(line));
        start = newline + 1;
    }
    return lines;
}

bool parseLineRange(const std::string& text, std::size_t& first, std::size_t& last) {
    const std::size_t colon = text.find(':');
    if (colon == std::string::npos) {
        return false;
    }
    const std::string startText = text.substr(0, colon);
    const std::string endText = text.substr(colon + 1);
    if (startText.empty()) {
        return false;
    }
    char* end = nullptr;
    const long startValue = std::strtol(startText.c_str(), &end, 10);
    if (end == startText.c_str() || *end != '\0' || startValue < 1) {
        return false;
    }
    long endValue = 0;
    if (endText.empty()) {
        endValue = 1000000000L;
    } else {
        end = nullptr;
        endValue = std::strtol(endText.c_str(), &end, 10);
        if (end == endText.c_str() || *end != '\0' || endValue < startValue) {
            return false;
        }
    }
    first = static_cast<std::size_t>(startValue);
    last = static_cast<std::size_t>(endValue);
    return true;
}

void printGeneralHelp() {
    std::cout << "pane " << kVersion << " - terminal editor, reader, and weather dashboard\n\n"
              << "Usage:\n"
              << "  pane [file]                    Open the interactive editor\n"
              << "  pane <command> [options]\n\n"
              << "Commands:\n"
              << "  read <file|-> [options]        Print a file or stdin\n"
              << "  search <pattern> [path...]     Search files or directories\n"
              << "  info <file>                    Show file metadata\n"
              << "  list [path] [options]          List a directory\n"
              << "  tree [path] [options]          Show a directory tree\n"
              << "  write <file> [options]         Create or overwrite a text file\n"
              << "  append <file> [options]        Append text to a file\n"
              << "  replace <file> [options]       Replace literal text in a file\n"
              << "  tail <file> [options]          Show or follow the end of a file\n"
              << "  watch <file> [options]         Wait for a file to change\n"
              << "  weather [options]              Show weather and forecast\n"
              << "  ip [options]                   Show the local IPv4 address\n"
              << "  schema                         Show the JSON schema version\n"
              << "  version                        Show the version\n"
              << "  help [command]                 Show help\n\n"
              << "Run 'pane help <command>' for command-specific options.\n";
}

void printReadHelp() {
    std::cout << "Usage: pane read <file|-> [options]\n\n"
              << "Options:\n"
              << "  --json              Emit JSON\n"
              << "  --number            Prefix lines with numbers\n"
              << "  --lines START:END   Print a 1-based inclusive line range\n";
}

void printSearchHelp() {
    std::cout << "Usage: pane search <pattern> [path...] [options]\n\n"
              << "Options:\n"
              << "  --json              Emit JSON\n"
              << "  -i, --ignore-case   Case-insensitive matching\n"
              << "  --files             Print matching files once\n"
              << "  --                 End option parsing\n\n"
              << "When no path is given, the current directory is searched recursively.\n";
}

void printInfoHelp() {
    std::cout << "Usage: pane info <file> [--json]\n";
}

void printWeatherHelp() {
    std::cout << "Usage: pane weather [options]\n\n"
              << "Options:\n"
              << "  --json              Emit JSON\n"
              << "  --hourly            Include the hourly forecast in text output\n";
}

void printIpHelp() {
    std::cout << "Usage: pane ip [--json]\n";
}

void printListHelp() {
    std::cout << "Usage: pane list [path] [options]\n\n"
              << "Options:\n"
              << "  --json              Emit JSON\n"
              << "  --all               Include dot entries\n"
              << "  --long              Show type and size in text output\n";
}

void printTreeHelp() {
    std::cout << "Usage: pane tree [path] [options]\n\n"
              << "Options:\n"
              << "  --json              Emit JSON\n"
              << "  --all               Include dot entries\n"
              << "  --depth N           Limit depth (default 3, 0 = unlimited)\n";
}

void printWriteHelp() {
    std::cout << "Usage: pane write <file> (--text TEXT | --stdin) [options]\n\n"
              << "Options:\n"
              << "  --text TEXT         Content to write\n"
              << "  --stdin             Read content from standard input\n"
              << "  --eol auto|lf|crlf|cr  Line ending mode (default auto)\n"
              << "  --no-create         Fail if the file does not exist\n"
              << "  --json              Emit JSON\n\n"
              << "Writes atomically through a temporary file.\n";
}

void printAppendHelp() {
    std::cout << "Usage: pane append <file> (--text TEXT | --stdin) [options]\n\n"
              << "Options:\n"
              << "  --text TEXT         Content to append\n"
              << "  --stdin             Read content from standard input\n"
              << "  --eol auto|lf|crlf|cr  Line ending mode (default auto)\n"
              << "  --no-create         Fail if the file does not exist\n"
              << "  --json              Emit JSON\n\n"
              << "Appends atomically through a temporary file.\n";
}

void printReplaceHelp() {
    std::cout << "Usage: pane replace <file> --find TEXT --with TEXT [options]\n\n"
              << "Options:\n"
              << "  --find TEXT         Literal text to find\n"
              << "  --with TEXT         Replacement text (may be empty)\n"
              << "  --all               Replace every occurrence (default: first only)\n"
              << "  --dry-run           Report matches without writing\n"
              << "  --eol auto|lf|crlf|cr  Line ending mode (default auto)\n"
              << "  --json              Emit JSON\n";
}

void printTailHelp() {
    std::cout << "Usage: pane tail <file> [options]\n\n"
              << "Options:\n"
              << "  -n, --lines N       Number of lines to show (default 10)\n"
              << "  --follow            Keep printing lines as the file grows\n"
              << "  --json              Emit JSON; with --follow, emit NDJSON events\n";
}

void printWatchHelp() {
    std::cout << "Usage: pane watch <file> [options]\n\n"
              << "Options:\n"
              << "  --interval MS       Poll interval in milliseconds (default 500)\n"
              << "  --once              Exit after the first change\n"
              << "  --json              Emit JSON; streaming mode emits NDJSON events\n";
}

bool wantsHelp(const std::vector<std::string>& args) {
    for (const std::string& arg : args) {
        if (arg == "--help" || arg == "-h") {
            return true;
        }
    }
    return false;
}

bool parseUnsigned(const std::string& text, std::size_t& value) {
    if (text.empty()) {
        return false;
    }
    char* end = nullptr;
    const unsigned long long parsed = std::strtoull(text.c_str(), &end, 10);
    if (end == text.c_str() || *end != '\0') {
        return false;
    }
    value = static_cast<std::size_t>(parsed);
    return true;
}

bool parseEolMode(const std::string& text, std::string& eol) {
    if (text == "auto") {
        eol.clear();
        return true;
    }
    if (text == "lf") {
        eol = "\n";
        return true;
    }
    if (text == "crlf") {
        eol = "\r\n";
        return true;
    }
    if (text == "cr") {
        eol = "\r";
        return true;
    }
    return false;
}

std::string resolveEol(const std::string& requested, const std::string& existing) {
    if (!requested.empty()) {
        return requested;
    }
    return existing.empty() ? "\r\n" : existing;
}

std::string eolLabel(const std::string& eol) {
    if (eol == "\r\n") {
        return "crlf";
    }
    if (eol == "\n") {
        return "lf";
    }
    if (eol == "\r") {
        return "cr";
    }
    return "none";
}

std::size_t byteCount(const std::string& text, const std::string& eol) {
    return lineending::serialize(text, eol).size();
}

int readCommand(const std::vector<std::string>& args) {
    if (wantsHelp(args)) {
        printReadHelp();
        return kOk;
    }
    bool json = false;
    bool number = false;
    bool endOptions = false;
    std::size_t firstLine = 1;
    std::size_t lastLine = 1000000000;
    std::string path;

    for (std::size_t i = 0; i < args.size(); ++i) {
        const std::string& arg = args[i];
        if (!endOptions && arg == "--") {
            endOptions = true;
        } else if (!endOptions && arg == "--json") {
            json = true;
        } else if (!endOptions && arg == "--number") {
            number = true;
        } else if (!endOptions && arg == "--lines") {
            if (++i >= args.size() || !parseLineRange(args[i], firstLine, lastLine)) {
                return commandError(args, "usage", "--lines expects START:END", kUsage);
            }
        } else if (!endOptions && arg.rfind("--lines=", 0) == 0) {
            if (!parseLineRange(arg.substr(8), firstLine, lastLine)) {
                return commandError(args, "usage", "--lines expects START:END", kUsage);
            }
        } else if (!endOptions && arg.size() > 1 && arg[0] == '-') {
            return commandError(args, "usage", "unknown read option: " + arg, kUsage);
        } else if (path.empty()) {
            path = nativePath(arg);
        } else {
            return commandError(args, "usage", "read accepts one file", kUsage);
        }
    }
    if (path.empty()) {
        return commandError(args, "usage", "read needs a file path or - for stdin", kUsage);
    }

    std::string raw;
    if (path == "-") {
        raw = readStdin();
    } else if (!readRaw(path, raw)) {
        return commandError(args, "read_failed", "cannot read " + path, kFail);
    }
    const std::string text = lineending::normalize(raw);
    const std::vector<std::string> lines = splitLines(text);
    const std::size_t start = std::min(firstLine, lines.size() + 1);
    const std::size_t end = std::min(lastLine, lines.size());

    if (json) {
        std::cout << successPrefix() << "{\"path\":" << jsonString(path)
                  << ",\"total_lines\":" << lines.size()
                  << ",\"start_line\":" << (lines.empty() ? 0 : start)
                  << ",\"end_line\":" << (lines.empty() ? 0 : end) << ",\"lines\":[";
        bool first = true;
        for (std::size_t i = start; i <= end && i >= 1; ++i) {
            if (i > lines.size()) {
                break;
            }
            if (!first) {
                std::cout << ',';
            }
            first = false;
            std::cout << jsonString(lines[i - 1]);
        }
        std::cout << "]}}\n";
        return kOk;
    }

    for (std::size_t i = start; i <= end && i >= 1; ++i) {
        if (i > lines.size()) {
            break;
        }
        if (number) {
            std::cout << std::setw(6) << i << '\t';
        }
        std::cout << lines[i - 1] << '\n';
    }
    return kOk;
}

int infoCommand(const std::vector<std::string>& args) {
    if (wantsHelp(args)) {
        printInfoHelp();
        return kOk;
    }
    bool json = false;
    std::string path;
    for (const std::string& arg : args) {
        if (arg == "--json") {
            json = true;
        } else if (!arg.empty() && arg[0] == '-') {
            return commandError(args, "usage", "unknown info option: " + arg, kUsage);
        } else if (path.empty()) {
            path = nativePath(arg);
        } else {
            return commandError(args, "usage", "info accepts one file", kUsage);
        }
    }
    if (path.empty()) {
        return commandError(args, "usage", "info needs a file path", kUsage);
    }

    std::string raw;
    if (!readRaw(path, raw)) {
        return commandError(args, "read_failed", "cannot read " + path, kFail);
    }
    const bool binary = raw.substr(0, std::min<std::size_t>(raw.size(), 8192)).find('\0') !=
                        std::string::npos;
    const std::vector<std::string> lines = splitLines(lineending::normalize(raw));
    const std::string eol = lineending::detect(raw);

    if (json) {
        std::cout << successPrefix() << "{\"path\":" << jsonString(path)
                  << ",\"size_bytes\":" << raw.size() << ",\"lines\":" << lines.size()
                  << ",\"eol\":" << jsonString(eolLabel(eol))
                  << ",\"binary\":" << (binary ? "true" : "false") << "}}\n";
        return kOk;
    }

    std::cout << path << '\n'
              << "  size:  " << raw.size() << " bytes\n"
              << "  lines: " << lines.size() << '\n'
              << "  eol:   " << eolLabel(eol) << '\n'
              << "  type:  " << (binary ? "binary" : "text") << '\n';
    return kOk;
}

struct SearchMatch {
    std::string file;
    std::size_t line = 0;
    std::size_t column = 0;
    std::string text;
};

void collectFiles(const std::filesystem::path& path, std::vector<std::string>& files) {
    std::error_code ec;
    const std::filesystem::file_status status = std::filesystem::status(path, ec);
    if (ec) {
        return;
    }
    if (std::filesystem::is_regular_file(status)) {
        files.push_back(path.string());
        return;
    }
    if (!std::filesystem::is_directory(status)) {
        return;
    }
    std::filesystem::recursive_directory_iterator iterator(
        path, std::filesystem::directory_options::skip_permission_denied, ec);
    const std::filesystem::recursive_directory_iterator end;
    while (!ec && iterator != end) {
        const std::filesystem::path entry = iterator->path();
        std::error_code entryError;
        if (iterator->is_directory(entryError)) {
            const std::string name = entry.filename().string();
            if (name == ".git") {
                iterator.disable_recursion_pending();
            }
        } else if (iterator->is_regular_file(entryError)) {
            files.push_back(entry.string());
        }
        iterator.increment(ec);
        if (ec) {
            ec.clear();
        }
    }
}

int searchCommand(const std::vector<std::string>& args) {
    if (wantsHelp(args)) {
        printSearchHelp();
        return kOk;
    }
    bool json = false;
    bool ignoreCase = false;
    bool filesOnly = false;
    bool endOptions = false;
    std::string pattern;
    std::vector<std::string> paths;

    for (const std::string& arg : args) {
        if (!endOptions && arg == "--") {
            endOptions = true;
        } else if (!endOptions && arg == "--json") {
            json = true;
        } else if (!endOptions && (arg == "-i" || arg == "--ignore-case")) {
            ignoreCase = true;
        } else if (!endOptions && arg == "--files") {
            filesOnly = true;
        } else if (!endOptions && !arg.empty() && arg[0] == '-') {
            return commandError(args, "usage", "unknown search option: " + arg, kUsage);
        } else if (pattern.empty()) {
            pattern = arg;
        } else {
            paths.push_back(nativePath(arg));
        }
    }
    if (pattern.empty()) {
        return commandError(args, "usage", "search needs a pattern", kUsage);
    }
    if (paths.empty()) {
        paths.push_back(".");
    }

    std::vector<std::string> files;
    for (const std::string& path : paths) {
        collectFiles(path, files);
    }
    std::sort(files.begin(), files.end());
    files.erase(std::unique(files.begin(), files.end()), files.end());

    const std::string needle = ignoreCase ? lowerAscii(pattern) : pattern;
    std::vector<SearchMatch> matches;
    for (const std::string& file : files) {
        std::error_code ec;
        const std::uintmax_t size = std::filesystem::file_size(file, ec);
        if (ec || size > kMaxSearchBytes) {
            continue;
        }
        std::string raw;
        if (!readRaw(file, raw)) {
            continue;
        }
        if (raw.substr(0, std::min<std::size_t>(raw.size(), 8192)).find('\0') !=
            std::string::npos) {
            continue;
        }
        const std::vector<std::string> lines = splitLines(raw);
        bool fileMatched = false;
        for (std::size_t lineIndex = 0; lineIndex < lines.size(); ++lineIndex) {
            const std::string& line = lines[lineIndex];
            const std::string haystack = ignoreCase ? lowerAscii(line) : line;
            std::size_t position = 0;
            while ((position = haystack.find(needle, position)) != std::string::npos) {
                if (!fileMatched) {
                    fileMatched = true;
                }
                if (!filesOnly) {
                    matches.push_back(SearchMatch{file, lineIndex + 1, position + 1, line});
                }
                position += needle.size();
            }
        }
        if (filesOnly && fileMatched) {
            matches.push_back(SearchMatch{file, 0, 0, {}});
        }
    }

    if (json) {
        std::cout << successPrefix() << "{\"count\":" << matches.size() << ",\"matches\":[";
        for (std::size_t i = 0; i < matches.size(); ++i) {
            if (i > 0) {
                std::cout << ',';
            }
            const SearchMatch& match = matches[i];
            std::cout << "{\"file\":" << jsonString(match.file);
            if (!filesOnly) {
                std::cout << ",\"line\":" << match.line << ",\"column\":" << match.column
                          << ",\"text\":" << jsonString(match.text);
            }
            std::cout << '}';
        }
        std::cout << "]}}\n";
    } else {
        for (const SearchMatch& match : matches) {
            if (filesOnly) {
                std::cout << match.file << '\n';
            } else {
                std::cout << match.file << ':' << match.line << ':' << match.column << ':'
                          << match.text << '\n';
            }
        }
    }
    return matches.empty() ? kFail : kOk;
}

struct DirEntry {
    std::string name;
    std::string path;
    std::string type;
    std::uintmax_t size = 0;
    std::size_t depth = 0;
};

bool dirEntryLess(const DirEntry& a, const DirEntry& b) {
    const bool aDir = a.type == "dir";
    const bool bDir = b.type == "dir";
    if (aDir != bDir) {
        return aDir;
    }
    return lowerAscii(a.name) < lowerAscii(b.name);
}

bool readDirectory(const std::filesystem::path& path, bool includeHidden,
                   std::vector<DirEntry>& entries, std::string& error) {
    std::error_code ec;
    const std::filesystem::file_status status = std::filesystem::status(path, ec);
    if (ec || !std::filesystem::is_directory(status)) {
        error = "not a directory: " + path.string();
        return false;
    }
    std::filesystem::directory_iterator iterator(
        path, std::filesystem::directory_options::skip_permission_denied, ec);
    const std::filesystem::directory_iterator end;
    while (!ec && iterator != end) {
        const std::filesystem::directory_entry& item = *iterator;
        const std::string name = item.path().filename().string();
        if (!includeHidden && !name.empty() && name[0] == '.') {
            iterator.increment(ec);
            if (ec) {
                ec.clear();
            }
            continue;
        }
        std::error_code itemError;
        DirEntry entry;
        entry.name = name;
        entry.path = item.path().string();
        if (item.is_symlink(itemError)) {
            entry.type = "link";
        } else {
            itemError.clear();
            if (item.is_directory(itemError)) {
                entry.type = "dir";
            } else {
                itemError.clear();
                if (item.is_regular_file(itemError)) {
                    entry.type = "file";
                    entry.size = item.file_size(itemError);
                    if (itemError) {
                        entry.size = 0;
                    }
                } else {
                    entry.type = "other";
                }
            }
        }
        entries.push_back(std::move(entry));
        iterator.increment(ec);
        if (ec) {
            ec.clear();
        }
    }
    std::sort(entries.begin(), entries.end(), dirEntryLess);
    return true;
}

void walkTree(const std::filesystem::path& path, std::size_t depth, std::size_t maxDepth,
              bool includeHidden, std::vector<DirEntry>& entries) {
    std::vector<DirEntry> children;
    std::string error;
    if (!readDirectory(path, includeHidden, children, error)) {
        return;
    }
    for (DirEntry& child : children) {
        child.depth = depth;
        const std::string childPath = child.path;
        const bool isDir = child.type == "dir";
        entries.push_back(std::move(child));
        if (isDir && (maxDepth == 0 || depth < maxDepth)) {
            walkTree(childPath, depth + 1, maxDepth, includeHidden, entries);
        }
    }
}

int listCommand(const std::vector<std::string>& args) {
    if (wantsHelp(args)) {
        printListHelp();
        return kOk;
    }
    bool json = false;
    bool includeHidden = false;
    bool longFormat = false;
    bool pathSet = false;
    std::string path = ".";
    for (const std::string& arg : args) {
        if (arg == "--json") {
            json = true;
        } else if (arg == "--all") {
            includeHidden = true;
        } else if (arg == "--long") {
            longFormat = true;
        } else if (!arg.empty() && arg[0] == '-') {
            return commandError(args, "usage", "unknown list option: " + arg, kUsage);
        } else if (!pathSet) {
            path = nativePath(arg);
            pathSet = true;
        } else {
            return commandError(args, "usage", "list accepts one path", kUsage);
        }
    }

    std::vector<DirEntry> entries;
    std::string error;
    if (!readDirectory(path, includeHidden, entries, error)) {
        return commandError(args, "not_directory", error, kFail);
    }

    if (json) {
        std::cout << successPrefix() << "{\"path\":" << jsonString(path)
                  << ",\"count\":" << entries.size() << ",\"entries\":[";
        for (std::size_t i = 0; i < entries.size(); ++i) {
            if (i > 0) {
                std::cout << ',';
            }
            const DirEntry& entry = entries[i];
            std::cout << "{\"name\":" << jsonString(entry.name)
                      << ",\"path\":" << jsonString(entry.path)
                      << ",\"type\":" << jsonString(entry.type)
                      << ",\"size_bytes\":" << entry.size << '}';
        }
        std::cout << "]}}\n";
        return kOk;
    }

    for (const DirEntry& entry : entries) {
        if (longFormat) {
            std::cout << entry.type << '\t' << entry.size << '\t';
        }
        std::cout << entry.name;
        if (entry.type == "dir") {
            std::cout << '/';
        }
        std::cout << '\n';
    }
    return kOk;
}

int treeCommand(const std::vector<std::string>& args) {
    if (wantsHelp(args)) {
        printTreeHelp();
        return kOk;
    }
    bool json = false;
    bool includeHidden = false;
    bool pathSet = false;
    std::size_t maxDepth = 3;
    std::string path = ".";
    for (std::size_t i = 0; i < args.size(); ++i) {
        const std::string& arg = args[i];
        if (arg == "--json") {
            json = true;
        } else if (arg == "--all") {
            includeHidden = true;
        } else if (arg == "--depth") {
            if (++i >= args.size() || !parseUnsigned(args[i], maxDepth)) {
                return commandError(args, "usage", "--depth expects a number", kUsage);
            }
        } else if (arg.rfind("--depth=", 0) == 0) {
            if (!parseUnsigned(arg.substr(8), maxDepth)) {
                return commandError(args, "usage", "--depth expects a number", kUsage);
            }
        } else if (!arg.empty() && arg[0] == '-') {
            return commandError(args, "usage", "unknown tree option: " + arg, kUsage);
        } else if (!pathSet) {
            path = nativePath(arg);
            pathSet = true;
        } else {
            return commandError(args, "usage", "tree accepts one path", kUsage);
        }
    }

    std::vector<DirEntry> entries;
    walkTree(path, 1, maxDepth, includeHidden, entries);
    if (entries.empty()) {
        std::error_code ec;
        if (!std::filesystem::is_directory(path, ec) || ec) {
            return commandError(args, "not_directory", "not a directory: " + path, kFail);
        }
    }

    if (json) {
        std::cout << successPrefix() << "{\"path\":" << jsonString(path)
                  << ",\"max_depth\":" << maxDepth << ",\"count\":" << entries.size()
                  << ",\"entries\":[";
        for (std::size_t i = 0; i < entries.size(); ++i) {
            if (i > 0) {
                std::cout << ',';
            }
            const DirEntry& entry = entries[i];
            std::cout << "{\"name\":" << jsonString(entry.name)
                      << ",\"path\":" << jsonString(entry.path)
                      << ",\"type\":" << jsonString(entry.type)
                      << ",\"depth\":" << entry.depth
                      << ",\"size_bytes\":" << entry.size << '}';
        }
        std::cout << "]}}\n";
        return kOk;
    }

    std::cout << path << '\n';
    for (const DirEntry& entry : entries) {
        std::cout << std::string((entry.depth - 1) * 2, ' ') << entry.name;
        if (entry.type == "dir") {
            std::cout << '/';
        }
        std::cout << '\n';
    }
    return kOk;
}

int writeCommand(const std::vector<std::string>& args, bool appendMode) {
    const std::string command = appendMode ? "append" : "write";
    if (wantsHelp(args)) {
        if (appendMode) {
            printAppendHelp();
        } else {
            printWriteHelp();
        }
        return kOk;
    }
    bool json = false;
    bool textSet = false;
    bool stdinFlag = false;
    bool noCreate = false;
    bool pathSet = false;
    std::string text;
    std::string eolRequest;
    std::string path;

    for (std::size_t i = 0; i < args.size(); ++i) {
        const std::string& arg = args[i];
        if (arg == "--json") {
            json = true;
        } else if (arg == "--stdin") {
            stdinFlag = true;
        } else if (arg == "--no-create") {
            noCreate = true;
        } else if (arg == "--text") {
            if (++i >= args.size()) {
                return commandError(args, "usage", "--text expects a value", kUsage);
            }
            text = args[i];
            textSet = true;
        } else if (arg.rfind("--text=", 0) == 0) {
            text = arg.substr(7);
            textSet = true;
        } else if (arg == "--eol") {
            if (++i >= args.size() || !parseEolMode(args[i], eolRequest)) {
                return commandError(args, "usage", "--eol expects auto, lf, crlf, or cr", kUsage);
            }
        } else if (arg.rfind("--eol=", 0) == 0) {
            if (!parseEolMode(arg.substr(6), eolRequest)) {
                return commandError(args, "usage", "--eol expects auto, lf, crlf, or cr", kUsage);
            }
        } else if (!arg.empty() && arg[0] == '-') {
            return commandError(args, "usage", "unknown " + command + " option: " + arg, kUsage);
        } else if (!pathSet) {
            path = nativePath(arg);
            pathSet = true;
        } else {
            return commandError(args, "usage", command + " accepts one file", kUsage);
        }
    }
    if (path.empty()) {
        return commandError(args, "usage", command + " needs a file path", kUsage);
    }
    if (textSet == stdinFlag) {
        return commandError(args, "usage",
                            command + " needs exactly one of --text or --stdin", kUsage);
    }

    const std::string content = lineending::normalize(stdinFlag ? readStdin() : text);
    const fileio::LoadedFile existing = fileio::load(path);
    if (noCreate && !existing.ok) {
        return commandError(args, "not_found", "file does not exist: " + path, kFail);
    }
    const std::string eol = resolveEol(eolRequest, existing.eol);
    const std::string output = appendMode && existing.ok ? existing.text + content : content;
    if (!fileio::save(path, output, eol)) {
        return commandError(args, "write_failed", "cannot write " + path, kFail);
    }

    const std::size_t bytes = byteCount(output, eol);
    const std::size_t lines = splitLines(output).size();
    if (json) {
        std::cout << successPrefix() << "{\"path\":" << jsonString(path)
                  << ",\"mode\":" << jsonString(appendMode ? "append" : "write")
                  << ",\"created\":" << (existing.ok ? "false" : "true")
                  << ",\"bytes\":" << bytes << ",\"lines\":" << lines
                  << ",\"eol\":" << jsonString(eolLabel(eol)) << "}}\n";
    } else {
        std::cout << (appendMode ? "appended " : "wrote ") << bytes << " bytes to " << path
                  << '\n';
    }
    return kOk;
}

int replaceCommand(const std::vector<std::string>& args) {
    if (wantsHelp(args)) {
        printReplaceHelp();
        return kOk;
    }
    bool json = false;
    bool all = false;
    bool dryRun = false;
    bool findSet = false;
    bool withSet = false;
    bool pathSet = false;
    std::string find;
    std::string replacement;
    std::string eolRequest;
    std::string path;

    for (std::size_t i = 0; i < args.size(); ++i) {
        const std::string& arg = args[i];
        if (arg == "--json") {
            json = true;
        } else if (arg == "--all") {
            all = true;
        } else if (arg == "--dry-run") {
            dryRun = true;
        } else if (arg == "--find") {
            if (++i >= args.size()) {
                return commandError(args, "usage", "--find expects a value", kUsage);
            }
            find = args[i];
            findSet = true;
        } else if (arg.rfind("--find=", 0) == 0) {
            find = arg.substr(7);
            findSet = true;
        } else if (arg == "--with") {
            if (++i >= args.size()) {
                return commandError(args, "usage", "--with expects a value", kUsage);
            }
            replacement = args[i];
            withSet = true;
        } else if (arg.rfind("--with=", 0) == 0) {
            replacement = arg.substr(7);
            withSet = true;
        } else if (arg == "--eol") {
            if (++i >= args.size() || !parseEolMode(args[i], eolRequest)) {
                return commandError(args, "usage", "--eol expects auto, lf, crlf, or cr", kUsage);
            }
        } else if (arg.rfind("--eol=", 0) == 0) {
            if (!parseEolMode(arg.substr(6), eolRequest)) {
                return commandError(args, "usage", "--eol expects auto, lf, crlf, or cr", kUsage);
            }
        } else if (!arg.empty() && arg[0] == '-') {
            return commandError(args, "usage", "unknown replace option: " + arg, kUsage);
        } else if (!pathSet) {
            path = nativePath(arg);
            pathSet = true;
        } else {
            return commandError(args, "usage", "replace accepts one file", kUsage);
        }
    }
    if (path.empty()) {
        return commandError(args, "usage", "replace needs a file path", kUsage);
    }
    if (!findSet || !withSet) {
        return commandError(args, "usage", "replace needs --find and --with", kUsage);
    }
    if (find.empty()) {
        return commandError(args, "usage", "--find cannot be empty", kUsage);
    }

    const fileio::LoadedFile existing = fileio::load(path);
    if (!existing.ok) {
        return commandError(args, "read_failed", "cannot read " + path, kFail);
    }
    const std::string eol = resolveEol(eolRequest, existing.eol);

    std::size_t totalMatches = 0;
    for (std::size_t position = existing.text.find(find); position != std::string::npos;
         position = existing.text.find(find, position + find.size())) {
        ++totalMatches;
    }
    if (totalMatches == 0) {
        return commandError(args, "no_match", "no matches in " + path, kFail);
    }

    std::string output;
    output.reserve(existing.text.size() + replacement.size());
    std::size_t position = 0;
    std::size_t replaced = 0;
    while (true) {
        const std::size_t found = existing.text.find(find, position);
        if (found == std::string::npos) {
            output.append(existing.text, position, std::string::npos);
            break;
        }
        output.append(existing.text, position, found - position);
        output += replacement;
        position = found + find.size();
        ++replaced;
        if (!all) {
            output.append(existing.text, position, std::string::npos);
            break;
        }
    }

    if (!dryRun && !fileio::save(path, output, eol)) {
        return commandError(args, "write_failed", "cannot write " + path, kFail);
    }

    const std::size_t bytes = dryRun ? existing.text.size() : byteCount(output, eol);
    const std::size_t lines = splitLines(dryRun ? existing.text : output).size();
    if (json) {
        std::cout << successPrefix() << "{\"path\":" << jsonString(path)
                  << ",\"matches\":" << totalMatches << ",\"replaced\":" << replaced
                  << ",\"dry_run\":" << (dryRun ? "true" : "false")
                  << ",\"bytes\":" << bytes << ",\"lines\":" << lines
                  << ",\"eol\":" << jsonString(eolLabel(eol)) << "}}\n";
    } else if (dryRun) {
        std::cout << "would replace " << replaced << " occurrence(s) in " << path << '\n';
    } else {
        std::cout << "replaced " << replaced << " occurrence(s) in " << path << '\n';
    }
    return kOk;
}

int tailCommand(const std::vector<std::string>& args) {
    if (wantsHelp(args)) {
        printTailHelp();
        return kOk;
    }
    bool json = false;
    bool follow = false;
    bool endOptions = false;
    bool pathSet = false;
    std::size_t lineCount = 10;
    std::string path;

    for (std::size_t i = 0; i < args.size(); ++i) {
        const std::string& arg = args[i];
        if (!endOptions && arg == "--") {
            endOptions = true;
        } else if (!endOptions && arg == "--json") {
            json = true;
        } else if (!endOptions && (arg == "-f" || arg == "--follow")) {
            follow = true;
        } else if (!endOptions && (arg == "-n" || arg == "--lines")) {
            if (++i >= args.size() || !parseUnsigned(args[i], lineCount)) {
                return commandError(args, "usage", "--lines expects a number", kUsage);
            }
        } else if (!endOptions && arg.rfind("--lines=", 0) == 0) {
            if (!parseUnsigned(arg.substr(8), lineCount)) {
                return commandError(args, "usage", "--lines expects a number", kUsage);
            }
        } else if (!endOptions && arg.size() > 2 && arg[0] == '-' && arg[1] == 'n') {
            if (!parseUnsigned(arg.substr(2), lineCount)) {
                return commandError(args, "usage", "-n expects a number", kUsage);
            }
        } else if (!endOptions && !arg.empty() && arg[0] == '-') {
            return commandError(args, "usage", "unknown tail option: " + arg, kUsage);
        } else if (!pathSet) {
            path = nativePath(arg);
            pathSet = true;
        } else {
            return commandError(args, "usage", "tail accepts one file", kUsage);
        }
    }
    if (path.empty()) {
        return commandError(args, "usage", "tail needs a file path", kUsage);
    }
    if (follow && path == "-") {
        return commandError(args, "usage", "tail cannot follow stdin", kUsage);
    }

    std::string raw;
    if (path == "-") {
        raw = readStdin();
    } else if (!readRaw(path, raw)) {
        return commandError(args, "read_failed", "cannot read " + path, kFail);
    }
    const std::vector<std::string> lines = splitLines(lineending::normalize(raw));
    const std::size_t start = lines.size() > lineCount ? lines.size() - lineCount : 0;

    if (json && !follow) {
        std::cout << successPrefix() << "{\"path\":" << jsonString(path)
                  << ",\"total_lines\":" << lines.size() << ",\"start_line\":"
                  << (lines.empty() ? 0 : start + 1) << ",\"end_line\":" << lines.size()
                  << ",\"lines\":[";
        for (std::size_t i = start; i < lines.size(); ++i) {
            if (i > start) {
                std::cout << ',';
            }
            std::cout << jsonString(lines[i]);
        }
        std::cout << "]}}\n";
        return kOk;
    }

    if (json) {
        std::cout << "{\"type\":\"snapshot\",\"path\":" << jsonString(path)
                  << ",\"total_lines\":" << lines.size() << ",\"lines\":[";
        for (std::size_t i = start; i < lines.size(); ++i) {
            if (i > start) {
                std::cout << ',';
            }
            std::cout << jsonString(lines[i]);
        }
        std::cout << "]}\n" << std::flush;
    } else {
        for (std::size_t i = start; i < lines.size(); ++i) {
            std::cout << lines[i] << '\n';
        }
        std::cout << std::flush;
    }

    if (!follow) {
        return kOk;
    }

    std::ifstream input(path, std::ios::binary);
    if (!input) {
        return commandError(args, "read_failed", "cannot read " + path, kFail);
    }
    std::uintmax_t offset = static_cast<std::uintmax_t>(raw.size());
    input.seekg(0, std::ios::end);
    const std::streamoff fileEnd = input.tellg();
    if (fileEnd < 0 || static_cast<std::uintmax_t>(fileEnd) < offset) {
        offset = fileEnd < 0 ? 0 : static_cast<std::uintmax_t>(fileEnd);
    }
    std::size_t lineNumber = lines.size();
    std::string pending;

    while (true) {
        std::error_code ec;
        const std::uintmax_t size = std::filesystem::file_size(path, ec);
        if (ec) {
            std::this_thread::sleep_for(std::chrono::milliseconds(250));
            continue;
        }
        if (size < offset) {
            offset = 0;
            lineNumber = 0;
            pending.clear();
            input.clear();
            input.seekg(0);
            if (json) {
                std::cout << "{\"type\":\"truncated\",\"path\":" << jsonString(path) << "}\n";
            }
        }
        if (size > offset) {
            std::string chunk(static_cast<std::size_t>(size - offset), '\0');
            input.clear();
            input.seekg(static_cast<std::streamoff>(offset));
            input.read(chunk.data(), static_cast<std::streamsize>(chunk.size()));
            const std::streamsize got = input.gcount();
            if (got > 0) {
                chunk.resize(static_cast<std::size_t>(got));
                offset += static_cast<std::uintmax_t>(got);
                pending += chunk;
                std::size_t newline = 0;
                while ((newline = pending.find('\n')) != std::string::npos) {
                    std::string line = pending.substr(0, newline);
                    pending.erase(0, newline + 1);
                    if (!line.empty() && line.back() == '\r') {
                        line.pop_back();
                    }
                    ++lineNumber;
                    if (json) {
                        std::cout << "{\"type\":\"line\",\"line\":" << lineNumber
                                  << ",\"text\":" << jsonString(line) << "}\n";
                    } else {
                        std::cout << line << '\n';
                    }
                }
                std::cout << std::flush;
            }
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(250));
    }
}

struct WatchState {
    bool exists = false;
    std::uintmax_t size = 0;
    std::int64_t mtime = 0;
};

WatchState watchState(const std::string& path) {
    WatchState state;
    std::error_code ec;
    const std::uintmax_t size = std::filesystem::file_size(path, ec);
    if (ec) {
        return state;
    }
    std::error_code timeError;
    const auto modified = std::filesystem::last_write_time(path, timeError);
    state.exists = true;
    state.size = size;
    state.mtime = timeError ? 0 : static_cast<std::int64_t>(modified.time_since_epoch().count());
    return state;
}

bool sameWatchState(const WatchState& a, const WatchState& b) {
    return a.exists == b.exists && a.size == b.size && a.mtime == b.mtime;
}

int watchCommand(const std::vector<std::string>& args) {
    if (wantsHelp(args)) {
        printWatchHelp();
        return kOk;
    }
    bool json = false;
    bool once = false;
    bool pathSet = false;
    std::size_t interval = 500;
    std::string path;

    for (std::size_t i = 0; i < args.size(); ++i) {
        const std::string& arg = args[i];
        if (arg == "--json") {
            json = true;
        } else if (arg == "--once") {
            once = true;
        } else if (arg == "--interval") {
            if (++i >= args.size() || !parseUnsigned(args[i], interval) || interval == 0) {
                return commandError(args, "usage", "--interval expects milliseconds", kUsage);
            }
        } else if (arg.rfind("--interval=", 0) == 0) {
            if (!parseUnsigned(arg.substr(11), interval) || interval == 0) {
                return commandError(args, "usage", "--interval expects milliseconds", kUsage);
            }
        } else if (!arg.empty() && arg[0] == '-') {
            return commandError(args, "usage", "unknown watch option: " + arg, kUsage);
        } else if (!pathSet) {
            path = nativePath(arg);
            pathSet = true;
        } else {
            return commandError(args, "usage", "watch accepts one file", kUsage);
        }
    }
    if (path.empty()) {
        return commandError(args, "usage", "watch needs a file path", kUsage);
    }

    WatchState current = watchState(path);
    if (!once) {
        if (json) {
            std::cout << "{\"type\":\"snapshot\",\"path\":" << jsonString(path)
                      << ",\"exists\":" << (current.exists ? "true" : "false")
                      << ",\"size_bytes\":" << current.size << ",\"mtime\":" << current.mtime
                      << "}\n"
                      << std::flush;
        } else {
            std::cout << "watching " << path << " (" << (current.exists ? "exists" : "missing")
                      << ", " << current.size << " bytes)\n"
                      << std::flush;
        }
    }

    while (true) {
        std::this_thread::sleep_for(std::chrono::milliseconds(interval));
        const WatchState next = watchState(path);
        if (sameWatchState(current, next)) {
            continue;
        }
        current = next;
        if (json) {
            std::cout << "{\"type\":\"changed\",\"path\":" << jsonString(path)
                      << ",\"exists\":" << (current.exists ? "true" : "false")
                      << ",\"size_bytes\":" << current.size << ",\"mtime\":" << current.mtime
                      << "}\n";
        } else {
            std::cout << "changed " << path << " (" << (current.exists ? "exists" : "missing")
                      << ", " << current.size << " bytes)\n";
        }
        std::cout << std::flush;
        if (once) {
            return kOk;
        }
    }
}

int weatherCommand(const std::vector<std::string>& args) {
    if (wantsHelp(args)) {
        printWeatherHelp();
        return kOk;
    }
    bool json = false;
    bool hourly = false;
    for (const std::string& arg : args) {
        if (arg == "--json") {
            json = true;
        } else if (arg == "--hourly") {
            hourly = true;
        } else if (!arg.empty() && arg[0] == '-') {
            return commandError(args, "usage", "unknown weather option: " + arg, kUsage);
        } else {
            return commandError(args, "usage", "weather takes no positional arguments", kUsage);
        }
    }

    Weather weather;
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(20);
    Weather::Snapshot snapshot;
    while (std::chrono::steady_clock::now() < deadline) {
        snapshot = weather.snapshot();
        if (snapshot.valid) {
            break;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(200));
    }

    if (!snapshot.valid) {
        return commandError(args, "weather_unavailable", "weather unavailable", kFail);
    }

    if (json) {
        std::cout << successPrefix() << "{\"valid\":true,\"city\":" << jsonString(snapshot.city)
                  << ",\"country\":" << jsonString(snapshot.country)
                  << ",\"updated\":" << jsonString(snapshot.updated)
                  << ",\"temperature_c\":" << jsonReal(snapshot.temperature, 1)
                  << ",\"feels_like_c\":" << jsonReal(snapshot.apparent, 1)
                  << ",\"humidity_pct\":" << jsonReal(snapshot.humidity, 0)
                  << ",\"wind_kmh\":" << jsonReal(snapshot.windSpeed, 1)
                  << ",\"wind_direction\":" << jsonString(snapshot.windDirection)
                  << ",\"precipitation_mm\":" << jsonReal(snapshot.precipitation, 1)
                  << ",\"condition\":" << jsonString(snapshot.condition)
                  << ",\"weather_code\":" << snapshot.code
                  << ",\"is_day\":" << (snapshot.isDay ? "true" : "false")
                  << ",\"sunrise\":" << jsonString(snapshot.sunrise)
                  << ",\"sunset\":" << jsonString(snapshot.sunset)
                  << ",\"air_quality\":{\"valid\":" << (snapshot.airValid ? "true" : "false")
                  << ",\"european_aqi\":" << snapshot.airQuality
                  << ",\"pm2_5\":" << jsonReal(snapshot.pm25, 1)
                  << ",\"label\":" << jsonString(snapshot.airLabel) << "},\"hourly\":[";
        for (std::size_t i = 0; i < snapshot.hourly.size(); ++i) {
            if (i > 0) {
                std::cout << ',';
            }
            const Weather::Hour& hour = snapshot.hourly[i];
            std::cout << "{\"time\":" << jsonString(hour.time)
                      << ",\"temperature_c\":" << jsonReal(hour.temperature, 1)
                      << ",\"precipitation_probability_pct\":" << jsonReal(hour.precipitation, 0)
                      << ",\"condition\":" << jsonString(hour.condition)
                      << ",\"weather_code\":" << hour.code << '}';
        }
        std::cout << "]}}\n";
        return kOk;
    }

    std::cout << (snapshot.city.empty() ? "Unknown location" : snapshot.city);
    if (!snapshot.country.empty()) {
        std::cout << ", " << snapshot.country;
    }
    std::cout << '\n'
              << fixed(snapshot.temperature, 0) << "C " << snapshot.condition << " (feels like "
              << fixed(snapshot.apparent, 0) << "C)\n"
              << "Humidity " << fixed(snapshot.humidity, 0) << "%  Wind "
              << fixed(snapshot.windSpeed, 0) << " km/h " << snapshot.windDirection << "  Precip "
              << fixed(snapshot.precipitation, 1) << " mm\n"
              << "Sunrise " << (snapshot.sunrise.empty() ? "--" : snapshot.sunrise) << "  Sunset "
              << (snapshot.sunset.empty() ? "--" : snapshot.sunset) << '\n';
    if (snapshot.airValid) {
        std::cout << "Air quality: European AQI " << snapshot.airQuality << " ("
                  << snapshot.airLabel << "), PM2.5 " << fixed(snapshot.pm25, 1) << " ug/m3\n";
    } else {
        std::cout << "Air quality: unavailable\n";
    }
    if (hourly) {
        std::cout << "\nHourly:\n";
        for (const Weather::Hour& hour : snapshot.hourly) {
            std::cout << "  " << hour.time << "  " << std::setw(4)
                      << std::lround(hour.temperature) << "C  " << std::setw(3)
                      << std::lround(hour.precipitation) << "%  " << hour.condition << '\n';
        }
    }
    return kOk;
}

int ipCommand(const std::vector<std::string>& args) {
    if (wantsHelp(args)) {
        printIpHelp();
        return kOk;
    }
    bool json = false;
    for (const std::string& arg : args) {
        if (arg == "--json") {
            json = true;
        } else {
            return commandError(args, "usage", "ip only accepts --json", kUsage);
        }
    }
    const std::string ip = getLocalIpAddress();
    if (ip == "unavailable") {
        return commandError(args, "ip_unavailable", "IP address unavailable", kFail);
    }
    if (json) {
        std::cout << successPrefix() << "{\"ip\":" << jsonString(ip) << "}}\n";
    } else {
        std::cout << ip << '\n';
    }
    return kOk;
}

int helpCommand(const std::string& command) {
    if (command.empty()) {
        printGeneralHelp();
    } else if (command == "read" || command == "cat") {
        printReadHelp();
    } else if (command == "search" || command == "find") {
        printSearchHelp();
    } else if (command == "info") {
        printInfoHelp();
    } else if (command == "list" || command == "ls") {
        printListHelp();
    } else if (command == "tree") {
        printTreeHelp();
    } else if (command == "write") {
        printWriteHelp();
    } else if (command == "append") {
        printAppendHelp();
    } else if (command == "replace") {
        printReplaceHelp();
    } else if (command == "tail") {
        printTailHelp();
    } else if (command == "watch") {
        printWatchHelp();
    } else if (command == "weather") {
        printWeatherHelp();
    } else if (command == "ip") {
        printIpHelp();
    } else if (command == "schema") {
        std::cout << "Usage: pane schema\n";
    } else if (command == "version") {
        std::cout << "Usage: pane version [--json]\n";
    } else {
        std::cerr << "pane: unknown command: " << command << '\n';
        return kUsage;
    }
    return kOk;
}

}  // namespace

namespace cli {

bool isCommand(const std::string& name) {
    return name == "help" || name == "read" || name == "cat" || name == "search" ||
           name == "find" || name == "info" || name == "list" || name == "ls" ||
           name == "tree" || name == "write" || name == "append" || name == "replace" ||
           name == "tail" || name == "watch" || name == "weather" || name == "ip" ||
           name == "schema" || name == "version" || name == "--help" || name == "-h" ||
           name == "--version" || name == "-V" || name == "--schema-version";
}

int run(int argc, char** argv) {
    if (argc < 2) {
        printGeneralHelp();
        return kUsage;
    }

    std::string command = argv[1];
    std::vector<std::string> args;
    for (int i = 2; i < argc; ++i) {
        args.emplace_back(argv[i]);
    }

    if (command == "--help" || command == "-h") {
        command = "help";
    } else if (command == "--version" || command == "-V") {
        command = "version";
    } else if (command == "--schema-version") {
        command = "schema";
    }

    if (command == "help") {
        return helpCommand(args.empty() ? std::string() : args.front());
    }
    if (command == "version") {
        if (wantsJson(args)) {
            std::cout << successPrefix() << "{\"version\":" << jsonString(kVersion)
                      << ",\"schema_version\":" << kSchemaVersion << "}}\n";
        } else {
            std::cout << "pane " << kVersion << '\n';
        }
        return kOk;
    }
    if (command == "schema") {
        if (wantsHelp(args)) {
            std::cout << "Usage: pane schema\n";
        } else {
            std::cout << "{\"schema_version\":" << kSchemaVersion << "}\n";
        }
        return kOk;
    }
    if (command == "read" || command == "cat") {
        return readCommand(args);
    }
    if (command == "search" || command == "find") {
        return searchCommand(args);
    }
    if (command == "info") {
        return infoCommand(args);
    }
    if (command == "list" || command == "ls") {
        return listCommand(args);
    }
    if (command == "tree") {
        return treeCommand(args);
    }
    if (command == "write") {
        return writeCommand(args, false);
    }
    if (command == "append") {
        return writeCommand(args, true);
    }
    if (command == "replace") {
        return replaceCommand(args);
    }
    if (command == "tail") {
        return tailCommand(args);
    }
    if (command == "watch") {
        return watchCommand(args);
    }
    if (command == "weather") {
        return weatherCommand(args);
    }
    if (command == "ip") {
        return ipCommand(args);
    }

    std::cerr << "pane: unknown command: " << command << '\n';
    return kUsage;
}

}  // namespace cli
