# GUI 输入探针

用 raylib 开一个真实窗口，检查 clasp 程序的键鼠事件顺序、失焦释放、鼠标坐标、
滚轮、双击和拖动。默认用文本后端编译。

```powershell
cd D:\_project\ClaspLanguage\clasp\examples\input_probe
pwsh .\run.ps1
```

运行后按窗口里的提示操作，然后关闭窗口（或按 ESC）。`run.ps1` 会把 stdout
保存到 `input_probe.log`。日志标记包括：

- `KEY_DOWN A` / `KEY_UP A`、`KEY_DOWN LCTRL` / `KEY_UP LCTRL`；
- `FOCUS_LOST` / `FOCUS_GAINED`；
- `MOUSE_DOWN LEFT` / `MOUSE_UP LEFT` / `DOUBLE_CLICK LEFT`；
- `MOUSE_WHEEL`、`MOUSE_MOVE`、`CHAR code=...`。

窗口底部有实时 HUD 和说明；按 F12 可让 raylib 保存截图。
