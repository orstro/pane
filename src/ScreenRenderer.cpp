#include "ScreenRenderer.hpp"

#include "TerminalSession.hpp"

#include <algorithm>
#include <utility>

void ScreenRenderer::invalidate() {
    fullRepaint_ = true;
}

void ScreenRenderer::render(TerminalSession& term, const Frame& frame) {
    auto [rows, cols] = term.getWindowSize();
    if (rows < 1) {
        rows = 1;
    }
    if (cols < 1) {
        cols = 1;
    }

    if (rows != rows_ || cols != cols_) {
        rows_ = rows;
        cols_ = cols;
        previous_.assign(static_cast<std::size_t>(rows), std::string());
        fullRepaint_ = true;
    }
    if (static_cast<int>(previous_.size()) != rows) {
        previous_.assign(static_cast<std::size_t>(rows), std::string());
        fullRepaint_ = true;
    }

    static const std::string kEmpty;
    std::string out = "\x1b[?25l";
    const int frameRows = static_cast<int>(frame.rows.size());
    for (int row = 0; row < rows; ++row) {
        const std::string& next = (row < frameRows) ? frame.rows[static_cast<std::size_t>(row)]
                                                    : kEmpty;
        if (!fullRepaint_ && next == previous_[static_cast<std::size_t>(row)]) {
            continue;
        }
        out += "\x1b[" + std::to_string(row + 1) + ";1H\x1b[2K";
        out.append(next.data(), next.size());
        previous_[static_cast<std::size_t>(row)] = next;
    }
    fullRepaint_ = false;

    const int cursorRow = std::clamp(frame.cursorRow, 1, rows);
    const int cursorCol = std::clamp(frame.cursorCol, 1, cols);
    out += "\x1b[" + std::to_string(cursorRow) + ";" + std::to_string(cursorCol) + "H";
    out += frame.showCursor ? "\x1b[?25h" : "\x1b[?25l";

    term.write(out);
}
