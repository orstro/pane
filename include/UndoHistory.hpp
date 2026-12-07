#pragma once

#include <cstddef>
#include <string>
#include <utility>
#include <vector>

// Snapshot-based undo/redo. The editor records the pre-edit text and cursor
// before a run of edits; undo/redo swaps snapshots between the two stacks.
class UndoHistory {
public:
    struct Snapshot {
        std::string text;
        std::size_t cursor = 0;
    };

    void record(std::string text, std::size_t cursor) {
        undo_.push_back(Snapshot{std::move(text), cursor});
        if (undo_.size() > kLimit) {
            undo_.erase(undo_.begin());
        }
        redo_.clear();
    }

    bool canUndo() const { return !undo_.empty(); }
    bool canRedo() const { return !redo_.empty(); }

    // Pushes the current state onto the redo stack and returns the state to
    // restore. Call only when canUndo() is true.
    Snapshot undo(Snapshot current) {
        redo_.push_back(std::move(current));
        Snapshot snapshot = std::move(undo_.back());
        undo_.pop_back();
        return snapshot;
    }

    // Pushes the current state onto the undo stack and returns the state to
    // restore. Call only when canRedo() is true.
    Snapshot redo(Snapshot current) {
        undo_.push_back(std::move(current));
        Snapshot snapshot = std::move(redo_.back());
        redo_.pop_back();
        return snapshot;
    }

    void clear() {
        undo_.clear();
        redo_.clear();
    }

private:
    static constexpr std::size_t kLimit = 256;
    std::vector<Snapshot> undo_;
    std::vector<Snapshot> redo_;
};
