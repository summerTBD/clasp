# 构建 / 测试 / 跑示例
CXX    ?= g++
CXXFLAGS ?= -std=c++20 -O2 -Wall -Wextra -fno-exceptions -fno-rtti
SRC    := src/claspc.cpp
FRAG   := $(wildcard src/0*.cpp)
BIN    := clasp.exe

all: $(BIN)

# 一个翻译单元,七个片段:任何片段变了都要重编
$(BIN): $(SRC) $(FRAG)
	$(CXX) $(CXXFLAGS) -o $(BIN) $(SRC)

test: $(BIN)
	pwsh -NoProfile -File tests/run.ps1
	pwsh -NoProfile -File tests/run-negative.ps1 -Backend text

demo: $(BIN)
	pwsh -NoProfile -File demo.ps1

clean:
	rm -f $(BIN) *.ll *.i *.obj examples/*.exe examples/*.ll

.PHONY: all test demo clean
