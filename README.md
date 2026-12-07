# pane

A minimalist, zero-dependency terminal text editor for Windows built in modern C++20.

> **Project Status:** **Milestone 2 + Syntax Highlighting + UX hardening** — Raw VT escape sequences are decoded into typed key events, text is stored in a gap buffer, files can be opened, edited, and saved (`Ctrl+S` / `Ctrl+Q`), C++ source is tokenized with ANSI RGB syntax colors, and the editor now supports Save-As, unsaved-change confirmation, line numbers, horizontal scrolling, tab expansion, UTF-8 text, and a live status-bar readout of elapsed coding time and the local IPv4 address. A flicker-free renderer plus search/undo are planned in upcoming milestones.

---

## Why pane?

Coding directly inside the Windows terminal without bulky IDEs or heavy external frameworks shouldn't feel like an afterthought. **pane** is designed from the ground up with clean, decoupled C++ architecture—using native Win32 Console APIs and ANSI escape sequences to deliver a fast, distraction-free terminal editor compiled into a single standalone `.exe`.

---

## Architecture & Design Goals

pane separates platform-specific Windows console handling from core text manipulation and rendering:

1. **`TerminalSession` (RAII Win32 Console Wrapper)** *(Implemented)*
   - Enables Raw Mode (`ENABLE_VIRTUAL_TERMINAL_INPUT`) and ANSI escape processing (`ENABLE_VIRTUAL_TERMINAL_PROCESSING`) on startup.
   - Switches to an Alternate Screen Buffer and automatically restores original console flags on exit—even if an exception occurs.
2. **`InputDecoder` (Escape Sequence Parser)** *(Implemented)*
   - Translates raw multi-byte VT escape sequences (arrow keys, `Home`/`End`, `Delete`, `PageUp`/`PageDown`, `Ctrl` chords) into strongly-typed `KeyEvent` structs.
   - Supports a timed read that emits `KeyType::Tick` when no key arrives within the timeout, letting the UI refresh the clock without busy-waiting.
3. **`GapBuffer` (Text Storage Engine)** *(Implemented)*
   - A decoupled, O(1) amortized text buffer that handles insertions, deletions, and cursor movement with zero dependency on Win32 or screen rendering. UTF-8 aware: cursor movement, backspace, and delete operate on whole codepoints.
4. **`ScreenRenderer` (Single-Flush ANSI Framebuffer)** *(Planned — Milestone 3)*
   - Composes the entire viewport, status bar, and line numbers into a single `std::string` buffer and flushes it in one `WriteConsoleA` call to eliminate flicker.
5. **`SyntaxHighlighter` (Stateless C++ Tokenizer)** *(Implemented)*
   - Lightweight per-line lexer (inspired by `antirez/kilo`) highlighting C++ keywords, types, string/char literals, numbers, preprocessor directives, comments, and function calls using ANSI 24-bit RGB colors. Block-comment state is carried line-to-line by a single boolean.
6. **`NetworkInfo` (Local Address Lookup)** *(Implemented)*
   - Uses `GetAdaptersAddresses` to find the primary active, non-loopback IPv4 address shown in the status bar. No Winsock initialization or external dependency is required.

---

## Project Structure

```text
pane/
├── include/
│   ├── TerminalSession.hpp   # RAII Win32 console mode & I/O interface
│   ├── KeyEvent.hpp          # Strongly-typed key event model
│   ├── InputDecoder.hpp      # VT escape-sequence → KeyEvent parser
│   ├── GapBuffer.hpp         # Text storage engine interface
│   ├── SyntaxHighlighter.hpp # C++ tokenizer interface
│   ├── NetworkInfo.hpp       # Local IPv4 address lookup
│   └── Utf8.hpp              # UTF-8 encode/decode/width helpers
├── src/
│   ├── TerminalSession.cpp   # Raw mode, alternate buffer, and window sizing
│   ├── InputDecoder.cpp      # VT escape-sequence + UTF-8 decoding
│   ├── GapBuffer.cpp         # Gap-buffer insert/delete/cursor operations
│   ├── SyntaxHighlighter.cpp # Per-line C++ tokenizer + ANSI RGB colors
│   ├── NetworkInfo.cpp       # GetAdaptersAddresses IPv4 discovery
│   └── main.cpp              # Editing loop, prompts, file I/O, rendering
├── install.ps1               # One-step Windows installer (adds pane to PATH)
├── Makefile                  # MinGW-w64 cross-compilation & Desktop deploy
└── README.md
```

---

## Install (Windows)

Download or clone this repository, then run once from the project folder:

```powershell
powershell -ExecutionPolicy Bypass -File .\install.ps1
```

This copies `pane.exe` into `%LOCALAPPDATA%\Microsoft\WindowsApps`, which is already on your PATH. Open a new terminal and `pane` works from **any** directory:

```bat
cd C:\some\project
pane main.py
```

Prefer a prebuilt binary? Download `pane.exe` and `install.ps1` from the [latest release](https://github.com/orstro/pane/releases/latest), place them in the same folder, and run the installer there.

If `main.py` exists it opens it; if not, you get an empty buffer and `Ctrl+S` creates the file in the current directory. No install step or admin rights are required.

---

## Building from WSL (Cross-Compiling for Windows)

### Prerequisites
Install the MinGW-w64 C++20 cross-compiler in WSL (Ubuntu/Debian):

```bash
sudo apt update && sudo apt install -y g++-mingw-w64-x86-64
```

### Compile
```bash
make
```
This produces a standalone `pane.exe` with static standard libraries (`-static -static-libgcc -static-libstdc++`) so it runs on any Windows 10/11 machine with zero DLL dependencies.

### Install to PATH (WindowsApps)
```bash
make install
```
*(Or manually copy `pane.exe` via `/mnt/c/Users/<YourUsername>/Desktop/`.)*

---

## Current Controls (Milestone 2 Prototype)

| Key | Action |
| :--- | :--- |
| **Printable keys** | Insert text at the cursor |
| **Enter / Tab** | Insert a newline / tab |
| **Backspace / Delete** | Delete before / after the cursor |
| **Arrow keys** | Move the cursor |
| **`Home` / `End`** | Move to the start / end of the line |
| **`Ctrl+S`** | Save the current file (prompts for a name when new) |
| **`Ctrl+Q`** | Quit; confirms if there are unsaved changes |

Additional behavior:

- Line numbers are shown in a gutter; long lines scroll horizontally and tabs expand to 4 spaces.
- UTF-8 text (e.g. `café`, CJK) is decoded, edited, and rendered as whole codepoints.
- C++ source is syntax-highlighted automatically (keywords, types, strings, numbers, preprocessor directives, comments, and function calls).
- The status bar shows the live session timer ("time wasted coding") and the machine's local IPv4 address on the right; it refreshes once per second without flicker.
- Save failures and actions are reported in the status bar.

Usage: `pane [path\to\file]` from any directory — an existing file is loaded, and `Ctrl+S` writes it back (creating it if it did not exist).

---

## Roadmap

- [x] **Milestone 1:** RAII `TerminalSession`, Win32 Raw Mode, Alternate Screen Buffer, and static cross-compilation
- [x] **Milestone 2:** `InputDecoder` for arrow keys/shortcuts + `GapBuffer` text engine + basic file loading/saving (`Ctrl+S`, `Ctrl+Q`)
- [x] **Syntax highlighting:** Kilo-inspired per-line C++ tokenizer with ANSI RGB colors
- [x] **UX hardening:** Save-As, unsaved-change confirmation, line numbers, horizontal scroll, tab expansion, UTF-8 support
- [x] **Live status readout:** session coding timer + local IPv4 address, refreshed by a timed input read
- [ ] **Milestone 3:** Flicker-free `ScreenRenderer`, scrolling viewport, and status bar polish
- [ ] **Milestone 4:** Search (`Ctrl+F`) and undo/redo history
