# 构建 / 测试 / 跑示例
CC     ?= cc
CFLAGS ?= -std=c23 -O2 -Wall -Wextra
SRC    := src/claspc.c
BIN    := clasp.exe

all: $(BIN)

$(BIN): $(SRC)
	$(CC) $(CFLAGS) -o $(BIN) $(SRC)

test: $(BIN)
	pwsh -NoProfile -File tests/run.ps1

demo: $(BIN)
	pwsh -NoProfile -File demo.ps1

clean:
	rm -f $(BIN) *.ll *.i *.obj examples/*.exe examples/*.ll

.PHONY: all test demo clean