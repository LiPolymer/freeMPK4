# MPK mini IV 固件 UI 预览工具

直接在电脑上编译固件的 C++ 显示代码，通过面板输入和模拟 USB MIDI 消息触发实际绘制函数。用 r23 可导出 **8 组、122 张**画面，覆盖当前控制器定义的 16 种页面状态。默认输出分组总览，也可以导出逐张 160×80 PNG。r20 到 r22 可导出 117 张。

## 运行

需要 Python 3、Pillow 和支持 C++17 的电脑端编译器。Windows 可用 MSYS2 UCRT64 的 `g++`，确保能在当前终端找到。已有 Clang 时可传入 `--cxx clang++`。输入目录是包含 `src/stock` 和 `include` 的复刻固件源码根目录。整个过程可在无设备的环境运行。

```sh
python -m pip install -r tools/ui-preview/requirements.txt
python tools/ui-preview/preview.py . --output "panel-preview.png" --frames "panel-frames"
python tools/ui-preview/preview.py . --group home --group hosts -o "panel-controls.png"
```

在仓库根目录运行以上命令。`--group` 可重复使用，省略时导出全部画面。`--frames` 把单图按场景名输出到指定目录。比较两版时，分别以同样的组参数运行，给各版指定不同的输出路径。

| 分组 | 覆盖 |
| --- | --- |
| `home` | DAW／Plugin／User／NKS 的板载主页、内外时钟、预设长标题、Pitch／Modulation、旋钮绝对及相对反馈、Pad Note／CC／PC、弹窗消失 |
| `programs` | Load、Save To、Program Edit 入口、保存等待、成功和写保护提示 |
| `global` | Global 全部字段与代表性编辑态 |
| `arp` | Arp Setup 全部字段、代表性编辑态和外部时钟选择 |
| `performance` | Note Repeat、Chord、Scale 的全部字段与代表性编辑态，包括 `Non-S` 选中 `Trans` |
| `pattern` | Pattern Edit 全部字段、槽选择与保存确认 |
| `editors` | Pad／Knob Edit 全部字段、Pad Bank B、编辑态切换旋钮目标 |
| `hosts` | DAW／SIC／NKS 基础画面、旋钮转动后的画面、DAW 弹窗与释放、NKS 小字行清除 |

## 添加画面

在 `capture.cpp` 对应组追加面板操作和 `group.shot()`。单图文件名和说明在这里一起定义，Python 自动读取。菜单用 `group.menu()` 遍历所有字段，指定需要抓取的编辑态。截图共用固件的 `Controller`、`drawPanel()` 和 `Display::Canvas`，拼图采用 2 倍最近邻放大，单图保留原始尺寸。工具目录的 `examples/` 有 r21 和 r23 的完整总览。

预览反映固件帧缓冲里的 RGB565 画面。宿主文字和状态由脚本模拟，实际 DAW／插件交互及 LCD 刷新观感需上板核对。
