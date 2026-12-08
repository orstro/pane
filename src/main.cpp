#include "Cli.hpp"
#include "Clipboard.hpp"
#include "FileIO.hpp"
#include "GapBuffer.hpp"
#include "InputDecoder.hpp"
#include "LineEndings.hpp"
#include "NetworkInfo.hpp"
#include "ScreenRenderer.hpp"
#include "Search.hpp"
#include "SyntaxHighlighter.hpp"
#include "SystemTemps.hpp"
#include "TempHelper.hpp"
#include "TerminalSession.hpp"
#include "UndoHistory.hpp"
#include "Utf8.hpp"
#include "Weather.hpp"
#include "WebSearch.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace {

constexpr int kTabWidth = 4;
constexpr int kTickMs = 250;
constexpr int kScrollMargin = 2;

struct LineView {
    std::string text;
    std::size_t offset = 0;
};

std::vector<LineView> splitLines(const std::string& text) {
    std::vector<LineView> lines;
    std::size_t lineStart = 0;
    std::string current;
    for (std::size_t i = 0; i < text.size(); ++i) {
        const char c = text[i];
        if (c == '\n') {
            if (!current.empty() && current.back() == '\r') {
                current.pop_back();
            }
            lines.push_back(LineView{current, lineStart});
            current.clear();
            lineStart = i + 1;
        } else {
            current.push_back(c);
        }
    }
    if (!current.empty() && current.back() == '\r') {
        current.pop_back();
    }
    lines.push_back(LineView{current, lineStart});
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
    bool selected = false;
    bool match = false;
};

std::vector<Cell> expandLine(std::string_view line, const std::vector<Token>& tokens,
                             std::size_t lineOffset, std::size_t selStart, std::size_t selEnd,
                             std::string_view highlight) {
    std::vector<std::pair<std::size_t, std::size_t>> matches;
    if (!highlight.empty()) {
        std::size_t position = 0;
        while (position <= line.size()) {
            const std::size_t found = line.find(highlight, position);
            if (found == std::string_view::npos) {
                break;
            }
            matches.emplace_back(found, found + highlight.size());
            position = found + 1;
        }
    }

    std::vector<Cell> cells;
    std::size_t tokenIndex = 0;
    std::size_t i = 0;
    const bool hasSelection = selStart < selEnd;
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

        const std::size_t absolute = lineOffset + i;
        const bool selected = hasSelection && absolute >= selStart && absolute < selEnd;
        bool matched = false;
        for (const auto& range : matches) {
            if (i >= range.first && i < range.second) {
                matched = true;
                break;
            }
        }

        if (cp == U'\t') {
            const int width = kTabWidth - (static_cast<int>(cells.size()) % kTabWidth);
            for (int k = 0; k < width; ++k) {
                cells.push_back(Cell{U' ', type, false, selected, matched});
            }
        } else {
            int width = utf8::codepointWidth(cp);
            if (width < 1) {
                width = 1;
            }
            cells.push_back(Cell{cp, type, false, selected, matched});
            for (int k = 1; k < width; ++k) {
                cells.push_back(Cell{0, type, true, selected, matched});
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

    TokenKind currentType = TokenKind::Default;
    bool currentSelected = false;
    bool currentMatched = false;
    bool styleActive = false;

    auto applyStyle = [&](TokenKind type, bool selected, bool matched) {
        if (styleActive) {
            out += "\x1b[0m";
        }
        bool any = false;
        if (selected) {
            out += "\x1b[48;2;38;79;120m";
            any = true;
        } else if (matched) {
            out += "\x1b[48;2;90;80;20m";
            any = true;
        }
        const std::string_view color = SyntaxHighlighter::colorFor(type);
        if (!color.empty()) {
            out.append(color.data(), color.size());
            any = true;
        }
        styleActive = any;
    };

    for (int j = start; j < end; ++j) {
        const Cell& cell = cells[static_cast<std::size_t>(j)];
        if (cell.continuation) {
            continue;
        }
        if (cell.type != currentType || cell.selected != currentSelected ||
            cell.match != currentMatched) {
            applyStyle(cell.type, cell.selected, cell.match);
            currentType = cell.type;
            currentSelected = cell.selected;
            currentMatched = cell.match;
        }
        char encoded[4];
        const int length = utf8::encode(cell.cp, encoded);
        out.append(encoded, static_cast<std::size_t>(length));
    }
    if (styleActive) {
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

void render(TerminalSession& term, ScreenRenderer& renderer, const GapBuffer& buffer,
            const std::string& filename, bool modified, int& scroll, int& colScroll,
            const SyntaxHighlighter& highlighter, const std::string& message,
            const std::string& localIp, std::chrono::steady_clock::time_point startTime,
            std::size_t anchor, const std::string& highlightQuery, const std::string& eolLabel,
            const std::string& tempsText) {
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

    const std::string fullText = buffer.str();
    const std::vector<LineView> lines = splitLines(fullText);
    const int totalLines = static_cast<int>(lines.size());
    const auto lineColumn = buffer.cursorLineColumn();
    const std::size_t cursorLine = lineColumn.first;
    const std::size_t cursorPos = buffer.cursor();
    const std::size_t selStart = std::min(anchor, cursorPos);
    const std::size_t selEnd = std::max(anchor, cursorPos);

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
        (cursorLine < lines.size()) ? std::string_view(lines[cursorLine].text)
                                    : std::string_view();
    std::size_t cursorByteCol = lineColumn.second;
    if (cursorByteCol > cursorLineText.size()) {
        cursorByteCol = cursorLineText.size();
    }
    const int cursorDisplayCol = displayWidth(cursorLineText.substr(0, cursorByteCol));
    const int cursorLineInt = static_cast<int>(cursorLine);

    const int margin = std::min(kScrollMargin, (viewRows - 1) / 2);
    if (cursorLineInt < scroll + margin) {
        scroll = cursorLineInt - margin;
    }
    if (cursorLineInt >= scroll + viewRows - margin) {
        scroll = cursorLineInt - viewRows + margin + 1;
    }
    if (scroll < 0) {
        scroll = 0;
    }
    const int maxScroll = std::max(0, totalLines - viewRows);
    if (scroll > maxScroll) {
        scroll = maxScroll;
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

    std::vector<std::string> screen(static_cast<std::size_t>(rows));
    bool inBlockComment = false;
    const int lastVisible = scroll + viewRows - 1;
    for (int index = 0; index < totalLines; ++index) {
        const LineView& line = lines[static_cast<std::size_t>(index)];
        const std::vector<Token> tokens = highlighter.tokenizeLine(line.text, inBlockComment);

        if (index >= scroll && index <= lastVisible) {
            std::string row;
            const std::string number = rightAlign(index + 1, lineNumWidth);
            row += "\x1b[38;2;110;115;125m";
            row.append(number.data(), number.size());
            row += " \x1b[0m";

            const std::vector<Cell> cells =
                expandLine(line.text, tokens, line.offset, selStart, selEnd, highlightQuery);
            appendCellRange(row, cells, colScroll, contentCols);
            screen[static_cast<std::size_t>(index - scroll)] = std::move(row);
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
            left += " *";
        }
        left += "   Ln " + std::to_string(cursorLineInt + 1) + ", Col " +
                std::to_string(cursorDisplayCol + 1);
        if (selStart < selEnd) {
            left += "   Sel";
        }
        left += "   " + eolLabel;
    }

    const std::string right =
        " " + tempsText + "   TIME " + formatElapsed(startTime) + "   IP " + localIp + " ";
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
    screen[static_cast<std::size_t>(statusRow - 1)] = "\x1b[7m" + status + "\x1b[0m";

    int screenRow = cursorLineInt - scroll + 1;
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

    renderer.render(term,
                    ScreenRenderer::Frame{std::move(screen), screenRow, screenCol, true});
}

std::string fixed(double value, int precision) {
    const double scale = std::pow(10.0, precision);
    double rounded = std::round(value * scale) / scale;
    if (rounded == 0.0) {
        rounded = 0.0;
    }
    char buffer[32];
    std::snprintf(buffer, sizeof(buffer), "%.*f", precision, rounded);
    return buffer;
}

std::string centered(const std::string& text, int width) {
    if (width <= 0) {
        return {};
    }
    if (static_cast<int>(text.size()) >= width) {
        return text.substr(0, static_cast<std::size_t>(width));
    }
    const int left = (width - static_cast<int>(text.size())) / 2;
    return std::string(static_cast<std::size_t>(left), ' ') + text +
           std::string(static_cast<std::size_t>(width - static_cast<int>(text.size()) - left), ' ');
}

std::string fitted(std::string text, int cols) {
    if (cols <= 0) {
        return {};
    }
    if (static_cast<int>(text.size()) > cols) {
        text.resize(static_cast<std::size_t>(cols));
    } else {
        text.append(static_cast<std::size_t>(cols - static_cast<int>(text.size())), ' ');
    }
    return text;
}

void renderWeatherPanel(TerminalSession& term, ScreenRenderer& renderer, const Weather& weather) {
    auto [rows, cols] = term.getWindowSize();
    if (rows < 2) {
        rows = 2;
    }
    if (cols < 8) {
        cols = 8;
    }
    const Weather::Snapshot snapshot = weather.snapshot();
    std::vector<std::string> screen(static_cast<std::size_t>(rows));

    std::string title = " WEATHER";
    if (snapshot.valid) {
        title += "  ";
        if (!snapshot.city.empty()) {
            title += snapshot.city;
            if (!snapshot.country.empty()) {
                title += ", " + snapshot.country;
            }
        } else {
            title += "Location unknown";
        }
    } else {
        title += "  updating...";
    }
    screen[0] = "\x1b[7m" + fitted(title, cols) + "\x1b[0m";

    std::string footer = " F9/Esc close";
    if (snapshot.valid && !snapshot.updated.empty()) {
        footer += "   Updated " + snapshot.updated;
    }
    screen[static_cast<std::size_t>(rows - 1)] =
        "\x1b[7m" + fitted(footer, cols) + "\x1b[0m";

    std::vector<std::string> body;
    if (!snapshot.valid) {
        body.push_back(" Fetching current conditions, hourly forecast, and air quality...");
        body.push_back(" Requires internet access; retries automatically.");
    } else {
        body.push_back(" " + fixed(snapshot.temperature, 0) + "C " + snapshot.condition +
                       "   Feels like " + fixed(snapshot.apparent, 0) + "C");
        body.push_back(" Humidity " + fixed(snapshot.humidity, 0) + "%   Wind " +
                       fixed(snapshot.windSpeed, 0) + " km/h " + snapshot.windDirection +
                       "   Precip " + fixed(snapshot.precipitation, 1) + " mm");
        body.push_back(" Sunrise " + (snapshot.sunrise.empty() ? "--" : snapshot.sunrise) +
                       "   Sunset " + (snapshot.sunset.empty() ? "--" : snapshot.sunset));

        if (rows >= 12) {
            body.push_back("");
            body.push_back(" HOURLY FORECAST");
            const int slotCount = std::min(
                12, std::min(static_cast<int>(snapshot.hourly.size()), std::max(1, (cols - 1) / 7)));
            if (slotCount == 0) {
                body.push_back(" No hourly data");
            } else {
                auto addRow = [&](auto value) {
                    std::string row = " ";
                    for (int i = 0; i < slotCount; ++i) {
                        row += centered(value(snapshot.hourly[static_cast<std::size_t>(i)]), 6) + " ";
                    }
                    body.push_back(row);
                };
                addRow([](const Weather::Hour& hour) { return hour.time; });
                addRow([](const Weather::Hour& hour) { return fixed(hour.temperature, 0) + "C"; });
                addRow([](const Weather::Hour& hour) {
                    return fixed(hour.precipitation, 0) + "%";
                });
                addRow([](const Weather::Hour& hour) { return hour.condition; });
            }
        }

        if (rows >= 15) {
            body.push_back("");
            if (snapshot.airValid) {
                body.push_back(" Air quality: European AQI " + std::to_string(snapshot.airQuality) +
                               " (" + snapshot.airLabel + ")   PM2.5 " +
                               fixed(snapshot.pm25, 1) + " ug/m3");
            } else {
                body.push_back(" Air quality: unavailable");
            }
        }
    }

    const int bodyRows = rows - 2;
    for (std::size_t i = 0; i < body.size() && static_cast<int>(i) < bodyRows; ++i) {
        screen[i + 1] = fitted(body[i], cols);
    }

    renderer.render(term, ScreenRenderer::Frame{std::move(screen), 1, 1, false});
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
                std::string& filename, const std::string& eol, std::string& message) {
    if (filename.empty()) {
        std::string entered;
        if (!readPrompt(term, decoder, "Save as: ", "", entered) || entered.empty()) {
            message = "Save cancelled";
            return false;
        }
        filename = entered;
    }
    if (fileio::save(filename, buffer.str(), eol)) {
        message = "Saved " + filename;
        return true;
    }
    message = "Save failed: " + filename;
    return false;
}

}  // namespace

int main(int argc, char** argv) {
    if (argc >= 3 && std::string(argv[1]) == "--temps-helper") {
        return temphelper::run(std::atoi(argv[2]));
    }
    if (argc >= 2) {
        const std::string first = argv[1];
        if (cli::isCommand(first) || (!first.empty() && first[0] == '-')) {
            return cli::run(argc, argv);
        }
    }
    try {
        GapBuffer buffer;
        std::string filename;
        std::string message;
        std::string eol = "\r\n";

        if (argc > 1) {
            filename = argv[1];
            const fileio::LoadedFile loaded = fileio::load(filename);
            if (loaded.ok) {
                eol = loaded.eol;
                buffer.setText(loaded.text);
            } else {
                std::error_code ec;
                if (std::filesystem::exists(filename, ec) && !ec) {
                    std::fprintf(stderr, "Cannot open file: %s\n", filename.c_str());
                    return 1;
                }
                buffer.setText("");
                message = "New file: " + filename;
            }
        }
        std::string savedText = buffer.str();

        TerminalSession term;
        InputDecoder decoder([&term](char* data, int maxBytes, int timeoutMs) {
            return term.readInput(data, maxBytes, timeoutMs);
        });

        SyntaxHighlighter highlighter;
        ScreenRenderer renderer;
        UndoHistory history;
        std::string lastQuery;

        const std::string eolLabel = (eol == "\r\n") ? "CRLF" : (eol == "\n") ? "LF" : "CR";
        const std::string localIp = getLocalIpAddress();
        SystemTemps temps;
        Weather weather;
        const auto startTime = std::chrono::steady_clock::now();
        long long lastTickSecond = elapsedSeconds(startTime);
        std::string lastTemps = temps.status() + "   " + weather.status();

        bool modified = false;
        bool weatherPanel = false;
        int scroll = 0;
        int colScroll = 0;
        std::size_t anchor = buffer.cursor();

        auto hasSelection = [&]() { return anchor != buffer.cursor(); };
        auto deleteSelection = [&]() -> bool {
            const std::size_t start = std::min(anchor, buffer.cursor());
            const std::size_t end = std::max(anchor, buffer.cursor());
            if (start == end) {
                return false;
            }
            const bool erased = buffer.eraseRange(start, end);
            buffer.moveTo(start);
            anchor = start;
            return erased;
        };

        auto redraw = [&]() {
            if (weatherPanel) {
                renderWeatherPanel(term, renderer, weather);
                return;
            }
            render(term, renderer, buffer, filename, modified, scroll, colScroll, highlighter,
                   message, localIp, startTime, anchor, lastQuery, eolLabel,
                   temps.status() + "   " + weather.status());
        };
        redraw();

        enum class EditRun { None, Insert, Backspace, Delete };
        EditRun run = EditRun::None;
        auto beginEdit = [&](EditRun kind) {
            if (run != kind || hasSelection()) {
                history.record(buffer.str(), buffer.cursor());
            }
            run = kind;
        };
        auto prepareMove = [&](bool shift) {
            run = EditRun::None;
            if (shift && !hasSelection()) {
                anchor = buffer.cursor();
            }
        };
        auto finishMove = [&](bool shift) {
            if (!shift) {
                anchor = buffer.cursor();
            }
        };
        auto doFind = [&](bool forward) {
            run = EditRun::None;
            if (lastQuery.empty()) {
                message = "No previous search";
                return;
            }
            const std::string text = buffer.str();
            if (forward) {
                std::size_t start = buffer.cursor();
                if (start < text.size() && text.compare(start, lastQuery.size(), lastQuery) == 0) {
                    ++start;
                }
                std::size_t found = 0;
                if (search::next(text, lastQuery, start, found)) {
                    buffer.moveTo(found);
                    anchor = buffer.cursor();
                    message = "Found: " + lastQuery;
                } else {
                    message = "Not found: " + lastQuery;
                }
            } else {
                const std::size_t cursor = buffer.cursor();
                std::size_t found = std::string::npos;
                if (cursor > 0) {
                    found = text.rfind(lastQuery, cursor - 1);
                }
                if (found == std::string::npos && !text.empty()) {
                    found = text.rfind(lastQuery);
                }
                if (found != std::string::npos) {
                    buffer.moveTo(found);
                    anchor = buffer.cursor();
                    message = "Found: " + lastQuery;
                } else {
                    message = "Not found: " + lastQuery;
                }
            }
        };

        for (;;) {
            const KeyEvent event = decoder.next(kTickMs);
            if (event.type == KeyType::EndOfInput) {
                break;
            }
            if (event.type == KeyType::Tick) {
                const long long second = elapsedSeconds(startTime);
                const std::string nowTemps = temps.status() + "   " + weather.status();
                if (second != lastTickSecond || nowTemps != lastTemps) {
                    lastTickSecond = second;
                    lastTemps = nowTemps;
                    redraw();
                }
                continue;
            }

            if (weatherPanel) {
                weatherPanel = false;
                renderer.invalidate();
                redraw();
                continue;
            }

            message.clear();
            const bool shift = event.shift;

            if (event.type == KeyType::Quit) {
                bool quit = true;
                if (modified) {
                    const QuitChoice choice = askQuit(term, decoder);
                    if (choice == QuitChoice::Cancel) {
                        quit = false;
                    } else if (choice == QuitChoice::Save) {
                        if (saveBuffer(term, decoder, buffer, filename, eol, message)) {
                            savedText = buffer.str();
                            modified = false;
                        } else {
                            quit = false;
                        }
                    }
                }
                run = EditRun::None;
                if (quit) {
                    return 0;
                }
                renderer.invalidate();
                redraw();
                continue;
            }

            switch (event.type) {
                case KeyType::Character:
                    beginEdit(EditRun::Insert);
                    deleteSelection();
                    buffer.insertCodepoint(event.character);
                    anchor = buffer.cursor();
                    modified = true;
                    break;
                case KeyType::Enter:
                    beginEdit(EditRun::Insert);
                    deleteSelection();
                    buffer.insert('\n');
                    anchor = buffer.cursor();
                    modified = true;
                    break;
                case KeyType::Tab:
                    beginEdit(EditRun::Insert);
                    deleteSelection();
                    buffer.insert('\t');
                    anchor = buffer.cursor();
                    modified = true;
                    break;
                case KeyType::Backspace:
                    if (hasSelection()) {
                        beginEdit(EditRun::Backspace);
                        deleteSelection();
                        modified = true;
                    } else if (buffer.cursor() > 0) {
                        beginEdit(EditRun::Backspace);
                        buffer.backspaceCodepoint();
                        anchor = buffer.cursor();
                        modified = true;
                    } else {
                        run = EditRun::None;
                    }
                    break;
                case KeyType::Delete:
                    if (hasSelection()) {
                        beginEdit(EditRun::Delete);
                        deleteSelection();
                        modified = true;
                    } else if (buffer.cursor() < buffer.size()) {
                        beginEdit(EditRun::Delete);
                        buffer.eraseCodepoint();
                        anchor = buffer.cursor();
                        modified = true;
                    } else {
                        run = EditRun::None;
                    }
                    break;
                case KeyType::ArrowLeft:
                    prepareMove(shift);
                    buffer.moveLeftCodepoint();
                    finishMove(shift);
                    break;
                case KeyType::ArrowRight:
                    prepareMove(shift);
                    buffer.moveRightCodepoint();
                    finishMove(shift);
                    break;
                case KeyType::ArrowUp:
                    prepareMove(shift);
                    buffer.moveUp();
                    finishMove(shift);
                    break;
                case KeyType::ArrowDown:
                    prepareMove(shift);
                    buffer.moveDown();
                    finishMove(shift);
                    break;
                case KeyType::Home:
                    prepareMove(shift);
                    buffer.moveHome();
                    finishMove(shift);
                    break;
                case KeyType::End:
                    prepareMove(shift);
                    buffer.moveEnd();
                    finishMove(shift);
                    break;
                case KeyType::PageUp:
                case KeyType::PageDown: {
                    prepareMove(shift);
                    const auto [rows, cols] = term.getWindowSize();
                    (void)cols;
                    const int pageRows = std::max(1, rows - 2);
                    for (int i = 0; i < pageRows; ++i) {
                        const bool moved = (event.type == KeyType::PageUp) ? buffer.moveUp()
                                                                           : buffer.moveDown();
                        if (!moved) {
                            break;
                        }
                    }
                    finishMove(shift);
                    break;
                }
                case KeyType::SelectAll:
                    run = EditRun::None;
                    anchor = 0;
                    buffer.moveTo(buffer.size());
                    message = "Selected all";
                    break;
                case KeyType::Copy: {
                    run = EditRun::None;
                    if (!hasSelection()) {
                        message = "Nothing selected";
                        break;
                    }
                    const std::size_t start = std::min(anchor, buffer.cursor());
                    const std::size_t end = std::max(anchor, buffer.cursor());
                    const std::string text = buffer.str().substr(start, end - start);
                    message = clipboard::setText(text) ? "Copied" : "Copy failed";
                    break;
                }
                case KeyType::Cut: {
                    run = EditRun::None;
                    if (!hasSelection()) {
                        message = "Nothing selected";
                        break;
                    }
                    const std::size_t start = std::min(anchor, buffer.cursor());
                    const std::size_t end = std::max(anchor, buffer.cursor());
                    const std::string text = buffer.str().substr(start, end - start);
                    if (!clipboard::setText(text)) {
                        message = "Cut failed";
                        break;
                    }
                    history.record(buffer.str(), buffer.cursor());
                    deleteSelection();
                    run = EditRun::None;
                    modified = true;
                    message = "Cut";
                    break;
                }
                case KeyType::Paste: {
                    run = EditRun::None;
                    const std::string clip = lineending::normalize(clipboard::getText());
                    if (clip.empty()) {
                        message = "Clipboard empty";
                        break;
                    }
                    history.record(buffer.str(), buffer.cursor());
                    deleteSelection();
                    buffer.insert(clip);
                    anchor = buffer.cursor();
                    modified = true;
                    message = "Pasted";
                    break;
                }
                case KeyType::Save:
                    run = EditRun::None;
                    if (saveBuffer(term, decoder, buffer, filename, eol, message)) {
                        savedText = buffer.str();
                        modified = false;
                    }
                    renderer.invalidate();
                    break;
                case KeyType::Find: {
                    run = EditRun::None;
                    std::string query;
                    if (!readPrompt(term, decoder, "Find: ", lastQuery, query)) {
                        message = "Search cancelled";
                    } else if (query.empty()) {
                        lastQuery.clear();
                        message = "Search cleared";
                    } else {
                        lastQuery = query;
                        const std::string text = buffer.str();
                        std::size_t start = buffer.cursor();
                        if (start < text.size() &&
                            text.compare(start, query.size(), query) == 0) {
                            ++start;
                        }
                        std::size_t found = 0;
                        if (search::next(text, query, start, found)) {
                            buffer.moveTo(found);
                            anchor = buffer.cursor();
                            message = "Found: " + query;
                        } else {
                            message = "Not found: " + query;
                        }
                    }
                    renderer.invalidate();
                    break;
                }
                case KeyType::FindNext:
                    doFind(true);
                    break;
                case KeyType::FindPrev:
                    doFind(false);
                    break;
                case KeyType::Weather:
                    run = EditRun::None;
                    weatherPanel = true;
                    break;
                case KeyType::WebSearch: {
                    run = EditRun::None;
                    std::string initial;
                    if (hasSelection()) {
                        const std::size_t start = std::min(anchor, buffer.cursor());
                        const std::size_t end = std::max(anchor, buffer.cursor());
                        initial = buffer.str().substr(start, end - start);
                        for (char& c : initial) {
                            if (c == '\n' || c == '\r') {
                                c = ' ';
                            }
                        }
                    }
                    std::string query;
                    if (!readPrompt(term, decoder, "Search web: ", initial, query) ||
                        query.empty()) {
                        message = "Web search cancelled";
                    } else if (websearch::open(query)) {
                        message = "Searching the web: " + query;
                    } else {
                        message = "Could not open the browser";
                    }
                    renderer.invalidate();
                    break;
                }
                case KeyType::GoToLine: {
                    run = EditRun::None;
                    std::string entered;
                    if (!readPrompt(term, decoder, "Go to line: ", "", entered) ||
                        entered.empty()) {
                        message = "Go to line cancelled";
                    } else {
                        long line = 0;
                        bool valid = true;
                        for (char c : entered) {
                            if (c < '0' || c > '9') {
                                valid = false;
                                break;
                            }
                            line = line * 10 + (c - '0');
                            if (line > 1000000000) {
                                valid = false;
                                break;
                            }
                        }
                        if (!valid || line < 1) {
                            message = "Invalid line: " + entered;
                        } else {
                            const std::string text = buffer.str();
                            std::size_t offset = 0;
                            long current = 1;
                            while (current < line) {
                                const std::size_t next = text.find('\n', offset);
                                if (next == std::string::npos) {
                                    offset = text.size();
                                    break;
                                }
                                offset = next + 1;
                                ++current;
                            }
                            buffer.moveTo(offset);
                            anchor = buffer.cursor();
                            message = "Line " + entered;
                        }
                    }
                    renderer.invalidate();
                    break;
                }
                case KeyType::Undo:
                    run = EditRun::None;
                    if (history.canUndo()) {
                        const UndoHistory::Snapshot snapshot =
                            history.undo(UndoHistory::Snapshot{buffer.str(), buffer.cursor()});
                        buffer.setText(snapshot.text);
                        buffer.moveTo(snapshot.cursor);
                        anchor = buffer.cursor();
                        modified = (buffer.str() != savedText);
                        message = "Undo";
                    } else {
                        message = "Nothing to undo";
                    }
                    break;
                case KeyType::Redo:
                    run = EditRun::None;
                    if (history.canRedo()) {
                        const UndoHistory::Snapshot snapshot =
                            history.redo(UndoHistory::Snapshot{buffer.str(), buffer.cursor()});
                        buffer.setText(snapshot.text);
                        buffer.moveTo(snapshot.cursor);
                        anchor = buffer.cursor();
                        modified = (buffer.str() != savedText);
                        message = "Redo";
                    } else {
                        message = "Nothing to redo";
                    }
                    break;
                default:
                    run = EditRun::None;
                    break;
            }

            redraw();
        }
    } catch (const std::exception& ex) {
        std::fprintf(stderr, "Error: %s\n", ex.what());
        return 1;
    }
    return 0;
}
