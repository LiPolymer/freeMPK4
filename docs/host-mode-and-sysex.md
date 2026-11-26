# 宿主模式、MIDI 路由与 SysEx 协议

本文档基于 [src/firmware/sysex.cpp](../src/firmware/sysex.cpp)、[src/firmware/controller.cpp](../src/firmware/controller.cpp)、[src/firmware/program.cpp](../src/firmware/program.cpp)、[src/firmware/screen_dump.hpp](../src/firmware/screen_dump.hpp) 与 [lib/mpk4-bsp/src/hal/usb_descriptors.c](../lib/mpk4-bsp/src/hal/usb_descriptors.c) 整理，说明当前固件的 USB 虚拟线缆拓扑、宿主切换、屏幕接管与完整 SysEx 指令集。

## 1. USB MIDI 线缆与宿主 Profile 映射

USB 配置描述符暴露 5 条主机到设备线缆（Cable `0–4`）与 4 条设备到主机线缆（Cable `0–3`）：

| Cable | 端口名称（字符串描述符） | 方向 | 对应预设槽 `selected_` | 内部缓存索引 `hostProfile()` | 协议线缆 Profile（`0x19` / `0x1C`） | `0x2D` 查询 / 广播值 | 默认旋钮格式与路由 |
| ---: | --- | --- | --- | ---: | ---: | --- | --- |
| **0** | `MPK mini IV MIDI Port` | 双向 | `2–14`（`USER1–13`） | `-1`（本地） | `0`（无宿主） | `02` / `02` | 按预设定义 → Main 0 |
| **1** | `MPK mini IV DAW Port` | 双向 | `0`（`DAW`） | `1` | `2` | `00` / `00` | Rel → DAW 1 |
| **2** | `MPK mini IV Plugin Port` | 双向 | `1`（`PLUGIN` / SIC） | `0` | `1` | `01` / `01` | Abs → Main 0 + Plugin 2 |
| **3** | `MPK mini IV Software Control Port` | 双向 | `15`（`NKS`） | `2` | `3` | `03` / `0F` | Abs → Main 0 + Soft Ctrl 3 |
| **4** | `MPK mini IV Din Port` | 仅主机→设备 | — | — | — | — | 直通硬件 DIN OUT（31,250 bps） |

> - 宿主文本缓存按 `profileForCable[] = {0, 1, 0, 2}` 索引内部数组（`0`=SIC、`1`=DAW、`2`=NKS），而协议报文上的 Profile 编号为 `hostProfile() + 1`（`1`=SIC、`2`=DAW、`3`=NKS、`0`=无/释放）。
> - 主机发往 Cable 4 的包直接转发至 DIN OUT；当全局 `DINsrc = USB`（`globals_.din == 0`）时，发往 Cable 0 的非 SysEx/MIDI 流也会镜像转发到 DIN OUT。

## 2. 预设加载与宿主握手

当前固件与原厂 v1.43 保持一致，**将“预设槽选择”与“屏幕握手”解耦**：

```mermaid
flowchart TD
    In["入站触发"] --> Sel{"命令类型"}
    Sel -->|"0x2D 设置 / 0x62 / 面板选槽"| Load["load(index): 切换槽位与工作预设"]
    Load --> Notify["notifyProgramChange(): 广播 0x2D 与 0x19"]
    Notify --> Ping{"DAW 或 SIC 槽？"}
    Ping -->|是| Empty19["向 activeHostCable() 发空 0x19 请求状态"]
    Ping -->|否| Done["等待对应握手或留本地页"]
    Sel -->|"0x1C / 0x19 带 Profile"| Cache["按 payload profile 缓存 16B 宿主名"]
    Cache --> Match{"profile == hostProfile() + 1？"}
    Match -->|是| Claim["更新 screenClaim_ 与 screenOwner_，刷新心跳计时"]
    Match -->|否| Bg["仅保留后台缓存，不改变当前预设槽"]
```

- **显式切槽路径**：仅面板操作（主页按 `PLUGIN/DAW` 在槽 `0` 与 `1` 间切换、`Load Program` 选槽）以及 SysEx `0x2D`（载荷 `0–3`，其中 `3` 映射为槽 `15`）、`0x62`（载荷 `1–16` 映射为槽 `0–15`）触发 `load()`。`0x1C` 不再自动切换槽位。
- **广播规则（`notifyProgramChange()`）**：切槽时向 Cable `1`、`2`、`3` 广播 `0x2D <mode>`（`0/1/2/15`）和 `0x19 <profile>`（DAW 为 `2`、SIC 为 `1`、User 与 NKS 为 `0`）；若为 DAW 或 SIC，再向 `activeHostCable()` 发送一条空载荷 `0x19` 主动询问屏幕。
- **NKS 与 SIC 切换策略**：进入 `load()` 时，DAW（槽 `0`）或 SIC（槽 `1`）若匹配此前记住的 `screenClaim_` 可直接保留 `screenOwner_`，而加载 NKS（槽 `15`）会先将 `screenOwner_` 置 `0` 等待重新握手（与原厂行为对齐）。此外，在 SIC（槽 `1`）与 NKS（槽 `15`）之间切换时，目标集成中来自上一次选中期间且未在后台更新的旧行文字会被清空（`textFromPreviousSelection`），但后台期间刚收到的新行文本会保留。

## 3. 工作预设与旋钮配置路由

- **共享工作预设模型**：加载预设时将目标槽的 275 字节复制到工作区 `current_`，并将 8 个旋钮当前累加值初始化为各自 `LoVal`。此后任意 USB 控制口发送的 `0x12`（单旋钮值）、`0x2C`（写全部 8 旋钮模式字节）、`0x6A`（单参数写入）或 `0x64 00`（覆写工作预设）都会直接作用于当前 `current_`，旋钮实时转动即按工作区中的 `mode` 与路由字节（`bytes[0x10f]`）输出。
- **独立路由字节**（`Program::bytes` 偏移 `0x10d–0x112`）：
  - `0x10d`：常规按钮 CC（`Bank`、`−`、`+`、主页编码器 `CC 13`/`CC 14`）目标口
  - `0x10e`：Pad 路由（`0/1/2/3` 分别指向 Cable `1/2/3` 或仅 Main；非 3 时与 Main 并行发出）
  - `0x10f`：旋钮路由（`0/2/3` 发往 Main，`1–3` 发往对应宿主口）
  - `0x110`：琴键路由（Main 必发，`1/2` 另发 Cable `2/3`）
  - `0x111`：强制 Pad Note 模式标记（`0x2B`，置 1 时强制 Pad 以 Note 模式输出）
  - `0x112`：`SHIFT` 按键附加路由

## 4. 屏幕接管、行缓存与 DAW 旋钮浮层

- **缓存与可见性分离**：3 套集成各自拥有独立的 5 行文本与样式缓冲（`hostLines_[3][5]`）。后台期间收到的 `0x10`/`0x11`/`0x14`/`0x15` 会写入对应集成缓冲但不会打断当前屏幕。
- **接管与释放**：
  - 匹配当前槽的 `0x1C` 设置 `screenOwner_` 并刷新计时，但**不会重新点亮此前因释放/超时而隐藏的旧行**。
  - 匹配当前槽且带 Profile 的 `0x19` 则会同步恢复已缓存行的可见性（`line.visible = (line.paintOrder != 0)`），使切回 DAW 等场景无需宿主重发文字即可复原画面。
  - `0x1C 00` 释放时清除 `screenClaim_`，隐藏来源线缆对应缓存并清除其参数弹窗表；若来源是当前活跃线缆，同步清零 `screenOwner_`。USB 断开重连（`setUsb(false)`）清空全部宿主缓存。
- **心跳与超时**（[controller.cpp](../src/firmware/controller.cpp#L1715-L1726)）：当屏幕由当前槽的宿主接管且 USB 在线时：
  - 约 **2 秒**（`100,000` 个 20 µs tick）无屏幕活动发送一次空 `0x19` 心跳；
  - 超过 **7 秒**（`350,000` 个 20 µs tick）仍无回应则主动发 `0x19 00`、撤回归属并隐藏该集成行缓存。
- **行布局、防残影与长行滚动**（[sysex.cpp](../src/firmware/sysex.cpp#L123-L144)、[panel.cpp](../src/firmware/panel.cpp#L251-L280)）：
  - 小字（`font < 2`）行高 16 px、缩放 1×（8 px 字符）；大字（`font >= 2`）行高 24 px、缩放 2×（16 px 字符）。每行按 `paintOrder` 由旧到新绘制。
  - 在 SIC/NKS（`profile != dawProfile`）中绘制某行时，若其纵向范围与另一行已存在字形的垂直包围盒相交，立即清空该旧行的文本缓冲，防止混合字号覆写留下裁切残影。
  - 行宽超过 160 px 时，停顿 1.5 s 后以 100 ms/像素水平滚动。DAW 宿主行启用紧凑空格（半宽空格），以便完整展示如 `1-808 Core Kit` 等标题。
- **DAW 标题与参数弹窗**：
  - DAW 槽（槽 `0`）在无可见宿主行时，本地主页保持显示工作预设名（含 `0x6D` 修改后的名字），仅当存在可见宿主行且主机提供可见名称时采用宿主名。
  - `0x1D` 为对应集成缓存 8 组 8B 名称 + 8B 显示值。当且仅当 **处于主页、当前为 DAW 槽（`selected_ == 0`）、DAW 拥有屏幕（`screenOwner_ == 2`）且目标旋钮名称非空** 时，转动旋钮会在现有宿主行之上覆盖第 1–2 行（`y = 24..71`）居中白字黑底弹窗，保留第 0 行轨道标题与背景色，持续 **3 秒**（`3000 ms`）；活跃端口的 `0x15` 或空文本 `0x10` 会立即关闭弹窗。

## 5. SysEx 协议完整参考

除通用设备查询（`F0 7E <id> 06 01 F7`）外，全部厂商消息采用包头 `F0 47 <deviceId> 5D <cmd> <len_hi> <len_lo> [payload...] F7`（`len = (len_hi << 7) | len_lo`，7-bit 编码）。

### 屏幕、宿主状态与灯光

| 命令 | 方向 / 端口限制 | 载荷格式 | 功能说明 |
| --- | --- | --- | --- |
| `0x10` | H→D，Cable 1–3 | `[font, row, text...]`（text ≤ 32 B） | 写入行字体（`0..4`）与文本（至少含 1 个可见 ASCII，否则清为空行）；空文本同时取消活跃弹窗 |
| `0x11` | H→D，Cable 1–3 | `[row, palette_idx]` | 用 128 色调色板设置行背景并自动匹配黑白前景，设为居中对齐 |
| `0x14` | H→D，Cable 1–3 | `[font, row, align, fg_rgb565(3B), bg_rgb565(3B)]` | 设置行字体、对齐（0 左/1 中/2 右）及 7-bit 打包 RGB565 前景/背景色 |
| `0x15` | H→D，Cable 1–3 | `[row, large_flag]` | 清空行文本（保留背景色），`large_flag` 为 0/1 设字号为 0/2（16/24 px），活跃端口清行同时取消弹窗 |
| `0x19` | 双向 | 空 / `[profile]` / `[profile, name(16B)]` | 空载荷查询状态；带 profile 缓存名称并（在匹配当前槽时）接管及恢复缓冲行可见性 |
| `0x1C` | H→D | `[profile]` / `[profile, name(16B)]` | `1–3` 声明接管当前匹配槽屏幕（不重放隐藏行），`0` 释放屏幕；总回复当前 `0x19` 状态 |
| `0x1D` | H→D，Cable 1–3 | `128 B`（前 64 B 为 8×8B 名称，后 64 B 为 8×8B 值） | 更新对应宿主集成的 8 个旋钮弹窗文本表 |
| `0x70` | H→D，仅活跃口 | `N × 13 B`（`[pad, off_rgb(6B), on_rgb(6B)]`） | 覆盖宿主控制期间的 Pad 灭/亮 RGB 颜色（颜色分量以 2 个 7-bit 字节编码 8-bit） |
| `0x71 / 0x72` | 双向 | 无载荷 | 请求导出 160×80 RGB565 帧缓冲；按 `30 + 30 + 20` 行分 3 条 SysEx（共 38,448 B）返回，RGB565 拆分为 `R5 / G6 / B5` 三字节 |

### 模式、预设、参数与系统控制

| 命令 | 方向 / 端口限制 | 载荷格式 | 功能说明 |
| --- | --- | --- | --- |
| `0x12` | H→D | `[knob(0..7), val]` | 设置指定旋钮当前工作值 |
| `0x13` | 双向 | 空 或 `[curve(0..2)]` | 查询键盘力度曲线（返回索引 + 4 个 14-bit 时间断点 + 黑键比例） |
| `0x2A` | 双向 | 空 / `[mode(0..2)]` | 查询或设置当前 `PadMode`（`0=Note, 1=PC, 2=CC`） |
| `0x2B` | 双向 | 空 / `[flag(0..1)]` | 查询或设置 `bytes[0x111]`（DAW/Plugin 强制 Pad Note 模式标记） |
| `0x2C` | 双向 | 空 / `[mode]` | 查询 K1 模式字节；写入时统一更新当前工作预设全部 8 个旋钮的模式字节 |
| `0x2D` | 双向 | 空 / `[mode(0..3)]` | 查询返回 `0/1/2(User)/3(NKS)`；写入时显式加载 `DAW(0)/SIC(1)/USER1(2)/NKS(15)` |
| `0x2E` | H→D | `[cable_plus_1(0..4)]` | 设置 `padMuteRoute_`（屏蔽向指定线缆发送 Pad 演奏输出） |
| `0x3A` | 双向，仅 Cable 2 | 空 / `[bank(0..1)]` | 查询或切换 Pad Bank A/B |
| `0x3B` | 双向 | 空 / `[octave(0..8)]` | 查询或设置当前八度（内部 `4` 为 0） |
| `0x5A` | 双向 | 无载荷 | 查询设备固定能力信息（32 字节常量响应） |
| `0x60` | 双向 | 4 字节（值忽略） | 返回 11 字节状态：`8 个旋钮值 + bank_ + padMode_ + 活跃 screenOwner_` |
| `0x61` | H→D | `[ch_cc, cc, ch_pc, pc]` | 在来源线缆立即发一条 CC（值 0）与一条 Program Change |
| `0x62` | H→D | `[slot_1_to_16]` | 显式加载预设槽 `slot - 1`（`1..16 → 0..15`） |
| `0x64` | H→D | `[slot(0..16), preset(275B)]` | `0` 直接覆写当前工作预设（`activateProgram`）；`1–16` 更新对应保存槽并标记待写 Flash |
| `0x66 → 0x67` | 双向 | `[slot(0..16)]` | 读取工作预设（`0`）或指定槽位（`1–16`）的 275 字节内容，通过 `0x67` 返回 |
| `0x68 → 0x69` | 双向 | 无载荷 | 回复 `0x69 {0x01}` |
| `0x6A` | 双向 | 查询 `[hi, lo]`；写入 `N×[hi, lo, val]` | 读写索引 `0–131` 的预设/运行参数（见下表） |
| `0x6B` | 双向 | 空 / `1..16 B` | 读取或改写当前编辑中 Pattern 的 16 步标志字节 |
| `0x6C` | 双向 | 空 / `[hi, lo]` | 读取或设置 BPM（7-bit 高低字节，钳位 `30–300`） |
| `0x6D` | 双向 | 空 / `0..16 B` | 读取或改写当前工作预设名 |
| `0x6E` | 双向 | `[knob(0..7)]` | 读取指定旋钮的 16 字节名称 |
| `0x74` | H→D | 无载荷 | 请求重启进入 Akai HID Bootloader（`Board::rebootToBootloader()`） |

#### 275 字节预设（`Program`）与 `0x6A` 参数索引对照

- `0x6A` 索引 `0..1` → `bytes[0x10..0x11]`（`MidiCh`、`PadCh`；写入任意一项会静音发声中的音符）
- `0x6A` 索引 `2` → 实时 `octave_`
- `0x6A` 索引 `3`、`13..19` → 内部运行时 `flags_[1..8]`
- `0x6A` 索引 `4..12` → `bytes[0x14..0x1C]`（依次为 `Taps`、`Aft`、`PadMode`、`Toggle`、`Protect`、`FullVel`、`FullVelFixed`、`Trnspt`、`KbdCrv`）
- `0x6A` 索引 `20..99` → 16 个 Pad 记录（每组 5 B：`Note, CC, PC, OnColour, OffColour`，起始偏移 `0x1D`）
- `0x6A` 索引 `100..131` → 8 个旋钮配置前 4 字节（每组 `CC, LoVal, HiVal, Mode`，起始偏移 `0x6D`，记录步长 20 B，后 16 B 为旋钮名）
- `bytes[0x10D..0x112]` → 6 个路由/模式字节（常规按钮、Pad、旋钮、琴键、Pad 强制 Note、`SHIFT`）
