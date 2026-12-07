#pragma once

#include <cstddef>
#include <string>
#include <vector>

class TerminalSession;

// Single-flush, diff-based screen renderer. Each frame is a list of already
// styled rows; only rows that changed since the previous frame are repainted,
// which avoids the full-screen clear flicker of naive renderers.
class ScreenRenderer {
public:
    struct Frame {
        std::vector<std::string> rows;  // styled content, one string per row
        int cursorRow = 1;              // 1-based screen row
        int cursorCol = 1;              // 1-based screen column
        bool showCursor = true;
    };

    void render(TerminalSession& term, const Frame& frame);

    // Forces the next frame to repaint every row (e.g. after a prompt drew
    // directly over the status line).
    void invalidate();

private:
    int rows_ = 0;
    int cols_ = 0;
    bool fullRepaint_ = true;
    std::vector<std::string> previous_;
};
