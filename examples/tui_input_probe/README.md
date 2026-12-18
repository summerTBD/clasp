# TUI/Win32 控制台输入探针

用 Win32 `ReadConsoleInputA` 直接读取控制台事件，不依赖 `_getch`，用于验证
std/tui 目前缺少的鼠标/窗口/焦点事件路径。

```powershell
cd D:\_project\ClaspLanguage\clasp\examples\tui_input_probe
pwsh .\run.ps1
```

在控制台里按顺序试：`A`、方向键、左 Ctrl/Shift、鼠标移动、左右中键、滚轮、
双击、改变窗口大小、切走再切回焦点；最后按 `ESC` 结束。`run.ps1` 把输出保存为
`tui_input_probe.log`。

日志标记：`KEY_DOWN/KEY_UP`（含 vk、scan、repeat、char、ctrl）、
`MOUSE_MOVE/MOUSE_DOWN/MOUSE_UP/DOUBLE_CLICK/MOUSE_WHEEL`、`RESIZE`、`FOCUS`。
如果鼠标事件不出现，说明当前控制台没有交付 `ENABLE_MOUSE_INPUT` 记录；这本身
是重要结论。
