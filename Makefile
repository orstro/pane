CXX = x86_64-w64-mingw32-g++
CXXFLAGS = -std=c++20 -Wall -Wextra -Wpedantic -O2 -pthread -Iinclude
LDFLAGS = -static -static-libgcc -static-libstdc++ -pthread
LIBS = -liphlpapi -lws2_32 -luser32 -lshell32 -lpdh

TARGET = pane.exe
SRCS = src/main.cpp src/TerminalSession.cpp src/InputDecoder.cpp src/GapBuffer.cpp src/SyntaxHighlighter.cpp src/NetworkInfo.cpp src/ScreenRenderer.cpp src/FileIO.cpp src/Clipboard.cpp src/WebSearch.cpp src/SystemTemps.cpp
HEADERS = include/TerminalSession.hpp include/InputDecoder.hpp include/KeyEvent.hpp include/GapBuffer.hpp include/SyntaxHighlighter.hpp include/Utf8.hpp include/NetworkInfo.hpp include/ScreenRenderer.hpp include/Search.hpp include/UndoHistory.hpp include/FileIO.hpp include/LineEndings.hpp include/Clipboard.hpp include/WebSearch.hpp include/SystemTemps.hpp

WINUSER ?= $(shell cmd.exe /c "echo %USERNAME%" 2>/dev/null | tr -d '\r')
DESKTOP ?= /mnt/c/Users/$(WINUSER)/Desktop
WINDOWSAPPS ?= /mnt/c/Users/$(WINUSER)/AppData/Local/Microsoft/WindowsApps

all: $(TARGET)

$(TARGET): $(SRCS) $(HEADERS)
	$(CXX) $(CXXFLAGS) $(SRCS) -o $(TARGET) $(LDFLAGS) $(LIBS)

deploy: $(TARGET)
	@test -d "$(DESKTOP)" || { echo "Desktop not found: $(DESKTOP) (override with make deploy WINUSER=<name>)"; exit 1; }
	cp $(TARGET) "$(DESKTOP)/$(TARGET)"
	@echo "Deployed to $(DESKTOP)/$(TARGET)"

install: $(TARGET)
	@test -d "$(WINDOWSAPPS)" || { echo "WindowsApps not found: $(WINDOWSAPPS) (override with make install WINUSER=<name>)"; exit 1; }
	cp $(TARGET) "$(WINDOWSAPPS)/$(TARGET)"
	@mkdir -p "$(HOME)/.local/bin"
	@ln -sf "$(WINDOWSAPPS)/$(TARGET)" "$(HOME)/.local/bin/pane"
	@echo "Installed to $(WINDOWSAPPS)/$(TARGET)"
	@echo "Linked $(HOME)/.local/bin/pane"
	@echo "Open a new terminal and run: pane file.py"

clean:
	rm -f $(TARGET)

.PHONY: all deploy install clean
