#pragma once

#include <cstdint>

// Strongly-typed keyboard events produced by InputDecoder. This type is
// platform agnostic so the rest of the editor never touches raw bytes.
enum class KeyType {
    Character,
    Enter,
    Tab,
    Backspace,
    Delete,
    Escape,
    ArrowUp,
    ArrowDown,
    ArrowLeft,
    ArrowRight,
    Home,
    End,
    PageUp,
    PageDown,
    Insert,
    Save,       // Ctrl+S
    Find,       // Ctrl+F
    FindNext,   // F3
    FindPrev,   // Shift+F3
    GoToLine,   // Ctrl+G
    Undo,       // Ctrl+Z
    Redo,       // Ctrl+Y
    SelectAll,  // Ctrl+A
    Copy,       // Ctrl+C
    Cut,        // Ctrl+X
    Paste,      // Ctrl+V
    Quit,       // Ctrl+Q
    Weather,    // F9
    WebSearch,  // F10
    Tick,       // timeout elapsed with no input (clock refresh)
    Unknown,
    EndOfInput
};

struct KeyEvent {
    KeyType type = KeyType::Unknown;
    char32_t character = 0;  // valid only when type == KeyType::Character
    bool shift = false;      // Shift modifier for navigation keys
};
