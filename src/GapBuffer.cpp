#include "GapBuffer.hpp"

#include "Utf8.hpp"

#include <algorithm>

GapBuffer::GapBuffer(std::size_t initialCapacity)
    : buf_(initialCapacity > 0 ? initialCapacity : 1, '\0'),
      gapStart_(0),
      gapEnd_(buf_.size()) {}

void GapBuffer::moveGap(std::size_t logicalPos) {
    if (logicalPos < gapStart_) {
        const std::size_t shift = gapStart_ - logicalPos;
        for (std::size_t i = 0; i < shift; ++i) {
            buf_[gapEnd_ - 1 - i] = buf_[gapStart_ - 1 - i];
        }
        gapStart_ -= shift;
        gapEnd_ -= shift;
    } else if (logicalPos > gapStart_) {
        const std::size_t shift = logicalPos - gapStart_;
        for (std::size_t i = 0; i < shift; ++i) {
            buf_[gapStart_ + i] = buf_[gapEnd_ + i];
        }
        gapStart_ += shift;
        gapEnd_ += shift;
    }
}

void GapBuffer::grow(std::size_t minCapacity) {
    std::size_t newCapacity = std::max(minCapacity, buf_.size() * 2);
    if (newCapacity == 0) {
        newCapacity = 1;
    }

    std::vector<char> next(newCapacity, '\0');
    const std::size_t prefixLen = gapStart_;
    const std::size_t suffixLen = buf_.size() - gapEnd_;

    std::copy(buf_.begin(), buf_.begin() + static_cast<std::ptrdiff_t>(prefixLen), next.begin());
    std::copy(buf_.begin() + static_cast<std::ptrdiff_t>(gapEnd_), buf_.end(),
              next.begin() + static_cast<std::ptrdiff_t>(newCapacity - suffixLen));

    gapStart_ = prefixLen;
    gapEnd_ = newCapacity - suffixLen;
    buf_.swap(next);
}

void GapBuffer::insert(char c) {
    if (gapSize() == 0) {
        grow(buf_.size() + 1);
    }
    buf_[gapStart_] = c;
    ++gapStart_;
}

void GapBuffer::insert(std::string_view text) {
    if (text.empty()) {
        return;
    }
    if (gapSize() < text.size()) {
        grow(size() + text.size());
    }
    for (char c : text) {
        buf_[gapStart_++] = c;
    }
}

void GapBuffer::insertCodepoint(char32_t codepoint) {
    char encoded[4];
    const int length = utf8::encode(codepoint, encoded);
    if (length > 0) {
        insert(std::string_view(encoded, static_cast<std::size_t>(length)));
    }
}

bool GapBuffer::backspace() {
    if (gapStart_ == 0) {
        return false;
    }
    --gapStart_;
    return true;
}

bool GapBuffer::erase() {
    if (cursor() >= size()) {
        return false;
    }
    ++gapEnd_;
    return true;
}

bool GapBuffer::backspaceCodepoint() {
    if (gapStart_ == 0) {
        return false;
    }
    std::size_t start = gapStart_ - 1;
    while (start > 0 && utf8::isContinuation(static_cast<unsigned char>(at(start)))) {
        --start;
    }
    gapStart_ = start;
    return true;
}

bool GapBuffer::eraseCodepoint() {
    const std::size_t pos = cursor();
    if (pos >= size()) {
        return false;
    }
    int length = utf8::sequenceLength(static_cast<unsigned char>(at(pos)));
    if (length < 1) {
        length = 1;
    }
    if (pos + static_cast<std::size_t>(length) > size()) {
        length = static_cast<int>(size() - pos);
    }
    gapEnd_ += static_cast<std::size_t>(length);
    return true;
}

bool GapBuffer::eraseRange(std::size_t start, std::size_t end) {
    if (start > size()) {
        start = size();
    }
    if (end > size()) {
        end = size();
    }
    if (end <= start) {
        return false;
    }
    start = alignToCodepointBoundary(start);
    if (end < size()) {
        while (end < size() && utf8::isContinuation(static_cast<unsigned char>(at(end)))) {
            ++end;
        }
    }
    if (end <= start) {
        return false;
    }
    moveGap(start);
    gapEnd_ += end - start;
    return true;
}

void GapBuffer::moveLeft() {
    if (gapStart_ == 0) {
        return;
    }
    moveGap(gapStart_ - 1);
}

void GapBuffer::moveRight() {
    if (cursor() >= size()) {
        return;
    }
    moveGap(gapStart_ + 1);
}

void GapBuffer::moveLeftCodepoint() {
    const std::size_t pos = cursor();
    if (pos == 0) {
        return;
    }
    std::size_t start = pos - 1;
    while (start > 0 && utf8::isContinuation(static_cast<unsigned char>(at(start)))) {
        --start;
    }
    moveGap(start);
}

void GapBuffer::moveRightCodepoint() {
    const std::size_t pos = cursor();
    if (pos >= size()) {
        return;
    }
    int length = utf8::sequenceLength(static_cast<unsigned char>(at(pos)));
    if (length < 1) {
        length = 1;
    }
    std::size_t target = pos + static_cast<std::size_t>(length);
    if (target > size()) {
        target = size();
    }
    moveGap(target);
}

std::size_t GapBuffer::alignToCodepointBoundary(std::size_t logicalPos) const {
    if (logicalPos >= size()) {
        return size();
    }
    while (logicalPos > 0 &&
           utf8::isContinuation(static_cast<unsigned char>(at(logicalPos)))) {
        --logicalPos;
    }
    return logicalPos;
}

std::size_t GapBuffer::lineStart(std::size_t logicalPos) const {
    std::size_t i = logicalPos;
    while (i > 0 && at(i - 1) != '\n') {
        --i;
    }
    return i;
}

bool GapBuffer::moveUp() {
    const std::size_t pos = cursor();
    if (pos == 0) {
        return false;
    }
    const std::size_t ls = lineStart(pos);
    if (ls == 0) {
        return false;
    }

    const std::size_t column = pos - ls;
    const std::size_t previousEnd = ls - 1;  // the '\n' terminating the line above
    const std::size_t previousStart = lineStart(previousEnd);
    const std::size_t previousLen = previousEnd - previousStart;
    const std::size_t target = previousStart + std::min(column, previousLen);

    moveGap(alignToCodepointBoundary(target));
    return true;
}

bool GapBuffer::moveDown() {
    const std::size_t pos = cursor();
    const std::size_t ls = lineStart(pos);
    const std::size_t column = pos - ls;

    std::size_t currentEnd = pos;
    while (currentEnd < size() && at(currentEnd) != '\n') {
        ++currentEnd;
    }
    if (currentEnd >= size()) {
        return false;  // already on the last line
    }

    const std::size_t nextStart = currentEnd + 1;
    std::size_t nextEnd = nextStart;
    while (nextEnd < size() && at(nextEnd) != '\n') {
        ++nextEnd;
    }
    const std::size_t nextLen = nextEnd - nextStart;
    const std::size_t target = nextStart + std::min(column, nextLen);

    moveGap(alignToCodepointBoundary(target));
    return true;
}

void GapBuffer::moveHome() {
    moveGap(lineStart(cursor()));
}

void GapBuffer::moveEnd() {
    std::size_t e = cursor();
    while (e < size() && at(e) != '\n') {
        ++e;
    }
    moveGap(e);
}

void GapBuffer::moveTo(std::size_t logicalPos) {
    if (logicalPos > size()) {
        logicalPos = size();
    }
    moveGap(alignToCodepointBoundary(logicalPos));
}

void GapBuffer::setText(std::string_view text) {
    buf_.assign(text.begin(), text.end());
    if (buf_.empty()) {
        buf_.push_back('\0');
    }
    gapStart_ = text.size();
    gapEnd_ = buf_.size();
}

char GapBuffer::at(std::size_t logicalIndex) const {
    if (logicalIndex < gapStart_) {
        return buf_[logicalIndex];
    }
    return buf_[logicalIndex + gapSize()];
}

std::string GapBuffer::str() const {
    std::string result;
    result.reserve(size());
    result.append(buf_.begin(), buf_.begin() + static_cast<std::ptrdiff_t>(gapStart_));
    result.append(buf_.begin() + static_cast<std::ptrdiff_t>(gapEnd_), buf_.end());
    return result;
}

std::pair<std::size_t, std::size_t> GapBuffer::cursorLineColumn() const {
    std::size_t line = 0;
    std::size_t column = 0;
    const std::size_t pos = cursor();
    for (std::size_t i = 0; i < pos; ++i) {
        if (at(i) == '\n') {
            ++line;
            column = 0;
        } else {
            ++column;
        }
    }
    return {line, column};
}
