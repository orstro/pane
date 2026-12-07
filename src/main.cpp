#include "GapBuffer.hpp"
#include "InputDecoder.hpp"
#include "NetworkInfo.hpp"
#include "SyntaxHighlighter.hpp"
#include "TerminalSession.hpp"
#include "Utf8.hpp"

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <fstream>
#include <sstream>
#include <string>
#include <string_view>
#include <vector>

namespace {

constexpr int kTabWidth = 4;
constexpr int kTickMs = 250;

bool loadFile(const std::string& path, GapBuffer& buffer) {
    std::ifstream in(path, std::ios::binary);
    if (!in) {
        return false;
    }
    std::ostringstream contents;
    contents << in.rdbuf();
    buffer.setText(contents.str());
    return true;
}

bool saveFile(const std::string& path, const GapBuffer& buffer) {
    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    if (!out) {
        return false;
    }
    const std::string text = buffer.str();
    out.write(text.data(), static_cast<std::streamsize>(text.size()));
    return static_cast<bool>(out);
}

std::vector<std::string> splitLines(const std::string& text) {
    std::vector<std::string> lines;
    std::string current;
    for (char c : text) {
        if (c == '\n') {
            if (!current.empty() && current.back() == '\r') {
                current.pop_back();
            }
            lines.push_back(current);
            current.clear();
        } else {
            current.push_back(c);
        }
    }
    if (!current.empty() && current.back() == '\r') {
        current.pop_back();
    }
    lines.push_back(current);
    return lines;
}

int displayWidth(std::string_view text) {
    int column = 0;
    std::size_t i = 0;
    while (i < text.size()) {
        char32_t cp = 0;
        const std::size_t len = utf8::decode(text, i, cp);
        if (len == 0) {
            break;
        }
        if (cp == U'\t') {
            column += kTabWidth - (column % kTabWidth);
        } else {
            const int width = utf8::codepointWidth(cp);
            column += (width < 1) ? 1 : width;
        }
        i += len;
    }
    return column;
}

struct Cell {
    char32_t cp = U' ';
    TokenKind type = TokenKind::Default;
    bool continuation = false;
};

std::vector<Cell> expandLine(std::string_view line, const std::vector<Token>& tokens) {
    std::vector<Cell> cells;
    std::size_t tokenIndex = 0;
    std::size_t i = 0;
    while (i < line.size()) {
        while (tokenIndex < tokens.size() &&
               i >= tokens[tokenIndex].start + tokens[tokenIndex].length) {
            ++tokenIndex;
        }
        TokenKind type = TokenKind::Default;
        if (tokenIndex < tokens.size() && i >= tokens[tokenIndex].start) {
            type = tokens[tokenIndex].type;
        }

        char32_t cp = 0;
        const std::size_t len = utf8::decode(line, i, cp);
        if (len == 0) {
            break;
        }
        if (cp == U'\t') {
            const int width = kTabWidth - (static_cast<int>(cells.size()) % kTabWidth);
            for (int k = 0; k < width; ++k) {
                cells.push_back(Cell{U' ', type, false});
            }
        } else {
            int width = utf8::codepointWidth(cp);
            if (width < 1) {
                width = 1;
            }
            cells.push_back(Cell{cp, type, false});
            for (int k = 1; k < width; ++k) {
                cells.push_back(Cell{0, type, true});
            }
        }
        i += len;
    }
    return cells;
}

void appendCellRange(std::string& out, const std::vector<Cell>& cells, int colScroll,
                     int maxCols) {
    const int total = static_cast<int>(cells.size());
    int start = std::max(0, colScroll);
    if (start > total) {
        start = total;
    }
    const int end = std::min(total, start + maxCols);

    TokenKind current = TokenKind::Default;
    bool colorActive = false;
    for (int j = start; j < end; ++j) {
        const Cell& cell = cells[static_cast<std::size_t>(j)];
        if (cell.continuation) {
            continue;
        }
        if (cell.type != current) {
            if (colorActive) {
                out += "\x1b[0m";
            }
            const std::string_view color = SyntaxHighlighter::colorFor(cell.type);
            if (!color.empty()) {
                out.append(color.data(), color.size());
                colorActive = true;
            } else {
                colorActive = false;
            }
            current = cell.type;
        }
        char encoded[4];
        const int length = utf8::encode(cell.cp, encoded);
        out.append(encoded, static_cast<std::size_t>(length));
    }
    if (colorActive) {
        out += "\x1b[0m";
    }
}

std::string rightAlign(int number, int width) {
    std::string text = std::to_string(number);
    if (static_cast<int>(text.size()) < width) {
        text.insert(0, static_cast<std::size_t>(width - static_cast<int>(text.size())), ' ');
    }
    return text;
}

std::string formatElapsed(std::chrono::steady_clock::time_point start) {
    using namespace std::chrono;
    long long totalSeconds = duration_cast<seconds>(steady_clock::now() - start).count();
    if (totalSeconds < 0) {
        totalSeconds = 0;
    }
    const long long hours = totalSeconds / 3600;
    const long long minutes = (totalSeconds % 3600) / 60;
    const long long secondsPart = totalSeconds % 60;
    char buf[32];
    std::snprintf(buf, sizeof(buf), "%02lld:%02lld:%02lld", hours, minutes, secondsPart);
    return buf;
}

long long elapsedSeconds(std::chrono::steady_clock::time_point start) {
    const long long seconds =
        std::chrono::duration_cast<std::chrono::seconds>(
            std::chrono::steady_clock::now() - start)
            .count();
    return seconds < 0 ? 0 : seconds;
}

void render(TerminalSession& term, const GapBuffer& buffer, const std::string& filename,
            bool modified, int& scroll, int& colScroll, const SyntaxHighlighter& highlighter,
            const std::string& message, const std::string& localIp,
            std::chrono::steady_clock::time_point startTime) {
    auto [rows, cols] = term.getWindowSize();
    if (rows < 2) {
        rows = 2;
    }
    if (cols < 8) {
        cols = 8;
    }

    const int statusRow = rows;
    int viewRows = rows - 1;
    if (viewRows < 1) {
        viewRows = 1;
    }

    const std::vector<std::string> lines = splitLines(buffer.str());
    const int totalLines = static_cast<int>(lines.size());
    const auto [cursorLine, cursorCol] = buffer.cursorLineColumn();

    int lineNumWidth = 1;
    for (int n = totalLines; n >= 10; n /= 10) {
        ++lineNumWidth;
    }
    const int gutterWidth = lineNumWidth + 1;
    int contentCols = cols - gutterWidth;
    if (contentCols < 1) {
        contentCols = 1;
    }

    const std::string_view cursorLineText =
        (cursorLine < lines.size()) ? std::string_view(lines[cursorLine]) : std::string_view();
    const int cursorDisplayCol = displayWidth(cursorLineText);

    if (static_cast<int>(cursorLine) < scroll) {
        scroll = static_cast<int>(cursorLine);
    }
    if (static_cast<int>(cursorLine) >= scroll + viewRows) {
        scroll = static_cast<int>(cursorLine) - viewRows + 1;
    }
    if (scroll < 0) {
        scroll = 0;
    }

    if (cursorDisplayCol < colScroll) {
        colScroll = cursorDisplayCol;
    }
    if (cursorDisplayCol >= colScroll + contentCols) {
        colScroll = cursorDisplayCol - contentCols + 1;
    }
    if (colScroll < 0) {
        colScroll = 0;
    }

    std::string out = "\x1b[?25l\x1b[2J\x1b[H";
    bool inBlockComment = false;
    bool firstVisible = true;
    const int lastVisible = scroll + viewRows - 1;
    for (int index = 0; index < totalLines; ++index) {
        const std::vector<Token> tokens =
            highlighter.tokenizeLine(lines[static_cast<std::size_t>(index)], inBlockComment);

        if (index >= scroll && index <= lastVisible) {
            if (!firstVisible) {
                out += "\r\n";
            }
            firstVisible = false;

            const std::string number = rightAlign(index + 1, lineNumWidth);
            out += "\x1b[38;2;110;115;125m";
            out.append(number.data(), number.size());
            out += " \x1b[0m";

            const std::vector<Cell> cells =
                expandLine(lines[static_cast<std::size_t>(index)], tokens);
            appendCellRange(out, cells, colScroll, contentCols);
        }
        if (index >= lastVisible) {
            break;
        }
    }

    std::string left;
    if (!message.empty()) {
        left = " " + message;
    } else {
        left = " " + (filename.empty() ? std::string("[No Name]") : filename);
        if (modified) {
            left += " [Modified]";
        }
        left += "  Ln " + std::to_string(cursorLine + 1) + ", Col " +
                std::to_string(cursorDisplayCol + 1);
        left += "   Ctrl+S Save  Ctrl+Q Quit";
    }

    const std::string right =
        " TIME " + formatElapsed(startTime) + "   IP " + localIp + " ";
    std::string status;
    if (static_cast<int>(right.size()) >= cols) {
        status = right.substr(0, static_cast<std::size_t>(cols));
    } else {
        const int leftSpace = cols - static_cast<int>(right.size());
        if (static_cast<int>(left.size()) > leftSpace) {
            left.resize(static_cast<std::size_t>(leftSpace));
        } else {
            left.append(static_cast<std::size_t>(leftSpace - static_cast<int>(left.size())), ' ');
        }
        status = left + right;
    }
    out += "\x1b[" + std::to_string(statusRow) + ";1H\x1b[2K\x1b[7m" + status + "\x1b[0m";

    int screenRow = static_cast<int>(cursorLine) - scroll + 1;
    int screenCol = gutterWidth + (cursorDisplayCol - colScroll) + 1;
    if (screenRow < 1) {
        screenRow = 1;
    }
    if (screenRow > viewRows) {
        screenRow = viewRows;
    }
    if (screenCol < 1) {
        screenCol = 1;
    }
    if (screenCol > cols) {
        screenCol = cols;
    }
    out += "\x1b[" + std::to_string(screenRow) + ";" + std::to_string(screenCol) +
           "H\x1b[?25h";

    term.write(out);
}

void drawPrompt(TerminalSession& term, const std::string& label, const std::string& value) {
    auto [rows, cols] = term.getWindowSize();
    if (rows < 1) {
        rows = 1;
    }
    std::string text = label + value;
    if (static_cast<int>(text.size()) > cols) {
        text.resize(static_cast<std::size_t>(cols));
    }
    std::string out = "\x1b[" + std::to_string(rows) + ";1H\x1b[2K\x1b[7m" + text + "\x1b[0m";
    int cursorCol = static_cast<int>(label.size() + value.size()) + 1;
    if (cursorCol > cols) {
        cursorCol = cols;
    }
    if (cursorCol < 1) {
        cursorCol = 1;
    }
    out += "\x1b[" + std::to_string(rows) + ";" + std::to_string(cursorCol) + "H";
    term.write(out);
}

bool readPrompt(TerminalSession& term, InputDecoder& decoder, const std::string& label,
                std::string initial, std::string& result) {
    std::string value = std::move(initial);
    drawPrompt(term, label, value);

    for (;;) {
        const KeyEvent event = decoder.next();
        if (event.type == KeyType::EndOfInput || event.type == KeyType::Escape) {
            return false;
        }
        if (event.type == KeyType::Enter) {
            result = value;
            return true;
        }
        if (event.type == KeyType::Backspace) {
            if (!value.empty()) {
                std::size_t pos = value.size() - 1;
                while (pos > 0 &&
                       utf8::isContinuation(static_cast<unsigned char>(value[pos]))) {
                    --pos;
                }
                value.resize(pos);
            }
        } else if (event.type == KeyType::Character) {
            char encoded[4];
            const int length = utf8::encode(event.character, encoded);
            value.append(encoded, static_cast<std::size_t>(length));
        }
        drawPrompt(term, label, value);
    }
}

enum class QuitChoice { Save, Discard, Cancel };

QuitChoice askQuit(TerminalSession& term, InputDecoder& decoder) {
    const std::string label =
        "Save changes before quitting? (y) Save  (n) Discard  (c) Cancel ";
    drawPrompt(term, label, "");
    for (;;) {
        const KeyEvent event = decoder.next();
        if (event.type == KeyType::EndOfInput || event.type == KeyType::Escape) {
            return QuitChoice::Cancel;
        }
        if (event.type == KeyType::Character) {
            char c = static_cast<char>(event.character);
            if (c >= 'A' && c <= 'Z') {
                c = static_cast<char>(c - 'A' + 'a');
            }
            if (c == 'y') {
                return QuitChoice::Save;
            }
            if (c == 'n') {
                return QuitChoice::Discard;
            }
            if (c == 'c') {
                return QuitChoice::Cancel;
            }
        }
    }
}

bool saveBuffer(TerminalSession& term, InputDecoder& decoder, const GapBuffer& buffer,
                std::string& filename, std::string& message) {
    if (filename.empty()) {
        std::string entered;
        if (!readPrompt(term, decoder, "Save as: ", "", entered) || entered.empty()) {
            message = "Save cancelled";
            return false;
        }
        filename = entered;
    }
    if (saveFile(filename, buffer)) {
        message = "Saved " + filename;
        return true;
    }
    message = "Save failed: " + filename;
    return false;
}

}  // namespace

int main(int argc, char** argv) {
    try {
        TerminalSession term;
        InputDecoder decoder([&term](char* data, int maxBytes, int timeoutMs) {
            return term.readInput(data, maxBytes, timeoutMs);
        });

        GapBuffer buffer;
        SyntaxHighlighter highlighter;
        std::string filename;
        std::string message;
        if (argc > 1) {
            filename = argv[1];
            if (!loadFile(filename, buffer)) {
                buffer.setText("");
                message = "New file: " + filename;
            }
        }

        const std::string localIp = getLocalIpAddress();
        const auto startTime = std::chrono::steady_clock::now();
        long long lastTickSecond = elapsedSeconds(startTime);

        bool modified = false;
        int scroll = 0;
        int colScroll = 0;
        render(term, buffer, filename, modified, scroll, colScroll, highlighter, message, localIp,
               startTime);

        for (;;) {
            const KeyEvent event = decoder.next(kTickMs);
            if (event.type == KeyType::EndOfInput) {
                break;
            }
            if (event.type == KeyType::Tick) {
                const long long second = elapsedSeconds(startTime);
                if (second != lastTickSecond) {
                    lastTickSecond = second;
                    render(term, buffer, filename, modified, scroll, colScroll, highlighter,
                           message, localIp, startTime);
                }
                continue;
            }

            message.clear();

            if (event.type == KeyType::Quit) {
                bool quit = true;
                if (modified) {
                    const QuitChoice choice = askQuit(term, decoder);
                    if (choice == QuitChoice::Cancel) {
                        quit = false;
                    } else if (choice == QuitChoice::Save) {
                        if (saveBuffer(term, decoder, buffer, filename, message)) {
                            modified = false;
                        } else {
                            quit = false;
                        }
                    }
                }
                if (quit) {
                    return 0;
                }
                render(term, buffer, filename, modified, scroll, colScroll, highlighter, message,
                       localIp, startTime);
                continue;
            }

            switch (event.type) {
                case KeyType::Character:
                    buffer.insertCodepoint(event.character);
                    modified = true;
                    break;
                case KeyType::Enter:
                    buffer.insert('\n');
                    modified = true;
                    break;
                case KeyType::Tab:
                    buffer.insert('\t');
                    modified = true;
                    break;
                case KeyType::Backspace:
                    if (buffer.backspaceCodepoint()) {
                        modified = true;
                    }
                    break;
                case KeyType::Delete:
                    if (buffer.eraseCodepoint()) {
                        modified = true;
                    }
                    break;
                case KeyType::ArrowLeft:
                    buffer.moveLeftCodepoint();
                    break;
                case KeyType::ArrowRight:
                    buffer.moveRightCodepoint();
                    break;
                case KeyType::ArrowUp:
                    buffer.moveUp();
                    break;
                case KeyType::ArrowDown:
                    buffer.moveDown();
                    break;
                case KeyType::Home:
                    buffer.moveHome();
                    break;
                case KeyType::End:
                    buffer.moveEnd();
                    break;
                case KeyType::Save:
                    if (saveBuffer(term, decoder, buffer, filename, message)) {
                        modified = false;
                    }
                    break;
                default:
                    break;
            }

            render(term, buffer, filename, modified, scroll, colScroll, highlighter, message,
                   localIp, startTime);
        }
    } catch (const std::exception& ex) {
        std::fprintf(stderr, "Error: %s\n", ex.what());
        return 1;
    }
    return 0;
}
