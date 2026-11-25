# Akai MPK mini IV C++ BSP

面向 AT32F405RCT7 的 C++17 板级支持包。它复用了 OPEN MPK4 v1.0.0 的开源 C 硬件驱动，提供了 C++ 接口和一份可替换的 PlatformIO 上板示例。公共接口不依赖 ArteryTek 或 TinyUSB 头文件。BSP 使用静态缓冲区，无需在运行中分配堆内存。

## 编译

安装 PlatformIO Core 后，在本目录编译。

```sh
pio run
```

构建输出在 `.pio/build/mpk4/`。`firmware.elf` 用于调试和查看符号，`firmware.bin` 是链接到 `0x0800C000` 的裸应用，`mpk4_app_package.bin` 是刷写脚本接受的应用包。自定义应用可以替换 `examples/bringup.cpp`。如果改了入口文件的位置，在 `platformio.ini` 的 `build_src_filter` 里更换相应条目。

构建使用项目固定的 ArteryTek PlatformIO 平台和 Arm 工具链。若工具链下载失败，可在 `platform_packages` 里指定本地 PlatformIO 工具链包。板卡镜像使用现有的 `ld/app.ld` 和 C 启动入口。启动代码会在 `.data` 和 `.bss` 初始化后执行 C++ 静态构造函数。全局构造只适合初始化数据，硬件访问从 `Board::begin()` 开始。构建关闭异常与 RTTI。

## 使用

```cpp
#include "mpk4/bsp.hpp"

int main()
{
    mpk4::Board::begin();
    for (;;) {
        mpk4::Board::poll();
        mpk4::UsbMidiPacket packet{};
        while (mpk4::UsbMidi::read(packet)) {
            // packet 是 USB-MIDI 1.0 的四字节事件。
        }
        mpk4::InputEvent event{};
        while (mpk4::Controls::read(event)) {
            if (event.kind == mpk4::InputKind::padOn) {
                mpk4::Leds::pad(event.index, 20, 0, 16);
            } else if (event.kind == mpk4::InputKind::padOff) {
                mpk4::Leds::pad(event.index, 0, 0, 0);
            }
        }
    }
}
```

| 接口 | 能力 |
| --- | --- |
| `Board` | 时钟、板级初始化、20 µs tick、毫秒计数、watchdog、读取序列号及进入 bootloader。晶振启动失败时 `begin()` 返回 `false`，USB 保持关闭。 |
| `Controls` | 25 键双触点力度、面板按钮、8 个打击垫、8 个无尽旋钮、编码器、弯音与调制轮、延音踏板，以及原始矩阵和 ADC。脚踏板接口返回物理电平，上层可按极性解释。 |
| `Leds` | Pad RGB、按钮灯和节拍提示。亮度范围 0–32。 |
| `Display` | 160 × 80 RGB565。单个 25 KiB DMA 帧缓冲。`draw()` 返回 `false` 时，调用方可下一轮重试。Canvas 仅在回调期间有效。 |
| `UsbMidi` | 单端口 USB MIDI 1.0 收发、厂商 HID 模式探测。应用定期排空 `UsbMidi::read()`，可响应现有刷写器进入更新模式的 SysEx。 |
| `DinMidi` | 31,250 baud DIN MIDI OUT。发送路径在定时器服务中。队列满时 `write()` 返回 `false`，调用方决定重试。 |
| `MidiClock` | 24 PPQN 内部节拍，可选转发至 DIN 或供 LED 节拍提示使用。 |

正常用法是在主循环调用接口，`Board::poll()` 服务 USB 和输入，`Controls::read()` 取出事件。USB 写调用返回 `true` 代表已交给发送队列。上板示例固定使用 MIDI 通道 1，键盘起音为 MIDI 音高 48，按键同时发往 USB 与 DIN。屏幕展示键和 Pad 状态，最上方绿条表示 USB MIDI 已挂载，橙条表示未挂载。

### 输入事件字段

编号从 0 开始，按钮编号由 `Button` 定义。表中省略的字段可忽略。

| `InputKind` | `index` | `value` | `delta` | `sample` |
| --- | --- | --- | --- | --- |
| `keyOn` | 琴键 | 力度 1–127 | 1 表示第二触点先闭合 | 两个触点间隔，20 µs 单位 |
| `keyOff` | 琴键 | | | |
| `padOn` | Pad | 力度 1–127 | | 峰值，10 bit |
| `padOff` | Pad | | | |
| `buttonDown` / `buttonUp` | `Button` 编号 | | | |
| `knob` | 旋钮 | | 有符号步进 | 距上一步的毫秒间隔 |
| `encoder` | | | 有符号卡位步进 | |
| `wheel` | `Wheel` 编号 | | 弯音 −8192 到 8191，或调制 0–127 | 滤波后的 ADC 值 |
| `pedal` | | 物理高低电平，1 为高 | | |
| `matrix` | 扫描行 | 当前闭合位 | | 变化位 |
| `adc` | ADC 通道 | MUX 位置 | | ADC 值 |

用 `Controls::enableRawEvents(true)` 打开最后两类诊断事件。高频采样可直接读 `Controls::adc()`、`knobWipers()` 和 `matrixBits()`。以事件为输入的应用可用 `droppedEvents()` 和 `droppedMatrixEvents()` 监测队列积压。

## 打包、离线校验与刷写

先准备 OPEN MPK4 工具认可的原厂 v1.41。可以导入已有的镜像，也可以运行 `python tools/fetch_stock.py` 从官方安装包提取。

```sh
python tools/fetch_stock.py --from-file /path/to/MPKminiIV_v1.41_stock.bin
python tools/mpk4_flash.py flash .pio/build/mpk4/mpk4_app_package.bin
```

上述第二条是离线 dry run。确认输出 `image OK` 后，可以使用下面的命令刷写。

```sh
python -m pip install hidapi mido python-rtmidi
python tools/mpk4_flash.py flash .pio/build/mpk4/mpk4_app_package.bin --write
```

也可使用 `pio run -t flash`，依赖装在运行 PlatformIO 的 Python 环境中。键盘的原厂 USB 更新模式也可通过断开 USB、按住 **SHIFT + UNDO** 再插线进入。更新会擦除应用区和预设区，需保留出厂固件自定义预设时，先用 OPEN MPK4 的工具导出。 [预设备份脚本](https://github.com/giusmarci/open-mpk4/blob/v1.0.0/tools/mpk4_backup.py)

## 来源和范围

- 硬件驱动、TinyUSB 和 ArteryTek/CMSIS 依赖来自 OPEN MPK4 v1.0.0 的开源代码。见 `LICENSE` 和 `NOTICE`。 [OPEN MPK4 v1.0.0](https://github.com/giusmarci/open-mpk4/tree/v1.0.0)
- 原厂 v1.43 用于交叉核对 GPIO 复用、LCD SPI2 初始化和 USB 描述符。压缩包内没有原厂镜像或更新器。 [硬件记录](https://github.com/giusmarci/open-mpk4/blob/v1.0.0/docs/hardware/hardware-map.md)
- USB 演奏端口拓扑沿用 OPEN MPK4 的单端口设计。DAW 多端口、专有预设协议、宿主机插件集成及 Flash 存储属于独立的应用层功能。

## 验证记录

使用 PlatformIO Core 6.2 与本地 Arm GNU 13.2 完成编译，示例占用 23,896 B 应用 Flash、34,348 B 静态 RAM，链接脚本另预留 4 KiB 栈。我用原厂 v1.41 完成了应用包的离线刷写校验。

在外设模型里，固件从 bootloader 的应用入口成功启动，切换了向量表，执行了 C++ 全局构造并进入主循环。双触点测试产生了对应的力度按下和释放事件。对上传的原厂 v1.43，比较的 44 个 GPIO 的引脚模式、上下拉和复用一致，输出引脚的驱动类型也一致。LCD 的 100 个 SPI2 初始化字节和 D/C 电平全部匹配。实体设备上的 USB 枚举、演奏和刷写仍需实测。
