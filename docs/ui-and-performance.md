# 面板交互、演奏引擎与灯光显示

本文档基于 [src/firmware/controller.hpp](../src/firmware/controller.hpp)、[src/firmware/controller.cpp](../src/firmware/controller.cpp)、[src/firmware/panel.cpp](../src/firmware/panel.cpp)、[src/firmware/program.cpp](../src/firmware/program.cpp) 与 [src/firmware/palette.hpp](../src/firmware/palette.hpp) 整理，描述当前固件实现的所有面板操作、菜单字段、演奏时序、LED 反馈与 LCD 版式。

## 1. 主循环与页面状态机

主循环（[main.cpp](../src/firmware/main.cpp)）每轮依次执行 `Board::poll()` → 更新 USB 挂载态 → `controller.advance(now, ticks)` → 消费全部 `Controls::read()` 输入事件 → 同步键盘力度曲线 → 消费最多 16 个 USB-MIDI 包 → 服务截屏导出（`ScreenDump`）与 DIN 发送 → 每 5 ms 刷新面板灯 → 距上帧 ≥ 30 ms 且未在截屏/DMA 空闲时刷新 LCD → `serviceStorage()`。

`mpk4::stock::Screen` 共定义了 **16 个页面状态**：

- **主页**：`home`（显示本地主页、本地控件浮层，或在宿主接管时显示宿主画面/DAW 参数浮层）
- **预设管理**：`load`、`save`、`savePending`、`saveDone`、`saveProtected`（2 s 后自动退回 `save`）、`editProtected`（2 s 后自动回 `home`）
- **编辑与全局设置**：`program`（等待选择 Pad/Knob）、`pad`、`knob`、`global`
- **演奏设置**：`arp`、`repeat`、`chord`、`scale`、`pattern`

```mermaid
flowchart TD
    Home["主页 (home)"]
    Home -->|"SHIFT + PLUGIN/DAW"| Load["Load Program"]
    Home -->|"SHIFT + OCT+"| Save["Save To"]
    Home -->|"SHIFT + OCT-"| EditCheck{"当前预设受保护？"}
    EditCheck -->|是| EditProt["editProtected (2 s → home)"]
    EditCheck -->|否| Prog["Program Edit"]
    Prog -->|"打击垫 / 旋钮"| Editors["Pad Edit / Knob Edit"]
    Home -->|"SHIFT + LOOP"| Global["Global (14 项)"]
    Home -->|"SHIFT + ARP / 按住 ARP"| Arp["Arp Setup (13 项)"]
    Home -->|"SHIFT + NOTE REPEAT / 按住 NOTE REPEAT"| Repeat["Note Repeat (2 项)"]
    Home <-->|"SHIFT + PAD 6 / PAD 8 (开关切换)"| ChordScale["Chord Setup / Scale Setup"]
    Arp -->|"按住 ARP + 第 22 键 (index 21)"| Pattern["Pattern Edit (7 项)"]
    Editors & Global & Arp & Repeat & ChordScale & Pattern & Load & Save -->|"单按 PLUGIN/DAW"| Home
```

## 2. 按键、快捷键与旋钮操作

### 面板按钮与编码器行为

| 按键 / 组合 | 动作与输出 |
| --- | --- |
| **PLUGIN/DAW** | 非主页时直接回 `home`；在 `home` 时按原厂行为在 **DAW（槽 0）** 与 **Plugin/SIC（槽 1）** 之间切换 |
| **SHIFT + PLUGIN/DAW** | 打开 `Load Program`（候选从当前槽开始；非槽 15 时向上限制到槽 14，仅在当前就是 NKS 槽 15 时保留候选 15） |
| **SHIFT + OCT+** | 打开 `Save To`（可浏览全部 16 槽；按下编码器检查 `bytes[0x18]` 保护位，否则写入并进入保存流程） |
| **SHIFT + OCT-** | 打开 `Program Edit`（受保护槽显示保护提示 2 s）；按 Pad 进入 `Pad Edit`，转 K1–K8 进入 `Knob Edit` |
| **SHIFT + LOOP** | 打开 `Global`；若先按住 `SHIFT` 再按 `LOOP`，本次按下及松开会抑制 `LOOP` 的 CC 74 发送 |
| **ARP / NOTE REPEAT** | 短按（`< 500 ms` 且未触发快捷键）切换对应功能开关；在主页按住打开临时菜单，松开恢复主页（经由 `ARP + 第 22 键` 进入 `Pattern Edit` 后不退回主页）；`SHIFT + 按键` 打开常驻菜单 |
| **OCT− / OCT+** | 调整实时八度（范围 `-4..+4`，内部 `0..8`，默认 `4`）；两键同时按下归零，并向 Plugin 口（Cable 2）回复 `0x3B` |
| **BANK** | 切换打击垫 Bank A / B，并向 Plugin 口回复 `0x3A` |
| **LATCH / SHIFT + LATCH** | 单按切换 Arp Latch（关闭 Latch 同时关闭 Freeze）；`SHIFT` 组合切换 Pad 全力度（Full Level） |
| **TAP / SHIFT + TAP** | 内部时钟下单按敲拍测速（取 `Taps - 1` 次间隔均值，范围 250–2000 ms）；`SHIFT` 组合切换节拍器（Channel 10 Note 37） |
| **导航编码器** | 主页旋转发送 CC 14（相对有符号值），按下/松开发送 CC 13（按按下时的页面锁定目标，即便中途退回菜单也成对释放）；菜单内旋转移动字段或调值，按下切换浏览/编辑态或确认动作 |
| **走带与控制 CC** | `UNDO`(73)、`LOOP`(74)、`PLAY`(76)、`REC`(77)、`OVERDUB`(78)、`TAP`(82) 固定发往 DAW 口（Cable 1）；`Trnspt = wOff`（`bytes[0x1b] == 1`）时松开才发 0；未按 `SHIFT` 且 `DINsrc = INT` 时 `PLAY/REC/OVERDUB` 同步发往 DIN；`SHIFT`(17) 发往 DAW 口及 `bytes[0x112]` |

### 按住键与打击垫快捷键

| 组合 | 效果 |
| --- | --- |
| **按住 ARP + 琴键 1–8** | 设置 Arp `DIV`（`1/4` 至 `1/32T`） |
| **按住 ARP + 琴键 9–15** | 设置 Arp `MODE`（`UP / DWN / EXC / INC / ORD / RND / Chord`） |
| **按住 ARP + 琴键 16–19** | 设置 Arp `OCT`（`1–4`） |
| **按住 ARP + 琴键 20 / 21 / 22** | 打开 `Arp Setup → SWING` 并进入编辑 / 切换 `Pattern` 开关 / 打开 `Pattern Edit` |
| **按住 ARP + 琴键 23 / 24 / 25** | 切换 `Mutate` / 切换 `Freeze` / 切换时钟源（`Int / Ext`） |
| **按住 NOTE REPEAT + 琴键 1–8 / 25** | 设置 Note Repeat `DIV` / 切换时钟源（临时菜单下切到 `Arp Setup → Clock` 显示） |
| **按住 ARP 或处于 `Arp Setup` / `Global` 时转 K1–K8** | K1–K7 依次直调 `DIV / SWING / MODE / OCT / LATCH / Clock / GATE`（累计步进阈值分别为 `11 / 6 / 11 / 11 / 11 / 11 / 4` 个 2° 步进，`SHIFT` 下步进 ÷ 4，反转方向重置累计）；K8（阈值 `4`）跳转并编辑 `Global → Tempo`（即便已到边界仍选中该项） |
| **SHIFT + PAD 1–4** | 按 Pad 路由发送 CC 32–35（127/0）；其中 PAD 2/3/4 同步切换 Pad 模式为 `PC(1) / CC(2) / Note(0)` 并在活跃控制端口回复 `0x2A` |
| **SHIFT + PAD 5 / 7** | 切换 `Chord` / `Scale` 开关 |
| **SHIFT + PAD 6 / 8** | 打开或退出 `Chord Setup` / `Scale Setup` 菜单 |
| **Pattern Edit 下按 PAD 1–8（A/B）** | 当前字段为 `Patt#` 或 `Save?`（`field >= 5`）时直接切换对应 1–16 号 Pattern 槽；否则按 `View` 编辑对应步进：`Acc`（关 → 开 → 重音 → 关）、`Sust`（翻转延音）、`Ratch`（翻转 Ratchet） |

## 3. 全部菜单字段与范围

菜单采用双行纸白高对比卡片（分隔线 `x = 91`，右列滑动轨道 `x = 155`），浏览态高亮标签、编辑态高亮数值；`Pad Edit` 与 `Knob Edit` 内切换同类目标时保留当前字段与编辑态。

| 页面 | 字段顺序与取值范围 | 说明 |
| --- | --- | --- |
| **Global** (14) | `MidiCh`(1–16)、`PadCh`(1–16)、`Oct`(-4..+4)、`KTrns`(-12..+12)、`Tempo`(30–240)、`Taps`(2–4)、`Aft`(Off/Chan/Poly)、`Toggle`(Off/On)、`FullVel`(Off/On)、`Trnspt`(nOff/wOff)、`KbdCrv`(Light/Norm/Heavy)、`KnobM`(Abs/Rel)、`Sust`(Norm/Inv)、`DINsrc`(USB/INT) | DAW/Plugin 槽（0–1）锁定 `PadCh`；`KnobM` 一次改写全部 8 个旋钮；`Sust` 与 `DINsrc` 在按编码器退出编辑时提交 Flash |
| **Arp Setup** (13) | `Enable`(Off/On)、`MODE`(7 种)、`DIV`(8 种)、`OCT`(1–4)、`SWING`(50%–75%)、`Mutate`(Off/On)、`Mut%`(0%–99%)、`Rnd%`(1%–99%)、`Clock`(Int/Ext)、`GATE`(10%–99%)、`Freeze`(Off/On)、`FrzCh#`(1–16)、`LATCH`(Off/On) | `DIV` / `SWING` 实时重对齐门限；`MODE` / `OCT` 到循环边界生效 |
| **Note Repeat** (2) | `Enable`(Off/On)、`DIV`(8 种) | 与 Arp 共用 `SWING` 与 `Clock` |
| **Chord Setup** (6) | `Mode`(Off/On)、`Type`(1-3-5/+7/+7+9/Maj7/Min7/Dom7)、`Key`(C..B)、`Scale`(19 种)、`Inv`(None/1st/2nd/3rd)、`Non-S`(Trans/Igno) | `Inv` 仅在按住 `SHIFT` 弹奏时应用；五声音阶与布鲁斯音阶（索引 4/5/12）采用原厂固定和弦指法表 |
| **Scale Setup** (4) | `Mode`(Off/On)、`Key`(C..B)、`Scale`(19 种)、`Non-S`(Trans/Igno) | 与 `Chord Setup` 共享 `Key`、`Scale`、`Non-S` 参数 |
| **Pad Edit** (6) | `MidiCh`(1–16)、`Note#`(0–127)、`PC#`(0–127)、`CC#`(0–127)、`Off C`(0–127)、`On C`(0–127) | `MidiCh` 全局于当前预设的所有 Pad；后 5 项按当前 Bank A/B（1–16）独立存储 |
| **Knob Edit** (4) | `CC#`(0–127)、`LoVal`(0–127)、`HiVal`(0–127)、`Mode`(Abs/Rel) | 值变化且 USB 在线时向活跃宿主端口发出 `0x6A` 通知（沿用原厂 `0x27 + 4*target + field` 索引） |
| **Pattern Edit** (7) | `Patt`(Off/On)、`View`(Acc/Sust/Ratch)、`Style`(Skip/Rest)、`Length`(8/16)、`Ac Amt`(10–100)、`Patt#`(1–16)、`Save?`(No/Yes) | `Patt#` 选槽写入新索引并标脏；`Save? = Yes` 确认后保存 401 B 完整 `PatternBank` 快照 |

## 4. 96 PPQN 演奏与时钟引擎

- **内部与外部时钟**：
  - 内部驱动以 **96 PPQN** 步进（`pulsePeriodNumerator = 60 × 50000 × 256 / 96`），菜单允许 `30–240 BPM`，SysEx `0x6C` 与内部钳位允许 `30–300 BPM`。若主循环延迟超过 24 脉冲，自动调用 `seekRates()` 追赶相位。
  - 外部时钟（`Clock = Ext`）监听 USB Cable 0–3 的实时字节：`0xFA` Start 重置时钟并设 `skipFirstClock_` 吸收首个 `0xF8`；每个 `0xF8` 触发 1 次主脉冲并按实测周期插值 3 个子脉冲；`0xFC` Stop 立即释放生成音符；`0xF2` SPP 按 `position × 24` 定位；超过 1 秒（`50000` ticks）无 `0xF8` 自动停音。
- **Pattern 步进与 Arp 实时编辑**：
  - 每个 Pattern 步含 4 个标志位：`stepOn(1)`、`stepAccent(2)`、`stepSustain(4)`、`stepRatchet(8)`。`Style = Skip(0)` 在休止步仍推进音符序列下标，`Rest(1)` 仅在发声步推进；切换 Pattern 槽在运行中推迟到当前循环边界（`arpGrid_ % length == 0`）换入。
  - 运行中调整 `DIV` 或 `SWING` 时，在下一脉冲通过 `syncArpTiming()` 从当前 Swing 节拍对起点按整数截断重算门限与 Ratchet 子步，保留既有的延音音符与步进游标；`GATE` 在下一音符触发时生效。
- **Freeze 路由**：开启 Freeze 时自动开启 Arp 与 Latch 并锁定当前音符组，随后琴键的直奏音符通过 `FrzCh#` 独立音轨和声卡计数器发送，与 Arp 音符互不抢占释放。

## 5. 显示渲染与面板灯光

- **字库与主页**：字库源自 `bitcount--BitcountSingle-Regular-10px.bdf.gz`（95 个可打印 ASCII 字符，单元高度 8 px；小字 1×，大字 2×）。主页顶栏显示 2 位固定槽位徽标 `01–16` 与预设名（超宽时停顿 1.5 s 后每 100 ms 滚屏 1 px），次行右侧显示 `BPM xxx` 或 `BPM EXT`。
- **本地控件浮层**：仅在 `home` 且无宿主接管（`!screenOwner_`）时显示，持续 **3 秒**（`3000 ms`）：
  - 绝对旋钮：旋钮名（空则 `Knob N`）+ 3 位数 + 单向进度条；相对旋钮显示 `INC` / `DEC`
  - Pad：显示 `PAD-1..PAD-16` 与力度/压力值（PC 模式显示 `---`；Poly 触后松手刷新 `000`）
  - 弯音轮与调制轮：`PITCH`（5 位数与双向中心条）与 `Modulation`（3 位数与单向条），量化输出变化时刷新
- **面板灯与优先级**：
  - 开机预加载前按钮统一处于 1/16 微亮（`dim = 4/64` → BSP `2/32`）。
  - Pad RGB 渲染优先级：**`SHIFT` 模式指示（Pad 2–8） > `Pattern Edit` 步/槽状态 > 宿主颜色覆盖（`0x70` 或音符反馈） > 预设 Pad 按下/待机色**。
  - 按钮 PWM 支持两路双色灯（`Bank`、`Plugin/DAW`）；其余按钮优先采用宿主反馈状态（常亮 0–6、与 BPM 同步呼吸 7–10、与 BPM 同步闪烁 11–15），否则显示本地八度 250 ms 闪烁、Arp/Note Repeat 100 ms 确认闪烁、Tap 节拍闪烁或开关常亮。Preset 切换或 `0x64 00` 覆写工作预设时会清除 `Tap / − / + / Shift` 的宿主灯反馈，同时**跨槽保留五颗走带灯（`Undo / Loop / Play / Record / Overdub`）的宿主反馈与效果相位**。
