# pane

<p align="center"><img src="assets/logo.png" alt="pane logo" width="420"></p>

A minimalist terminal text editor for Windows built in modern C++20 with no runtime DLL dependencies.

> **Project Status:** **Milestones 1–9 complete** — Raw VT escape sequences become typed key events, text lives in a gap buffer, files open/edit/save (`Ctrl+S` / `Ctrl+Q`), C++ is syntax-highlighted with ANSI RGB colors, and the editor has a diff-based flicker-free renderer, a scrolling viewport with page keys, search with match highlighting (`Ctrl+F`, `F3` / `Shift+F3`), undo/redo (`Ctrl+Z` / `Ctrl+Y`), selection with clipboard copy/cut/paste, go-to-line (`Ctrl+G`), web search in the default browser (`F10`), atomic saves that preserve CRLF/LF/CR line endings, a live status bar with CPU/GPU temperatures, elapsed coding time, local IPv4 address, and current outdoor weather, an `F9` weather dashboard with hourly forecast and air quality, and a full headless CLI for reading, searching, listing, writing, replacing, tailing, watching, weather, and network info.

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
4. **`ScreenRenderer` (Diff-Based ANSI Framebuffer)** *(Implemented)*
   - Composes the viewport, gutter, and status bar into styled rows, then repaints only the rows that changed since the previous frame. The whole frame is flushed in a single `WriteConsoleA`, so typing and the ticking clock no longer cause full-screen flicker.
5. **`SyntaxHighlighter` (Stateless C++ Tokenizer)** *(Implemented)*
   - Lightweight per-line lexer (inspired by `antirez/kilo`) highlighting C++ keywords, types, string/char literals, numbers, preprocessor directives, comments, and function calls using ANSI 24-bit RGB colors. Block-comment state is carried line-to-line by a single boolean.
6. **`NetworkInfo` (Local Address Lookup)** *(Implemented)*
   - Uses `GetAdaptersAddresses` to find the primary active, non-loopback IPv4 address shown in the status bar. No Winsock initialization or external dependency is required.
7. **`UndoHistory` + `Search` (Editing Services)** *(Implemented)*
   - Snapshot undo/redo with per-run grouping (a burst of typing undoes as one step), plus wrap-around search that reuses the previous query.
8. **`FileIO` + `LineEndings` (Safe Persistence)** *(Implemented)*
   - Loads normalize CRLF/CR to LF internally; saves are atomic (temp file + `MoveFileEx`) and re-serialize to the original CRLF/LF/CR convention.
9. **`Clipboard` (Selection Copy/Paste)** *(Implemented)*
   - Selection-aware copy/cut/paste through the Win32 clipboard (`CF_UNICODETEXT`, with an ANSI fallback), UTF-8 in both directions.
10. **`WebSearch` (Search in Browser)** *(Implemented)*
    - `F10` prompts for a query (prefilled from the selection), percent-encodes it, and opens the system default browser via `ShellExecute` — handy for looking things up without leaving the terminal.
11. **`SystemTemps` (Hardware Temperatures)** *(Implemented)*
    - A background thread refreshes once per second. CPU temperature is read from Intel DTS MSRs (`0x1A2` TjMax, `0x1B1` package, `0x19C` core) through the signed, HVCI-compatible [PawnIO](https://github.com/namazso/PawnIO) driver. Because PawnIO is Administrator-only, a normal `pane.exe` launches a short-lived elevated helper (`pane.exe --temps-helper <pid>`) once per session; the helper installs the bundled driver on first use, publishes readings over shared memory, and exits with the editor. The PDH thermal-zone counter and WMI remain as fallbacks for machines without PawnIO. GPU uses NVML directly when available, with `nvidia-smi` fallback. Shows `CPU nC  GPU nC` in the status bar and never blocks typing or quitting.
12. **`Weather` (Outdoor Conditions)** *(Implemented)*
    - A background thread resolves an approximate location from the public IP (`ipwho.is`, with `ipapi.co` as fallback), then queries [Open-Meteo](https://open-meteo.com/) for current conditions, hourly temperature/precipitation/condition, sunrise/sunset, and European AQI + PM2.5. Shows `WX nC CLEAR/CLOUD/RAIN/SNOW/...` in the status bar; `F9` opens a dashboard with the full forecast. Refreshes every 10 minutes, retries failures after 2 minutes, and never blocks the editor. No API key or configuration is required.
13. **`CLI` (Headless Commands)** *(Implemented)*
    - `pane <command>` bypasses the TUI for scripts, pipes, and AI agents. Commands cover reading files/stdin, searching, directory listing/tree views, atomic writes/appends/replacements, tail/follow, file-change watching, file metadata, weather, the local IP, and schema discovery. `--json` outputs a stable envelope (`ok`, `schema_version`, `data` or `error`) with deterministic exit codes (`0` success, `1` no result/runtime failure, `2` usage error). WSL paths are translated for the Windows executable. `pane [file]` still opens the editor.

---

## Project Structure

```text
pane/
├── assets/
│   └── logo.png              # Project logo
├── include/
│   ├── TerminalSession.hpp   # RAII Win32 console mode & I/O interface
│   ├── KeyEvent.hpp          # Strongly-typed key event model
│   ├── InputDecoder.hpp      # VT escape-sequence → KeyEvent parser
│   ├── GapBuffer.hpp         # Text storage engine interface
│   ├── SyntaxHighlighter.hpp # C++ tokenizer interface
│   ├── ScreenRenderer.hpp    # Diff-based, single-flush renderer
│   ├── UndoHistory.hpp       # Snapshot undo/redo stacks
│   ├── Search.hpp            # Wrap-around search helper
│   ├── FileIO.hpp            # Load + atomic save interface
│   ├── LineEndings.hpp       # CRLF/LF/CR detect, normalize, serialize
│   ├── Clipboard.hpp         # Win32 clipboard UTF-8 bridge
│   ├── WebSearch.hpp         # Query encoding + default-browser launch
│   ├── SystemTemps.hpp       # Background CPU/GPU temperature monitor
│   ├── PawnIO.hpp            # PawnIO device/module/MSR client
│   ├── TempHelper.hpp        # Elevated helper + shared-memory temp client
│   ├── Weather.hpp           # Background outdoor weather monitor
│   ├── Cli.hpp               # Headless command entry point
│   ├── NetworkInfo.hpp       # Local IPv4 address lookup
│   └── Utf8.hpp              # UTF-8 encode/decode/width helpers
├── src/
│   ├── TerminalSession.cpp   # Raw mode, alternate buffer, and window sizing
│   ├── InputDecoder.cpp      # VT escape-sequence + UTF-8 decoding
│   ├── GapBuffer.cpp         # Gap-buffer insert/delete/cursor operations
│   ├── SyntaxHighlighter.cpp # Per-line C++ tokenizer + ANSI RGB colors
│   ├── ScreenRenderer.cpp    # Row-diff rendering + cursor placement
│   ├── FileIO.cpp            # Normalized load + temp-file atomic save
│   ├── Clipboard.cpp         # CF_UNICODETEXT read/write helpers
│   ├── WebSearch.cpp         # ShellExecute search in default browser
│   ├── SystemTemps.cpp       # PDH/NVML samplers + helper-backed CPU temp
│   ├── PawnIO.cpp            # Device open, module load, MSR read IOCTLs
│   ├── TempHelper.cpp        # Elevated MSR reader + shared-memory client
│   ├── Weather.cpp           # WinHTTP geolocation + Open-Meteo forecast
│   ├── Cli.cpp               # read/search/list/tree/write/replace/tail/watch + JSON
│   ├── NetworkInfo.cpp       # GetAdaptersAddresses IPv4 discovery
│   └── main.cpp              # Editing loop, prompts, search, undo, rendering
├── resources/                # pane.rc + multi-size pane.ico (exe icon)
├── third_party/pawnio/       # Bundled PawnIOSetup.exe + IntelMSR.bin + notices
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

This copies `pane.exe`, `IntelMSR.bin`, and `PawnIOSetup.exe` into `%LOCALAPPDATA%\Microsoft\WindowsApps`, which is already on your PATH. Open a new terminal and `pane` works from **any** directory:

```bat
cd C:\some\project
pane main.py
```

Prefer a prebuilt binary? Download the release archive (it includes `pane.exe`, `install.ps1`, and the `third_party\pawnio` files), extract it, and run the installer there.

If `main.py` exists it opens it; if not, you get an empty buffer and `Ctrl+S` creates the file in the current directory. Editing never requires admin rights. On each launch pane asks for elevation once for its temperature helper; the first approval also installs PawnIO. Decline and CPU still falls back to the Windows thermal-zone counter (`--` if none). All PawnIO components are listed in [third_party/pawnio/NOTICE.md](third_party/pawnio/NOTICE.md).

---

## Command-line mode (scripts + AI agents)

`pane [file]` still opens the interactive editor. If the first argument is a command, pane runs headlessly instead:

```bat
pane help
pane read notes.txt
pane read notes.txt --lines 20:40 --number
pane read - < input.txt
pane search TODO . --json
pane list logs --long
pane tree src --depth 2
pane write notes.txt --text "hello"
echo hello | pane append notes.txt --stdin
pane replace notes.txt --find old --with new --all
pane tail app.log -n 50 --follow
pane watch config.ini --once --json
pane info data.csv --json
pane weather --json
pane ip --json
pane schema
```

`read` supports `-` for stdin, `--number`, `--lines START:END`, and `--json`. `search` walks directories recursively unless given files, skips `.git`, large files, and binaries, and supports `-i`/`--ignore-case`, `--files`, and `--json`. `write`/`append` accept `--text` or `--stdin`, preserve line endings with `--eol auto|lf|crlf|cr`, and save atomically. `replace` does literal replacement with `--all` and `--dry-run`. `tail` supports `-n` and `--follow`; `watch` waits for a change with `--once` or streams NDJSON events with `--interval`. `weather --json` includes current conditions, air quality, and the next 12 hours.

JSON uses a stable envelope: success is `{"ok":true,"schema_version":1,"data":{...}}`, failure is `{"ok":false,"schema_version":1,"error":{"code":"...","message":"..."}}`. `pane schema` / `pane --schema-version` reports the schema. Streaming `tail --follow --json` and `watch --json` emit one JSON object per line (NDJSON). Exit codes are `0` on success, `1` for no matches or runtime failure, and `2` for usage errors.

WSL paths are translated automatically: `/mnt/c/...` becomes `C:\...`, and other absolute paths use `\\wsl.localhost\<distro>\...` when available.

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
This produces a standalone `pane.exe` with static standard libraries (`-static -static-libgcc -static-libstdc++`) so it has no runtime DLL dependencies. Keep `IntelMSR.bin` and `PawnIOSetup.exe` from `third_party/pawnio/` next to the executable if you want real CPU temperature; `make install` and `make deploy` copy them automatically.

### Install to PATH (WindowsApps)
```bash
make install
```
*(Or manually copy `pane.exe` via `/mnt/c/Users/<YourUsername>/Desktop/`.)*

---

## Controls

| Key | Action |
| :--- | :--- |
| **Printable keys** | Insert text at the cursor |
| **Enter / Tab** | Insert a newline / tab |
| **Backspace / Delete** | Delete before / after the cursor |
| **Arrow keys** | Move the cursor |
| **`Shift` + movement** | Extend the selection |
| **`Home` / `End`** | Move to the start / end of the line |
| **`PageUp` / `PageDown`** | Scroll the viewport by a page |
| **`Ctrl+A`** | Select all |
| **`Ctrl+C` / `Ctrl+X`** | Copy / cut the selection |
| **`Ctrl+V`** | Paste from the clipboard |
| **`Ctrl+F`** | Find; reuses the previous query and highlights matches |
| **`F3` / `Shift+F3`** | Find next / previous |
| **`Ctrl+G`** | Go to a line number |
| **`F9`** | Open the weather dashboard; press any key to close |
| **`F10`** | Search the web for a query (or the selection) in your default browser |
| **`Ctrl+Z` / `Ctrl+Y`** | Undo / redo (typing bursts group into one step) |
| **`Ctrl+S`** | Save the current file (prompts for a name when new) |
| **`Ctrl+Q`** | Quit; confirms if there are unsaved changes |

Additional behavior:

- Line numbers are shown in a gutter; long lines scroll horizontally, tabs expand to 4 spaces, and the viewport keeps a small scroll margin around the cursor.
- UTF-8 text (e.g. `café`, CJK) is decoded, edited, and rendered as whole codepoints.
- C++ source is syntax-highlighted automatically (keywords, types, strings, numbers, preprocessor directives, comments, and function calls).
- The status bar shows the live session timer ("time wasted coding"), CPU/GPU temperatures in Celsius, outdoor weather, and the machine's local IPv4 address on the right; it refreshes without flicker.
- Temperatures are best-effort: CPU prefers PawnIO DTS MSRs via a one-time elevated helper (with the Windows thermal-zone counter and WMI as fallbacks), GPU uses NVML or `nvidia-smi`. Missing sensors simply show `--`; sampling runs on a background thread and never blocks the editor.
- Weather is best-effort and keyless: pane sends your public IP to `ipwho.is` (or `ipapi.co`) for an approximate location, then asks Open-Meteo for current conditions, the next 12 hours, sunrise/sunset, and air quality. Results refresh every 10 minutes; `WX --` means unavailable. No coordinates or queries are stored locally.
- Rendering is row-diffed: only changed lines are repainted, so the per-second clock update does not flicker.
- Save, search, undo/redo, deletion, and clipboard results are reported in the status bar.
- Saves are atomic (write to `.panetmp`, then replace) and preserve the file's original line endings; the current convention (`CRLF`/`LF`/`CR`) is shown in the status bar.
- Search matches in the visible viewport are highlighted, and selections invert to a blue background.

Usage: `pane [path\to\file]` from any directory — an existing file is loaded, and `Ctrl+S` writes it back (creating it if it did not exist).

### Status bar at a glance

| Element | Meaning |
| :--- | :--- |
| `filename *` | Current file; the `*` marks unsaved changes |
| `Ln x, Col y` | 1-based cursor line and display column |
| `Sel` | Shown while a selection is active |
| `CRLF` / `LF` / `CR` | Line-ending convention that will be used on save |
| `CPU nC` / `GPU nC` | Current temperatures in Celsius (`--` when unavailable) |
| `WX nC COND` | Current outdoor temperature + condition (`WX --` when unavailable) |
| `TIME hh:mm:ss` | Elapsed editing time this session |
| `IP a.b.c.d` | Machine's primary local IPv4 address |

---

## Roadmap

- [x] **Milestone 1:** RAII `TerminalSession`, Win32 Raw Mode, Alternate Screen Buffer, and static cross-compilation
- [x] **Milestone 2:** `InputDecoder` for arrow keys/shortcuts + `GapBuffer` text engine + basic file loading/saving (`Ctrl+S`, `Ctrl+Q`)
- [x] **Syntax highlighting:** Kilo-inspired per-line C++ tokenizer with ANSI RGB colors
- [x] **UX hardening:** Save-As, unsaved-change confirmation, line numbers, horizontal scroll, tab expansion, UTF-8 support
- [x] **Live status readout:** session coding timer + local IPv4 address, refreshed by a timed input read
- [x] **Milestone 3:** Diff-based flicker-free `ScreenRenderer`, scrolling viewport with page keys, and status bar polish
- [x] **Milestone 4:** Search (`Ctrl+F`) and snapshot undo/redo history (`Ctrl+Z` / `Ctrl+Y`)
- [x] **Milestone 5:** Selection + clipboard (`Shift` movement, `Ctrl+A/C/X/V`), atomic saves with CRLF/LF/CR preservation, find-next/highlight (`F3` / `Shift+F3`), and go-to-line (`Ctrl+G`)
- [x] **Milestone 6:** Web search from the editor (`F10`): prompt for a query (prefilled from the selection) and open the default browser
- [x] **Milestone 7:** Live CPU/GPU temperatures in the status bar via a non-blocking background monitor
- [x] **Milestone 8:** Live outdoor weather in the status bar, plus an `F9` dashboard with hourly forecast, sunrise/sunset, and air quality
- [x] **Milestone 9:** Full headless CLI (`read`, `search`, `list`, `tree`, `write`, `append`, `replace`, `tail`, `watch`, `info`, `weather`, `ip`) with a stable JSON schema for scripts and AI agents

### Planned / ideas

- [ ] Replace (`Ctrl+H`) with replace-one / replace-all and a match count
- [ ] Line operations: duplicate (`Ctrl+D`), move up/down (`Alt+↑/↓`), delete line (`Ctrl+K`), toggle comment (`Ctrl+/`)
- [ ] Word-wise motion (`Ctrl+←/→`, `Ctrl+Backspace/Delete`) and select word/line
- [ ] Open (`Ctrl+O`), new (`Ctrl+N`), and reload from disk (`F5`); warn on external changes
- [ ] Auto-indent on Enter and auto-close brackets/quotes
- [ ] Mouse support: click to place cursor, drag-select, wheel scroll
- [ ] `F1` help overlay listing shortcuts
- [ ] `.panerc` settings (tab width, theme, status-bar toggle)
- [ ] Per-extension syntax highlighting (Python, JS/TS, JSON, Markdown, …)
- [ ] GitHub Actions cross-build/test and automated release packaging
- [ ] Optional autosave and crash recovery buffer
