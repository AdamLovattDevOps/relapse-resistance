# Host-native build: SteamOS ships libSDL2.so but no headers, so they are
# vendored under vendor/SDL2. Falls back to pkg-config when it is available.
CXX      ?= g++
CXXFLAGS ?= -O2 -std=c++17 -Wall -Wextra -Wno-unused-parameter
SDL_CFLAGS := $(shell pkg-config --cflags sdl2 2>/dev/null || echo -Ivendor)
SDL_LIBS   := $(shell pkg-config --libs sdl2 2>/dev/null || echo -lSDL2)
HEADERS := $(wildcard src/*.h)

relapse: src/main.cpp $(HEADERS)
	$(CXX) $(CXXFLAGS) $(SDL_CFLAGS) -o $@ $< $(SDL_LIBS) -lGL -lm

clean:
	rm -f relapse

# --- cross-compiled Windows build -------------------------------------------
WINSDL := vendor/win/SDL2-2.30.9/x86_64-w64-mingw32
WINCXX := x86_64-w64-mingw32-g++

windows: relapse.exe

# Fully static: one self-contained .exe, no SDL2.dll or mingw runtime DLLs
# alongside it. Console subsystem so the log is visible when run from a shell.
relapse.exe: src/main.cpp $(HEADERS)
	$(WINCXX) $(CXXFLAGS) -I$(WINSDL)/include -o $@ $< \
	    -L$(WINSDL)/lib -static -static-libgcc -static-libstdc++ \
	    -lmingw32 -lSDL2main $(WINSDL)/lib/libSDL2.a -lopengl32 \
	    -lm -lkernel32 -luser32 -lgdi32 -lwinmm -limm32 -lole32 -loleaut32 \
	    -lversion -luuid -ladvapi32 -lsetupapi -lshell32 -ldinput8
