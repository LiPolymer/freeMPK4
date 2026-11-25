# MPK mini IV v1.43 复刻工程

以用户提供的 256 KiB v1.43 镜像为参照，使用 OPEN MPK4 C++ BSP 重写应用，目标硬件为 AT32F405RCT7。默认编译复刻应用，原 BSP 自检示例仍可单独构建。应用代码、打包方式、对照结果和剩余差异见 [RECONSTRUCTION.md](RECONSTRUCTION.md)。

## 版本历史

`bsp` 和 `r1` 至 `r28` 的历史按原始 BSP 和历次交付快照重建。`r29` 是拆分 BSP 之前的行为基线，后续在 `main` 继续提交。可以用 `git log --oneline --decorate` 浏览，或用 `git diff r27 r28` 比较。提交时间是归档重建时间。

- [RECONSTRUCTION.md](RECONSTRUCTION.md) 记录原厂对照和剩余差异。
- [HOST_MODE_FLOW.md](HOST_MODE_FLOW.md) 记录宿主切换、控制路由和屏幕接管。
- [docs/analysis](docs/analysis) 收录分阶段的分析和流程图。查阅文档里的源码行号时，使用文件名对应的版本标签。
- [tools/ui-preview](tools/ui-preview) 可直接渲染当前固件源码的屏幕场景。预览工具的历史版本标记为 `ui-preview-v1` 至 `ui-preview-v4`。

## 目录结构

| 目录 | 职责 |
| --- | --- |
| `src/firmware/` | 复刻固件的演奏、菜单、宿主协议和预设策略 |
| `src/bringup/` | 使用同一 BSP 的硬件自检 |
| `lib/mpk4-bsp/` | 板级库。公共头文件在 `include/mpk4/`，实现和固定版本的硬件依赖在 `src/` 和 `vendor/` |
| `boards/`、`ld/`、`scripts/` | 板卡定义、链接分区、构建与应用包 |
| `tests/`、`tools/`、`docs/` | 离线回归、预览和刷写工具、行为分析 |

## 编译

安装 PlatformIO Core 后，在本目录编译。

```sh
pio run -e mpk4
```

构建输出在 `.pio/build/mpk4/`。`firmware.elf` 用于调试和查看符号，`firmware.bin` 是链接到 `0x0800C000` 的裸应用，`mpk4_app_package.bin` 是刷写脚本接受的应用包。默认入口在 `src/firmware/main.cpp`。运行 `pio run -e bringup` 可编译 `src/bringup/main.cpp` 的硬件自检。两个环境共用 `lib/mpk4-bsp/` 本地库。

构建使用项目固定的 ArteryTek PlatformIO 平台和 Arm 工具链。若工具链下载失败，可在 `platform_packages` 里指定本地 PlatformIO 工具链包。板卡镜像使用现有的 `ld/app.ld` 和 C 启动入口。BSP 使用工程提供的链接分区和 `FW_VERSION_BCD`，后者由 `scripts/build.py` 从环境配置生成。启动代码会在 `.data` 和 `.bss` 初始化后执行 C++ 静态构造函数。全局构造只适合初始化数据，硬件访问从 `Board::begin()` 开始。构建关闭异常与 RTTI。

## 使用

切换时钟源时，按住 **SHIFT**，短按 **ARP**，松开 **SHIFT**。在 **Arp Setup** 内转动屏幕旁的编码器，从 **Enable** 往后 8 格到 **Clock**。按下编码器、转到 **Int** 或 **Ext**，再次按下确认。按 **PLUGIN/DAW** 回到原来的主页或宿主画面。长按 **ARP** 会暂时打开同一个菜单，松开返回。

**SYNC** 的快捷入口是按住 **ARP** 或 **NOTE REPEAT**，再按最右侧的琴键。按住 **ARP** 转动 **旋钮 6（SYNC）** 也可以切换。Arp 和 Note Repeat 共用这个时钟源。

在 **Arp Setup** 中，K1–K7 分别调 **Div、Swing、Mode、Oct、Latch、Clock、Gate**。转过对应的行程后，屏幕选中该项并进入编辑。K8 跳到 **Global → Tempo**，可调范围为 **30–240 BPM**。用 **SHIFT + ARP** 打开菜单后，可以松开按钮直接转旋钮。

用 **SHIFT + LOOP** 打开 **Global**。转动屏幕旁的编码器选中参数，按一下进入编辑，再按一下回到浏览。DAW 和 Plugin 的 **PadCh** 按 v1.43 镜像的行为保持固定。

按住 **ARP** 可用琴键选择时值、方向和八度，也可以用标有 **PATTERN**、**EDIT**、**FREEZE**、**SYNC** 的琴键切换相应功能。Freeze 保留已有的琶音，之后弹的音符按 **FrzCH#** 路由。建议先用 Latch 留住一组音，再打开 Freeze。按住 **NOTE REPEAT** 后按时值键可改变 Pad 连击速度。

Pattern 编辑用两组 Pad，**View** 可以切换重音、延音和 Ratchet。**Patt#** 选择 1–16 号 Pattern，可用编码器确认，也可以在该项高亮时用 Pad 直接触发。播放期间从下一轮 Pattern 开始应用切换。**Save?** 选 **Yes** 并按下编码器保存。当前编辑的 Pattern 步数据也可以通过 SysEx `0x6B` 读取和更新。

DAW、Plugin 和 Software Control 分别走 USB MIDI 线缆 1、2、3，琴键和常规 MIDI 使用线缆 0。宿主脚本可以申请驱动屏幕、设置旋钮标签和读写模式。复刻应用可处理 NKS 模式请求和面板控制消息。预设索引、参数映射和浏览器来自电脑上的宿主软件。

下面是直接使用 BSP 接口的最小示例。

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
| `Controls` | 25 键双触点力度、面板按钮、8 个打击垫、8 个无尽旋钮、编码器、弯音与调制轮、延音踏板，以及原始矩阵和 ADC。脚踏板接口返回物理电平，上层可按极性解释。另提供输入空闲时间。 |
| `Leds` | Pad RGB、按钮灯和节拍提示。亮度范围 0–32。 |
| `Display` | 160 × 80 RGB565。单个 25 KiB DMA 帧缓冲。`draw()` 返回 `false` 时，调用方可下一轮重试。Canvas 仅在回调期间有效。屏幕导出可以读取原始传输字序的只读帧缓冲。 |
| `UsbMidi` | USB MIDI 1.0 收发，支持主机到设备 5 条线缆、设备到主机 4 条及厂商 HID 模式探测。应用定期排空 `UsbMidi::read()`，可响应现有刷写器进入更新模式的 SysEx。 |
| `mpk4/usb_midi.hpp` | USB MIDI 事件封包、按 CIN 取消息长度和 SysEx 分片头，供应用和屏幕导出共用。 |
| `DinMidi` | 31,250 baud DIN MIDI OUT。发送路径在定时器服务中。队列满时 `write()` 返回 `false`，调用方决定重试。 |
| `MidiClock` | BSP 的 24 PPQN 节拍接口，可选转发至 DIN 或供 LED 节拍提示使用。复刻应用由自己的 96 PPQN 演奏调度器驱动。 |
| `mpk4/storage.h` | Flash 槽的字节记录读写与提交。应用选择数据布局、槽号和允许擦写的空闲时机。 |

正常用法是在主循环调用接口，`Board::poll()` 服务 USB 和输入，`Controls::read()` 取出事件。USB 写调用返回 `true` 代表已交给发送队列。上板示例固定使用 MIDI 通道 1，键盘起音为 MIDI 音高 48，按键同时发往 USB 与 DIN。屏幕展示键和 Pad 状态，最上方绿条表示 USB MIDI 已挂载，橙条表示未挂载。

### 输入事件字段

编号从 0 开始，按钮编号由 `Button` 定义。表中省略的字段可忽略。

| `InputKind` | `index` | `value` | `delta` | `sample` |
| --- | --- | --- | --- | --- |
| `keyOn` | 琴键 | 力度 1–127 | 1 表示第二触点先闭合 | 两个触点间隔，20 µs 单位 |
| `keyOff` | 琴键 | | | |
| `padOn` | Pad | 力度 1–127 | | 峰值，10 bit |
| `padOff` | Pad | | | |
| `padPressure` | Pad | 压力 1–127 | | ADC 样本，10 bit |
| `buttonDown` / `buttonUp` | `Button` 编号 | | | |
| `knob` | 旋钮 | | 有符号步进 | 距上一步的毫秒间隔 |
| `encoder` | | | 有符号卡位步进 | |
| `wheel` | `Wheel` 编号 | | 弯音 −8192 到 8191，或调制 0–127 | 滤波后的 ADC 值 |
| `pedal` | | 物理高低电平，1 为高 | | |
| `matrix` | 扫描行 | 当前闭合位 | | 变化位 |
| `adc` | ADC 通道 | MUX 位置 | | ADC 值 |

用 `Controls::enableRawEvents(true)` 打开最后两类诊断事件。高频采样可直接读 `Controls::adc()`、`knobWipers()` 和 `matrixBits()`。以事件为输入的应用可用 `droppedEvents()` 和 `droppedMatrixEvents()` 监测队列积压。

## 打包、离线校验与刷写

使用这次提供的 v1.43 原厂文件，对应用安装包进行离线校验。同一条命令也可把应用安装包换成 `stock`，检查原厂镜像。

```sh
python tools/mpk4_flash.py flash .pio/build/mpk4/mpk4_app_package.bin --stock "AD41_ICYH113M17_Y1-43_6043(1).bin"
```

上述命令只做离线校验。实际刷写前先退出占用 MIDI 端口的音乐软件，再用同一个原厂文件运行下面的命令。`--write` 会在探测到更新模式后直接擦写。PlatformIO 的 `upload` 目标也会传入 `--write`。

```sh
python tools/mpk4_flash.py flash .pio/build/mpk4/mpk4_app_package.bin --stock "AD41_ICYH113M17_Y1-43_6043(1).bin" --write
```

实际刷写和 `probe` 使用 HID，缺少 `hidapi` 时会尝试通过当前 Python 的 pip 安装。从运行中的固件切入更新模式时，Windows 直连 Kernel Streaming MIDI 输出，其他平台使用 Mido 和 python-rtmidi，缺失时同样尝试安装。

键盘的原厂 USB 更新模式也可通过断开 USB、按住 **SHIFT + UNDO** 再插线进入。更新会擦除应用区和预设区，需保留出厂固件自定义预设时，先用 OPEN MPK4 的工具导出。 [预设备份脚本](https://github.com/giusmarci/open-mpk4/blob/v1.0.0/tools/mpk4_backup.py)

## 来源和范围

- 硬件驱动、TinyUSB 和 ArteryTek/CMSIS 依赖来自 OPEN MPK4 v1.0.0 的开源代码。见 `LICENSE` 和 `NOTICE`。 [OPEN MPK4 v1.0.0](https://github.com/giusmarci/open-mpk4/tree/v1.0.0)
- 原厂 v1.43 用于交叉核对 GPIO 复用、LCD SPI2 初始化和 USB 描述符。压缩包内没有原厂镜像或更新器。 [硬件记录](https://github.com/giusmarci/open-mpk4/blob/v1.0.0/docs/hardware/hardware-map.md)
- 应用用 TinyUSB 运行 v1.43 的多线缆描述符。复刻的板载行为与应用级 SysEx 位于 `src/firmware/`。

## 离线复验

安装 Python 的 `unicorn` 与 `pyelftools`，并准备主机 C++17 编译器。脚本对照用户提供的镜像、ARM ELF 和从源码编译的主机测试程序。

```sh
python -m pip install unicorn pyelftools
python tools/verify_replica.py "AD41_ICYH113M17_Y1-43_6043(1).bin" --build .pio/build/mpk4
```
