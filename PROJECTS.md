# clasp 相关项目标注

最后重编/验证：2026-12-18

| 标注 | 项目 | 位置 | 检查重点 | 重编/验证 |
| --- | --- | --- | --- | --- |
| **C ABI（raylib）检查** | Snake | `D:\_project\snake` | 真实 raylib 项目；`Color` C struct 按值传参/返回，帧循环与 `Snake.draw` 的栈 alloca；C ABI 与文本/API 后端 | 文本 `snake.exe`、API `snake_api.exe` 都已重编；交互式游戏，未自动跑完整一局 |
| 编译器本体 / 标准库 / 回归 | clasp | `D:\_project\ClaspLanguage\clasp` | 文本与 CIR+API 后端；标准库；CIR verifier；C ABI/Unicode 回归 | 文本 80/80、API 80/80、负向各 45/45；`make` / `cmake --build` |
| 真实应用（TUI/Unicode/Lua） | Easedit | `D:\_project\ClaspLanguage\Easedit` | 真实编辑器；TUI、Unicode 宽度、grapheme、Win32 终端、Lua 5.5 插件、命令补全/历史 | 文本/API 各 28/28；vendor 已同步 |
| JSON 解析/校验/查询 | jsonq | `D:\_project\jsonq` | JSON parser、转义/UTF-8、对象/数组、路径查询、文件 IO | 文本/API 各 24 条断言通过；`run.ps1` |
| 行级 diff + patch | linediff | `D:\_project\linediff` | LCS 行级 diff、hunk 解析、patch 校验/应用、动态数组 | 文本/API 各 4 条断言通过；`run.ps1` |
| 词频 + 过滤回调 | wordfreq | `D:\_project\wordfreq` | 函数指针过滤回调、字符串、词频计数与排序 | 文本/API 各 6 条断言通过；`run.ps1` |
| 中型真实项目（首个切片） | BongoCat / core/shortcut | `D:\_project\ClaspLanguage\BongoCat\shortcut` | 从 BongoCat 原 C 核心移植的快捷键状态机；SDL/OpenGL/Live2D 暂不搬 | 文本/API 各 16 条 shortcut 断言通过；原项目基线构建受依赖下载阻塞 |
| 中型真实项目（第 2 切片） | BongoCat / core/input_state | `D:\_project\ClaspLanguage\BongoCat\input_state` | 显式原子队列、恢复队列、修饰键、鼠标、自动释放；C11 `_Atomic` 改 clasp atomic | 文本/API 各 622 条断言通过；暴露并修复 API 64 位原子 load/store 对齐 bug |
| C ABI 专项检查 | clasp_abi_check | `D:\_project\ClaspLanguage\clasp_abi_check` | 结构体大小/布局、按值传参/返回、C 回调、反向调用、符号命名 | `run.ps1`：文本+API 都 PASS |
| 泛型 / 接口 / ABI 检查 | clasp_generic_check | `D:\_project\ClaspLanguage\clasp_generic_check` | 泛型单态化、约束、namespace、接口/回调与 C ABI 组合 | `run.ps1`：文本+API 都 PASS |
| C ABI（miniaudio）检查 | examples/player | `D:\_project\ClaspLanguage\clasp\examples\player` | miniaudio 外部库；`ClaspMaOptions` 按值 C ABI；文本/API 链接 | 文本 `work\player.exe`、API `work\player_api.exe` 都已重编 |
| 旧交互式示例 | examples/editor | `D:\_project\ClaspLanguage\clasp\examples\editor` | 旧的行编辑器示例（不是当前 Easedit）；文本/API 编译 | 已重编 `examples\editor.exe`、`work\editor_api.exe`；不自动运行 |
| 语言特性示例 | examples/counter | `D:\_project\ClaspLanguage\clasp\examples\counter` | class、方法与全局状态 | `demo.ps1` 已重跑 |
| 接口/vtable 示例 | examples/iface、examples/shapes | `D:\_project\ClaspLanguage\clasp\examples` | 接口约束与动态分派 | `demo.ps1` 已重跑 |
| 包/模块示例 | examples/hello、hello_pkg、modules、inc | `D:\_project\ClaspLanguage\clasp\examples` | 包导入、跨文件可见性、namespace | `demo.ps1` 已重跑 |
| 文件 IO/循环示例 | examples/wc | `D:\_project\ClaspLanguage\clasp\examples\wc` | 文件读取、循环、字节/行数统计 | `demo.ps1` 已重跑 |
| WIP，不属于通过项目 | _forth | `D:\_project\_forth` | 早期 Forth 尝试；仍是旧语法 | 用当前编译器试编失败：`main.clsp:3: expected ';', got 'extern'`；未纳入通过清单 |

## 测试标注（clasp/tests）

- `tests/vec`：泛型 `Vec<T>`；包含 15000 次 `Vec<Big>.push`（大聚合体循环按值传参的
  alloca-in-loop 回归）。
- `tests/tui`：TUI Screen；包含 46×158 / 30×120 终端尺寸切换回归（F11 栈溢出路径）。
- `tests/atomic`、`tests/volatile`、`tests/union`、`tests/packalign`：原子操作、volatile
  访问、union/打包/对齐与 C ABI。
- `tests/grapheme`、`tests/rune`：grapheme cluster、UTF-8/rune。
- `tests/boolsem`、`tests/cabi`：条件语义、C ABI。

## 通用重编命令

```powershell
cd D:\_project\ClaspLanguage\clasp
make
cmake --build work\api-build\build-clang
pwsh tests\run.ps1
pwsh tools\cir-status.ps1 -Run
pwsh tests\run-negative.ps1 -Backend text
pwsh tests\run-negative.ps1 -Backend api

cd D:\_project\ClaspLanguage\Easedit
pwsh .\build.ps1
pwsh .\build.ps1 -Backend api -Out .\work\easedit_api.exe
pwsh .\tests\run.ps1
pwsh .\tests\run.ps1 -Exe .\work\easedit_api.exe

cd D:\_project\snake
pwsh .\clasp\build.ps1    # 会编译后直接启动游戏
```
