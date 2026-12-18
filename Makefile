# 仅用于 bootstrap：clasp 编译器本身是 C++/LLVM。
# 普通 clasp 项目请使用 Claspfile + `clasp make`。
SRC    := src/claspc.cpp
FRAG   := $(wildcard src/*.cpp)
BIN    := clasp.exe

all: $(BIN)

# 通过 CMake/Ninja 构建 LLVM API 后端，然后把结果放到仓库根目录。
$(BIN): $(SRC) $(FRAG)
	pwsh -NoProfile -File tools/build.ps1

test: $(BIN)
	pwsh -NoProfile -File tools/check-all.ps1 -NoBuild

check: $(BIN)
	pwsh -NoProfile -File tools/check-all.ps1 -NoBuild

demo: $(BIN)
	pwsh -NoProfile -File demo.ps1

clean:
	rm -f $(BIN) *.ll *.i *.obj examples/*.exe examples/*.ll

.PHONY: all test check demo clean
