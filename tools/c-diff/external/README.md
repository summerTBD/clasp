# 外部 C 测试集

## c-testsuite

来源：<https://github.com/c-testsuite/c-testsuite>

本目录不提交整个上游仓库。已将 `tests/single-exec/00001.c`–`00009.c` 的 9 个
基础测试移植为 `cases/ctest_00001`–`ctest_00009`：

- C 侧保留原始程序（加注释标明来源），用 clang C99 编译；
- clasp 侧按 clasp 语法等价改写；
- 运行 `tools/c-diff/run.ps1` 会同时比较退出码和 stdout。

上游大量测试使用 VLA、位域、goto、字符串数组初始化等 clasp 明确不支持或语义
不同的特性；后续应按 README 的分类筛选，不能直接把整个上游算作 clasp 失败。

## Csmith

**本机确认：没有安装 Csmith。**

`Get-Command csmith` 无结果；本机 PATH 上的 `ctest.exe` 是 CMake 的 CTest，
不是 c-testsuite，也不能生成 C 程序。

另外，Csmith 生成的是 C 源文件，而 clasp 不接受 C 语法；直接把 Csmith 输出
交给 clasp 编译需要额外的 **C → clasp 源码翻译层**（或给 clasp 增加 C 前端）。
因此当前没有伪造“Csmith 差分脚本”的运行结果。可复现路径是：

1. 安装 Csmith 和 C 编译器；
2. 对 Csmith 输出做过滤，只保留 clasp 子集；
3. 通过 C → clasp 翻译层生成 `main.clsp`；
4. 再复用 `tools/c-diff/run.ps1` 的比较逻辑。

在翻译层存在前，Csmith 只能作为 C oracle 生成器，不能自动驱动 clasp 差分。
