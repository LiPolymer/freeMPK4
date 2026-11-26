# MPK mini IV 固件 UI 预览工具

在主机端直接编译固件显示源码（`src/firmware/` 与 `lib/mpk4-bsp/src/display.cpp`），通过 `capture.cpp` 注入面板输入与模拟 USB MIDI 消息，触发真实的 `Controller::view()`、`drawPanel()` 与 `Display::Canvas` 生成帧缓冲，导出 **8 组、122 张** 160×80 屏幕画面总览图及单张 PNG，无需连接实体硬件。

## 运行方法

需要 Python 3、Pillow 与支持 C++17 的编译器（默认为环境变量 `CXX` 或 `g++`，Windows 可使用 MSYS2 UCRT64 / MinGW `g++`，也可通过 `--cxx clang++` 指定 Clang）。在仓库根目录执行：

```sh
python -m pip install -r tools/ui-preview/requirements.txt
python tools/ui-preview/preview.py . -o panel-preview.png --frames panel-frames
```

常用参数：

- `-o, --output PATH`：总览拼图输出路径（默认 `MPK-mini-IV-UI-preview.png`，2 倍最近邻放大，每行 3 列）
- `--frames DIR`：同时将每张 160×80 原始尺寸单帧保存为 PNG 到指定目录
- `--group NAME`：仅导出指定分组（可重复传参），例如：
  ```sh
  python tools/ui-preview/preview.py . --group home --group hosts -o panel-controls.png
  ```
- `--cxx COMPILER`：指定主机 C++17 编译器可执行文件

## 分组覆盖（8 组共 122 帧）

| 分组 | 帧数 | 覆盖画面 |
| --- | ---: | --- |
| `home` | 20 | DAW / Plugin / NKS / User 本地主页、内外时钟、长标题滚屏、Pitch / Modulation 浮层、旋钮绝对/相对反馈、Pad Note/CC/PC 反馈、3 秒超时消隐 |
| `programs` | 10 | `Load Program`、`Save To`、写保护提示（2 s 后退回）、保存等待与完成、`Program Edit` 入口与保护提示 |
| `global` | 18 | `Global` 全部 14 个字段，以及 `MidiCh`、`Tempo`、`KnobM`、`DINsrc` 编辑态 |
| `arp` | 18 | `Arp Setup` 全部 13 个字段、`MODE`/`SWING`/`Clock`/`GATE` 编辑态及外部时钟切换结果 |
| `performance` | 18 | `Note Repeat`（2 字段 + `DIV` 编辑）、`Chord Setup`（6 字段 + `Type`/`Inv` 编辑）、`Scale Setup`（4 字段 + `Key`/`Scale` 编辑与 `Non-S [Trans]`） |
| `pattern` | 12 | `Pattern Edit` 全部 7 个字段、`View`/`Length`/`Patt#`/`Save?` 编辑态与 `Save? [Yes]` |
| `editors` | 16 | `Pad Edit`（6 字段 + `Note#`/`On C` 编辑、Bank B 选目标）与 `Knob Edit`（4 字段 + `CC#`/`Mode` 编辑、编辑态切旋钮保留焦点） |
| `hosts` | 10 | DAW 三行与参数弹窗（3 s 超时）及释放、SIC 多字体行与旋钮后画面、NKS 混合字号与底部清行（`0x15`） |

## 扩展场景

在 [capture.cpp](capture.cpp) 的对应分组中追加模拟输入与 `group.shot()`（或通过 `group.menu()` 自动遍历菜单字段并截取指定编辑态），文件标识符与图注由 `capture.cpp` 输出并由 [preview.py](preview.py) 自动汇总排版。`examples/` 目录下存有历史阶段的总览样例图（`r21-overview.png`、`r23-overview.png`）。

> 预览结果反映固件帧缓冲的 RGB565 输出；宿主侧文本与状态由测试桩构造，实际 DAW / 插件联机文字及物理 LCD 刷新观感仍需上板确认。
