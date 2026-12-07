#pragma once

#include <cstddef>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

// Text storage engine using the gap-buffer technique. Insertions and deletions
// at the cursor are O(1) amortized; cursor movement moves the gap. No Win32 or
// rendering dependency, so it is fully testable in isolation.
class GapBuffer {
public:
    explicit GapBuffer(std::size_t initialCapacity = 64);

    void insert(char c);
    void insert(std::string_view text);
    void insertCodepoint(char32_t codepoint);

    bool backspace();  // delete the character before the cursor
    bool erase();      // delete the character at the cursor (Delete key)
    bool backspaceCodepoint();
    bool eraseCodepoint();

    // Deletes the byte range [start, end), aligned to codepoint boundaries.
    bool eraseRange(std::size_t start, std::size_t end);

    void moveLeft();
    void moveRight();
    void moveLeftCodepoint();
    void moveRightCodepoint();
    bool moveUp();
    bool moveDown();
    void moveHome();
    void moveEnd();

    // Moves the cursor to logicalPos (clamped; aligned to a codepoint start).
    void moveTo(std::size_t logicalPos);

    void setText(std::string_view text);

    std::size_t cursor() const noexcept { return gapStart_; }
    std::size_t size() const noexcept { return buf_.size() - (gapEnd_ - gapStart_); }
    bool empty() const noexcept { return size() == 0; }

    char at(std::size_t logicalIndex) const;
    std::string str() const;

    // zero-based {line, column} of the cursor
    std::pair<std::size_t, std::size_t> cursorLineColumn() const;

private:
    std::size_t gapSize() const noexcept { return gapEnd_ - gapStart_; }
    void moveGap(std::size_t logicalPos);
    void grow(std::size_t minCapacity);
    std::size_t lineStart(std::size_t logicalPos) const;
    std::size_t alignToCodepointBoundary(std::size_t logicalPos) const;

    std::vector<char> buf_;
    std::size_t gapStart_ = 0;
    std::size_t gapEnd_ = 0;
};
