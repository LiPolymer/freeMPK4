# MPK mini IV 固件 UI 预览工具

直接在电脑上编译固件的 C++ 显示代码，模拟面板按键和编码器输入，从实际绘制函数导出画面。默认生成 12 宫格预览，也可以输出逐张 160×80 PNG，方便比较不同版本。

## 运行

需要 Python 3、Pillow 和支持 C++17 的电脑端编译器。Windows 可用 MSYS2 UCRT64 的 `g++`，确保能在当前终端找到。已有 Clang 时可传入 `--cxx clang++`。输入目录是解压后的复刻固件源码根目录，里面有 `src/stock` 和 `include`。整个过程可在无设备的环境运行。

```sh
python -m pip install -r requirements.txt
python preview.py "../mpk4-v143-r21" --output "r21-preview.png" --frames "r21-frames"
```

`--frames` 可省略。也可以分别把 r20 和 r21 的源码目录传给脚本，指定不同输出文件。

## 添加画面

在 `capture.cpp` 的 `capture()` 追加面板操作和 `snapshot()`，然后在 `preview.py` 的 `SCREENS` 添加对应的文件名和标题。截图逻辑共用固件的 `Controller`、`drawPanel()` 和 `Display::Canvas`，由电脑端帧缓冲接住像素。拼图做 2 倍最近邻放大，单图保留原始尺寸。拼图标题使用本机 DejaVu Sans，可用时与交付的 r21 预览一致。

预览反映固件帧缓冲里的 RGB565 画面。实际 LCD 的亮度、对比度和刷新效果需要上板检查。
