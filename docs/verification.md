# 离线对照测试、验证范围与待实机核对边界

本项目通过主机端 C++17 测试桩（[tests/replica_host.cpp](../tests/replica_host.cpp)）与基于 Unicorn 的原厂 ARM Thumb 仿真脚本（[tools/verify_replica.py](../tools/verify_replica.py)）持续对照固件源码、编译产物（`firmware.elf` / `mpk4_app_package.bin`）与 Akai 原厂 **v1.43** 参考镜像的行为一致性。

## 1. 离线验证体系与运行方式

执行全量校验需要 Python `unicorn` 与 `pyelftools`、主机 C++17 编译器（`CXX`，默认 `g++`）、已编译的 `mpk4` 构建目录以及一份经过 SHA-256 校验的 v1.43 原厂镜像：

```sh
pio run -e mpk4
python -m pip install unicorn pyelftools
python tools/verify_replica.py /path/to/stock_v143.bin --build .pio/build/mpk4
```

验证链由三层组成：

1. **镜像与 Bootloader 常量门禁**（[mpk4_layout.py](../tools/mpk4_layout.py) / [mkimage.py](../tools/mkimage.py)）：从原厂 Bootloader 机器码反查 16 处文字池常量（`derive_from_bootloader()`），解包 `mpk4_app_package.bin` 组装完整 256 KiB 镜像并检查向量表、存储区约束、`APP_VALID` 与总校验和。
2. **ARM 编译产物直接检查**（`check_usb()`、`check_compiled_undo()`）：直接加载 `firmware.elf` 到 Unicorn：
   - 对比 `tud_descriptor_device_cb`、`tud_descriptor_configuration_cb`（176 B）、`tud_hid_descriptor_report_cb`（52 B）、11 条 USB 字符串描述符与 128 项 RGB 调色板；
   - 驱动编译后的真实 BSP `TMR3_GLOBAL_IRQHandler` 与 LED 移位链状态（模拟 DMA1 通道 3 完成中断），检验 `Undo` 灯（Chain Bit `0x24`）在启动与四类宿主反馈下的 32 级 PWM 占空比。
3. **主机侧控制器与原厂 Thumb 对照**（[replica_host.cpp](../tests/replica_host.cpp) + `check_controller()`）：将 `src/firmware/{controller,program,sysex,panel}.cpp` 与 `display.cpp` 编译为主机二进制，执行单元测试及数百条与原厂 Thumb 函数的逐包/逐脉冲对比。

## 2. 已覆盖的原厂对照项

| 模块 | 对照内容（[verify_replica.py](../tools/verify_replica.py)） |
| --- | --- |
| **USB 与调色板** | 设备/配置/HID 描述符、11 项字符串与 128 项调色板与 v1.43 完全一致 |
| **工厂预设与 Pad 曲线** | 16 槽共 4,400 字节工厂预设逐字节一致；1,024 项 10-bit Pad 力度输出与原厂 `0x0801A800` 一致 |
| **Wire SysEx 与截屏** | 设备识别、`0x13/0x19/0x3B/0x5A/0x60/0x66/0x68/0x6A(0..131)/0x6B/0x6C/0x6D/0x6E` 共 160+ 条回包一致；`0x71/0x72` 屏幕导出分 `30+30+20` 行（38,448 B）逐字节一致 |
| **宿主会话与切换** | 覆盖 DAW/SIC/NKS 有状态交互、跨端口 `0x12/0x2C/0x6A/0x64` 旋钮写回与 NKS 重载测试、4 种初始槽 × 6 种并发启动顺序、跨宿主释放后的 `0x2D` 查询、16 槽 `PLUGIN/DAW` 按键切换及三宿主往返后 DAW 缓冲恢复 |
| **屏幕心跳与行几何** | 2 s 心跳、7 s 超时与重接管序列逐包对比；20 组 SIC/NKS `0x15` 清行坐标、高度与背景保留对比 |
| **本地与宿主浮层** | 原厂 DAW `0x1D` 弹窗（3 s）、本地 Pad/Knob 弹窗（3 s）及 Pitch/Modulation 浮层触发条件与超时对比；主机测试覆盖本地 UI 布局、混合行高重叠防残影及 1.5 s 长文本滚屏 |
| **菜单字段与边界** | `Global`（14 项 × 4 槽）、6 个本地菜单（`Arp/Repeat/Chord/Scale/Pad/Knob` 共 35 行初值与上下限）、4 槽×3 入口共 12 条 `Load/Save/Program Edit` 轨迹、64 条 Arp 旋钮轨迹（含反向清零与 K8 跳 `Tempo`）、5 种预设保存 BPM 与八度保留、以及全部 64 条 Knob Edit `0x6A` 通知 |
| **按键与灯光** | 4 槽双色模式/Bank 灯、16 种宿主反馈灯效（5 ms 采样）、开机前及 16 槽加载/按下/松开 42 路 32 级 PWM、4 槽×750 帧走带灯跨切槽保留、16 槽×`DINsrc`×`Trnspt`×`Shift` 共 1,536 条走带按键边沿（含 `Shift + Loop` 抑制）、以及 56 条导航编码器跨页面按下/松开 `CC 13` 路由 |
| **演奏与时钟引擎** | 1,700+ 次 Scale/Chord 音高映射、24 组 Note Repeat 时值与 Swing 分割、20 组 96 PPQN Arp/Pattern 轨迹（7 模式、向下八度、Mutate/Random、Accent/Sustain/Ratchet/Skip）、及内外时钟下数百条运行中修改 `DIV/SWING/MODE/OCT/GATE`（含 Ratchet/Sustain 重对齐）的逐脉冲对比 |

## 3. 已知局限与待实机验证项

由于上述验证均运行在固件源码测试桩、外设模型与 CPU 仿真器之上，以下场景**尚未经过实机与真实宿主软件联调确认**：

1. **物理硬件与刷写实测**：
   - AT32F405RCT7 实机上的 Windows/macOS/Linux USB 枚举、Windows Kernel Streaming 触发更新模式、HID 实际擦写耗时与断电/异常复位恢复；
   - 物理 FSR 打击垫采样手感（20 µs MUX 稳定延迟优化后的实机表现）、双触点琴键力度、旋钮静止唤醒阈值及编码器消抖；
   - ST7735S LCD 实体面板刷屏观感、SPI2 DMA 与 50 kHz 中断并发调度稳定性；
   - 32 级软件 PWM 的实际视觉亮度、`Shift` 指示色与多键同时按下的时序。
2. **真实宿主联机抓包**：
   - Ableton Live、Bitwig Studio、Studio Instrument Collection（SIC）、Komplete Kontrol 与 Maschine 在真实电脑端下发的 `0x10/0x11/0x14/0x15/0x19/0x1C/0x1D/0x2C/0x2D/0x64/0x6A/0x70` 报文顺序、跨线缆反馈及走带反馈包；
   - 长时间外部 MIDI Clock（`0xF8`）存在宿主机抖动或多端口同时注入时钟时的同步稳定性；
   - 极端多键和弦 + Pattern 循环切换 + 瞬时存储擦除（13–16 ms）叠加下的完整边界轨迹。
3. **未完整覆盖的原厂专有功能**：
   - 仅使用公开参考与观测协议覆盖主要演奏与宿主交互；部分原厂私有命令、产线校准流程与工厂自测指令未作逆向或实现。
4. **独立存储区兼容性**：
   - 复刻固件的用户修改与 Pattern 持久保存在 `0x0802C000–0x080387FF`（`storage.c`），该区域在刷写工具执行 `C1` 时会被整段擦除；原厂固件不会读取该区域。
