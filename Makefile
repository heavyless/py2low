CXX := g++
CXXFLAGS := -std=c++17 -Os -s -fno-rtti -fno-exceptions -ffunction-sections -fdata-sections -Wall -Wextra
LDFLAGS := -Wl,--gc-sections
SRCS := src/lexer.cpp src/parser.cpp src/sema.cpp src/emit_c.cpp src/emit_cpp.cpp src/emit_asm.cpp src/main.cpp

ifeq ($(OS),Windows_NT)
	BIN := py2low.exe
	LDFLAGS += -static
else
	BIN := py2low
endif

all: $(BIN)

$(BIN): $(SRCS)
	$(CXX) $(CXXFLAGS) $(SRCS) -o $(BIN) $(LDFLAGS)

clean:
	rm -f py2low py2low.exe
