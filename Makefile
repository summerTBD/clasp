# 构建 / 测试 / 跑示例
CC     ?= cc
CFLAGS ?= -std=c23 -O2 -Wall -Wextra
SRC    := src/claspc.c
FRAG   := $(wildcard src/0*.c)
BIN    := clasp.exe

all: $(BIN)

# 一个翻译单元,七个片段:任何片段变了都要重编
$(BIN): $(SRC) $(FRAG)
	$(CC) $(CFLAGS) -o $(BIN) $(SRC)

test: $(BIN)
	pwsh -NoProfile -File tests/run.ps1

demo: $(BIN)
	pwsh -NoProfile -File demo.ps1

size:
	@echo "翻译单元: $(shell cat $(SRC) $(FRAG) | wc -l) 行"
	@wc -l $(SRC) $(FRAG)

clean:
	rm -f $(BIN) *.ll *.i *.obj examples/*.exe examples/*.ll

.PHONY: all test demo size clean