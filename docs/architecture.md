# 系统架构与硬件抽象

本文档基于 [platformio.ini](../platformio.ini)、[ld/app.ld](../ld/app.ld)、[lib/mpk4-bsp/](../lib/mpk4-bsp) 与 [src/firmware/main.cpp](../src/firmware/main.cpp) 整理，说明编译目标、Flash 分区、事务存储、启动流程与 BSP 分层设计。工程模板、`mpk4-bsp` 板级支持库与基础镜像/刷写工具链直接承接自上游 [LiPolymer/MPK-mini-IV-platformio](https://github.com/LiPolymer/MPK-mini-IV-platformio)（其底层硬件驱动与存储方案源自 [open-mpk4](https://github.com/giusmarci/open-mpk4)）。

## 1. 模块分层与构建环境

```mermaid
flowchart TB
    subgraph Apps["上层应用 (src/)"]
        FW["src/firmware/ · 主固件 (env: mpk4)"]
        BR["src/bringup/ · 硬件自检 (env: bringup)"]
    end
    subgraph BSP["板级库 (lib/mpk4-bsp/)"]
        API["include/mpk4/ · bsp.hpp, storage.h, usb_midi.hpp, key_curves.h"]
        IMPL["src/ · bsp.cpp, display.cpp, storage.c"]
        HAL["src/hal/ · startup, clock, board, inputs, timed, usb_*"]
        VENDOR["vendor/ · TinyUSB 0.21.0, AT32F402_405 SDK v2.1.5, CMSIS"]
    end
    FW --> API
    BR --> API
    API --> IMPL --> HAL --> VENDOR
```

- **构建配置**（[platformio.ini](../platformio.ini)、[boards/mpk_mini_iv.json](../boards/mpk_mini_iv.json)、[scripts/build.py](../scripts/build.py)）：
  - MCU 为 **AT32F405RCT7**（Cortex-M4，256 KiB Flash，96 KiB SRAM，主频 216 MHz）。
  - C11（`-std=gnu11`）与 C++17（`-std=gnu++17 -fno-use-cxa-atexit`），关闭异常与 RTTI，软浮点（`-mfloat-abi=soft`），`-nostartfiles` 配合自定义向量表与启动代码。
  - 两个环境共用 `lib/mpk4-bsp`（`library.json` 禁用静态库归档 `libArchive: false`，以确保中断向量与弱符号直接参与链接）：
    - `mpk4`（默认）：编译 `src/firmware/`，`custom_firmware_version = 01.43`（生成 `FW_VERSION_BCD=0x0143`）。
    - `bringup`：编译 `src/bringup/`，`custom_firmware_version = 41.00`。
- **应用包生成**（[scripts/package.py](../scripts/package.py)、[tools/mkimage.py](../tools/mkimage.py)）：
  - 构建完成后从 `firmware.elf` 提取 `__storage_start` 与 `__storage_end` 符号，调用 `mkimage.py --app-package` 生成 `mpk4_app_package.bin`。
  - 应用包格式为 `app_bytes + 56B 小端页脚`（`mpk4_layout.PKG_FOOTER`，魔数 `OPENMPK4APP\0`、格式版本 `1`、BCD 版本、应用长度、存储区起止偏移及应用字节 SHA-256，与上游 `MPK-mini-IV-platformio` / `open-mpk4` 工具链保持兼容），不含任何原厂二进制数据。

## 2. Flash 分区与启动链路

### Flash 地址空间（[ld/app.ld](../ld/app.ld) & [tools/mpk4_layout.py](../tools/mpk4_layout.py)）

| Flash 地址范围 | 偏移范围 | 容量 | 归属与用途 |
| --- | --- | ---: | --- |
| `0x08000000–0x08005FFF` | `0x00000–0x05FFF` | 24 KiB | Akai 原厂 Bootloader（刷写工具逐字节保留，Bootloader 不自擦） |
| `0x08006000–0x0800BFFF` | `0x06000–0x0BFFF` | 24 KiB | Bootloader 暂存副本（须与 `0x00000` 一致，避免原厂镜像校验回写出错） |
| `0x0800C000–0x0802BFFF` | `0x0C000–0x2BFFF` | 128 KiB | **`FLASH` 应用区**：向量表位于 `0x0800C000`，Bootloader 跳转至 `*(0x0800C004)` |
| `0x0802C000–0x080387FF` | `0x2C000–0x387FF` | 50 KiB | **`STORAGE` 事务存储区**：25 个 2 KiB 扇区，镜像构建时填 `0xFF`（空） |
| `0x08038800–0x08038FFF` | `0x38800–0x38FFF` | 2 KiB | 含 `APP_VALID` 标记（`0x38FFE/F`，从原厂镜像复制；任一字节为 `0xFF` 将停留更新模式） |
| `0x08039000–0x0803EFFF` | `0x39000–0x3EFFF` | 24 KiB | 原厂应用数据页（若原厂数据仍驻留则由主固件作启动兜底读取，干净打包下为 `0xFF`） |
| `0x0803F000–0x0803F7FF` | `0x3F000–0x3F7FF` | 2 KiB | **`PROTECTED` 设置备份页**：Bootloader `C1`/`C2` 不擦写此页，逐字节从原厂复制 |
| `0x0803F800–0x0803FFFF` | `0x3F800–0x3FFFF` | 2 KiB | **`SETTINGS_PAGE`**：序列号、滚轮校准、键盘曲线、尾标（VID/PID、布局字节、版本号与 sum16 校验） |

`ld/app.ld` 与 `mpk4_layout.storage_errors()` 共同强制约束：存储区必须对齐 2 KiB 扇区，且完全位于 Bootloader `C1` 更新擦除区间 `[0x06000, 0x3F000)` 之内、同时避开 Bootloader、`APP` 代码、`APP_VALID` 扇区与 `0x3F000–0x3FFFF` 保护设置区。

### 启动、向量表与故障恢复（[startup.c](../lib/mpk4-bsp/src/hal/startup.c)、[clock.c](../lib/mpk4-bsp/src/hal/clock.c)）

1. **重置现场**：Akai Bootloader 跳转至应用时中断仍关闭，MSP 与 `SCB->VTOR` 仍指向 Bootloader。`Reset_Handler` 立即设置 `_estack`（4 KiB 栈预留），`reset_c()` 禁用 SysTick 与所有 NVIC 中断并脉冲复位全部用到的外设（GPIOA–D/F、DMA1/2、OTGHS/FS1、TMR3、SPI1/2、USART1、ADC1）。
2. **SRAM 向量表与 `.ramfunc`**：由于 AT32F405 为单 Bank Flash，擦除 2 KiB 扇区期间（13–16 ms）CPU 无法读取 Flash。启动代码将 `.data`、`.ramfunc` 复制到 SRAM，并将 120 项向量表（16 系统异常 + 104 IRQ）复制至 512 字节对齐的 `ram_vectors` 后重设 `SCB->VTOR`。
3. **复位标志与看门狗**：`startup.c` 将 `CRM->ctrlsts` 锁存至 `g_reset_flags` 并立即清零（`rstfc`）。意外故障或 `Fault_Handler` 执行 `NVIC_SystemReset()`，使 Bootloader 检测到软件复位标志而停留在 HID 更新模式便于救砖；正常运行时由 LICK 驱动的独立看门狗（`WDT_MIN_MS = 250` ms）仅在 `g_ticks` 推进时于主循环喂狗，看门狗复位不带 POR/SW 标志，将直接重启进入应用。
4. **时钟初始化**：`clock_init()` 先回退到 HICK，配置 6 等待周期（`FLASH->psr = 0x156`）与 1.3 V LDO，随后尝试起振 12 MHz HEXT 经 PLL 倍频至 **216 MHz**（USB `PLLU / 18 = 48 MHz`）。若外部晶振起振失败，`Board::begin()` 返回 `false` 并保持 USB 关闭，其余本地外设以 8 MHz HICK 运行。

## 3. BSP 硬件抽象与中断调度

| 模块 | 硬件资源 | 关键实现与参数（[board.c](../lib/mpk4-bsp/src/hal/board.c)、[inputs.c](../lib/mpk4-bsp/src/hal/inputs.c)） |
| --- | --- | --- |
| **50 kHz 核心节拍** | `TMR3`（20 µs，RAMFUNC） | 每次中断推进 `g_ticks`、扫描 1 行矩阵、采样正交编码器并运行 `timed_tick()`；每 5 拍（100 µs）依次完成 ADC 读取、ADC 触发与 LED 帧步进；按需通过 `PendSV`（最低优先级）调度 `board_service` |
| **矩阵按键** | 11 驱动线 × 8 感应线 | 每拍扫描 1 线（220 µs 完整扫一遍）；25 个琴键采用双触点时间差算力度（4 段折线，黑键 × `0.9`）；面板按钮 10 ms 按下消抖、即时释放 |
| **ADC 与多路复用** | `ADC1`（PA0–PA5）+ MUX（PB0–PB2）+ `DMA1_CH2` | 先切换 MUX 再等待 **20 µs**（1 tick）才触发转换，留出高阻抗 FSR 打击垫采样节点建立时间，消除邻通道鬼影 |
| **打击垫** | 8 路 FSR（10-bit） | 起音阈值 `209`、释放阈值 `62`、峰值采样窗口与最短释放间隔 `1001` tick（约 20 ms），触后每 `2501` tick 更新（初次延迟 `10000` tick），经 `stock_pad_velocity()` 查表映射（1,024 项与原厂逐值对齐） |
| **旋钮 / 滚轮 / 踏板** | 8 路双滑臂电位器、弯音/调制轮、PA7 | 旋钮静止 `200 ms` 后需转动 `6°` 唤醒，连续转动每 `2°` 发出一步；弯音轮中心 ±300 死区输出 `-8192..8191`，滞回滤除 `<21` 抖动，优先读取 `SETTINGS_PAGE` 校准值；踏板 5 ms 消抖 |
| **LED 链与单灯** | `SPI1`（PB3/PB5）+ `DMA1_CH3` + PB4/PB8 + PB7/PB9 | 40-bit 移位链 + 独立 GPIO（`SHIFT` PB9、`LOOP` PB7），共 42 路；32 级软件 PWM（每帧 200 µs）；节拍开始时调用 `led_beat_now()` 立即重装 PWM 帧以对齐鼓点 |
| **LCD 显示** | ST7735S 类 160×80 RGB565，`SPI2` + `DMA1_CH1` | 13.5 MHz SPI，行偏移 `24`，单一 25 KiB 帧缓冲（小端内存中存大端交换字序 `panelWord`）。`Display::draw()` 仅在 DMA 空闲时加锁回调 |
| **DIN MIDI & 时基** | `USART1` TX（PB6，31,250 bps）+ [timed.h](../lib/mpk4-bsp/src/hal/timed.h) | 分级发送队列：实时字节（`>= 0xF8` 与 `0xF2` SPP）优先插队，随后是到期定时包与 256 B 主队列；`MidiClock` 提供硬件定时 24 PPQN（主固件改用自身 96 PPQN 引擎） |
| **USB 复合设备** | `OTGFS1` + TinyUSB + [usb_descriptors.c](../lib/mpk4-bsp/src/hal/usb_descriptors.c) | VID `0x09E8`、PID `0x005D`，176 B 配置描述符；IF0 为 32 B 厂商 HID（响应 `55 4F C4 -> 55 49 E4`）；IF1/IF2 为 5 入 4 出 USB-MIDI 1.0；`UsbMidi::read()` 在 Cable 0 监听固件更新复位 SysEx |

### `mpk4::InputEvent` 字段约定（[bsp.hpp](../lib/mpk4-bsp/include/mpk4/bsp.hpp)）

`Controls::read(event)` 返回 `{ kind, index, value, delta, sample }`，通道索引均从 `0` 开始；调用 `Controls::enableRawEvents(true)` 可开启 `matrix` 与 `adc` 诊断事件：

| `InputKind` | `index` | `value` | `delta` | `sample` |
| --- | --- | --- | --- | --- |
| `keyOn` / `keyOff` | 琴键（0–24） | `keyOn` 力度（1–127） | `1` 表示第二触点先闭合 | 双触点间隔（20 µs 单位，上限 16383） |
| `padOn` / `padOff` | 打击垫（0–7） | `padOn` 力度（1–127） | | 峰值样本（10-bit） |
| `padPressure` | 打击垫（0–7） | 压力（1–127） | | ADC 样本（10-bit） |
| `buttonDown` / `buttonUp` | `Button` 编号 | | | |
| `knob` | 旋钮（0–7） | | 有符号步进（每步 2°） | 距上一步的毫秒间隔（上限 `200`） |
| `encoder` | | | 有符号卡位步进 | |
| `wheel` | `Wheel`（`pitch` / `modulation`） | | 弯音 `-8192..8191`，调制 `0..127` | 滞回滤波后的 12-bit ADC 值 |
| `pedal` | | 引脚电平（`1` 为高） | | |
| `matrix` | 扫描行（0–10） | 当前闭合位掩码 | | 变化位掩码 |
| `adc` | ADC 通道（0–5） | MUX 位置（0–7） | | 12-bit ADC 值 |

## 4. 事务型 Flash 存储与启动回退

### `storage.c` 断电安全机制（[storage.h](../lib/mpk4-bsp/include/mpk4/storage.h)、[storage.c](../lib/mpk4-bsp/src/storage.c)）

- 支持 **19 个逻辑槽**（`STORAGE_SLOTS = 19`，编号 `0–18`），单块最大 `STORAGE_MAX_PARTS = 6` 个扇区（`6 × 2024 = 12,144` 字节）。
- 每扇区头部 24 字节（魔数 `"OMS1"`、单调递增序列号 `seq`、槽号、分片号、总片数、格式号、片长度、总长度、`data_crc`、`hdr_crc`）。
- **原子提交**：`storage_write()` 异步排队，`storage_poll(idle)` 每次最多烧写 4 个 32-bit 字（约 0.17 ms）；所有分片数据写完并读回校验无误、且二次校验源缓冲区未在写入途中被修改后，最后才写入扇区头作为提交标志。老版本扇区随后转为 `S_DIRTY`，仅在 `idle == true` 时每次至多擦除 1 个最旧 `seq` 扇区。
- **RAM 安全约束**：`flash_op()` 位于 `.ramfunc`，操作前屏蔽所有向量不在 SRAM 内的 NVIC 中断（USB 仅暂挂至多 16 ms，硬件会自动 NAK 重传，不丢包），并校验目标地址严格落在 `[__storage_start, __storage_end)` 且对齐。

### 主固件槽位分配与调度优先级（[src/firmware/main.cpp](../src/firmware/main.cpp)）

| 存储槽 | 内容 | 长度 | 兜底读取源（仅当 `storage_read` 无有效记录时） |
| --- | --- | ---: | --- |
| `0–15` | 16 套预设（`DAW`、`PLUGIN`、`USER1–13`、`NKS`） | 275 B | 原厂 Flash `0x0803D000` → 镜像 `0x0803B000`（步距 `0x200`，末字节 `0x5A` 有效） → `factoryProgram(i)` |
| `16` | 当前选中预设槽号（`selectedSlot`） | 1 B | 原厂选择日志 `0x0803A800` 末条有效值 → `0`（DAW） |
| `17` | 16 槽 Pattern 库 + 选中槽号（`patternsSlot`） | 401 B | 原厂 Pattern `0x0803A000` → 镜像 `0x08039800` + 日志 `0x08039000` → 默认 Pattern |
| `18` | 全局永久设置（`Sust` 极性、`DINsrc`）（`globalsSlot`） | 2 B | 原厂设置页 `0x0803F857` → `{Norm, INT}` |

主循环每轮调用 `serviceStorage()`，当 `Controls::idleMillis() >= 25` ms 时允许擦除脏扇区；无写任务时的排队优先级为：**脏预设记录 → 选中槽号 → 已确认的全局设置 → Pattern 库**。
