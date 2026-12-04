# Makefile - Build the OpenFlights web server on Linux/macOS (and in Docker).
CXX      ?= g++
CXXFLAGS ?= -std=c++17 -O2 -Wall -Wextra -pthread
SRC      := $(wildcard src/*.cpp)
BIN      := openflights

$(BIN): $(SRC) $(wildcard src/*.hpp)
	$(CXX) $(CXXFLAGS) -o $@ $(SRC)

run: $(BIN)
	./$(BIN)

clean:
	rm -f $(BIN)

.PHONY: run clean
