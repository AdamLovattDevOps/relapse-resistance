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
